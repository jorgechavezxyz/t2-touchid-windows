// SPDX-License-Identifier: GPL-2.0-only
// t2sepctl - client for T2SepTransport (4a read-only queries + 4c one-shot identity create). Run as Administrator.
//   t2sepctl info
//   t2sepctl caps
//   t2sepctl primary           (AKS 0x51 get_primary_identity; -3 = no identity)
//   t2sepctl state <alias>     (AKS 0x19, alias must be in -10..INT32_MIN)
//   t2sepctl config <alias>    (AKS 0x23)
//   t2sepctl preview-create    (prints the exact 88-byte create body layout; touches nothing)
//   t2sepctl provision --i-accept-irreversible   (step 4c, ONE attempt ever; state in C:\ProgramData\OpenBootCamp\TouchID)
//   t2sepctl reload            (step 4d: load the saved keybag, check its UUID, unload; no durable change)
//   t2sepctl activate          (step 4e-1: unlock alias -501 with the saved activation secret, read back, release)
//   t2sepctl probe             (step 4e-5: read-only 0x06/0x19/0x23 on handles -501, 0, -4, -1; driver EnableProbe=1)
// Bodies that could carry secrets are never printed in full: only lengths and status words.
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <sddl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "..\..\driver\T2SepTransport\T2SepTransport.h"

static HANDLE Open(void)
{
    HANDLE h = CreateFileW(T2SEP_USER_PATH, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) { fprintf(stderr, "open failed: %lu\n", GetLastError()); exit(2); }
    return h;
}

static int g_v1;
static int Aks(HANDLE h, unsigned char op, const unsigned char *body, unsigned long n)
{
    unsigned char inb[T2SEP_AKS_REQUEST_HEADER + 64] = { 0 }, outb[T2SEP_AKS_RESPONSE_HEADER + 0x4000];
    T2SEP_AKS_REQUEST *rq = (T2SEP_AKS_REQUEST *)inb; T2SEP_AKS_RESPONSE *rs = (T2SEP_AKS_RESPONSE *)outb;
    DWORD got = 0;
    rq->Operation = op; rq->Reserved[0] = (unsigned char)g_v1; rq->BodyLength = n; memcpy(rq->Body, body, n);
    if (!DeviceIoControl(h, T2SEP_IOCTL_AKS, inb, (DWORD)(T2SEP_AKS_REQUEST_HEADER + n), outb, sizeof(outb), &got, NULL)) {
        fprintf(stderr, "ioctl failed: %lu\n", GetLastError()); return 2;
    }
    printf("op=0x%02x transport=0x%08lx sepStatus=%d hdrVer=%u bodyLen=%lu\n", op, (unsigned long)rs->Transport, rs->SepStatus, rs->HeaderVersion, rs->BodyLength);
    if (rs->BodyLength >= 4) printf("  result(u32)=%ld\n", *(long *)rs->Body);
    if (op == 0x4D && rs->BodyLength >= 12) printf("  capabilities=0x%llx\n", *(unsigned long long *)(rs->Body + 4));
    if (op == 0x51 && rs->BodyLength == 8) printf("  %s\n", *(long *)rs->Body == -3 ? "primary identity ABSENT" : "primary identity: unexpected short reply");
    if (op == 0x51 && rs->BodyLength > 8) printf("  primary identity PRESENT (%lu bytes, not printed)\n", rs->BodyLength);
    if ((op == 0x19 || op == 0x23) && rs->BodyLength >= 8) printf("  blob length=%lu (not printed)\n", *(unsigned long *)(rs->Body + 4));
    if (op == 0x19 && rs->BodyLength >= 12) {                                // lock state "sls" only (0c 03 "sls" 02 len value)
        unsigned long i, k, v, bl = rs->BodyLength; const unsigned char *p = rs->Body;
        for (i = 9; i + 5 <= bl; i++) if (p[i - 1] == 3 && p[i] == 's' && p[i + 1] == 'l' && p[i + 2] == 's' && p[i + 3] == 2 && p[i + 4] >= 1 && p[i + 4] <= 4 && i + 5 + p[i + 4] <= bl) {
            for (v = 0, k = 0; k < p[i + 4]; k++) v = (v << 8) | p[i + 5 + k];
            printf("  sls=0x%lx\n", v); break;
        }
    }
    if (op == 0x06 && rs->BodyLength == 24 && *(unsigned long *)(rs->Body + 4) == 16) {
        const unsigned char *u = rs->Body + 8; int k;
        printf("  bagUuid="); for (k = 0; k < 16; k++) printf("%02x%s", u[k], (k == 3 || k == 5 || k == 7 || k == 9) ? "-" : ""); printf("\n");
    }
    SecureZeroMemory(outb, sizeof(outb));
    return rs->Transport ? 1 : 0;
}

static void Put32(unsigned char *p, unsigned long v) { memcpy(p, &v, 4); }
static void Put64(unsigned char *p, unsigned long long v) { memcpy(p, &v, 8); }

// ---------------- step 4c: one-shot identity creation ----------------
#define STATE_DIR L"C:\\ProgramData\\OpenBootCamp\\TouchID"
#define APPLE_UID 501u

static void Fail(const char *what) { fprintf(stderr, "ABORT: %s (error %lu)\n", what, GetLastError()); exit(3); }

static void Hex(char *out, const unsigned char *p, int n) { int i; for (i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", p[i]); out[2 * n] = 0; }

static void Uuid(char *out, const unsigned char *u)
{
    sprintf(out, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
            u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
}

static void Sha256(const unsigned char *p, unsigned long n, unsigned char out[32])
{
    if (!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0, (PUCHAR)p, n, out, 32))) Fail("sha256");
}

static void Random(unsigned char *p, unsigned long n)
{
    if (!BCRYPT_SUCCESS(BCryptGenRandom(NULL, p, n, BCRYPT_USE_SYSTEM_PREFERRED_RNG))) Fail("random");
}

// Creates a file that must not exist yet, writes it, flushes it to disk.
static void WriteNew(const wchar_t *name, const void *data, DWORD len)
{
    wchar_t path[MAX_PATH]; DWORD w = 0; HANDLE f;
    swprintf(path, MAX_PATH, L"%s\\%s", STATE_DIR, name);
    f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (f == INVALID_HANDLE_VALUE) Fail("create state file (already exists?)");
    if (!WriteFile(f, data, len, &w, NULL) || w != len || !FlushFileBuffers(f)) Fail("write state file");
    CloseHandle(f);
}

// DPAPI, machine scope: readable only by code on this Windows install; folder ACL limits it to SYSTEM+Administrators.
static void WriteProtected(const wchar_t *name, const unsigned char *data, DWORD len)
{
    DATA_BLOB in, out;
    in.pbData = (BYTE *)data; in.cbData = len;
    if (!CryptProtectData(&in, L"OpenBootCamp T2 TouchID", NULL, NULL, NULL, CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out)) Fail("DPAPI protect");
    WriteNew(name, out.pbData, out.cbData);
    LocalFree(out.pbData);
}

static void Journal(const char *line)
{
    wchar_t path[MAX_PATH]; DWORD w = 0; HANDLE f;
    swprintf(path, MAX_PATH, L"%s\\provision-journal.txt", STATE_DIR);
    f = CreateFileW(path, FILE_APPEND_DATA, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, NULL);
    if (f == INVALID_HANDLE_VALUE) Fail("open journal");
    if (!WriteFile(f, line, (DWORD)strlen(line), &w, NULL) || !FlushFileBuffers(f)) Fail("write journal");
    CloseHandle(f);
}

static void PrepareStateDir(void)
{
    SECURITY_ATTRIBUTES sa; PSECURITY_DESCRIPTOR sd = NULL; wchar_t path[MAX_PATH];
    CreateDirectoryW(L"C:\\ProgramData\\OpenBootCamp", NULL);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &sd, NULL)) Fail("SDDL");
    sa.nLength = sizeof(sa); sa.lpSecurityDescriptor = sd; sa.bInheritHandle = FALSE;
    if (!CreateDirectoryW(STATE_DIR, &sa) && GetLastError() != ERROR_ALREADY_EXISTS) Fail("create state dir");
    if (!SetFileSecurityW(STATE_DIR, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, sd)) Fail("set state dir ACL");
    LocalFree(sd);
    // Never create a second identity: any previous attempt's journal blocks this command forever.
    swprintf(path, MAX_PATH, L"%s\\provision-journal.txt", STATE_DIR);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "ABORT: %ls exists. A create was already attempted; reconcile it, never re-run.\n", path);
        exit(3);
    }
}

static const char *CodeName(unsigned long c)
{
    switch (c) {
    case 0: return "COMPLETE";
    case 0xBA5E0060: return "DISABLED (gate off or ACM not registered): nothing sent";
    case 0xBA5E0061: return "ALREADY ATTEMPTED THIS BOOT";
    case 0xBA5E0062: return "NOT EMPTY (0x51 did not report absent twice): nothing created";
    case 0xBA5E0063: return "ACM step failed: nothing created";
    case 0xBA5E0064: return "CREATE refused or OUTCOME UNKNOWN (see CreateSepStatus/CreateTransport)";
    case 0xBA5E0065: return "EXPORT failed: identity exists but keybag NOT saved";
    case 0xBA5E0066: return "bad input";
    default: return "?";
    }
}

static int Provision(HANDLE h)
{
    static T2SEP_PROVISION_REQUEST rq;
    static T2SEP_PROVISION_RESULT rs;
    char line[1024], su[40], sh[65], ext[33];
    unsigned char dg[32];
    DWORD got = 0;
    SYSTEMTIME t;
    BOOL ok;

    PrepareStateDir();
    memset(&rq, 0, sizeof(rq));
    rq.Acknowledge = T2SEP_PROVISION_ACK;
    rq.AppleUid = APPLE_UID;
    do { Random((unsigned char *)&rq.Session, 8); } while (rq.Session == 0);
    Random(rq.AccountUuid, 16);
    rq.AccountUuid[6] = (unsigned char)((rq.AccountUuid[6] & 0x0F) | 0x40);   // RFC 4122 v4
    rq.AccountUuid[8] = (unsigned char)((rq.AccountUuid[8] & 0x3F) | 0x80);
    rq.SecretLength = 32;
    Random(rq.Secret, 32);
    Uuid(su, rq.AccountUuid);

    // Write-ahead: intent and the ACM type-5 secret are durable BEFORE anything is sent.
    WriteProtected(L"identity-secret.dpapi", rq.Secret, rq.SecretLength);
    GetSystemTime(&t);
    sprintf(line, "%04u-%02u-%02uT%02u:%02u:%02uZ INTENT session=%016llx account_uuid=%s apple_uid=%u create=v5/88 flags=6 internal=0x4100\r\n",
            t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, rq.Session, su, APPLE_UID);
    Journal(line);
    printf("%s", line);

    ok = DeviceIoControl(h, T2SEP_IOCTL_PROVISION, &rq, sizeof(rq), &rs, sizeof(rs), &got, NULL);
    SecureZeroMemory(rq.Secret, sizeof(rq.Secret));
    if (!ok || got < sizeof(rs) - T2SEP_KEYBAG_MAX) {
        sprintf(line, "IOCTL-FAILED error=%lu got=%lu: OUTCOME UNKNOWN, DO NOT RE-RUN; check 0x51 after reboot\r\n", GetLastError(), got);
        Journal(line); printf("%s", line); return 1;
    }

    // Persist every secret result FIRST, then describe it.
    if (rs.Step >= T2SEP_STEP_CREATE) WriteProtected(L"activation-secret.dpapi", rs.ExternalForm, 16);
    if (rs.KeybagLength) WriteProtected(L"user.kb.dpapi", rs.Keybag, rs.KeybagLength);
    if (rs.KeybagLength) { Sha256(rs.Keybag, rs.KeybagLength, dg); Hex(sh, dg, 32); } else strcpy(sh, "-");
    Sha256(rs.ExternalForm, 16, dg); Hex(ext, dg, 16);                     // digest only, never the secret
    SecureZeroMemory(rs.ExternalForm, 16);
    SecureZeroMemory(rs.Keybag, sizeof(rs.Keybag));

    sprintf(line, "RESULT code=0x%08lx (%s) step=%lu absence=%lu,%lu acm=0x%08lx acmDelete=0x%08lx "
                  "create{transport=0x%08lx sep=%d bodyLen=%lu handle=%ld kekLen=%lu} export{transport=0x%08lx sep=%d keybagLen=%lu keybagSha256=%s} "
                  "uuid{sep=%d valid=%lu} unload{sep=%d ok=%lu} activationSecretSha256/128=%s\r\n",
            rs.Code, CodeName(rs.Code), rs.Step, rs.AbsenceKind[0], rs.AbsenceKind[1], rs.AcmCode, rs.AcmDeleteCode,
            rs.CreateTransport, rs.CreateSepStatus, rs.CreateBodyLength, rs.LiveHandle, rs.KekLength,
            rs.ExportTransport, rs.ExportSepStatus, rs.KeybagLength, sh, rs.UuidSepStatus, rs.BagUuidValid,
            rs.UnloadSepStatus, rs.UnloadOk, rs.Step >= T2SEP_STEP_CREATE ? ext : "-");
    Journal(line); printf("%s", line);
    if (rs.BagUuidValid) { Uuid(su, rs.BagUuid); sprintf(line, "BAG-UUID %s\r\n", su); Journal(line); printf("%s", line); }
    return rs.Code ? 1 : 0;
}

// ---------------- step 4d: reload check ----------------
static int ReadProtected(const wchar_t *name, unsigned char *out, DWORD cap, DWORD *len)
{
    wchar_t path[MAX_PATH]; static unsigned char raw[32768]; DWORD n = 0; HANDLE f; DATA_BLOB in, plain;
    swprintf(path, MAX_PATH, L"%s\\%s", STATE_DIR, name);
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!ReadFile(f, raw, sizeof(raw), &n, NULL)) { CloseHandle(f); return 0; }
    CloseHandle(f);
    in.pbData = raw; in.cbData = n;
    if (!CryptUnprotectData(&in, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain)) return 0;
    if (plain.cbData > cap) { SecureZeroMemory(plain.pbData, plain.cbData); LocalFree(plain.pbData); return 0; }
    memcpy(out, plain.pbData, plain.cbData); *len = plain.cbData;
    SecureZeroMemory(plain.pbData, plain.cbData); LocalFree(plain.pbData);
    return 1;
}

// The BAG-UUID line written by "provision" is the reference value.
static int JournalBagUuid(char out[40])
{
    wchar_t path[MAX_PATH]; static char text[8192]; DWORD n = 0; HANDLE f; char *p;
    swprintf(path, MAX_PATH, L"%s\\provision-journal.txt", STATE_DIR);
    f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    ReadFile(f, text, sizeof(text) - 1, &n, NULL); CloseHandle(f); text[n] = 0;
    p = strstr(text, "BAG-UUID ");
    if (!p || strlen(p) < 9 + 36) return 0;
    memcpy(out, p + 9, 36); out[36] = 0;
    return 1;
}

static int Reload(HANDLE h)
{
    static T2SEP_RELOAD_REQUEST rq; static T2SEP_RELOAD_RESULT rs;
    char want[40], got[40], line[512], sh[65]; unsigned char dg[32]; DWORD n = 0, bytes = 0; SYSTEMTIME t; BOOL ok;

    if (!JournalBagUuid(want)) { fprintf(stderr, "ABORT: no BAG-UUID in the provisioning journal\n"); return 3; }
    memset(&rq, 0, sizeof(rq));
    if (!ReadProtected(L"user.kb.dpapi", rq.Keybag, T2SEP_KEYBAG_MAX, &n) || n == 0) { fprintf(stderr, "ABORT: cannot decrypt user.kb.dpapi (%lu)\n", GetLastError()); return 3; }
    Sha256(rq.Keybag, n, dg); Hex(sh, dg, 32);
    rq.Acknowledge = T2SEP_RELOAD_ACK; rq.KeybagLength = n;
    ok = DeviceIoControl(h, T2SEP_IOCTL_RELOAD, &rq, sizeof(rq), &rs, sizeof(rs), &bytes, NULL);
    SecureZeroMemory(rq.Keybag, sizeof(rq.Keybag));
    if (!ok) { fprintf(stderr, "ioctl failed: %lu\n", GetLastError()); return 2; }
    if (rs.UuidValid) Uuid(got, rs.BagUuid); else strcpy(got, "-");
    GetSystemTime(&t);
    sprintf(line, "%04u-%02u-%02uT%02u:%02u:%02uZ RELOAD code=0x%08lx load{transport=0x%08lx sep=%d handle=%ld} uuid{sep=%d %s} "
                  "match=%s primary{sep=%d bodyLen=%lu} unload{sep=%d ok=%lu} keybagLen=%lu keybagSha256=%s\r\n",
            t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, rs.Code, rs.LoadTransport, rs.LoadSepStatus, rs.Handle,
            rs.UuidSepStatus, got, (rs.UuidValid && !_stricmp(got, want)) ? "YES" : "NO", rs.PrimarySepStatus, rs.PrimaryBodyLength,
            rs.UnloadSepStatus, rs.UnloadOk, n, sh);
    Journal(line); printf("%s", line);
    return (rs.Code == 0 && rs.UuidValid && !_stricmp(got, want) && rs.UnloadOk) ? 0 : 1;
}

// ---------------- step 4e-1: activate, read back, release ----------------
static int ParseUuid(const char *s, unsigned char u[16])
{
    int i = 0, hi = -1; unsigned v;
    for (; *s && i < 16; s++) {
        if (*s == '-') continue;
        if (*s >= '0' && *s <= '9') v = *s - '0'; else if (*s >= 'a' && *s <= 'f') v = *s - 'a' + 10; else if (*s >= 'A' && *s <= 'F') v = *s - 'A' + 10; else return 0;
        if (hi < 0) hi = (int)v; else { u[i++] = (unsigned char)(hi << 4 | v); hi = -1; }
    }
    return i == 16;
}

static int Activate(HANDLE h)
{
    static T2SEP_ACTIVATE_REQUEST rq; static T2SEP_ACTIVATE_RESULT rs; T2SEP_RELEASE_RESULT rr;
    char want[40], line[1024], sh[65], st0[2 * 64 + 1]; unsigned char dg[32]; DWORD n = 0, sn = 0, bytes = 0; SYSTEMTIME t; BOOL ok; int k;

    if (!JournalBagUuid(want)) { fprintf(stderr, "ABORT: no BAG-UUID in the provisioning journal\n"); return 3; }
    memset(&rq, 0, sizeof(rq));
    if (!ParseUuid(want, rq.ExpectedBagUuid)) { fprintf(stderr, "ABORT: journal BAG-UUID malformed\n"); return 3; }
    if (!ReadProtected(L"user.kb.dpapi", rq.Keybag, T2SEP_KEYBAG_MAX, &n) || n == 0) { fprintf(stderr, "ABORT: cannot decrypt user.kb.dpapi (%lu)\n", GetLastError()); return 3; }
    if (!ReadProtected(L"activation-secret.dpapi", rq.Secret, 16, &sn) || sn != 16) { SecureZeroMemory(&rq, sizeof(rq)); fprintf(stderr, "ABORT: cannot decrypt activation-secret.dpapi\n"); return 3; }
    Sha256(rq.Keybag, n, dg); Hex(sh, dg, 32);
    rq.Acknowledge = T2SEP_ACTIVATE_ACK; rq.AppleUid = 501; rq.KeybagLength = n;
    GetSystemTime(&t);
    sprintf(line, "%04u-%02u-%02uT%02u:%02u:%02uZ ACTIVATE-INTENT uid=501 alias=-501 keybagSha256=%s\r\n",
            t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, sh);
    Journal(line);
    ok = DeviceIoControl(h, T2SEP_IOCTL_ACTIVATE, &rq, sizeof(rq), &rs, sizeof(rs), &bytes, NULL);
    SecureZeroMemory(&rq, sizeof(rq));
    if (!ok) { fprintf(stderr, "activate ioctl failed: %lu\n", GetLastError()); return 2; }
    GetSystemTime(&t);
    sprintf(line, "%04u-%02u-%02uT%02u:%02u:%02uZ ACTIVATE code=0x%08lx step=%lu alreadyReady=%lu live=%lu load{sep=%d handle=%ld} uuidMatches=%lu bind=%d "
                  "obs0{uuid=%d/%d match=%lu state=%d sls=0x%lx len=%lu} config{sep=%d len=%lu} acm=0x%08lx preflight{result=%lu type=%lu} "
                  "verify{sep=%d len=%lu first=%lu} policy=%lu transition{sep=%d len=%lu first=%lu} obs1{uuid=%d/%d match=%lu state=%d sls=0x%lx len=%lu} "
                  "cleanup{tgt=%d in=%d unload=%d}\r\n",
            t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, rs.Code, rs.Step, rs.AlreadyReady, rs.Live, rs.LoadSep, rs.Handle,
            rs.UuidMatches, rs.BindSep, rs.AliasUuidSep[0][0], rs.AliasUuidSep[0][1], rs.AliasUuidMatch[0], rs.StateSep[0], rs.LockState[0], rs.StateLength[0],
            rs.ConfigSep, rs.ConfigLength, rs.AcmCode, rs.PreflightResult, rs.PreflightReqType, rs.VerifySep, rs.VerifyLength, rs.VerifyFirst,
            rs.PolicyResult, rs.TransitionSep, rs.TransitionLength, rs.TransitionFirst, rs.AliasUuidSep[1][0], rs.AliasUuidSep[1][1], rs.AliasUuidMatch[1],
            rs.StateSep[1], rs.LockState[1], rs.StateLength[1], rs.CleanupTargetDel, rs.CleanupInputDel, rs.CleanupUnloadSep);
    Journal(line); printf("%s", line);
    for (k = 0; k < 2; k++) if (rs.StateLength[k]) {                          // status dictionary (no secrets): first 64 bytes for diagnosis
        Hex(st0, rs.State[k], rs.StateLength[k] > 64 ? 64 : (int)rs.StateLength[k]);
        printf("state%d[0..64) %s\n", k, st0);
    }
    if (!rs.Live) return rs.Code == 0 ? 0 : 1;
    memset(&rr, 0, sizeof(rr));
    ok = DeviceIoControl(h, T2SEP_IOCTL_RELEASE, NULL, 0, &rr, sizeof(rr), &bytes, NULL);
    GetSystemTime(&t);
    sprintf(line, "%04u-%02u-%02uT%02u:%02u:%02uZ RELEASE ioctl=%d code=0x%08lx targetDel=0x%08lx inputDel=0x%08lx unload{transport=0x%08lx sep=%d}\r\n",
            t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, ok, rr.Code, rr.TargetDeleteCode, rr.InputDeleteCode, rr.UnloadTransport, rr.UnloadSep);
    Journal(line); printf("%s", line);
    return (rs.Code == 0 && ok && rr.Code == 0) ? 0 : 1;
}

// Prints the exact 88-byte create body the driver builds, with the two per-attempt values masked.
static void Preview(void)
{
    static const char *rows[] = {
        "+00 u32  version          = 05 00 00 00",
        "+04 u64  session          = <random, nonzero, same as the two 0x51 reads>",
        "+12 u32  internal_flags   = 00 41 00 00   (0x4100)",
        "+16 i32  bag_handle       = ff ff ff ff   (-1)",
        "+20 blob item1            = 10 00 00 00 | <16-byte ACM external form>",
        "+40 blob item2            = 00 00 00 00",
        "+44 blob account_uuid     = 10 00 00 00 | <16-byte random v4 UUID>",
        "+64 blob item3            = 00 00 00 00",
        "+68 u64  original_flags   = 06 00 00 00 00 00 00 00",
        "+76 u64  scalar2          = 00 00 00 00 00 00 00 00",
        "+84 blob optional         = 00 00 00 00",
        "    total 88 bytes, AKS header v2 (0x50), endpoint 7 op 0x01, sent once, 30 s timeout",
    };
    int i;
    for (i = 0; i < (int)(sizeof(rows) / sizeof(rows[0])); i++) printf("%s\n", rows[i]);
}

int main(int argc, char **argv)
{
    unsigned char b[64] = { 0 };
    HANDLE h;
    if (argc < 2) { fprintf(stderr, "usage: t2sepctl info|caps|primary|state <alias>|config <alias>|preview-create|provision --i-accept-irreversible|reload|activate\n"); return 2; }
    if (!strcmp(argv[1], "-v1")) { g_v1 = 1; argv++; argc--; if (argc < 2) return 2; }
    if (!strcmp(argv[1], "preview-create")) { Preview(); return 0; }
    if (!strcmp(argv[1], "provision") && (argc != 3 || strcmp(argv[2], "--i-accept-irreversible"))) {
        fprintf(stderr, "provision requires --i-accept-irreversible\n"); return 2;
    }
    h = Open();
    if (!strcmp(argv[1], "provision")) return Provision(h);
    if (!strcmp(argv[1], "reload")) return Reload(h);
    if (!strcmp(argv[1], "activate")) return Activate(h);
    if (!strcmp(argv[1], "info")) {
        T2SEP_INFO i; DWORD got = 0;
        if (!DeviceIoControl(h, T2SEP_IOCTL_INFO, NULL, 0, &i, sizeof(i), &got, NULL)) { fprintf(stderr, "ioctl failed: %lu\n", GetLastError()); return 2; }
        printf("version=0x%08lx ready=%lu init=0x%08lx hdrVer=%lu caps=0x%llx inbox=0x%08lx outbox=0x%08lx\n",
               i.Version, i.Ready, i.InitCode, i.AksHeaderVersion, i.Capabilities, i.MailboxInbox, i.MailboxOutbox);
        return 0;
    }
    if (!strcmp(argv[1], "caps")) { Put64(b + 4, 1); return Aks(h, 0x4D, b, 16); }
    if (!strcmp(argv[1], "primary")) {
        Put64(b + 4, 1); Put32(b + 20, 0xFFFFFFFFu); Put32(b + 28, 0xFFFFFFFFu);  // session 1, no handles
        return Aks(h, 0x51, b, 36);
    }
    if ((!strcmp(argv[1], "state") || !strcmp(argv[1], "config")) && argc == 3) {
        unsigned long alias = (unsigned long)strtol(argv[2], NULL, 0);
        if (!strcmp(argv[1], "state")) { Put32(b, 1); Put64(b + 4, 1); Put32(b + 12, alias); return Aks(h, 0x19, b, 24); }
        Put64(b + 4, 1); Put32(b + 12, alias); return Aks(h, 0x23, b, 16);
    }
    if (!strcmp(argv[1], "probe")) {                                         // step 4e-5: read-only, needs EnableProbe=1
        static const long hs[] = { -501, 0, -4, -1 }; int i;
        for (i = 0; i < 4; i++) {
            printf("-- handle %ld\n", hs[i]);
            memset(b, 0, sizeof(b)); Put64(b + 4, 1); Put32(b + 12, (unsigned long)hs[i]); Aks(h, 0x06, b, 16);
            memset(b, 0, sizeof(b)); Put32(b, 1); Put64(b + 4, 1); Put32(b + 12, (unsigned long)hs[i]); Aks(h, 0x19, b, 24);
            memset(b, 0, sizeof(b)); Put64(b + 4, 1); Put32(b + 12, (unsigned long)hs[i]); Aks(h, 0x23, b, 16);
        }
        return 0;
    }
    fprintf(stderr, "unknown command\n");
    return 2;
}
