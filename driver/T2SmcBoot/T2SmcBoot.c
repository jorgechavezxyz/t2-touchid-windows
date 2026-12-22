// SPDX-License-Identifier: GPL-2.0-only
//
// T2SmcBoot - publishes the T2 SEP boot state through the Apple SMC (ACPI\APP0001),
// at most once per boot. See docs/research/smc-boot-state.md.
//
// Ported from packaging/applesmc-t2touch/applesmc.c in nichols2124/TouchID-Linux, a fork of
// macintog/t2touch (GPL-2.0-only): applesmc_publish_t2_sep_boot_state and the MMIO helpers.
// That file is the Linux applesmc driver:
//   Copyright (C) 2007 Nicolas Boichat <nicolas@boichat.ch>
//   Copyright (C) 2010 Henrik Rydberg <rydberg@euromail.se>
//   Copyright (C) 2019 Paul Pawlowski <paul@mrarm.io>
//
// Only EFMV, EFMS and EFBS can be written, only with the values built here, and
// only on an explicit request. Nothing is sent when the driver loads.
// Added to the Linux sequence: EFMV is read back before the EFBS commit.
#include <ntddk.h>
#include <wdf.h>
#include <wdmsec.h>
#include "T2SmcBoot.h"

#define SMC_DATA      0x0000
#define SMC_NAME      0x0078
#define SMC_DATA_LEN  0x007D
#define SMC_ID        0x007E
#define SMC_CMD       0x007F
#define SMC_STATUS    0x4005
#define SMC_MIN_SIZE  0x4006
#define SMC_CMD_READ  0x10
#define SMC_CMD_WRITE 0x11
#define SMC_DONE      0x20
#define EFMV_LENGTH   32
#define EFBS_COMMIT   0x11
#define EPOCH_MAJOR   1
#define EPOCH_MINOR   0
#define TIMEOUT_MS    40000

typedef struct _DEVICE_CONTEXT { PUCHAR Base; SIZE_T Size; } DEVICE_CONTEXT;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetContext)

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE EvtPrepare;
EVT_WDF_DEVICE_RELEASE_HARDWARE EvtRelease;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL EvtIoctl;

static UCHAR Rd8(PUCHAR b, ULONG o) { return READ_REGISTER_UCHAR(b + o); }
static void Wr8(PUCHAR b, ULONG o, UCHAR v) { WRITE_REGISTER_UCHAR(b + o, v); }

static BOOLEAN WaitDone(PUCHAR base)
{
    LONGLONG us = 8;
    for (int i = 0; i < 24; i++) {
        LARGE_INTEGER delay;
        if (Rd8(base, SMC_STATUS) & SMC_DONE) return TRUE;
        delay.QuadPart = -10 * us;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
        if (i > 9) us <<= 1;
    }
    return FALSE;
}

static BOOLEAN Finish(PUCHAR base, UCHAR command)
{
    Wr8(base, SMC_ID, 0);
    Wr8(base, SMC_CMD, command);
    return WaitDone(base) && Rd8(base, SMC_CMD) == 0;
}

static void Begin(PUCHAR base, const char *key)
{
    if (Rd8(base, SMC_STATUS)) Wr8(base, SMC_STATUS, 0);
    WRITE_REGISTER_ULONG((PULONG)(base + SMC_NAME), *(const ULONG UNALIGNED *)key);
}

static BOOLEAN ReadKey(PUCHAR base, const char *key, UCHAR *data, UCHAR length)
{
    Begin(base, key);
    if (!Finish(base, SMC_CMD_READ) || Rd8(base, SMC_DATA_LEN) != length) return FALSE;
    for (ULONG i = 0; i < length; i++) data[i] = Rd8(base, SMC_DATA + i);
    return TRUE;
}

static BOOLEAN WriteKey(PUCHAR base, const char *key, const UCHAR *data, UCHAR length)
{
    Begin(base, key);
    for (ULONG i = 0; i < length; i++) Wr8(base, SMC_DATA + i, data[i]);
    Wr8(base, SMC_DATA_LEN, length);
    return Finish(base, SMC_CMD_WRITE);
}

static BOOLEAN Usable(PUCHAR base)
{
    UCHAR version = 0;
    return Rd8(base, SMC_STATUS) != 0xFF && ReadKey(base, "LDKN", &version, 1) && version >= 2;
}

static BOOLEAN ReadState(PUCHAR base, T2BOOT_STATE *s)
{
    s->Valid = ReadKey(base, "EFMV", s->Efmv, EFMV_LENGTH) &&
               ReadKey(base, "EFMS", &s->Efms, 1) && ReadKey(base, "EFBS", &s->Efbs, 1);
    return s->Valid;
}

// Records the attempt in a volatile key, which survives a driver reload but not a
// reboot. FALSE if it was already there or could not be recorded.
static BOOLEAN ClaimThisBoot(void)
{
    DECLARE_CONST_UNICODE_STRING(path,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\T2SmcBoot\\SentThisBoot");
    OBJECT_ATTRIBUTES attributes;
    HANDLE key;
    ULONG disposition = 0;
    InitializeObjectAttributes(&attributes, (PUNICODE_STRING)&path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateKey(&key, KEY_READ, &attributes, 0, NULL, REG_OPTION_VOLATILE, &disposition))) return FALSE;
    ZwClose(key);
    return disposition == REG_CREATED_NEW_KEY;
}

static void Send(PUCHAR base, const ULONG version[6], T2BOOT_SEND_OUT *out)
{
    UCHAR efmv[EFMV_LENGTH] = { 0 }, check[EFMV_LENGTH], efms = 0;
    const UCHAR commit = EFBS_COMMIT;
    LARGE_INTEGER delay;
    ULONGLONG start;

    out->Result = T2BOOT_REJECTED;
    out->Step = 1;
    if (!Usable(base) || !ReadState(base, &out->Before)) return;
    out->Step = 2;
    if (out->Before.Efmv[0] != 0xFE) return;
    for (ULONG i = 1; i < EFMV_LENGTH; i++) if (out->Before.Efmv[i]) return;
    out->Step = 3;
    if (!ClaimThisBoot()) { out->Result = T2BOOT_ALREADY_TRIED; return; }

    efmv[0] = 1;
    efmv[1] = EPOCH_MAJOR;
    efmv[2] = EPOCH_MINOR;
    RtlCopyMemory(&efmv[4], version, 6 * sizeof(ULONG));   // little-endian on x64

    out->Result = T2BOOT_UNCERTAIN;
    out->Step = 4;
    if (!WriteKey(base, "EFMV", efmv, EFMV_LENGTH)) return;
    out->Step = 5;
    if (!ReadKey(base, "EFMV", check, EFMV_LENGTH) ||
        RtlCompareMemory(check, efmv, EFMV_LENGTH) != EFMV_LENGTH) return;
    out->Step = 6;
    if (!WriteKey(base, "EFMS", &efms, 1)) return;
    out->Step = 7;
    if (!WriteKey(base, "EFBS", &commit, 1)) return;
    out->Step = 8;
    start = KeQueryInterruptTime();
    delay.QuadPart = -10 * 1000 * 10;
    for (;;) {
        if (!ReadKey(base, "EFMS", &efms, 1)) return;
        out->WaitedMs = (ULONG)((KeQueryInterruptTime() - start) / 10000);
        if (efms) break;
        if (out->WaitedMs >= TIMEOUT_MS) return;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }
    out->Efms = efms;
    out->Result = T2BOOT_RESPONSE;
    ReadState(base, &out->After);
}

VOID EvtIoctl(WDFQUEUE queue, WDFREQUEST request, size_t outLen, size_t inLen, ULONG code)
{
    PUCHAR base = GetContext(WdfIoQueueGetDevice(queue))->Base;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(outLen);
    UNREFERENCED_PARAMETER(inLen);

    if (code == IOCTL_T2BOOT_READ) {
        T2BOOT_STATE *state;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*state), (PVOID *)&state, NULL);
        if (NT_SUCCESS(status)) {
            RtlZeroMemory(state, sizeof(*state));
            if (Usable(base)) ReadState(base, state);
            WdfRequestCompleteWithInformation(request, STATUS_SUCCESS, sizeof(*state));
            return;
        }
    } else if (code == IOCTL_T2BOOT_SEND) {
        T2BOOT_SEND_IN *in, copy;
        T2BOOT_SEND_OUT *out = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*in), (PVOID *)&in, NULL);
        if (NT_SUCCESS(status)) status = WdfRequestRetrieveOutputBuffer(request, sizeof(*out), (PVOID *)&out, NULL);
        if (NT_SUCCESS(status)) {
            copy = *in;                       // Buffered I/O shares one buffer.
            if (copy.Magic != T2BOOT_SEND_MAGIC || copy.Version[0] == 0) status = STATUS_INVALID_PARAMETER;
        }
        if (NT_SUCCESS(status)) {
            RtlZeroMemory(out, sizeof(*out));
            Send(base, (const ULONG *)copy.Version, out);
            WdfRequestCompleteWithInformation(request, STATUS_SUCCESS, sizeof(*out));
            return;
        }
    } else {
        status = STATUS_INVALID_DEVICE_REQUEST;
    }
    WdfRequestComplete(request, status);
}

NTSTATUS EvtPrepare(WDFDEVICE device, WDFCMRESLIST raw, WDFCMRESLIST translated)
{
    DEVICE_CONTEXT *ctx = GetContext(device);
    UNREFERENCED_PARAMETER(raw);
    for (ULONG i = 0; i < WdfCmResourceListGetCount(translated); i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR d = WdfCmResourceListGetDescriptor(translated, i);
        if (d->Type != CmResourceTypeMemory || d->u.Memory.Length < SMC_MIN_SIZE) continue;
        ctx->Size = d->u.Memory.Length;
        ctx->Base = MmMapIoSpaceEx(d->u.Memory.Start, ctx->Size, PAGE_READWRITE | PAGE_NOCACHE);
        return ctx->Base ? STATUS_SUCCESS : STATUS_INSUFFICIENT_RESOURCES;
    }
    return STATUS_DEVICE_CONFIGURATION_ERROR;
}

NTSTATUS EvtRelease(WDFDEVICE device, WDFCMRESLIST translated)
{
    DEVICE_CONTEXT *ctx = GetContext(device);
    UNREFERENCED_PARAMETER(translated);
    if (ctx->Base) { MmUnmapIoSpace(ctx->Base, ctx->Size); ctx->Base = NULL; }
    return STATUS_SUCCESS;
}

NTSTATUS EvtDeviceAdd(WDFDRIVER driver, PWDFDEVICE_INIT init)
{
    DECLARE_CONST_UNICODE_STRING(name, L"\\Device\\T2SmcBoot");
    DECLARE_CONST_UNICODE_STRING(link, L"\\DosDevices\\Global\\T2SmcBoot");
    WDF_PNPPOWER_EVENT_CALLBACKS pnp;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_IO_QUEUE_CONFIG queue;
    WDFDEVICE device;
    NTSTATUS status;
    UNREFERENCED_PARAMETER(driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp);
    pnp.EvtDevicePrepareHardware = EvtPrepare;
    pnp.EvtDeviceReleaseHardware = EvtRelease;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &pnp);
    WdfDeviceInitSetExclusive(init, TRUE);
    WdfDeviceInitSetCharacteristics(init, FILE_DEVICE_SECURE_OPEN, TRUE);
    status = WdfDeviceInitAssignSDDLString(init, &SDDL_DEVOBJ_SYS_ALL_ADM_ALL);
    if (!NT_SUCCESS(status)) return status;
    status = WdfDeviceInitAssignName(init, &name);
    if (!NT_SUCCESS(status)) return status;

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, DEVICE_CONTEXT);
    attributes.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfDeviceCreate(&init, &attributes, &device);
    if (!NT_SUCCESS(status)) return status;
    status = WdfDeviceCreateSymbolicLink(device, &link);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.EvtIoDeviceControl = EvtIoctl;
    return WdfIoQueueCreate(device, &queue, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, EvtDeviceAdd);
    return WdfDriverCreate(driver, path, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
}
