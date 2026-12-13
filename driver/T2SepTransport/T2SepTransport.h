// SPDX-License-Identifier: GPL-2.0-only
// Shared user/kernel interface for T2SepTransport (step 4a: read-only AKS allow-list).
#pragma once

#define T2SEP_DOS_NAME      L"\\DosDevices\\T2SepTransport"
#define T2SEP_USER_PATH     L"\\\\.\\T2SepTransport"

#define T2SEP_IOCTL_AKS     CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
#define T2SEP_IOCTL_INFO    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_DATA)

#define T2SEP_IOCTL_PROVISION CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)

#define T2SEP_MAX_BODY      0x1000u
#define T2SEP_PROVISION_ACK 0x45434E4Fu      // "ONCE": caller acknowledges a one-shot, irreversible create
#define T2SEP_SECRET_MAX    128u
#define T2SEP_KEYBAG_MAX    16000u

// Provisioning steps reached (T2SEP_PROVISION_RESULT.Step)
#define T2SEP_STEP_ABSENCE   1   // two 0x51 reads
#define T2SEP_STEP_ACM       2   // ACM context create + type-5 secret + externalize
#define T2SEP_STEP_CREATE    3   // AKS 0x01 SENT (from here on the SEP may have state)
#define T2SEP_STEP_EXPORT    4   // AKS 0x02 sent
#define T2SEP_STEP_UUID      5   // AKS 0x06 on the live handle
#define T2SEP_STEP_UNLOAD    6   // AKS 0x05 on the live handle
#define T2SEP_STEP_DONE      7

#pragma pack(push, 1)
typedef struct _T2SEP_AKS_REQUEST {
    unsigned char  Operation;          // AKS endpoint-7 operation
    unsigned char  Reserved[3];        // must be 0
    unsigned long  BodyLength;         // bytes in Body
    unsigned char  Body[1];            // operation body (after the AKS envelope)
} T2SEP_AKS_REQUEST;

typedef struct _T2SEP_AKS_RESPONSE {
    long           Transport;          // 0 or a 0xBA5E00xx transport/validation code
    signed char    SepStatus;          // signed status byte from the mailbox reply (0 = ok)
    unsigned char  HeaderVersion;      // AKS header version used for the request (1 or 2)
    unsigned char  Reserved[2];
    unsigned long  BodyLength;         // bytes in Body (reply body after the envelope)
    unsigned char  Body[1];
} T2SEP_AKS_RESPONSE;

typedef struct _T2SEP_INFO {
    unsigned long  Version;            // 0x0004000A = step 4a
    unsigned long  Ready;              // 1 = OOL registered + capabilities negotiated
    unsigned long  InitCode;           // 0 or the first failing code
    unsigned long  AksHeaderVersion;   // negotiated (1 or 2)
    unsigned long long Capabilities;
    unsigned long  MailboxInbox;       // status registers at query time
    unsigned long  MailboxOutbox;
} T2SEP_INFO;
typedef struct _T2SEP_PROVISION_REQUEST {
    unsigned long      Acknowledge;          // must be T2SEP_PROVISION_ACK
    unsigned long      AppleUid;             // ACM user id (501)
    unsigned long long Session;              // nonzero, fresh per attempt
    unsigned char      AccountUuid[16];      // nonzero; becomes the identity "uuid"
    unsigned long      SecretLength;         // 1..T2SEP_SECRET_MAX
    unsigned char      Secret[T2SEP_SECRET_MAX]; // ACM type-5 data
} T2SEP_PROVISION_REQUEST;

typedef struct _T2SEP_PROVISION_RESULT {
    unsigned long  Version;                  // 1
    unsigned long  Code;                     // 0 = complete; else 0xBA5E00xx
    unsigned long  Step;                     // last T2SEP_STEP_* reached
    unsigned long  AbsenceKind[2];           // 1 = mailbox -3, 2 = body -3, 0 = not absent
    unsigned long  AcmCode;                  // first ACM failure code (0 = ok)
    unsigned long  AcmDeleteCode;            // cleanup of the ACM context (0 = ok)
    signed char    CreateSepStatus;
    signed char    ExportSepStatus;
    signed char    UuidSepStatus;
    signed char    UnloadSepStatus;
    unsigned long  CreateTransport;          // transport code for the create exchange
    unsigned long  CreateBodyLength;
    long           LiveHandle;
    unsigned long  KekLength;                // returned "OTI + KEK" length (bytes NOT returned)
    unsigned long  ExportTransport;
    unsigned long  BagUuidValid;
    unsigned long  UnloadOk;
    unsigned char  ExternalForm[16];         // creation-time ACM external form: ACTIVATION SECRET
    unsigned char  BagUuid[16];
    unsigned long  KeybagLength;
    unsigned char  Keybag[T2SEP_KEYBAG_MAX]; // saved keybag (op 0x02 output)
} T2SEP_PROVISION_RESULT;
// Step 4d: load the saved keybag, read its UUID, unload. Creates no durable state.
#define T2SEP_IOCTL_RELOAD  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x804, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
#define T2SEP_RELOAD_ACK    0x44414F4Cu      // "LOAD"

typedef struct _T2SEP_RELOAD_REQUEST {
    unsigned long  Acknowledge;              // T2SEP_RELOAD_ACK
    unsigned long  KeybagLength;             // 1..T2SEP_KEYBAG_MAX
    unsigned char  Keybag[T2SEP_KEYBAG_MAX];
} T2SEP_RELOAD_REQUEST;

typedef struct _T2SEP_RELOAD_RESULT {
    unsigned long  Version;                  // 1
    unsigned long  Code;                     // 0 = loaded, UUID read and unloaded
    unsigned long  LoadTransport;
    signed char    LoadSepStatus;
    signed char    UuidSepStatus;
    signed char    UnloadSepStatus;
    signed char    PrimarySepStatus;         // 0x51 read while the bag is loaded (informational)
    long           Handle;
    unsigned long  UuidValid;
    unsigned char  BagUuid[16];
    unsigned long  UnloadOk;
    unsigned long  PrimaryBodyLength;        // >8 = a primary identity record exists (not returned)
} T2SEP_RELOAD_RESULT;
// Step 4e-1: activate (unlock) the Windows identity for alias -AppleUid; RELEASE deletes the
// two ACM contexts and unloads the keybag. Gate EnableActivate; one ACTIVATE per boot.
#define T2SEP_IOCTL_ACTIVATE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x805, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
#define T2SEP_IOCTL_RELEASE  CTL_CODE(FILE_DEVICE_UNKNOWN, 0x806, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA)
#define T2SEP_ACTIVATE_ACK   0x56544341u     // "ACTV"
#define T2SEP_STATE_MAX      512

typedef struct _T2SEP_ACTIVATE_REQUEST {
    unsigned long  Acknowledge;              // T2SEP_ACTIVATE_ACK
    unsigned long  AppleUid;                 // 501
    unsigned char  ExpectedBagUuid[16];
    unsigned char  Secret[16];               // activation secret (creation-time ACM external form)
    unsigned long  KeybagLength;
    unsigned char  Keybag[T2SEP_KEYBAG_MAX];
} T2SEP_ACTIVATE_REQUEST;

// Observation index: 0 = after bind (before unlock), 1 = after the device-state transition
typedef struct _T2SEP_ACTIVATE_RESULT {
    unsigned long  Version;                  // 1
    unsigned long  Code;                     // 0 = ready (or already ready)
    unsigned long  Step;                     // last step reached (1..12)
    unsigned long  AlreadyReady;             // alias was unlocked before 0x21/0x18 were sent
    unsigned long  Live;                     // handle + INPUT + TARGET kept live: call RELEASE
    long           Handle;
    signed char    LoadSep, BindSep, ConfigSep, VerifySep;
    signed char    TransitionSep, Pad[3];
    unsigned long  UuidMatches;              // of the two 0x06(handle) reads
    signed char    AliasUuidSep[2][2];       // 0x06(alias) before/after 0x19, per observation
    unsigned long  AliasUuidMatch[2];        // both alias reads equal the expected bag UUID
    signed char    StateSep[2], Pad2[2];
    unsigned long  LockState[2];             // "sls", 0xFFFFFFFF = not found
    unsigned long  StateLength[2];
    unsigned char  State[2][T2SEP_STATE_MAX];// raw 0x19 DER dictionaries (status only, no secrets)
    unsigned long  ConfigLength;
    unsigned long  AcmCode;                  // first failing ACM step (transport code or info)
    unsigned long  PreflightResult, PreflightReqType, PolicyResult;
    unsigned long  VerifyLength, VerifyFirst, TransitionLength, TransitionFirst;
    signed char    CleanupTargetDel, CleanupInputDel, CleanupUnloadSep, Pad3;   // when ACTIVATE cleaned up itself
    unsigned char  Target[16];               // live TARGET (policy TouchIdEnrollment) context: only when Live
} T2SEP_ACTIVATE_RESULT;

typedef struct _T2SEP_RELEASE_RESULT {
    unsigned long  Version;                  // 1
    unsigned long  Code;                     // 0 = all three succeeded
    unsigned long  TargetDeleteCode, InputDeleteCode, UnloadTransport;
    signed char    UnloadSep, Pad[3];
} T2SEP_RELEASE_RESULT;
#pragma pack(pop)

#define T2SEP_AKS_RESPONSE_HEADER  (sizeof(T2SEP_AKS_RESPONSE) - 1)
#define T2SEP_AKS_REQUEST_HEADER   (sizeof(T2SEP_AKS_REQUEST) - 1)
