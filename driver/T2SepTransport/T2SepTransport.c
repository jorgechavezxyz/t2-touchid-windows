// SPDX-License-Identifier: GPL-2.0-only
//
// T2SepTransport - step 4a transport for the Apple T2 SEP mailbox (PCI 106B:1802).
//
// At device start (only when Device Parameters\EnableTransport == 1):
//   control NOP -> register the AKS (endpoint 7) OOL pair -> pin the device (no PnP
//   stop/remove until reboot) -> AKS GET_CAPABILITIES (v1) to negotiate the header.
// Then it exposes \\.\T2SepTransport (SDDL from the INF: SYSTEM + Administrators only)
// with one AKS IOCTL whose requests are checked against an exact-shape allow-list.
//
// Step 4a allow-list = READ-ONLY operations only:
//   0x4d get_capabilities        (16 bytes: 0, 1, 0)
//   0x51 get_primary_identity    (36 bytes: shape from t2touch)
//   0x19 get_device_state v1     (24 bytes, special negative alias only)
//   0x23 get_configuration       (16 bytes, special negative alias only)
// The generic IOCTL can never create, load, unlock or delete anything.
//
// Step 4c adds ONE fixed transaction, T2SEP_IOCTL_PROVISION, reachable only when
// Device Parameters\EnableProvision == 1 at device start (which also registers ACM
// OOL on endpoint 10). It creates the Windows-owned AKS identity at most once per
// boot and never retries. See TxProvision.
//
// Request shapes: macintog/t2touch (GPL-2.0-only), re-implemented, not copied.
// Register offsets: macintog/t2-platform-research (MIT).

#include <ntddk.h>
#include <wdf.h>
#include <initguid.h>
#include <wdmguid.h>
#include <bcrypt.h>
#include "T2SepTransport.h"

#define SEP_BAR_CONFIG_OFFSET   0x20u
#define SEP_BAR_MIN_SIZE        0x10000u
#define SEP_INBOX_STATUS        0x0108u
#define SEP_OUTBOX_STATUS       0x010Cu
#define SEP_INBOX_DATA          0x0810u
#define SEP_OUTBOX_DATA         0x0820u
#define SEP_INBOX_EMPTY         (1u << 17)
#define SEP_OUTBOX_FULL         (1u << 16)
#define SEP_SEND_TIMEOUT_MS     100u
#define SEP_REPLY_TIMEOUT_MS    2000u
#define SEP_MAX_SKIPPED         32u
#define SEP_SET_OOL_IN          2u
#define SEP_SET_OOL_OUT         3u
#define SEP_AKS_ENDPOINT        7u
#define SEP_OOL_SIZE            0x4000u
#define SEP_DMA_LIMIT           (1ULL << 44)

#define AKS_GET_CAPABILITIES    0x4Du
#define AKS_GET_PRIMARY_ID      0x51u
#define AKS_GET_DEVICE_STATE    0x19u
#define AKS_GET_CONFIGURATION   0x23u
#define AKS_HDR_V1_SIZE         0x48u
#define AKS_HDR_V2_SIZE         0x50u

#define C_OK            0u
#define C_BUSY          0xBA5E0010u
#define C_TIMEOUT       0xBA5E0011u
#define C_FLOOD         0xBA5E0012u
#define C_CTRL_RESULT   0xBA5E0013u
#define C_NOT_READY     0xBA5E0050u
#define C_DENIED        0xBA5E0051u
#define C_BAD_LENGTH    0xBA5E0052u
#define C_ENVELOPE      0xBA5E0053u
#define C_DIGEST        0xBA5E0054u
#define C_HASH          0xBA5E0055u
#define C_PROV_DISABLED 0xBA5E0060u   // EnableProvision gate off, or ACM not registered
#define C_PROV_USED     0xBA5E0061u   // already attempted this boot
#define C_PROV_NOT_EMPTY 0xBA5E0062u  // 0x51 did not report "absent" twice: nothing sent
#define C_PROV_ACM      0xBA5E0063u   // ACM create/secret/externalize failed: nothing created
#define C_PROV_CREATE   0xBA5E0064u   // create reply malformed: OUTCOME UNKNOWN
#define C_PROV_EXPORT   0xBA5E0065u   // export failed/malformed: identity exists, keybag NOT saved
#define C_PROV_INPUT    0xBA5E0066u
#define C_RELOAD_REFUSED 0xBA5E0067u  // SEP refused to load the saved keybag (status in LoadSepStatus)

#define SEP_ACM_ENDPOINT        10u
#define ACM_OP_DELETE           0x02u
#define ACM_OP_EXTERNALIZE      0x13u
#define ACM_OP_CREATE_TRACKING  0x24u
#define ACM_OP_SET_DATA         0x28u
#define ACM_CONTEXT_SIZE        16u
#define AKS_CREATE_IDENTITY     0x01u
#define AKS_COPY_KEYBAG         0x02u
#define AKS_UNLOAD_KEYBAG       0x05u
#define AKS_COPY_KEYBAG_UUID    0x06u
#define PROV_CREATE_TIMEOUT_MS  30000u   // create/export may run a KDF: long timeout avoids a false "ambiguous"

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD TxEvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE TxEvtPrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE TxEvtReleaseHardware;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL TxEvtIoctl;

typedef struct _TX_CTX {
    PUCHAR Bar;
    SIZE_T BarLength;
    WDFDMAENABLER Dma;
    WDFCOMMONBUFFER OolIn;      // never freed once posted to SEP
    WDFCOMMONBUFFER OolOut;
    BOOLEAN Pinned;
    BOOLEAN Ready;
    BOOLEAN ProvisionEnabled;   // EnableProvision == 1 at this start
    BOOLEAN AcmReady;           // ACM (endpoint 10) OOL registered
    BOOLEAN ProvisionAttempted; // one-shot per boot: never cleared
    BOOLEAN ReloadEnabled;      // EnableReload == 1 at this start
    BOOLEAN ReloadBlocked;      // a loaded bag may still be live (unload not confirmed): no more loads this boot
    BOOLEAN ActivateEnabled;    // EnableActivate == 1 at this start
    BOOLEAN ProbeEnabled;       // EnableProbe == 1 at this start: read-only 0x06/0x19/0x23 on handles 0, -1, -4, -501
    BOOLEAN ActivateAttempted;  // one ACTIVATE per boot: never cleared
    BOOLEAN ActLive;            // handle + INPUT + TARGET live, owned by the driver until RELEASE
    LONG    ActHandle;
    UCHAR   ActInput[16];
    UCHAR   ActTarget[16];
    WDFCOMMONBUFFER AcmIn;      // never freed once posted to SEP
    WDFCOMMONBUFFER AcmOut;
    UCHAR Transaction;
    ULONG HeaderVersion;
    ULONGLONG Capabilities;
    ULONG InitCode;
} TX_CTX, *PTX_CTX;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(TX_CTX, TxGetCtx)

static ULONG Le32(const UCHAR *p) { return *(const ULONG UNALIGNED *)p; }
static ULONGLONG Le64(const UCHAR *p) { return *(const ULONGLONG UNALIGNED *)p; }
static ULONG TxRd(PTX_CTX c, ULONG off) { return READ_REGISTER_ULONG((volatile ULONG *)(c->Bar + off)); }
static VOID TxWr(PTX_CTX c, ULONG off, ULONG v) { WRITE_REGISTER_ULONG((volatile ULONG *)(c->Bar + off), v); }
static VOID TxSleepMs(ULONG ms) { LARGE_INTEGER t; t.QuadPart = -10000LL * ms; KeDelayExecutionThread(KernelMode, FALSE, &t); }

static VOID TxPublish(WDFDEVICE Device, PCWSTR Name, ULONG Value)
{
    WDFKEY params, sub; UNICODE_STRING s, v;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_WRITE, WDF_NO_OBJECT_ATTRIBUTES, &params))) return;
    RtlInitUnicodeString(&s, L"T2SepTransport");
    if (NT_SUCCESS(WdfRegistryCreateKey(params, &s, KEY_WRITE, REG_OPTION_VOLATILE, NULL, WDF_NO_OBJECT_ATTRIBUTES, &sub))) {
        RtlInitUnicodeString(&v, Name); (VOID)WdfRegistryAssignULong(sub, &v, Value); WdfRegistryClose(sub);
    }
    WdfRegistryClose(params);
}

static ULONG TxReadParam(WDFDEVICE Device, PCWSTR Name)
{
    WDFKEY key; UNICODE_STRING n; ULONG v = 0;
    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device, PLUGPLAY_REGKEY_DEVICE, KEY_READ, WDF_NO_OBJECT_ATTRIBUTES, &key))) return 0;
    RtlInitUnicodeString(&n, Name);
    if (!NT_SUCCESS(WdfRegistryQueryULong(key, &n, &v))) v = 0;
    WdfRegistryClose(key);
    return v;
}

// ---- mailbox ----
static ULONG TxSend(PTX_CTX c, ULONG w0, ULONG w1, ULONG w2)
{
    ULONG waited = 0;
    while (TxRd(c, SEP_OUTBOX_STATUS) & SEP_OUTBOX_FULL) {
        if (waited >= SEP_SEND_TIMEOUT_MS) return C_BUSY;
        TxSleepMs(1); waited++;
    }
    TxWr(c, SEP_OUTBOX_DATA + 0x0, w0); TxWr(c, SEP_OUTBOX_DATA + 0x4, w1);
    TxWr(c, SEP_OUTBOX_DATA + 0x8, w2); TxWr(c, SEP_OUTBOX_DATA + 0xC, 0);   // posts
    return C_OK;
}

static ULONG TxReceiveT(PTX_CTX c, ULONG w[4], ULONG timeoutMs)
{
    ULONG waited = 0;
    while (TxRd(c, SEP_INBOX_STATUS) & SEP_INBOX_EMPTY) {
        if (waited >= timeoutMs) return C_TIMEOUT;
        TxSleepMs(1); waited++;
    }
    w[0] = TxRd(c, SEP_INBOX_DATA + 0x0); w[1] = TxRd(c, SEP_INBOX_DATA + 0x4);
    w[2] = TxRd(c, SEP_INBOX_DATA + 0x8); w[3] = TxRd(c, SEP_INBOX_DATA + 0xC); // pops
    return C_OK;
}
static ULONG TxReceive(PTX_CTX c, ULONG w[4]) { return TxReceiveT(c, w, SEP_REPLY_TIMEOUT_MS); }

static ULONG TxControl(PTX_CTX c, ULONG w0, ULONG w1, ULONG w2, ULONG tag, PBOOLEAN Posted)
{
    ULONG r[4], code, skipped = 0;
    *Posted = FALSE;
    code = TxSend(c, w0, w1, w2);
    if (code) return code;
    *Posted = TRUE;
    for (;;) {
        code = TxReceive(c, r);
        if (code) return code;
        if ((r[0] & 0x1F) == 0 && ((r[0] >> 8) & 0xFF) == tag) break;
        if (++skipped >= SEP_MAX_SKIPPED) return C_FLOOD;
    }
    return r[1] == 0 ? C_OK : C_CTRL_RESULT;
}

// ---- AKS envelope ----
// digest = SHA-256(msg[4+16 .. 4+digestHdr) || msg[bodyOff .. len))[0..16)
static ULONG TxDigest(const UCHAR *msg, ULONG len, ULONG digestHdr, ULONG bodyOff, UCHAR out16[16])
{
    BCRYPT_ALG_HANDLE alg = NULL; BCRYPT_HASH_HANDLE h = NULL; UCHAR d[32];
    NTSTATUS st = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, BCRYPT_PROV_DISPATCH);
    if (NT_SUCCESS(st)) st = BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0);
    if (NT_SUCCESS(st)) st = BCryptHashData(h, (PUCHAR)msg + 4 + 16, digestHdr - 16, 0);
    if (NT_SUCCESS(st) && len > bodyOff) st = BCryptHashData(h, (PUCHAR)msg + bodyOff, len - bodyOff, 0);
    if (NT_SUCCESS(st)) st = BCryptFinishHash(h, d, sizeof(d), 0);
    if (NT_SUCCESS(st)) RtlCopyMemory(out16, d, 16);
    RtlSecureZeroMemory(d, sizeof(d));
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return NT_SUCCESS(st) ? C_OK : C_HASH;
}

static BOOLEAN TxSpecialAlias(ULONG a) { return a >= 0x80000000u && a <= 0xFFFFFFF6u; }

// The step-4a allow-list. Anything not matched exactly is refused before touching hardware.
// Step 4e-5 probe handles: device bag 0, -1 (UIDs 1-9), -4 (UID 0), -501 (our alias). Read-only ops only.
static BOOLEAN TxProbeHandle(ULONG a) { return a == 0 || a == 0xFFFFFFFFu || a == 0xFFFFFFFCu || a == 0xFFFFFE0Bu; }

static BOOLEAN TxAllowed(UCHAR op, const UCHAR *b, ULONG n, BOOLEAN probe)
{
    if (probe && n >= 16 && Le64(b + 4) == 1 && TxProbeHandle(Le32(b + 12))) {
        if (op == AKS_COPY_KEYBAG_UUID) return n == 16 && Le32(b) == 0;
        if (op == AKS_GET_CONFIGURATION) return n == 16 && Le32(b) == 0;
        if (op == AKS_GET_DEVICE_STATE) return n == 24 && Le32(b) == 1 && Le32(b + 16) == 0 && Le32(b + 20) == 0;
    }
    switch (op) {
    case AKS_GET_CAPABILITIES:
        return n == 16 && Le32(b) == 0 && Le64(b + 4) == 1 && Le32(b + 12) == 0;
    case AKS_GET_PRIMARY_ID:
        return n == 36 && Le32(b) == 0 && Le64(b + 4) != 0 && Le64(b + 12) == 0 &&
               Le32(b + 20) == 0xFFFFFFFFu && Le32(b + 24) == 0 && Le32(b + 28) == 0xFFFFFFFFu && Le32(b + 32) == 0;
    case AKS_GET_DEVICE_STATE:
        return n == 24 && Le32(b) == 1 && Le64(b + 4) == 1 && TxSpecialAlias(Le32(b + 12)) &&
               Le32(b + 16) == 0 && Le32(b + 20) == 0;
    case AKS_GET_CONFIGURATION:
        return n == 16 && Le32(b) == 0 && Le64(b + 4) == 1 && TxSpecialAlias(Le32(b + 12));
    default:
        return FALSE;
    }
}

// One AKS exchange. Caller serializes (sequential queue, or PrepareHardware before the queue runs).
// On success *Body points into OolOut (valid until the next exchange).
// Raw AKS exchange: NO allow-list check. Called only by TxAks (allow-listed) and by the
// fixed one-shot provisioning transaction, which builds its own exact bodies.
static ULONG TxAksCore(PTX_CTX c, UCHAR op, BOOLEAN forceV1, const UCHAR *body, ULONG bodyLen, ULONG timeoutMs, PCHAR SepStatus, PUCHAR *Body, PULONG BodyLenOut, PULONG HdrVerUsed);

static ULONG TxAks(PTX_CTX c, UCHAR op, BOOLEAN forceV1, const UCHAR *body, ULONG bodyLen, PCHAR SepStatus, PUCHAR *Body, PULONG BodyLenOut, PULONG HdrVerUsed)
{
    *SepStatus = 0; *Body = NULL; *BodyLenOut = 0; *HdrVerUsed = 0;
    if (!TxAllowed(op, body, bodyLen, c->ProbeEnabled)) return C_DENIED;
    return TxAksCore(c, op, forceV1, body, bodyLen, SEP_REPLY_TIMEOUT_MS, SepStatus, Body, BodyLenOut, HdrVerUsed);
}

static ULONG TxAksCore(PTX_CTX c, UCHAR op, BOOLEAN forceV1, const UCHAR *body, ULONG bodyLen, ULONG timeoutMs, PCHAR SepStatus, PUCHAR *Body, PULONG BodyLenOut, PULONG HdrVerUsed)
{
    PUCHAR in = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(c->OolIn);
    PUCHAR out = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(c->OolOut);
    ULONG ver = (op == AKS_GET_CAPABILITIES || forceV1) ? 1u : c->HeaderVersion;
    ULONG hdr = ver == 2 ? AKS_HDR_V2_SIZE : AKS_HDR_V1_SIZE;
    ULONG wire = 4 + hdr, len = wire + bodyLen, w[4], code, skipped = 0, rlen, rhdr, rver, dhdr;
    UCHAR tx, want[16], got[16];
    LARGE_INTEGER now;

    *SepStatus = 0; *Body = NULL; *BodyLenOut = 0; *HdrVerUsed = ver;
    if (len > SEP_OOL_SIZE) return C_BAD_LENGTH;

    RtlZeroMemory(in, SEP_OOL_SIZE); RtlZeroMemory(out, SEP_OOL_SIZE);
    *(PULONG)in = hdr;
    *(PULONG)(in + 4 + 16) = ver;
    now.QuadPart = (LONGLONG)(KeQueryInterruptTime() / 10);                  // usec since boot
    RtlCopyMemory(in + 4 + 20, &now, 8);
    if (ver == 2) {                                                           // calendar seconds (Unix)
        LARGE_INTEGER sys; ULONGLONG secs;
        KeQuerySystemTimePrecise(&sys);
        secs = (ULONGLONG)(sys.QuadPart / 10000000LL) - 11644473600ULL;
        RtlCopyMemory(in + 4 + AKS_HDR_V1_SIZE, &secs, 8);
    }
    if (bodyLen) RtlCopyMemory(in + wire, body, bodyLen);
    code = TxDigest(in, len, hdr, wire, in + 4);
    if (code) return code;
    KeMemoryBarrier();

    tx = ++c->Transaction; if (tx == 0) tx = ++c->Transaction;
    code = TxSend(c, SEP_AKS_ENDPOINT | ((ULONG)op << 8) | ((ULONG)tx << 16), len << 16, 0);
    if (code) return code;
    for (;;) {
        code = TxReceiveT(c, w, timeoutMs);
        if (code) return code;
        if ((w[0] & 0xFF) == SEP_AKS_ENDPOINT && ((w[0] >> 8) & 0xFF) == (op | 0x80u) && ((w[0] >> 16) & 0xFF) == tx) break;
        if (++skipped >= SEP_MAX_SKIPPED) return C_FLOOD;
    }
    KeMemoryBarrier();
    RtlSecureZeroMemory(in, SEP_OOL_SIZE);                                    // request may carry secrets
    *SepStatus = (CHAR)(w[0] >> 24);
    if (*SepStatus) return C_OK;                                             // SEP refused: status says why
    rlen = w[1] >> 16;
    if (rlen < wire || rlen > SEP_OOL_SIZE) return C_ENVELOPE;
    rhdr = Le32(out); rver = Le32(out + 4 + 16);
    if (ver == 1 && rver == 1 && (rhdr == AKS_HDR_V1_SIZE || rhdr == AKS_HDR_V2_SIZE)) dhdr = AKS_HDR_V1_SIZE;
    else if (ver == 2 && rver == 2 && rhdr == AKS_HDR_V2_SIZE) dhdr = AKS_HDR_V2_SIZE;
    else return C_ENVELOPE;
    if (rlen < 4 + rhdr) return C_ENVELOPE;
    RtlCopyMemory(want, out + 4, 16); RtlZeroMemory(out + 4, 16);
    code = TxDigest(out, rlen, dhdr, 4 + rhdr, got);
    if (!code && RtlCompareMemory(want, got, 16) != 16) code = C_DIGEST;
    RtlSecureZeroMemory(in, SEP_OOL_SIZE);
    if (code) return code;
    *Body = out + 4 + rhdr;
    *BodyLenOut = rlen - (4 + rhdr);
    return C_OK;
}

// ---- bring-up ----
static NTSTATUS TxAllocOol(PTX_CTX c, WDFCOMMONBUFFER *Buf, PULONGLONG La)
{
    WDF_COMMON_BUFFER_CONFIG cfg;
    WDF_COMMON_BUFFER_CONFIG_INIT(&cfg, 0xFFF);
    NTSTATUS st = WdfCommonBufferCreateWithConfig(c->Dma, SEP_OOL_SIZE, &cfg, WDF_NO_OBJECT_ATTRIBUTES, Buf);
    if (!NT_SUCCESS(st)) return st;
    RtlZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(*Buf), SEP_OOL_SIZE);
    *La = (ULONGLONG)WdfCommonBufferGetAlignedLogicalAddress(*Buf).QuadPart;
    if ((*La & 0xFFF) || *La + SEP_OOL_SIZE > SEP_DMA_LIMIT) return STATUS_DEVICE_CONFIGURATION_ERROR;
    return STATUS_SUCCESS;
}

static ULONG TxBringUp(WDFDEVICE Device, PTX_CTX c)
{
    WDF_DMA_ENABLER_CONFIG dc;
    ULONGLONG inLa = 0, outLa = 0;
    ULONG code, blen, hv;
    BOOLEAN posted;
    CHAR sepSt;
    PUCHAR rb;
    UCHAR caps[16] = { 0 };
    NTSTATUS st;

    code = TxControl(c, 0xF0u << 8, 0, 0, 0xF0, &posted);                    // NOP, tag 0xF0
    TxPublish(Device, L"NopCode", code);
    if (code) return code;

    WDF_DMA_ENABLER_CONFIG_INIT(&dc, WdfDmaProfileScatterGather64, SEP_OOL_SIZE);
    st = WdfDmaEnablerCreate(Device, &dc, WDF_NO_OBJECT_ATTRIBUTES, &c->Dma);
    if (NT_SUCCESS(st)) st = TxAllocOol(c, &c->OolIn, &inLa);
    if (NT_SUCCESS(st)) st = TxAllocOol(c, &c->OolOut, &outLa);
    if (!NT_SUCCESS(st)) return (ULONG)st;

    code = TxControl(c, (1u << 8) | (SEP_SET_OOL_IN << 16) | (SEP_AKS_ENDPOINT << 24), (ULONG)(inLa >> 12), SEP_OOL_SIZE, 1, &posted);
    if (posted && !c->Pinned) { c->Pinned = TRUE; WdfDeviceSetStaticStopRemove(Device, FALSE); TxPublish(Device, L"Pinned", 1); }
    TxPublish(Device, L"OolInCode", code);
    if (code) return code;
    code = TxControl(c, (2u << 8) | (SEP_SET_OOL_OUT << 16) | (SEP_AKS_ENDPOINT << 24), (ULONG)(outLa >> 12), SEP_OOL_SIZE, 2, &posted);
    TxPublish(Device, L"OolOutCode", code);
    if (code) return code;

    c->HeaderVersion = 1;
    *(PULONGLONG)(caps + 4) = 1;
    code = TxAks(c, AKS_GET_CAPABILITIES, FALSE, caps, sizeof(caps), &sepSt, &rb, &blen, &hv);
    TxPublish(Device, L"CapsCode", code);
    TxPublish(Device, L"CapsSepStatus", (ULONG)(LONG)sepSt);
    if (code) return code;
    if (sepSt || blen < 12 || Le32(rb) != 0) return C_ENVELOPE;
    c->Capabilities = Le64(rb + 4);
    c->HeaderVersion = c->Capabilities >= 2 ? 2u : 1u;                       // t2touch negotiation rule
    TxPublish(Device, L"CapsLow", (ULONG)c->Capabilities);
    TxPublish(Device, L"HeaderVersion", c->HeaderVersion);

    if (c->ProvisionEnabled || c->ActivateEnabled) {                        // ACM OOL only when provisioning or activation is armed
        st = TxAllocOol(c, &c->AcmIn, &inLa);
        if (NT_SUCCESS(st)) st = TxAllocOol(c, &c->AcmOut, &outLa);
        if (!NT_SUCCESS(st)) { TxPublish(Device, L"AcmOolCode", (ULONG)st); return C_OK; }
        code = TxControl(c, (3u << 8) | (SEP_SET_OOL_IN << 16) | (SEP_ACM_ENDPOINT << 24), (ULONG)(inLa >> 12), SEP_OOL_SIZE, 3, &posted);
        if (!code) code = TxControl(c, (4u << 8) | (SEP_SET_OOL_OUT << 16) | (SEP_ACM_ENDPOINT << 24), (ULONG)(outLa >> 12), SEP_OOL_SIZE, 4, &posted);
        TxPublish(Device, L"AcmOolCode", code);
        c->AcmReady = code == C_OK;
    }
    TxPublish(Device, L"ProvisionArmed", c->ProvisionEnabled && c->AcmReady);
    TxPublish(Device, L"ActivateArmed", c->ActivateEnabled && c->AcmReady);
    return C_OK;
}

// ---- ACM (endpoint 10): request code 1, info 0; reply len = w0>>16, info = w1 ----
static ULONG TxAcm(PTX_CTX c, const UCHAR *req, ULONG reqLen, PULONG respLen, PULONG respInfo)
{
    PUCHAR in = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(c->AcmIn);
    PUCHAR out = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(c->AcmOut);
    ULONG w[4], code, skipped = 0;
    *respLen = 0; *respInfo = 0;
    if (reqLen > SEP_OOL_SIZE) return C_BAD_LENGTH;
    RtlZeroMemory(in, SEP_OOL_SIZE); RtlZeroMemory(out, SEP_OOL_SIZE);
    RtlCopyMemory(in, req, reqLen);
    KeMemoryBarrier();
    code = TxSend(c, SEP_ACM_ENDPOINT | (1u << 8) | (reqLen << 16), 0, 0);
    if (code) { RtlSecureZeroMemory(in, SEP_OOL_SIZE); return code; }
    for (;;) {
        code = TxReceive(c, w);
        if (code) { RtlSecureZeroMemory(in, SEP_OOL_SIZE); return code; }
        if ((w[0] & 0xFF) == SEP_ACM_ENDPOINT && ((w[0] >> 8) & 0xFF) == 1) break;
        if (++skipped >= SEP_MAX_SKIPPED) { RtlSecureZeroMemory(in, SEP_OOL_SIZE); return C_FLOOD; }
    }
    KeMemoryBarrier();
    RtlSecureZeroMemory(in, SEP_OOL_SIZE);
    *respLen = w[0] >> 16; *respInfo = w[1];
    return *respLen > SEP_OOL_SIZE ? C_ENVELOPE : C_OK;
}

// Step 4d: op 0x03 load (u32 0 | u64 1 | blob keybag) -> (u32 0 | u32 handle);
// 0x06 UUID and 0x51 primary read while loaded; 0x05 unload. No retries.
static VOID TxReload(PTX_CTX c, const UCHAR *kb, ULONG kbLen, T2SEP_RELOAD_RESULT *rs)
{
    static UCHAR b[16 + T2SEP_KEYBAG_MAX + 4];                                // serialized by the sequential queue
    PUCHAR rb = NULL; ULONG blen = 0, hv = 0, code, padded = (kbLen + 3) & ~3u;
    CHAR sepSt = 0; LONG handle;

    rs->Version = 1;
    RtlZeroMemory(b, 16 + padded);
    *(ULONGLONG UNALIGNED *)(b + 4) = 1;
    *(ULONG UNALIGNED *)(b + 12) = kbLen;
    RtlCopyMemory(b + 16, kb, kbLen);
    c->ReloadBlocked = TRUE;                                                  // cleared only by a confirmed unload
    code = TxAksCore(c, 0x03, FALSE, b, 16 + padded, PROV_CREATE_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
    RtlSecureZeroMemory(b, sizeof(b));
    rs->LoadTransport = code; rs->LoadSepStatus = sepSt;
    if (code || sepSt) { rs->Code = code ? code : C_RELOAD_REFUSED; if (sepSt) c->ReloadBlocked = FALSE; return; }
    if (blen != 8 || Le32(rb) != 0 || Le32(rb + 4) == 0 || Le32(rb + 4) > 0x7FFFFFFFu) { rs->Code = C_ENVELOPE; return; }
    handle = (LONG)Le32(rb + 4);
    rs->Handle = handle;

    RtlZeroMemory(b, 16);
    *(ULONGLONG UNALIGNED *)(b + 4) = 1;
    *(LONG UNALIGNED *)(b + 12) = handle;
    code = TxAksCore(c, AKS_COPY_KEYBAG_UUID, FALSE, b, 16, SEP_REPLY_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
    rs->UuidSepStatus = sepSt;
    if (!code && !sepSt && blen == 24 && Le32(rb) == 0 && Le32(rb + 4) == 16) { RtlCopyMemory(rs->BagUuid, rb + 8, 16); rs->UuidValid = 1; }

    RtlZeroMemory(b, 36);                                                     // read-only primary inventory while loaded
    *(ULONGLONG UNALIGNED *)(b + 4) = 1;
    *(ULONG UNALIGNED *)(b + 20) = 0xFFFFFFFFu;
    *(ULONG UNALIGNED *)(b + 28) = 0xFFFFFFFFu;
    code = TxAksCore(c, AKS_GET_PRIMARY_ID, FALSE, b, 36, SEP_REPLY_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
    rs->PrimarySepStatus = sepSt; rs->PrimaryBodyLength = (!code && !sepSt) ? blen : 0;
    if (rb && blen) RtlSecureZeroMemory(rb, blen);

    RtlZeroMemory(b, 16);
    *(ULONGLONG UNALIGNED *)(b + 4) = 1;
    *(LONG UNALIGNED *)(b + 12) = handle;
    code = TxAksCore(c, AKS_UNLOAD_KEYBAG, FALSE, b, 16, SEP_REPLY_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
    rs->UnloadSepStatus = sepSt;
    rs->UnloadOk = code == 0 && sepSt == 0;
    if (rs->UnloadOk) c->ReloadBlocked = FALSE;
    if (!rs->UuidValid) rs->Code = C_ENVELOPE;
    RtlSecureZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(c->OolOut), SEP_OOL_SIZE);
}

static VOID TxAcmHeader(PUCHAR b, UCHAR op) { b[0] = 'D'; b[1] = 'R'; b[2] = 'C'; b[3] = 'S'; b[4] = op; b[5] = 0; b[6] = 0; b[7] = 1; }

static BOOLEAN TxIsAbsent(ULONG code, CHAR sepSt, const UCHAR *rb, ULONG blen, PULONG kind)
{
    *kind = 0;
    if (code) return FALSE;
    if (sepSt == -3) { *kind = 1; return TRUE; }                               // t2touch: "mailbox-status:-3"
    if (!sepSt && blen == 8 && Le32(rb) == 0xFFFFFFFDu) { *kind = 2; return TRUE; }
    return FALSE;
}

// The ONE identity-creation transaction (t2touch request-10 + create/export ordering, re-implemented).
// Order: 0x51 x2 (absent) -> ACM create(0x24) -> set type-5 secret (0x28) -> externalize (0x13)
//        -> AKS 0x01 v5 (88 bytes) ONCE -> AKS 0x02 export ONCE -> 0x06 UUID -> 0x05 unload -> ACM delete.
// Never retries anything. Any failure after the create is sent is reported, not repaired.
static VOID TxProvision(PTX_CTX c, const T2SEP_PROVISION_REQUEST *rq, T2SEP_PROVISION_RESULT *rs)
{
    UCHAR b[200], ctx[ACM_CONTEXT_SIZE];
    PUCHAR rb = NULL, acmOut;
    ULONG blen = 0, hv = 0, code, i, rlen, info, off;
    CHAR sepSt = 0;
    BOOLEAN haveCtx = FALSE, haveHandle = FALSE;
    LONG handle = 0;

    rs->Version = 1;
    // -- step 1: stable absence, under this exact session (no state change possible) --
    rs->Step = T2SEP_STEP_ABSENCE;
    for (i = 0; i < 2; i++) {
        RtlZeroMemory(b, 36);
        *(ULONGLONG UNALIGNED *)(b + 4) = rq->Session;
        *(ULONG UNALIGNED *)(b + 20) = 0xFFFFFFFFu;
        *(ULONG UNALIGNED *)(b + 28) = 0xFFFFFFFFu;
        code = TxAksCore(c, AKS_GET_PRIMARY_ID, FALSE, b, 36, SEP_REPLY_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
        if (!TxIsAbsent(code, sepSt, rb, blen, &rs->AbsenceKind[i])) { rs->Code = C_PROV_NOT_EMPTY; return; }
    }

    // -- step 2: ACM credential-bearing context (transient; deleted at the end) --
    rs->Step = T2SEP_STEP_ACM;
    acmOut = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(c->AcmOut);
    TxAcmHeader(b, ACM_OP_CREATE_TRACKING); *(ULONG UNALIGNED *)(b + 8) = rq->AppleUid;
    code = TxAcm(c, b, 12, &rlen, &info);
    if (!code && rlen >= ACM_CONTEXT_SIZE) { RtlCopyMemory(ctx, acmOut, ACM_CONTEXT_SIZE); haveCtx = TRUE; }
    if (code || info || rlen != 21) { rs->AcmCode = code ? code : C_PROV_ACM; goto cleanup; }

    TxAcmHeader(b, ACM_OP_SET_DATA);                                          // header|ctx|u32 5|u32 len|secret|u32 0
    RtlCopyMemory(b + 8, ctx, 16);
    *(ULONG UNALIGNED *)(b + 24) = 5;
    *(ULONG UNALIGNED *)(b + 28) = rq->SecretLength;
    RtlCopyMemory(b + 32, rq->Secret, rq->SecretLength);
    *(ULONG UNALIGNED *)(b + 32 + rq->SecretLength) = 0;
    code = TxAcm(c, b, 36 + rq->SecretLength, &rlen, &info);
    RtlSecureZeroMemory(b, sizeof(b));
    if (code || info || rlen != 0) { rs->AcmCode = code ? code : C_PROV_ACM; goto cleanup; }

    TxAcmHeader(b, ACM_OP_EXTERNALIZE); RtlCopyMemory(b + 8, ctx, 16);
    code = TxAcm(c, b, 24, &rlen, &info);
    if (code || info || rlen != 0) { rs->AcmCode = code ? code : C_PROV_ACM; goto cleanup; }

    // -- step 3: AKS create v5, exactly 88 bytes, sent ONCE --
    // u32 5 | u64 session | u32 0x4100 | i32 -1 | blob(ctx16) | blob() | blob(uuid16) | blob() | u64 6 | u64 0 | blob()
    RtlZeroMemory(b, 88);
    *(ULONG UNALIGNED *)(b + 0) = 5;
    *(ULONGLONG UNALIGNED *)(b + 4) = rq->Session;
    *(ULONG UNALIGNED *)(b + 12) = 0x4100;
    *(LONG UNALIGNED *)(b + 16) = -1;
    *(ULONG UNALIGNED *)(b + 20) = 16; RtlCopyMemory(b + 24, ctx, 16);      // item1 = ACM external form
    *(ULONG UNALIGNED *)(b + 40) = 0;                                          // item2
    *(ULONG UNALIGNED *)(b + 44) = 16; RtlCopyMemory(b + 48, rq->AccountUuid, 16);
    *(ULONG UNALIGNED *)(b + 64) = 0;                                          // item3
    *(ULONGLONG UNALIGNED *)(b + 68) = 6;                                      // original flags
    *(ULONGLONG UNALIGNED *)(b + 76) = 0;                                      // scalar2
    *(ULONG UNALIGNED *)(b + 84) = 0;                                          // optional blob
    RtlCopyMemory(rs->ExternalForm, ctx, 16);                                  // returned even if the outcome is unknown
    rs->Step = T2SEP_STEP_CREATE;
    c->ProvisionAttempted = TRUE;                                              // nothing below may ever run twice
    code = TxAksCore(c, AKS_CREATE_IDENTITY, FALSE, b, 88, PROV_CREATE_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
    RtlSecureZeroMemory(b, sizeof(b));
    rs->CreateTransport = code; rs->CreateSepStatus = sepSt; rs->CreateBodyLength = blen;
    if (code) { rs->Code = C_PROV_CREATE; goto cleanup; }                    // timeout/malformed: OUTCOME UNKNOWN
    if (sepSt) { rs->Code = C_PROV_CREATE; goto cleanup; }                   // SEP refused
    if (blen < 12 || Le32(rb) != 5) { rs->Code = C_PROV_CREATE; goto cleanup; }
    handle = (LONG)Le32(rb + 4);
    rs->KekLength = Le32(rb + 8);
    off = 12 + ((rs->KekLength + 3) & ~3u);
    RtlSecureZeroMemory(rb, blen);                                             // KEK bytes never leave the kernel
    if (off != blen || handle <= 0) { rs->Code = C_PROV_CREATE; goto cleanup; }
    rs->LiveHandle = handle; haveHandle = TRUE;

    // -- step 4: export the saved keybag, ONCE (u32 1 | u64 session | i32 handle | blob()) --
    rs->Step = T2SEP_STEP_EXPORT;
    RtlZeroMemory(b, 20);
    *(ULONG UNALIGNED *)(b + 0) = 1;
    *(ULONGLONG UNALIGNED *)(b + 4) = rq->Session;
    *(LONG UNALIGNED *)(b + 12) = handle;
    code = TxAksCore(c, AKS_COPY_KEYBAG, FALSE, b, 20, PROV_CREATE_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
    rs->ExportTransport = code; rs->ExportSepStatus = sepSt;
    if (code || sepSt || blen < 8 || Le32(rb) != 1) { rs->Code = C_PROV_EXPORT; goto unload; }
    rlen = Le32(rb + 4);
    if (rlen == 0 || rlen > T2SEP_KEYBAG_MAX || 8 + ((rlen + 3) & ~3u) != blen) { rs->Code = C_PROV_EXPORT; goto unload; }
    RtlCopyMemory(rs->Keybag, rb + 8, rlen);
    rs->KeybagLength = rlen;
    RtlSecureZeroMemory(rb, blen);

    // -- step 5: UUID of the live bag (u32 0 | u64 session | i32 handle) --
    rs->Step = T2SEP_STEP_UUID;
    RtlZeroMemory(b, 16);
    *(ULONGLONG UNALIGNED *)(b + 4) = rq->Session;
    *(LONG UNALIGNED *)(b + 12) = handle;
    code = TxAksCore(c, AKS_COPY_KEYBAG_UUID, FALSE, b, 16, SEP_REPLY_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
    rs->UuidSepStatus = sepSt;
    if (!code && !sepSt && blen == 24 && Le32(rb) == 0 && Le32(rb + 4) == 16) { RtlCopyMemory(rs->BagUuid, rb + 8, 16); rs->BagUuidValid = 1; }

unload:
    // -- step 6: release the live handle (u32 0 | u64 session | i32 handle) --
    if (haveHandle) {
        if (rs->Step < T2SEP_STEP_UNLOAD && rs->Code == 0) rs->Step = T2SEP_STEP_UNLOAD;
        RtlZeroMemory(b, 16);
        *(ULONGLONG UNALIGNED *)(b + 4) = rq->Session;
        *(LONG UNALIGNED *)(b + 12) = handle;
        code = TxAksCore(c, AKS_UNLOAD_KEYBAG, FALSE, b, 16, SEP_REPLY_TIMEOUT_MS, &sepSt, &rb, &blen, &hv);
        rs->UnloadSepStatus = sepSt;
        rs->UnloadOk = code == 0 && sepSt == 0;
    }
    if (rs->Code == 0) rs->Step = T2SEP_STEP_DONE;

cleanup:
    if (haveCtx) {                                                            // ACM context is always deleted
        TxAcmHeader(b, ACM_OP_DELETE); RtlCopyMemory(b + 8, ctx, 16);
        code = TxAcm(c, b, 24, &rlen, &info);
        rs->AcmDeleteCode = code ? code : (rlen != 0 ? C_PROV_ACM : 0);
    }
    if (rs->Code == 0 && rs->AcmCode) rs->Code = C_PROV_ACM;
    RtlSecureZeroMemory(ctx, sizeof(ctx)); RtlSecureZeroMemory(b, sizeof(b));
    RtlSecureZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(c->OolOut), SEP_OOL_SIZE);
    RtlSecureZeroMemory(acmOut, SEP_OOL_SIZE);
}

// ---------------- step 4e-1: activation (t2touch D178/D179 order) ----------------
#define AKS_LOAD_KEYBAG         0x03u
#define AKS_BIND_ALIAS          0x0Du
#define AKS_STATE_TRANSITION    0x18u
#define AKS_VERIFY_SECRET_V1    0x21u
#define ACM_OP_POLICY           0x03u
#define C_ACT_LOAD       0xBA5E0070u
#define C_ACT_UUID       0xBA5E0071u
#define C_ACT_BIND       0xBA5E0072u
#define C_ACT_STATE      0xBA5E0073u
#define C_ACT_CONFIG     0xBA5E0074u
#define C_ACT_ACM        0xBA5E0075u
#define C_ACT_PREFLIGHT  0xBA5E0076u
#define C_ACT_VERIFY     0xBA5E0077u
#define C_ACT_POLICY     0xBA5E0078u
#define C_ACT_TRANSITION 0xBA5E0079u
#define C_ACT_NOT_READY  0xBA5E007Au
#define C_ACT_RELEASE    0xBA5E007Bu
#define LOCK_NOT_READY   (0x1u | 0x2u | 0x4u | 0x10u | 0x40u | 0x80u)

static ULONG TxAk(PTX_CTX c, UCHAR op, const UCHAR *b, ULONG n, PCHAR st, PUCHAR *rb, PULONG bl)
{
    ULONG hv = 0;
    *st = 0; *rb = NULL; *bl = 0;
    return TxAksCore(c, op, FALSE, b, n, SEP_REPLY_TIMEOUT_MS, st, rb, bl, &hv);
}

static VOID TxBody16(PUCHAR b, LONG x) { RtlZeroMemory(b, 16); *(ULONGLONG UNALIGNED *)(b + 4) = 1; *(LONG UNALIGNED *)(b + 12) = x; }

// "sls" INTEGER inside the 0x19 DER dictionary: key preceded by its length byte 3, value tag 0x02.
static BOOLEAN TxFindSls(const UCHAR *p, ULONG n, PULONG v)
{
    ULONG i, k, len, x;
    for (i = 1; i + 5 <= n; i++) {
        if (p[i - 1] != 3 || p[i] != 's' || p[i + 1] != 'l' || p[i + 2] != 's' || p[i + 3] != 0x02) continue;
        len = p[i + 4];
        if (len < 1 || len > 4 || i + 5 + len > n) return FALSE;
        for (x = 0, k = 0; k < len; k++) x = (x << 8) | p[i + 5 + k];
        *v = x; return TRUE;
    }
    return FALSE;
}

// 0x06(alias), 0x19(alias), 0x06(alias). Returns TRUE when the lock state was found.
static BOOLEAN TxObserve(PTX_CTX c, LONG alias, const UCHAR *want, T2SEP_ACTIVATE_RESULT *rs, ULONG k)
{
    UCHAR b[24]; PUCHAR rb; ULONG bl, code, j, match = 0; CHAR st;
    rs->LockState[k] = 0xFFFFFFFFu;
    for (j = 0; j < 2; j++) {
        if (j == 1) {
            RtlZeroMemory(b, 24); *(ULONG UNALIGNED *)b = 1; *(ULONGLONG UNALIGNED *)(b + 4) = 1; *(LONG UNALIGNED *)(b + 12) = alias;
            code = TxAk(c, AKS_GET_DEVICE_STATE, b, 24, &st, &rb, &bl);
            rs->StateSep[k] = st;
            if (!code && !st && bl >= 12 && Le32(rb) == 1 && Le32(rb + 4) && Le32(rb + 4) <= bl - 8) {
                ULONG dl = Le32(rb + 4) > T2SEP_STATE_MAX ? T2SEP_STATE_MAX : Le32(rb + 4);
                RtlCopyMemory(rs->State[k], rb + 8, dl); rs->StateLength[k] = dl;
                TxFindSls(rb + 8, Le32(rb + 4), &rs->LockState[k]);
            }
        }
        TxBody16(b, alias);
        code = TxAk(c, AKS_COPY_KEYBAG_UUID, b, 16, &st, &rb, &bl);
        rs->AliasUuidSep[k][j] = st;
        if (!code && !st && bl == 24 && Le32(rb) == 0 && Le32(rb + 4) == 16 && RtlCompareMemory(rb + 8, want, 16) == 16) match++;
    }
    rs->AliasUuidMatch[k] = match == 2;
    return rs->LockState[k] != 0xFFFFFFFFu;
}

static ULONG TxAcmNew(PTX_CTX c, ULONG uid, UCHAR ctx[16])
{
    UCHAR b[12]; ULONG rlen, info, code;
    TxAcmHeader(b, ACM_OP_CREATE_TRACKING); *(ULONG UNALIGNED *)(b + 8) = uid;
    code = TxAcm(c, b, 12, &rlen, &info);
    if (code) return code;
    if (info || rlen != 21) return C_ACT_ACM;
    RtlCopyMemory(ctx, WdfCommonBufferGetAlignedVirtualAddress(c->AcmOut), 16);
    return C_OK;
}

static ULONG TxAcmSimple(PTX_CTX c, UCHAR op, const UCHAR ctx[16])
{
    UCHAR b[24]; ULONG rlen, info, code;
    TxAcmHeader(b, op); RtlCopyMemory(b + 8, ctx, 16);
    code = TxAcm(c, b, 24, &rlen, &info);
    return code ? code : ((info || rlen) ? C_ACT_ACM : C_OK);
}

// Policy "TouchIdEnrollment" (51 bytes). *result = u32 0/1; *reqType = first requirement type or 0.
static ULONG TxAcmPolicy(PTX_CTX c, const UCHAR ctx[16], UCHAR preflight, PULONG result, PULONG reqType)
{
    static const char name[] = "TouchIdEnrollment";                        // 17 chars + NUL
    UCHAR b[51]; ULONG rlen, info, code; PUCHAR o = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(c->AcmOut);
    RtlZeroMemory(b, sizeof(b));
    TxAcmHeader(b, ACM_OP_POLICY); RtlCopyMemory(b + 8, ctx, 16);
    RtlCopyMemory(b + 24, name, 18);
    b[42] = preflight;                                                        // then u32 0 (no max age), u32 0 (no params)
    *result = 0xFFFFFFFFu; *reqType = 0;
    code = TxAcm(c, b, 51, &rlen, &info);
    if (code) return code;
    if (info || rlen < 4 || Le32(o) > 1) return C_ACT_ACM;
    *result = Le32(o);
    if (rlen >= 20) *reqType = Le32(o + 4);
    return C_OK;
}

// Deletes TARGET then INPUT, then unloads. Clears ActLive only when all three succeed.
static ULONG TxActRelease(PTX_CTX c, T2SEP_RELEASE_RESULT *rr)
{
    UCHAR b[16]; PUCHAR rb; ULONG bl; CHAR st = 0;
    rr->Version = 1;
    rr->TargetDeleteCode = TxAcmSimple(c, ACM_OP_DELETE, c->ActTarget);
    rr->InputDeleteCode = TxAcmSimple(c, ACM_OP_DELETE, c->ActInput);
    TxBody16(b, c->ActHandle);
    rr->UnloadTransport = TxAk(c, AKS_UNLOAD_KEYBAG, b, 16, &st, &rb, &bl);
    rr->UnloadSep = st;
    RtlSecureZeroMemory(c->ActInput, 16); RtlSecureZeroMemory(c->ActTarget, 16);
    RtlSecureZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(c->AcmOut), SEP_OOL_SIZE);
    c->ActLive = FALSE;
    rr->Code = (rr->TargetDeleteCode || rr->InputDeleteCode || rr->UnloadTransport || st) ? C_ACT_RELEASE : C_OK;
    if (rr->UnloadTransport || st) c->ReloadBlocked = TRUE;                   // bag may still be loaded: no further loads this boot
    return rr->Code;
}

static VOID TxActivate(PTX_CTX c, const T2SEP_ACTIVATE_REQUEST *rq, T2SEP_ACTIVATE_RESULT *rs)
{
    static UCHAR b[16 + T2SEP_KEYBAG_MAX + 4];
    PUCHAR rb = NULL; ULONG bl = 0, code, i, padded = (rq->KeybagLength + 3) & ~3u, rlen, info;
    CHAR st = 0; LONG alias = -(LONG)rq->AppleUid, handle;
    BOOLEAN haveIn = FALSE, haveTgt = FALSE;
    T2SEP_RELEASE_RESULT rr;

    rs->Version = 1;
    c->ActivateAttempted = TRUE;                                              // never more than one per boot
    // 1. load
    rs->Step = 1;
    RtlZeroMemory(b, 16 + padded);
    *(ULONGLONG UNALIGNED *)(b + 4) = 1;
    *(ULONG UNALIGNED *)(b + 12) = rq->KeybagLength;
    RtlCopyMemory(b + 16, rq->Keybag, rq->KeybagLength);
    c->ReloadBlocked = TRUE;
    code = TxAksCore(c, AKS_LOAD_KEYBAG, FALSE, b, 16 + padded, PROV_CREATE_TIMEOUT_MS, &st, &rb, &bl, &i);
    RtlSecureZeroMemory(b, sizeof(b));
    rs->LoadSep = st;
    if (code || st) { rs->Code = code ? code : C_ACT_LOAD; if (!code) c->ReloadBlocked = FALSE; return; }
    if (bl != 8 || Le32(rb) != 0 || Le32(rb + 4) == 0 || Le32(rb + 4) > 0x7FFFFFFFu) { rs->Code = C_ENVELOPE; return; }
    handle = (LONG)Le32(rb + 4); rs->Handle = handle;
    c->ActHandle = handle; c->ActLive = TRUE;                                 // from here on every exit releases

    // 2. 0x06(handle) twice == expected UUID
    rs->Step = 2;
    for (i = 0; i < 2; i++) {
        TxBody16(b, handle);
        code = TxAk(c, AKS_COPY_KEYBAG_UUID, b, 16, &st, &rb, &bl);
        if (!code && !st && bl == 24 && Le32(rb) == 0 && Le32(rb + 4) == 16 && RtlCompareMemory(rb + 8, rq->ExpectedBagUuid, 16) == 16) rs->UuidMatches++;
    }
    if (rs->UuidMatches != 2) { rs->Code = C_ACT_UUID; goto fail; }

    // 3. bind handle to alias -uid (24 bytes)
    rs->Step = 3;
    RtlZeroMemory(b, 24); *(ULONGLONG UNALIGNED *)(b + 4) = 1; *(LONG UNALIGNED *)(b + 12) = handle; *(LONG UNALIGNED *)(b + 16) = alias;
    code = TxAk(c, AKS_BIND_ALIAS, b, 24, &st, &rb, &bl);
    rs->BindSep = st;
    if (code || st || bl != 4 || Le32(rb) != 0) { rs->Code = code ? code : C_ACT_BIND; goto fail; }

    // 4. observe the alias
    rs->Step = 4;
    if (!TxObserve(c, alias, rq->ExpectedBagUuid, rs, 0) || !rs->AliasUuidMatch[0]) { rs->Code = C_ACT_STATE; goto fail; }
    // Already unlocked (warm T2): still build INPUT/TARGET and verify (t2touch does the same for a
    // retained ready identity), but skip configuration and never send 0x18 again.
    if ((rs->LockState[0] & LOCK_NOT_READY) == 0) rs->AlreadyReady = 1;
    else if ((rs->LockState[0] & ~(0x1u | 0x10u) & LOCK_NOT_READY) != 0) { rs->Code = C_ACT_STATE; goto fail; }  // lockout / corrupt: stop (locked + before-first-unlock expected)

    // 5. configuration (body discarded) before any ACM work
    if (!rs->AlreadyReady) {
    rs->Step = 5;
    TxBody16(b, alias);
    code = TxAk(c, AKS_GET_CONFIGURATION, b, 16, &st, &rb, &bl);
    rs->ConfigSep = st;
    if (code || st || bl < 8 || Le32(rb) != 0 || Le32(rb + 4) == 0) { rs->Code = code ? code : C_ACT_CONFIG; goto fail; }
    rs->ConfigLength = Le32(rb + 4);
    RtlSecureZeroMemory(rb, bl);
    }

    // 6. INPUT: tracking context holding the activation secret as type-5 data
    rs->Step = 6;
    code = TxAcmNew(c, rq->AppleUid, c->ActInput);
    if (code) { rs->AcmCode = code; rs->Code = C_ACT_ACM; goto fail; }
    haveIn = TRUE;
    TxAcmHeader(b, ACM_OP_SET_DATA); RtlCopyMemory(b + 8, c->ActInput, 16);
    *(ULONG UNALIGNED *)(b + 24) = 5; *(ULONG UNALIGNED *)(b + 28) = 16;
    RtlCopyMemory(b + 32, rq->Secret, 16); *(ULONG UNALIGNED *)(b + 48) = 0;
    code = TxAcm(c, b, 52, &rlen, &info);
    RtlSecureZeroMemory(b, 64);
    if (code || info || rlen) { rs->AcmCode = code ? code : C_ACT_ACM; rs->Code = C_ACT_ACM; goto fail; }
    code = TxAcmSimple(c, ACM_OP_EXTERNALIZE, c->ActInput);
    if (code) { rs->AcmCode = code; rs->Code = C_ACT_ACM; goto fail; }

    // 7. TARGET: tracking context, enrollment policy preflight must be unsatisfied with requirement type 1
    rs->Step = 7;
    code = TxAcmNew(c, rq->AppleUid, c->ActTarget);
    if (code) { rs->AcmCode = code; rs->Code = C_ACT_ACM; goto fail; }
    haveTgt = TRUE;
    code = TxAcmPolicy(c, c->ActTarget, 1, &rs->PreflightResult, &rs->PreflightReqType);
    if (code) { rs->AcmCode = code; rs->Code = C_ACT_ACM; goto fail; }
    if (rs->PreflightResult != 0 || rs->PreflightReqType != 1) { rs->Code = C_ACT_PREFLIGHT; goto fail; }
    code = TxAcmSimple(c, ACM_OP_EXTERNALIZE, c->ActTarget);
    if (code) { rs->AcmCode = code; rs->Code = C_ACT_ACM; goto fail; }

    // 8. 0x21 verify_secret_v1 (64 bytes): u32 1|u64 1|i32 handle|u32 16|INPUT|u32 16|TARGET|u64 0x100
    rs->Step = 8;
    RtlZeroMemory(b, 64);
    *(ULONG UNALIGNED *)b = 1; *(ULONGLONG UNALIGNED *)(b + 4) = 1; *(LONG UNALIGNED *)(b + 12) = handle;
    *(ULONG UNALIGNED *)(b + 16) = 16; RtlCopyMemory(b + 20, c->ActInput, 16);
    *(ULONG UNALIGNED *)(b + 36) = 16; RtlCopyMemory(b + 40, c->ActTarget, 16);
    *(ULONGLONG UNALIGNED *)(b + 56) = 0x100;
    code = TxAk(c, AKS_VERIFY_SECRET_V1, b, 64, &st, &rb, &bl);
    RtlSecureZeroMemory(b, 64);
    rs->VerifySep = st; rs->VerifyLength = bl; rs->VerifyFirst = bl >= 4 ? Le32(rb) : 0xFFFFFFFFu;
    if (rb && bl) RtlSecureZeroMemory(rb, bl);
    if (code || st || bl != 12 || rs->VerifyFirst != 1) { rs->Code = code ? code : C_ACT_VERIFY; goto fail; }

    // 9. policy on TARGET, now satisfied
    rs->Step = 9;
    code = TxAcmPolicy(c, c->ActTarget, 0, &rs->PolicyResult, &info);
    if (code) { rs->AcmCode = code; rs->Code = C_ACT_ACM; goto fail; }
    if (rs->PolicyResult != 1) { rs->Code = C_ACT_POLICY; goto fail; }

    // 10. 0x18 transition (48 bytes): u32 0|u64 1|i32 alias|u32 0|u64 0x100|u32 16|INPUT. Sent once.
    if (!rs->AlreadyReady) {
    rs->Step = 10;
    RtlZeroMemory(b, 48);
    *(ULONGLONG UNALIGNED *)(b + 4) = 1; *(LONG UNALIGNED *)(b + 12) = alias;
    *(ULONGLONG UNALIGNED *)(b + 20) = 0x100;
    *(ULONG UNALIGNED *)(b + 28) = 16; RtlCopyMemory(b + 32, c->ActInput, 16);
    code = TxAk(c, AKS_STATE_TRANSITION, b, 48, &st, &rb, &bl);
    RtlSecureZeroMemory(b, 48);
    rs->TransitionSep = st; rs->TransitionLength = bl; rs->TransitionFirst = bl >= 4 ? Le32(rb) : 0xFFFFFFFFu;
    if (rb && bl) RtlSecureZeroMemory(rb, bl);
    if (code || st || bl != 20 || rs->TransitionFirst != 0) { rs->Code = code ? code : C_ACT_TRANSITION; goto fail; }
    }

    // 11. read-back is the only proof
    rs->Step = 11;
    if (!TxObserve(c, alias, rq->ExpectedBagUuid, rs, 1) || !rs->AliasUuidMatch[1] || (rs->LockState[1] & LOCK_NOT_READY)) { rs->Code = C_ACT_NOT_READY; goto fail; }
    rs->Step = 12;
    rs->Live = 1;
    RtlCopyMemory(rs->Target, c->ActTarget, 16);                              // enrollment start (0x03) carries TARGET
    RtlSecureZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(c->OolOut), SEP_OOL_SIZE);
    return;
fail:
    if (!haveTgt) RtlZeroMemory(c->ActTarget, 16);
    if (!haveIn) RtlZeroMemory(c->ActInput, 16);
    RtlZeroMemory(&rr, sizeof(rr));
    if (haveTgt) rr.TargetDeleteCode = TxAcmSimple(c, ACM_OP_DELETE, c->ActTarget);
    if (haveIn) rr.InputDeleteCode = TxAcmSimple(c, ACM_OP_DELETE, c->ActInput);
    TxBody16(b, handle);
    rr.UnloadTransport = TxAk(c, AKS_UNLOAD_KEYBAG, b, 16, &st, &rb, &bl);
    rs->CleanupTargetDel = (CHAR)(rr.TargetDeleteCode != 0);
    rs->CleanupInputDel = (CHAR)(rr.InputDeleteCode != 0);
    rs->CleanupUnloadSep = rr.UnloadTransport ? (CHAR)-128 : st;
    if (rr.UnloadTransport || st) c->ReloadBlocked = TRUE;
    RtlSecureZeroMemory(c->ActInput, 16); RtlSecureZeroMemory(c->ActTarget, 16);
    c->ActLive = FALSE;
    RtlSecureZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(c->OolOut), SEP_OOL_SIZE);
}

static NTSTATUS TxReadBar4(WDFDEVICE Device, PULONGLONG Base)
{
    BUS_INTERFACE_STANDARD bus; ULONG raw[2] = { 0, 0 }, got; ULONGLONG base;
    NTSTATUS st = WdfFdoQueryForInterface(Device, &GUID_BUS_INTERFACE_STANDARD, (PINTERFACE)&bus, sizeof(bus), 1, NULL);
    if (!NT_SUCCESS(st)) return st;
    got = bus.GetBusData(bus.Context, PCI_WHICHSPACE_CONFIG, raw, SEP_BAR_CONFIG_OFFSET, sizeof(raw));
    bus.InterfaceDereference(bus.Context);
    if (got < sizeof(ULONG) || (raw[0] & 1)) return STATUS_DEVICE_CONFIGURATION_ERROR;
    base = raw[0] & ~0xFull;
    if (((raw[0] >> 1) & 3) == 2) { if (got < sizeof(raw)) return STATUS_DEVICE_CONFIGURATION_ERROR; base |= ((ULONGLONG)raw[1]) << 32; }
    if (!base) return STATUS_DEVICE_CONFIGURATION_ERROR;
    *Base = base;
    return STATUS_SUCCESS;
}

NTSTATUS TxEvtPrepareHardware(WDFDEVICE Device, WDFCMRESLIST Raw, WDFCMRESLIST Translated)
{
    PTX_CTX c = TxGetCtx(Device);
    ULONGLONG bar4 = 0; ULONG i, n;
    NTSTATUS st = TxReadBar4(Device, &bar4);
    c->InitCode = C_NOT_READY;
    if (!NT_SUCCESS(st)) { TxPublish(Device, L"InitCode", (ULONG)st); return STATUS_SUCCESS; }
    n = WdfCmResourceListGetCount(Raw);
    for (i = 0; i < n; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR r = WdfCmResourceListGetDescriptor(Raw, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR t = WdfCmResourceListGetDescriptor(Translated, i);
        if (!r || !t || r->Type != CmResourceTypeMemory || (ULONGLONG)r->u.Memory.Start.QuadPart != bar4) continue;
        if (r->u.Memory.Length < SEP_BAR_MIN_SIZE) break;
        c->BarLength = t->u.Memory.Length;
        c->Bar = (PUCHAR)MmMapIoSpaceEx(t->u.Memory.Start, c->BarLength, PAGE_READWRITE | PAGE_NOCACHE);
        if (!c->Bar) break;
        TxPublish(Device, L"InboxStatus", TxRd(c, SEP_INBOX_STATUS));
        TxPublish(Device, L"OutboxStatus", TxRd(c, SEP_OUTBOX_STATUS));
        if (TxReadParam(Device, L"EnableTransport") != 1) { TxPublish(Device, L"InitCode", C_NOT_READY); return STATUS_SUCCESS; }
        if (c->Ready) return STATUS_SUCCESS;                                  // pinned: never re-registers in one boot
        c->ProvisionEnabled = TxReadParam(Device, L"EnableProvision") == 1;
        c->ReloadEnabled = TxReadParam(Device, L"EnableReload") == 1;
        c->ActivateEnabled = TxReadParam(Device, L"EnableActivate") == 1;
        c->ProbeEnabled = TxReadParam(Device, L"EnableProbe") == 1;
        c->InitCode = TxBringUp(Device, c);
        c->Ready = c->InitCode == C_OK;
        TxPublish(Device, L"InitCode", c->InitCode);
        TxPublish(Device, L"InboxStatusAfter", TxRd(c, SEP_INBOX_STATUS));
        TxPublish(Device, L"OutboxStatusAfter", TxRd(c, SEP_OUTBOX_STATUS));
        return STATUS_SUCCESS;
    }
    TxPublish(Device, L"InitCode", 0xBA5E0002);
    return STATUS_SUCCESS;
}

NTSTATUS TxEvtReleaseHardware(WDFDEVICE Device, WDFCMRESLIST Translated)
{
    PTX_CTX c = TxGetCtx(Device);
    UNREFERENCED_PARAMETER(Translated);
    if (c->ActLive && c->Bar && c->Ready) { T2SEP_RELEASE_RESULT rr; RtlZeroMemory(&rr, sizeof(rr)); TxActRelease(c, &rr); }  // best effort
    c->Ready = FALSE;
    if (c->Bar) { MmUnmapIoSpace(c->Bar, c->BarLength); c->Bar = NULL; }
    return STATUS_SUCCESS;
}

VOID TxEvtIoctl(WDFQUEUE Queue, WDFREQUEST Request, size_t OutLen, size_t InLen, ULONG Code)
{
    PTX_CTX c = TxGetCtx(WdfIoQueueGetDevice(Queue));
    NTSTATUS st; size_t got = 0;

    if (Code == T2SEP_IOCTL_INFO) {
        T2SEP_INFO *info;
        st = WdfRequestRetrieveOutputBuffer(Request, sizeof(*info), (PVOID *)&info, NULL);
        if (NT_SUCCESS(st)) {
            RtlZeroMemory(info, sizeof(*info));
            info->Version = 0x0005020F; info->Ready = c->Ready; info->InitCode = c->InitCode;
            info->AksHeaderVersion = c->HeaderVersion; info->Capabilities = c->Capabilities;
            if (c->Bar) { info->MailboxInbox = TxRd(c, SEP_INBOX_STATUS); info->MailboxOutbox = TxRd(c, SEP_OUTBOX_STATUS); }
            got = sizeof(*info);
        }
        WdfRequestCompleteWithInformation(Request, st, got);
        return;
    }
    if (Code == T2SEP_IOCTL_AKS) {
        T2SEP_AKS_REQUEST *rq = NULL; T2SEP_AKS_RESPONSE *rs = NULL;
        UCHAR body[64]; PUCHAR rb = NULL; ULONG blen = 0, hv = 0, n;
        CHAR sepSt = 0;
        st = WdfRequestRetrieveInputBuffer(Request, T2SEP_AKS_REQUEST_HEADER, (PVOID *)&rq, NULL);
        if (NT_SUCCESS(st)) st = WdfRequestRetrieveOutputBuffer(Request, T2SEP_AKS_RESPONSE_HEADER, (PVOID *)&rs, NULL);
        if (!NT_SUCCESS(st)) { WdfRequestComplete(Request, st); return; }
        // METHOD_BUFFERED: input and output share one buffer, so copy the request out first.
        n = rq->BodyLength;
        if (rq->Reserved[0] > 1 || rq->Reserved[1] || rq->Reserved[2] || n > sizeof(body) || InLen < T2SEP_AKS_REQUEST_HEADER + (size_t)n) {
            WdfRequestComplete(Request, STATUS_INVALID_PARAMETER); return;
        }
        {
            UCHAR op = rq->Operation; BOOLEAN v1 = rq->Reserved[0] == 1;
            RtlCopyMemory(body, rq->Body, n);
            RtlZeroMemory(rs, T2SEP_AKS_RESPONSE_HEADER);
            if (!c->Ready) rs->Transport = (LONG)C_NOT_READY;
            else rs->Transport = (LONG)TxAks(c, op, v1, body, n, &sepSt, &rb, &blen, &hv);
        }
        rs->SepStatus = sepSt; rs->HeaderVersion = (UCHAR)hv;
        got = T2SEP_AKS_RESPONSE_HEADER;
        if (rs->Transport == 0 && blen) {
            if (OutLen < T2SEP_AKS_RESPONSE_HEADER + (size_t)blen) { rs->Transport = (LONG)C_BAD_LENGTH; }
            else { RtlCopyMemory(rs->Body, rb, blen); rs->BodyLength = blen; got += blen; }
        }
        if (c->Ready) RtlSecureZeroMemory(WdfCommonBufferGetAlignedVirtualAddress(c->OolOut), SEP_OOL_SIZE);
        RtlSecureZeroMemory(body, sizeof(body));
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, got);
        return;
    }
    if (Code == T2SEP_IOCTL_PROVISION) {
        T2SEP_PROVISION_REQUEST *in = NULL, rq; T2SEP_PROVISION_RESULT *rs = NULL;
        ULONG i, nz = 0;
        st = WdfRequestRetrieveInputBuffer(Request, sizeof(rq), (PVOID *)&in, NULL);
        if (NT_SUCCESS(st)) st = WdfRequestRetrieveOutputBuffer(Request, sizeof(*rs), (PVOID *)&rs, NULL);
        if (!NT_SUCCESS(st)) { WdfRequestComplete(Request, st); return; }
        RtlCopyMemory(&rq, in, sizeof(rq));                                  // input and output share one buffer
        RtlZeroMemory(rs, sizeof(*rs));
        rs->Version = 1;
        for (i = 0; i < 16; i++) nz |= rq.AccountUuid[i];
        if (rq.Acknowledge != T2SEP_PROVISION_ACK || rq.Session == 0 || nz == 0 || rq.AppleUid == 0 ||
            rq.SecretLength == 0 || rq.SecretLength > T2SEP_SECRET_MAX) rs->Code = C_PROV_INPUT;
        else if (!c->Ready || !c->ProvisionEnabled || !c->AcmReady || c->HeaderVersion != 2) rs->Code = C_PROV_DISABLED;
        else if (c->ProvisionAttempted) rs->Code = C_PROV_USED;
        else TxProvision(c, &rq, rs);
        RtlSecureZeroMemory(&rq, sizeof(rq));
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(*rs));
        return;
    }
    if (Code == T2SEP_IOCTL_ACTIVATE) {
        static T2SEP_ACTIVATE_REQUEST aq;                                     // serialized by the sequential queue
        T2SEP_ACTIVATE_REQUEST *in = NULL; T2SEP_ACTIVATE_RESULT *rs = NULL;
        st = WdfRequestRetrieveInputBuffer(Request, sizeof(aq), (PVOID *)&in, NULL);
        if (NT_SUCCESS(st)) st = WdfRequestRetrieveOutputBuffer(Request, sizeof(*rs), (PVOID *)&rs, NULL);
        if (!NT_SUCCESS(st)) { WdfRequestComplete(Request, st); return; }
        RtlCopyMemory(&aq, in, sizeof(aq));
        RtlSecureZeroMemory(in, sizeof(aq));                                  // METHOD_BUFFERED: in and out share the system buffer
        RtlZeroMemory(rs, sizeof(*rs));
        rs->Version = 1;
        if (aq.Acknowledge != T2SEP_ACTIVATE_ACK || aq.AppleUid < 501 || aq.AppleUid > 0x7FFFFFF5u ||
            aq.KeybagLength == 0 || aq.KeybagLength > T2SEP_KEYBAG_MAX) rs->Code = C_PROV_INPUT;
        else if (!c->Ready || !c->ActivateEnabled || !c->AcmReady || c->HeaderVersion != 2) rs->Code = C_PROV_DISABLED;
        else if (c->ActivateAttempted || c->ActLive || c->ReloadBlocked) rs->Code = C_PROV_USED;
        else TxActivate(c, &aq, rs);
        RtlSecureZeroMemory(&aq, sizeof(aq));
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(*rs));
        return;
    }
    if (Code == T2SEP_IOCTL_RELEASE) {
        T2SEP_RELEASE_RESULT *rr = NULL;
        st = WdfRequestRetrieveOutputBuffer(Request, sizeof(*rr), (PVOID *)&rr, NULL);
        if (!NT_SUCCESS(st)) { WdfRequestComplete(Request, st); return; }
        RtlZeroMemory(rr, sizeof(*rr));
        rr->Version = 1;
        if (!c->Ready || !c->ActLive) rr->Code = C_PROV_DISABLED;
        else TxActRelease(c, rr);
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(*rr));
        return;
    }
    if (Code == T2SEP_IOCTL_RELOAD) {
        static T2SEP_RELOAD_REQUEST rq;                                       // serialized by the sequential queue
        T2SEP_RELOAD_REQUEST *in = NULL; T2SEP_RELOAD_RESULT *rs = NULL;
        st = WdfRequestRetrieveInputBuffer(Request, sizeof(rq), (PVOID *)&in, NULL);
        if (NT_SUCCESS(st)) st = WdfRequestRetrieveOutputBuffer(Request, sizeof(*rs), (PVOID *)&rs, NULL);
        if (!NT_SUCCESS(st)) { WdfRequestComplete(Request, st); return; }
        RtlCopyMemory(&rq, in, sizeof(rq));
        RtlZeroMemory(rs, sizeof(*rs));
        rs->Version = 1;
        if (rq.Acknowledge != T2SEP_RELOAD_ACK || rq.KeybagLength == 0 || rq.KeybagLength > T2SEP_KEYBAG_MAX) rs->Code = C_PROV_INPUT;
        else if (!c->Ready || !c->ReloadEnabled || c->HeaderVersion != 2) rs->Code = C_PROV_DISABLED;
        else if (c->ReloadBlocked) rs->Code = C_PROV_USED;
        else TxReload(c, rq.Keybag, rq.KeybagLength, rs);
        RtlSecureZeroMemory(&rq, sizeof(rq));
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(*rs));
        return;
    }
    UNREFERENCED_PARAMETER(InLen);
    WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
}

NTSTATUS TxEvtDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT Init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attr;
    WDF_IO_QUEUE_CONFIG qc;
    WDFDEVICE device;
    UNICODE_STRING link;
    NTSTATUS st;
    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = TxEvtPrepareHardware;
    pnp.EvtDeviceReleaseHardware = TxEvtReleaseHardware;
    WdfDeviceInitSetPnpPowerEventCallbacks(Init, &pnp);
    WdfDeviceInitSetExclusive(Init, TRUE);                                   // one client (the service) at a time
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attr, TX_CTX);
    st = WdfDeviceCreate(&Init, &attr, &device);
    if (!NT_SUCCESS(st)) return st;

    RtlInitUnicodeString(&link, T2SEP_DOS_NAME);
    st = WdfDeviceCreateSymbolicLink(device, &link);
    if (!NT_SUCCESS(st)) return st;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qc, WdfIoQueueDispatchSequential); // serializes all mailbox use
    qc.EvtIoDeviceControl = TxEvtIoctl;
    qc.PowerManaged = WdfFalse;
    return WdfIoQueueCreate(device, &qc, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG cfg;
    WDF_DRIVER_CONFIG_INIT(&cfg, TxEvtDeviceAdd);
    return WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &cfg, WDF_NO_HANDLE);
}
