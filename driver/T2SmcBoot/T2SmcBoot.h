// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#define T2BOOT_DEVICE_PATH L"\\\\.\\T2SmcBoot"
#define IOCTL_T2BOOT_READ CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
#define IOCTL_T2BOOT_SEND CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_ACCESS | FILE_WRITE_ACCESS)
#define T2BOOT_SEND_MAGIC 0x32544F42u

typedef struct _T2BOOT_STATE { unsigned char Valid, Efms, Efbs, Reserved; unsigned char Efmv[32]; } T2BOOT_STATE;

// The caller supplies only the bridgeOS version. Epoch, keys and commit value are fixed.
typedef struct _T2BOOT_SEND_IN { unsigned int Magic; unsigned int Version[6]; } T2BOOT_SEND_IN;

enum {
    T2BOOT_REJECTED,           // nothing was written
    T2BOOT_ALREADY_TRIED,      // nothing was written now; reboot first
    T2BOOT_UNCERTAIN,          // something may have been written; reboot, do not retry
    T2BOOT_RESPONSE            // the T2 answered; see Efms
};
typedef struct _T2BOOT_SEND_OUT {
    unsigned int Result, Step, WaitedMs, Efms;
    T2BOOT_STATE Before, After;
} T2BOOT_SEND_OUT;
