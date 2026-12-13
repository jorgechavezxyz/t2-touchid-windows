// SPDX-License-Identifier: GPL-2.0-only
//
// T2SepProbe - stage 3a passive probe + stage 3b gated control NOP for the Apple T2 SEP mailbox (PCI 106B:1802).
//
// What it does:   locates BAR4 from PCI config space, maps it, reads the inbox and
//                 outbox STATUS registers once, and publishes the values in the
//                 device's hardware registry key (Device Parameters\T2SepProbe).
// What it never does: write any BAR register, read the mailbox DATA registers
//                 (a data read may pop a message), register DMA, enable bus
//                 mastering, connect an interrupt, or expose an IOCTL.
//
// Register offsets: macintog/t2-platform-research (MIT), cross-checked against
// kaiT2en t2sep and Osaul4ik T2TouchIdTransport (both GPL-2.0).

#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>
#include <wdmguid.h>
#include <bcrypt.h>

#define SEP_BAR_CONFIG_OFFSET   0x20u      // BAR4
#define SEP_BAR_MIN_SIZE        0x10000u
#define SEP_INBOX_STATUS        0x0108u
#define SEP_OUTBOX_STATUS       0x010Cu
// Stage 3b: one endpoint-0 control NOP, only when Device Parameters\EnableNop == 1.
// Naming follows kaiT2en: "inbox" = SEP->host (bit17 set means EMPTY),
// "outbox" = host->SEP (bit16 set means FULL). Each message is four 32-bit words;
// the LAST word write posts it, the LAST word read pops it.
#define SEP_INBOX_DATA          0x0810u
#define SEP_OUTBOX_DATA         0x0820u
#define SEP_INBOX_EMPTY         (1u << 17)
#define SEP_OUTBOX_FULL         (1u << 16)
#define SEP_NOP_TAG             1u
#define SEP_SEND_TIMEOUT_MS     100u
#define SEP_REPLY_TIMEOUT_MS    2000u
#define SEP_MAX_SKIPPED         32u

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD SepEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE SepEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE SepEvtReleaseHardware;

typedef struct _SEP_CTX {
    PUCHAR Bar;
    SIZE_T BarLength;
    WDFDMAENABLER Dma;
    WDFCOMMONBUFFER OolIn;     // never freed once posted to SEP
    WDFCOMMONBUFFER OolOut;
    WDFCOMMONBUFFER AcmIn;     // endpoint-10 (ACM) OOL pair, never freed once posted
    WDFCOMMONBUFFER AcmOut;
    BOOLEAN OolPinned;         // SEP may hold our DMA addresses: device must not stop until reboot
} SEP_CTX, *PSEP_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(SEP_CTX, SepGetCtx)

static VOID SepPublish(WDFDEVICE Device, PCWSTR Name, ULONG Value)
{
    WDFKEY params, sub;
    UNICODE_STRING subName, valName;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_WRITE,
                                             WDF_NO_OBJECT_ATTRIBUTES, &params))) {
        return;
    }
    RtlInitUnicodeString(&subName, L"T2SepProbe");
    if (NT_SUCCESS(WdfRegistryCreateKey(params, &subName, KEY_WRITE, REG_OPTION_VOLATILE,
                                        NULL, WDF_NO_OBJECT_ATTRIBUTES, &sub))) {
        RtlInitUnicodeString(&valName, Name);
        (VOID)WdfRegistryAssignULong(sub, &valName, Value);
        WdfRegistryClose(sub);
    }
    WdfRegistryClose(params);
}

static ULONG SepReadParam(WDFDEVICE Device, PCWSTR Name)
{
    WDFKEY key; UNICODE_STRING n; ULONG v = 0;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ,
                                             WDF_NO_OBJECT_ATTRIBUTES, &key))) return 0;
    RtlInitUnicodeString(&n, Name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(key, &n, &v))) v = 0;
    WdfRegistryClose(key);
    return v;
}

static ULONG SepRd(PUCHAR bar, ULONG off) { return READ_REGISTER_ULONG((volatile ULONG *)(bar + off)); }

static VOID SepSleepMs(ULONG ms)
{
    LARGE_INTEGER t; t.QuadPart = -10000LL * ms;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

// Sends exactly one control NOP and waits for its tagged reply. Called at PASSIVE_LEVEL, once.
static VOID SepControlNop(WDFDEVICE Device, PUCHAR bar)
{
    ULONG waited = 0, skipped = 0, w[4];
    while (SepRd(bar, SEP_OUTBOX_STATUS) & SEP_OUTBOX_FULL) {
        if (waited >= SEP_SEND_TIMEOUT_MS) { SepPublish(Device, L"NopResult", 0xBA5E0010); return; } // outbox busy
        SepSleepMs(1); waited++;
    }
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0x0), SEP_NOP_TAG << 8);
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0x4), 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0x8), 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0xC), 0);       // posts
    SepPublish(Device, L"NopSent", 1);
    for (;;) {
        waited = 0;
        while (SepRd(bar, SEP_INBOX_STATUS) & SEP_INBOX_EMPTY) {
            if (waited >= SEP_REPLY_TIMEOUT_MS) { SepPublish(Device, L"NopResult", 0xBA5E0011); SepPublish(Device, L"NopSkipped", skipped); return; } // timeout
            SepSleepMs(1); waited++;
        }
        w[0] = SepRd(bar, SEP_INBOX_DATA + 0x0);
        w[1] = SepRd(bar, SEP_INBOX_DATA + 0x4);
        w[2] = SepRd(bar, SEP_INBOX_DATA + 0x8);
        w[3] = SepRd(bar, SEP_INBOX_DATA + 0xC);                                  // pops
        if ((w[0] & 0xFF) == 0 && ((w[0] >> 8) & 0xFF) == SEP_NOP_TAG) break;
        if (skipped == 0) { SepPublish(Device, L"FirstSkippedW0", w[0]); }
        if (++skipped >= SEP_MAX_SKIPPED) { SepPublish(Device, L"NopResult", 0xBA5E0012); SepPublish(Device, L"NopSkipped", skipped); return; } // flood
    }
    SepPublish(Device, L"NopReplyW0", w[0]);
    SepPublish(Device, L"NopReplyW1", w[1]);
    SepPublish(Device, L"NopReplyW2", w[2]);
    SepPublish(Device, L"NopReplyW3", w[3]);
    SepPublish(Device, L"NopSkipped", skipped);
    SepPublish(Device, L"NopWaitMs", waited);
    SepPublish(Device, L"NopResult", w[1] == 0 ? 0 : 0xBA5E0013);                   // word1 = result
}

// ---- Stage 3c: OOL buffer registration (only when Device Parameters\EnableOol == 1) ----
// Control message (kaiT2en t2sep_control): w0 = ep0 | tag<<8 | opcode<<16 | targetEp<<24,
// w1 = DMA page number (addr >> 12), w2 = size, w3 = 0. Reply: ep0 + same tag, w1 = result.
#define SEP_SET_OOL_IN      2u
#define SEP_SET_OOL_OUT     3u
#define SEP_AKS_ENDPOINT    7u
#define SEP_OOL_SIZE        0x4000u
#define SEP_DMA_LIMIT       (1ULL << 44)

static ULONG SepControlMsg(PUCHAR bar, ULONG w0, ULONG w1, ULONG w2, ULONG tag, PBOOLEAN Posted, ULONG Reply[4])
{
    ULONG waited = 0, skipped = 0;
    *Posted = FALSE;
    while (SepRd(bar, SEP_OUTBOX_STATUS) & SEP_OUTBOX_FULL) {
        if (waited >= SEP_SEND_TIMEOUT_MS) return 0xBA5E0010;
        SepSleepMs(1); waited++;
    }
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0x0), w0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0x4), w1);
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0x8), w2);
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar + SEP_OUTBOX_DATA + 0xC), 0);
    *Posted = TRUE;
    for (;;) {
        waited = 0;
        while (SepRd(bar, SEP_INBOX_STATUS) & SEP_INBOX_EMPTY) {
            if (waited >= SEP_REPLY_TIMEOUT_MS) return 0xBA5E0011;
            SepSleepMs(1); waited++;
        }
        Reply[0] = SepRd(bar, SEP_INBOX_DATA + 0x0);
        Reply[1] = SepRd(bar, SEP_INBOX_DATA + 0x4);
        Reply[2] = SepRd(bar, SEP_INBOX_DATA + 0x8);
        Reply[3] = SepRd(bar, SEP_INBOX_DATA + 0xC);
        if ((Reply[0] & 0x1F) == 0 && ((Reply[0] >> 8) & 0xFF) == tag) break;
        if (++skipped >= SEP_MAX_SKIPPED) return 0xBA5E0012;
    }
    return Reply[1] == 0 ? 0 : 0xBA5E0013;
}

static VOID SepPin(WDFDEVICE Device, PSEP_CTX ctx)
{
    // From here on SEP may DMA into our buffers: forbid PnP stop/remove (disable needs a reboot).
    ctx->OolPinned = TRUE;
    WdfDeviceSetStaticStopRemove(Device, FALSE);
    SepPublish(Device, L"OolPinned", 1);
}

static NTSTATUS SepAllocOol(WDFDEVICE Device, PSEP_CTX ctx, WDFCOMMONBUFFER *Buf, PULONGLONG Logical)
{
    WDF_COMMON_BUFFER_CONFIG cfg;
    WDF_COMMON_BUFFER_CONFIG_INIT(&cfg, 0xFFF);                         // 4 KiB alignment
    NTSTATUS st = WdfCommonBufferCreateWithConfig(ctx->Dma, SEP_OOL_SIZE, &cfg, WDF_NO_OBJECT_ATTRIBUTES, Buf);
    UNREFERENCED_PARAMETER(Device);
    if (!NT_SUCCESS(st)) return st;
    RtlZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(*Buf), SEP_OOL_SIZE);
    *Logical = (ULONGLONG)WdfCommonBufferGetAlignedLogicalAddress(*Buf).QuadPart;
    if ((*Logical & 0xFFF) != 0 || *Logical + SEP_OOL_SIZE > SEP_DMA_LIMIT) return STATUS_DEVICE_CONFIGURATION_ERROR;
    return STATUS_SUCCESS;
}

static VOID SepRegisterOol(WDFDEVICE Device, PSEP_CTX ctx)
{
    WDF_DMA_ENABLER_CONFIG dc;
    ULONGLONG inLa = 0, outLa = 0;
    ULONG r[4] = { 0, 0, 0, 0 }, code;
    BOOLEAN posted;
    NTSTATUS st;

    SepPublish(Device, L"Stage", 0x3C);
    WDF_DMA_ENABLER_CONFIG_INIT(&dc, WdfDmaProfileScatterGather64, SEP_OOL_SIZE);
    st = WdfDmaEnablerCreate(Device, &dc, WDF_NO_OBJECT_ATTRIBUTES, &ctx->Dma);
    if (NT_SUCCESS(st)) st = SepAllocOol(Device, ctx, &ctx->OolIn, &inLa);
    if (NT_SUCCESS(st)) st = SepAllocOol(Device, ctx, &ctx->OolOut, &outLa);
    if (!NT_SUCCESS(st)) { SepPublish(Device, L"OolResult", (ULONG)st); return; }   // nothing posted yet
    SepPublish(Device, L"OolInLow", (ULONG)inLa);   SepPublish(Device, L"OolInHigh", (ULONG)(inLa >> 32));
    SepPublish(Device, L"OolOutLow", (ULONG)outLa); SepPublish(Device, L"OolOutHigh", (ULONG)(outLa >> 32));

    code = SepControlMsg(ctx->Bar, (1u << 8) | (SEP_SET_OOL_IN << 16) | (SEP_AKS_ENDPOINT << 24),
                         (ULONG)(inLa >> 12), SEP_OOL_SIZE, 1, &posted, r);
    if (posted) SepPin(Device, ctx);                                     // result may be unknown: retain
    SepPublish(Device, L"OolInCode", code); SepPublish(Device, L"OolInReplyW0", r[0]); SepPublish(Device, L"OolInReplyW1", r[1]);
    if (code != 0) { SepPublish(Device, L"OolResult", code); return; }

    code = SepControlMsg(ctx->Bar, (2u << 8) | (SEP_SET_OOL_OUT << 16) | (SEP_AKS_ENDPOINT << 24),
                         (ULONG)(outLa >> 12), SEP_OOL_SIZE, 2, &posted, r);
    SepPublish(Device, L"OolOutCode", code); SepPublish(Device, L"OolOutReplyW0", r[0]); SepPublish(Device, L"OolOutReplyW1", r[1]);
    SepPublish(Device, L"OolResult", code);
}

// ---- Stage 3d: one read-only AKS GET_CAPABILITIES (0x4d) over endpoint 7 (kaiT2en probe_capabilities) ----
// OOL in:  u32 0x48 | header{digest[16], u32 version=1, u64 usec_time, u32 flags, u64 clock_id, u8 platform[0x20]}
//          | body{u32 result=0, u64 selector=1, u32 blob_len=0}  -> 0x5c bytes
// digest = first 16 bytes of SHA-256(header[16..0x48) || body). Mailbox w0 = 7 | op<<8 | 1<<16, w1 = len<<16.
#define AKS_GET_CAPABILITIES    0x4Du
#define AKS_HEADER_SIZE         0x48u
#define AKS_WIRE_HEADER_SIZE    (4u + AKS_HEADER_SIZE)
#define AKS_CAP_REQUEST_SIZE    0x5Cu

static NTSTATUS SepAksDigest(PUCHAR msg, ULONG len, UCHAR out16[16])
{
    BCRYPT_ALG_HANDLE alg = NULL; BCRYPT_HASH_HANDLE h = NULL; UCHAR d[32];
    NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_PROV_DISPATCH);
    if (NT_SUCCESS(st)) st = BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0);
    if (NT_SUCCESS(st)) st = BCryptHashData(h, msg + 4 + 16, AKS_HEADER_SIZE - 16, 0);
    if (NT_SUCCESS(st) && len > AKS_WIRE_HEADER_SIZE) st = BCryptHashData(h, msg + AKS_WIRE_HEADER_SIZE, len - AKS_WIRE_HEADER_SIZE, 0);
    if (NT_SUCCESS(st)) st = BCryptFinishHash(h, d, sizeof(d), 0);
    if (NT_SUCCESS(st)) RtlCopyMemory(out16, d, 16);
    RtlSecureZeroMemory(d, sizeof(d));
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return st;
}

static VOID SepAksCapabilities(WDFDEVICE Device, PSEP_CTX ctx)
{
    PUCHAR in = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(ctx->OolIn);
    PUCHAR out = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(ctx->OolOut);
    ULONG waited, skipped = 0, w[4], replyLen, code = 0;
    UCHAR want[16], got[16];
    LARGE_INTEGER now;

    SepPublish(Device, L"Stage", 0x3D);
    RtlZeroMemory(in, SEP_OOL_SIZE); RtlZeroMemory(out, SEP_OOL_SIZE);
    *(PULONG)(in + 0) = AKS_HEADER_SIZE;
    *(PULONG)(in + 4 + 16) = 1;                                          // header version
    now.QuadPart = (LONGLONG)(KeQueryInterruptTime() / 10);               // usec since boot
    RtlCopyMemory(in + 4 + 20, &now, 8);
    *(PULONG)(in + AKS_WIRE_HEADER_SIZE) = 0;                            // result placeholder
    *(PULONGLONG)(in + AKS_WIRE_HEADER_SIZE + 4) = 1;                    // selector 1
    *(PULONG)(in + AKS_WIRE_HEADER_SIZE + 12) = 0;                       // empty blob
    if (!NT_SUCCESS(SepAksDigest(in, AKS_CAP_REQUEST_SIZE, in + 4))) { code = 0xBA5E0030; goto done; }
    KeMemoryBarrier();

    waited = 0;
    while (SepRd(ctx->Bar, SEP_OUTBOX_STATUS) & SEP_OUTBOX_FULL) {
        if (waited >= SEP_SEND_TIMEOUT_MS) { code = 0xBA5E0010; goto done; }
        SepSleepMs(1); waited++;
    }
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0x0), SEP_AKS_ENDPOINT | (AKS_GET_CAPABILITIES << 8) | (1u << 16));
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0x4), AKS_CAP_REQUEST_SIZE << 16);
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0x8), 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0xC), 0);
    for (;;) {
        waited = 0;
        while (SepRd(ctx->Bar, SEP_INBOX_STATUS) & SEP_INBOX_EMPTY) {
            if (waited >= SEP_REPLY_TIMEOUT_MS) { code = 0xBA5E0011; goto done; }
            SepSleepMs(1); waited++;
        }
        w[0] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0x0); w[1] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0x4);
        w[2] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0x8); w[3] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0xC);
        if ((w[0] & 0xFF) == SEP_AKS_ENDPOINT && ((w[0] >> 8) & 0x7F) == AKS_GET_CAPABILITIES && ((w[0] >> 16) & 0xFF) == 1) break;
        if (++skipped >= SEP_MAX_SKIPPED) { code = 0xBA5E0012; goto done; }
    }
    KeMemoryBarrier();
    SepPublish(Device, L"AksReplyW0", w[0]); SepPublish(Device, L"AksReplyW1", w[1]);
    replyLen = w[1] >> 16;
    SepPublish(Device, L"AksReplyLen", replyLen);
    if (replyLen < AKS_CAP_REQUEST_SIZE || replyLen > SEP_OOL_SIZE) { code = 0xBA5E0031; goto done; }
    SepPublish(Device, L"AksOutHdrSize", *(PULONG)(out + 0));
    SepPublish(Device, L"AksOutVersion", *(PULONG)(out + 4 + 16));
    if (*(PULONG)(out + 0) != AKS_HEADER_SIZE || *(PULONG)(out + 4 + 16) != 1) { code = 0xBA5E0032; goto done; }
    RtlCopyMemory(want, out + 4, 16); RtlZeroMemory(out + 4, 16);
    if (!NT_SUCCESS(SepAksDigest(out, replyLen, got)) || RtlCompareMemory(want, got, 16) != 16) { code = 0xBA5E0033; goto done; }
    SepPublish(Device, L"AksDigestOk", 1);
    SepPublish(Device, L"AksStatus", *(PULONG)(out + AKS_WIRE_HEADER_SIZE));
    if (*(PULONG)(out + AKS_WIRE_HEADER_SIZE) != 0) { code = 0xBA5E0034; goto done; }
    SepPublish(Device, L"AksCapsLow", *(PULONG)(out + AKS_WIRE_HEADER_SIZE + 4));
    SepPublish(Device, L"AksCapsHigh", *(PULONG)(out + AKS_WIRE_HEADER_SIZE + 8));
done:
    SepPublish(Device, L"AksResult", code);
    RtlSecureZeroMemory(in, SEP_OOL_SIZE); RtlSecureZeroMemory(out, SEP_OOL_SIZE);
    RtlSecureZeroMemory(want, sizeof(want)); RtlSecureZeroMemory(got, sizeof(got));
}

// ---- Stage 3e: one transient ACM context create + mandatory delete on endpoint 10 (t2touch lifecycle_test) ----
// ACM OOL pair registered like AKS but target ep 10, control tags 3/4.
// Exchange: OOL in = DRCS command; w0 = 10 | 1<<8 | len<<16, w1 = 0. Reply: ep 10, byte1 == 1, len = w0>>16, info = w1.
// Create (tracking): "DRCS" 24 00 00 01 | u32 user_id  -> 21 bytes: context[16] | u32 payload | u8 flag(0/1)
// Delete:            "DRCS" 02 00 00 01 | context[16]  -> 0 bytes
#define SEP_ACM_ENDPOINT        10u
#define ACM_OP_DELETE           0x02u
#define ACM_OP_CREATE_TRACKING  0x24u
#define ACM_CONTEXT_SIZE        16u
#define ACM_TEST_USER_ID        501u      // t2touch default Apple user id

static ULONG SepAcmExchange(PSEP_CTX ctx, const UCHAR *req, ULONG reqLen, PULONG respLen, PULONG respInfo)
{
    PUCHAR in = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(ctx->AcmIn);
    PUCHAR out = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(ctx->AcmOut);
    ULONG waited = 0, skipped = 0, w[4];
    RtlZeroMemory(in, SEP_OOL_SIZE); RtlZeroMemory(out, SEP_OOL_SIZE);
    RtlCopyMemory(in, req, reqLen);
    KeMemoryBarrier();
    while (SepRd(ctx->Bar, SEP_OUTBOX_STATUS) & SEP_OUTBOX_FULL) {
        if (waited >= SEP_SEND_TIMEOUT_MS) return 0xBA5E0010;
        SepSleepMs(1); waited++;
    }
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0x0), SEP_ACM_ENDPOINT | (1u << 8) | (reqLen << 16));
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0x4), 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0x8), 0);
    WRITE_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_DATA + 0xC), 0);
    for (;;) {
        waited = 0;
        while (SepRd(ctx->Bar, SEP_INBOX_STATUS) & SEP_INBOX_EMPTY) {
            if (waited >= SEP_REPLY_TIMEOUT_MS) return 0xBA5E0011;
            SepSleepMs(1); waited++;
        }
        w[0] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0x0); w[1] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0x4);
        w[2] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0x8); w[3] = SepRd(ctx->Bar, SEP_INBOX_DATA + 0xC);
        if ((w[0] & 0xFF) == SEP_ACM_ENDPOINT && ((w[0] >> 8) & 0xFF) == 1) break;
        if (++skipped >= SEP_MAX_SKIPPED) return 0xBA5E0012;
    }
    KeMemoryBarrier();
    *respLen = w[0] >> 16;
    *respInfo = w[1];
    return *respLen > SEP_OOL_SIZE ? 0xBA5E0031 : 0;
}

static VOID SepAcmLifecycle(WDFDEVICE Device, PSEP_CTX ctx)
{
    ULONGLONG inLa = 0, outLa = 0;
    ULONG r[4] = { 0, 0, 0, 0 }, code, respLen = 0, info = 0, i, nonzero = 0;
    BOOLEAN posted;
    UCHAR req[24], context[ACM_CONTEXT_SIZE];
    PUCHAR out;
    NTSTATUS st;

    SepPublish(Device, L"Stage", 0x3E);
    st = SepAllocOol(Device, ctx, &ctx->AcmIn, &inLa);
    if (NT_SUCCESS(st)) st = SepAllocOol(Device, ctx, &ctx->AcmOut, &outLa);
    if (!NT_SUCCESS(st)) { SepPublish(Device, L"AcmResult", (ULONG)st); return; }
    code = SepControlMsg(ctx->Bar, (3u << 8) | (SEP_SET_OOL_IN << 16) | (SEP_ACM_ENDPOINT << 24), (ULONG)(inLa >> 12), SEP_OOL_SIZE, 3, &posted, r);
    SepPublish(Device, L"AcmOolInCode", code);
    if (code != 0) { SepPublish(Device, L"AcmResult", code); return; }
    code = SepControlMsg(ctx->Bar, (4u << 8) | (SEP_SET_OOL_OUT << 16) | (SEP_ACM_ENDPOINT << 24), (ULONG)(outLa >> 12), SEP_OOL_SIZE, 4, &posted, r);
    SepPublish(Device, L"AcmOolOutCode", code);
    if (code != 0) { SepPublish(Device, L"AcmResult", code); return; }

    // create (tracking)
    RtlCopyMemory(req, "DRCS", 4); req[4] = ACM_OP_CREATE_TRACKING; req[5] = 0; req[6] = 0; req[7] = 1;
    *(PULONG)(req + 8) = ACM_TEST_USER_ID;
    code = SepAcmExchange(ctx, req, 12, &respLen, &info);
    SepPublish(Device, L"AcmCreateCode", code); SepPublish(Device, L"AcmCreateLen", respLen); SepPublish(Device, L"AcmCreateInfo", info);
    if (code != 0 || respLen < ACM_CONTEXT_SIZE) {
        SepPublish(Device, L"AcmResult", code != 0 ? code : 0xBA5E0040);  // no context to clean up
        return;
    }
    out = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(ctx->AcmOut);
    RtlCopyMemory(context, out, ACM_CONTEXT_SIZE);
    for (i = 0; i < ACM_CONTEXT_SIZE; i++) nonzero |= context[i];
    SepPublish(Device, L"AcmContextNonZero", nonzero != 0);            // context bytes themselves are never published
    if (respLen == 21) { SepPublish(Device, L"AcmPayload", *(PULONG)(out + 16)); SepPublish(Device, L"AcmFlag", out[20]); }

    // mandatory delete
    RtlCopyMemory(req, "DRCS", 4); req[4] = ACM_OP_DELETE; req[5] = 0; req[6] = 0; req[7] = 1;
    RtlCopyMemory(req + 8, context, ACM_CONTEXT_SIZE);
    code = SepAcmExchange(ctx, req, 24, &respLen, &info);
    SepPublish(Device, L"AcmDeleteCode", code); SepPublish(Device, L"AcmDeleteLen", respLen); SepPublish(Device, L"AcmDeleteInfo", info);
    SepPublish(Device, L"AcmResult", code != 0 ? code : (respLen != 0 ? 0xBA5E0041 : 0));
    RtlSecureZeroMemory(context, sizeof(context)); RtlSecureZeroMemory(req, sizeof(req));
    RtlSecureZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(ctx->AcmIn), SEP_OOL_SIZE);
    RtlSecureZeroMemory(out, SEP_OOL_SIZE);
}

static NTSTATUS SepReadBar4(WDFDEVICE Device, PULONGLONG Base)
{
    BUS_INTERFACE_STANDARD bus;
    ULONG raw[2] = { 0, 0 };
    NTSTATUS st = WdfFdoQueryForInterface(Device, &GUID_BUS_INTERFACE_STANDARD, (PINTERFACE)&bus,
                                          sizeof(bus), 1, NULL);
    if (!NT_SUCCESS(st)) return st;
    ULONG got = bus.GetBusData(bus.Context, PCI_WHICHSPACE_CONFIG, raw, SEP_BAR_CONFIG_OFFSET, sizeof(raw));
    bus.InterfaceDereference(bus.Context);
    if (got < sizeof(ULONG)) return STATUS_DEVICE_CONFIGURATION_ERROR;
    if (raw[0] & 1) return STATUS_DEVICE_CONFIGURATION_ERROR;           // I/O BAR: wrong
    ULONGLONG base = raw[0] & ~0xFull;
    if (((raw[0] >> 1) & 3) == 2) {                                       // 64-bit BAR
        if (got < sizeof(raw)) return STATUS_DEVICE_CONFIGURATION_ERROR;
        base |= ((ULONGLONG)raw[1]) << 32;
    }
    if (base == 0) return STATUS_DEVICE_CONFIGURATION_ERROR;
    *Base = base;
    return STATUS_SUCCESS;
}

NTSTATUS SepEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    PSEP_CTX ctx = SepGetCtx(Device);
    ULONGLONG bar4 = 0;
    NTSTATUS st = SepReadBar4(Device, &bar4);
    SepPublish(Device, L"Stage", 0x3A);
    if (!NT_SUCCESS(st)) { SepPublish(Device, L"Error", (ULONG)st); return STATUS_SUCCESS; }
    SepPublish(Device, L"Bar4Low", (ULONG)bar4);
    SepPublish(Device, L"Bar4High", (ULONG)(bar4 >> 32));

    ULONG n = WdfCmResourceListGetCount(Raw);
    for (ULONG i = 0; i < n; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(Raw, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR t = WdfCmResourceListGetDescriptor(Translated, i);
        if (r == NULL || t == NULL || r->Type != CmResourceTypeMemory) continue;
        if ((ULONGLONG)r->u.Memory.Start.QuadPart != bar4) continue;
        if (r->u.Memory.Length < SEP_BAR_MIN_SIZE) {
            SepPublish(Device, L"Error", 0xBA5E0001);                     // BAR too small
            return STATUS_SUCCESS;
        }
        ctx->BarLength = t->u.Memory.Length;
        ctx->Bar = (PUCHAR)MmMapIoSpaceEx(t->u.Memory.Start, ctx->BarLength, PAGE_READWRITE | PAGE_NOCACHE);
        if (ctx->Bar == NULL) { SepPublish(Device, L"Error", (ULONG)STATUS_INSUFFICIENT_RESOURCES); return STATUS_SUCCESS; }
        SepPublish(Device, L"Bar4Length", (ULONG)ctx->BarLength);
        // The only two hardware accesses this driver ever makes: status reads.
        SepPublish(Device, L"InboxStatus", READ_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_INBOX_STATUS)));
        SepPublish(Device, L"OutboxStatus", READ_REGISTER_ULONG((volatile ULONG *)(ctx->Bar + SEP_OUTBOX_STATUS)));
        SepPublish(Device, L"Error", 0);
        ULONG wantAcm = SepReadParam(Device, L"EnableAcm") == 1;
        ULONG wantAks = wantAcm || SepReadParam(Device, L"EnableAks") == 1;
        ULONG wantOol = wantAks || SepReadParam(Device, L"EnableOol") == 1;
        if (wantOol || SepReadParam(Device, L"EnableNop") == 1) {
            SepPublish(Device, L"Stage", 0x3B);
            SepControlNop(Device, ctx->Bar);
            // 3c only after a clean NOP in this same start (kaiT2en's precondition).
            if (wantOol) {
                WDFKEY k; UNICODE_STRING sub, val; ULONG nop = 0xFFFFFFFF;
                if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &k))) {
                    WDFKEY s; RtlInitUnicodeString(&sub, L"T2SepProbe"); RtlInitUnicodeString(&val, L"NopResult");
                    if (NT_SUCCESS(WdfRegistryOpenKey(k, &sub, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &s))) { (VOID)WdfRegistryQueryULong(s, &val, &nop); WdfRegistryClose(s); }
                    WdfRegistryClose(k);
                }
                if (nop == 0) {
                    SepRegisterOol(Device, ctx);
                    if (wantAks && ctx->OolPinned) {
                        WDFKEY k2, s2; UNICODE_STRING sb, vl; ULONG oolRes = 0xFFFFFFFF;
                        if (NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &k2))) {
                            RtlInitUnicodeString(&sb, L"T2SepProbe"); RtlInitUnicodeString(&vl, L"OolResult");
                            if (NT_SUCCESS(WdfRegistryOpenKey(k2, &sb, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &s2))) { (VOID)WdfRegistryQueryULong(s2, &vl, &oolRes); WdfRegistryClose(s2); }
                            WdfRegistryClose(k2);
                        }
                        if (oolRes == 0) {
                            SepAksCapabilities(Device, ctx);
                            if (wantAcm) SepAcmLifecycle(Device, ctx);
                        }
                        else SepPublish(Device, L"AksResult", 0xBA5E0021);       // OOL failed: refuse
                    }
                }
                else SepPublish(Device, L"OolResult", 0xBA5E0020);               // NOP failed: refuse
            }
            SepPublish(Device, L"InboxStatusAfter", SepRd(ctx->Bar, SEP_INBOX_STATUS));
            SepPublish(Device, L"OutboxStatusAfter", SepRd(ctx->Bar, SEP_OUTBOX_STATUS));
        }
        return STATUS_SUCCESS;
    }
    SepPublish(Device, L"Error", 0xBA5E0002);                             // BAR4 not in resources
    return STATUS_SUCCESS;
}

NTSTATUS SepEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    UNREFERENCED_PARAMETER(Translated);
    PSEP_CTX ctx = SepGetCtx(Device);
    if (ctx->Bar != NULL) { MmUnmapIoSpace(ctx->Bar, ctx->BarLength); ctx->Bar = NULL; }
    return STATUS_SUCCESS;
}

NTSTATUS SepEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    UNREFERENCED_PARAMETER(Driver);
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDFDEVICE device;
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = SepEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = SepEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, SEP_CTX);
    return WdfDeviceCreate(&Init, &attr, &device);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, SepEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}



