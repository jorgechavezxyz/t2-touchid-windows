// SPDX-License-Identifier: GPL-2.0-only
// smcboot          show the current state and exactly what would be sent
// smcboot --send   send it (the driver allows one attempt per boot)
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "..\..\driver\T2SmcBoot\T2SmcBoot.h"
static void Show(const char *label, const T2BOOT_STATE *s)
{
    printf("%s: ", label);
    if (!s->Valid) { printf("unreadable\n"); return; }
    printf("EFMS=%02x EFBS=%02x EFMV=", s->Efms, s->Efbs);
    for (int i = 0; i < 32; i++) printf("%02x", s->Efmv[i]);
    printf("\n");
}
int main(int argc, char **argv)
{
    char bios[256] = { 0 }, extra; DWORD size = sizeof bios - 1, n;
    T2BOOT_SEND_IN in = { T2BOOT_SEND_MAGIC, { 0 } }; T2BOOT_SEND_OUT out; T2BOOT_STATE state;
    unsigned int *v = in.Version;
    int send = argc == 2 && !strcmp(argv[1], "--send");
    if (argc > 1 && !send) { printf("usage: smcboot [--send]\n"); return 1; }
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\BIOS", "BIOSVersion", RRF_RT_REG_SZ, NULL, bios, &size)) return 1;
    const char *p = strstr(bios, "(iBridge: ");
    if (!p || sscanf(p, "(iBridge: %u.%u.%u.%u.%u,%u)%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &extra) != 6) {
        printf("cannot parse bridgeOS version from '%s'\n", bios); return 1;
    }
    printf("bridgeOS %u.%u.%u.%u.%u,%u epoch 1.0\n", v[0], v[1], v[2], v[3], v[4], v[5]);
    HANDLE h = CreateFileW(T2BOOT_DEVICE_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { printf("open failed: %lu\n", GetLastError()); return 1; }
    if (!DeviceIoControl(h, IOCTL_T2BOOT_READ, NULL, 0, &state, sizeof state, &n, NULL)) { printf("read failed: %lu\n", GetLastError()); return 1; }
    Show("current", &state);
    printf("to send: EFMV=01010000"); for (int i = 0; i < 24; i++) printf("%02x", ((unsigned char *)v)[i]); printf("00000000, EFMS=00, EFBS=11\n");
    if (!send) { printf("dry run: nothing sent\n"); return 0; }
    if (!DeviceIoControl(h, IOCTL_T2BOOT_SEND, &in, sizeof in, &out, sizeof out, &n, NULL)) { printf("send request failed: %lu; reboot before retrying\n", GetLastError()); return 1; }
    static const char *names[] = { "REJECTED (nothing written)", "ALREADY TRIED THIS BOOT", "UNCERTAIN (reboot, do not retry)", "RESPONSE RECEIVED" };
    printf("result: %s, step %u, waited %u ms, EFMS reply %u\n", out.Result < 4 ? names[out.Result] : "?", out.Step, out.WaitedMs, out.Efms);
    Show("before", &out.Before); Show("after ", &out.After);
    return out.Result == T2BOOT_RESPONSE && out.Efms == 1 ? 0 : 2;
}
