# t2touch extraction: unlock, Catacomb, first enrollment

Source: the macintog/t2touch shallow clone (GPL-2.0-only). Paths below are relative to the repo root. All integers are little-endian. "Session" means the AKS u64 session field. ALIAS = `-apple_uid` (for example -501), from `src/t2_user_mapping.py:124-127`. All ACM contexts use `user_id = apple_uid` (`src/t2-native-enroll.py:1318-1321`, `src/t2_acm_device.py:445-470`).

## 1. Unlocking a reloaded Linux-native identity after reboot

The variant that worked is D178/D179. It is the "schema-2" path: a replacement identity whose 16-byte creation-time external form was kept as the activation secret (`linux_native/IDENTITY_PERSISTENCE.md:3-5,310-320`, `src/README.md:395-404`). The README states the required ordering: "Configuration deliberately precedes ACM context creation and option `0x21`" (`src/README.md:401-403`). The owners are `src/t2_aks_replacement_activation_operation.py:279-600` (first activation) and `src/t2-native-enroll.py:876-924,1305-1397` / `src/t2-touchid-manage.py:470-506` (every later use).

### Ordered sequence (one AKS descriptor, one ACM descriptor, session = 1)

| # | Endpoint/op | Request | Response / check |
|---|---|---|---|
| 0 | (optional) observe alias: 0x06 on ALIAS, twice | see below | 0x06 status -3 (or body `FDFFFFFF 00000000`) means alias absent, which is normal after reboot (`src/t2_aks_transport.py:520-530,620-627`) |
| 1 | AKS 0x03 load | `u32 0, u64 session=1, u32 len, keybag bytes, zero-pad to 4` (16+padded) | 8 bytes: `u32 status=0, u32 handle` with 1..0x7FFFFFFF (`src/t2_aks_transport.py:472-492`; `src/t2_aks_protocol.h` load validators) |
| 2 | AKS 0x06 on the positive handle, twice; the two results must match | `u32 0, u64 1, i32 handle` (16 B) | 24 B: `u32 0, u32 16, uuid[16]`. Must equal the saved bag UUID (`src/t2_aks_transport.py:517-547`) |
| 3 | AKS 0x0d bind | `u32 0, u64 1, u32 handle, i32 ALIAS, u32 0` (24 B) | 4 B `u32 status` (0 = bound) (`src/t2_aks_transport.py:549-567`; `src/t2_aks_protocol.h` bind_alias_request_matches) |
| 4 | Observe alias: 0x06(ALIAS), 0x19(ALIAS), 0x06(ALIAS) | 0x19: `u32 1, u64 1, i32 ALIAS, u32 0, u32 0` (24 B) | 0x19: `u32 version=1, u32 len, DER dict, pad`. Expect state `device-locked` or `before-first-unlock` (or already `ready`) (`src/t2_aks_transport.py:569-634`) |
| 5 | AKS 0x23 get_configuration (only if locked) | `u32 0, u64 1, i32 ALIAS` (16 B) | `u32 0, u32 len>0, opaque blob, zero pad`. The contents are discarded (`src/t2_aks_transport.py:706-732`; `src/t2_user_activation_operation.py:438-497`) |
| 6 | ACM 0x24 create-tracking (INPUT) | `DRCS 24 00 00 01` + `u32 apple_uid` | 21 B: ctx[16], u32, u8 flag (`src/t2_acm_protocol.py:85-104`) |
| 7 | ACM 0x28 set data on INPUT | `DRCS 28 00 00 01`, ctx[16], `u32 type=5`, `u32 len=16`, **activation_secret[16]**, `u32 0` | empty (`src/t2_acm_protocol.py:121-135`; `src/t2_acm_device.py:461-462`) |
| 8 | ACM 0x13 externalize INPUT | `DRCS 13 00 00 01`, ctx[16] | empty. identity_reference = INPUT ctx (`src/t2_acm_device.py:463-464,293-298`) |
| 9 | ACM 0x24 create-tracking (TARGET) | same as step 6 | must differ from INPUT (`src/t2_acm_device.py:466-484`) |
| 10 | ACM 0x03 policy, preflight=1, on TARGET | 51 B: `DRCS 03 00 00 01`, ctx[16], `"TouchIdEnrollment\0"`, `u8 1`, `u32 0`, `u32 0` | `u32 result=0` + requirement (`u32 type=1, state, flags, payload_len` + payload). Must be unsatisfied with type 1 (`src/t2_acm_protocol.py:138-186`; `src/t2_acm_device.py:485-495`) |
| 11 | ACM 0x13 externalize TARGET | | authorization_context = TARGET ctx (`src/t2_acm_device.py:496-497`) |
| 12 | AKS 0x21 verify_secret_v1 | see layout below. target_handle = **positive load handle** (not the alias), secret = INPUT ctx, context = TARGET ctx, options 0x100 | 12 B, first `u32 == 1` (`src/t2_aks_transport.py:316-395`; `src/t2_aks_protocol.h:669-714,822-828`) |
| 13 | ACM 0x03 policy, preflight=0, on TARGET | same as step 10 with `u8 0` | must be satisfied (`src/t2_acm_device.py:500-510`) |
| 14 | AKS 0x18 device_state_transition | 48-byte record (below). The credential is the **INPUT** ctx, not TARGET | 20 B: `u32 0` + two opaque u64 values, wiped and ignored (`src/t2_aks_transport.py:666-704`; `src/t2_aks_protocol.h:172-245`) |
| 15 | Observe alias (0x06/0x19/0x06) | | must be `ready` (`src/t2_user_activation_operation.py:540-578`) |
| 16 | (enrollment/consumers run here while both contexts are live) | | `src/t2-native-enroll.py:1347-1363` |
| 17 | ACM 0x02 delete TARGET, then 0x02 delete INPUT | `DRCS 02 00 00 01`, ctx[16] | empty. Deletion runs in reverse order (`src/t2_acm_device.py:526-536`) |
| 18 | AKS 0x05 unload | `u32 0, u64 1, u32 handle` (16 B) | 4 zero bytes (`src/t2_aks_transport.py:498-515`) |
| 19 | Fresh observation (a new descriptor is preferred) | | alias still `ready`. Unloading the positive handle does not relock the alias (`src/t2_aks_replacement_activation_operation.py:560-597`) |

The first activation path (`run_attempt`) skips step 0 and goes straight to load (`src/t2_aks_replacement_activation_operation.py:317-335`).

### 0x21 verify_secret_v1 request (option 0x100, authorize form, 56 bytes)

```
off  size  field
0    4     version = 1
4    8     session = 1
12   4     target handle = positive load handle (i32)
16   4     secret_len = 16
20   16    secret = INPUT ctx external form (new context holding type-5 = activation secret)
36   4     ctx_len = 16   (0 = verify-only form, which grants no authorization)
40   16    TARGET ctx external form (must differ from INPUT)
56   8     options = 0x100   (u64; selector-42 compatibility uses 0x200 with plaintext)
```
Total length is 32 + padded(secret) + ctx_len. Response: `u32 1, u64 opaque` (12 B). Sources: `src/t2_aks_transport.py:344-361`, `src/t2_aks_protocol.h:679-714,794-808`.

### 0x18 request (48 bytes, packed, with an unaligned u64)

```
0   u32 0          (version/result)
4   u64 1          (session)
12  i32 ALIAS      (bound negative alias, e.g. -501)
16  u32 0          (transition)
20  u64 0x100      (flags)
28  u32 16         (credential length)
32  16 bytes       INPUT ctx external form (the same bytes sent as the 0x21 secret)
```
Sources: `src/t2_aks_transport.py:680-694`, `src/t2_aks_protocol.h:180-198`, `linux_native/IDENTITY_PERSISTENCE.md:161-176`. The kernel allows 0x18 only once per loaded handle, and only when the TARGET authorized by 0x21 is still live and differs from INPUT (`src/t2_aks_protocol.h:208-226`; `linux_native/IDENTITY_PERSISTENCE.md:211-220`).

### What "ready" means

The 0x19 blob is a DER dictionary with exactly the keys `bh, mua, sb, sfa, sgs, sls, sms, srcd, ss, uuuid`, in sorted order (`src/t2_aks_state.py:133-161`). Ready requires all of the following:
- `bh == ALIAS`
- 0x06(ALIAS) equals the bag UUID on both reads
- `uuuid` equals the account UUID
- `sls` has none of these bits: DEVICE_LOCKED 0x1, PASSCODE_LOCKOUT 0x2, BIO_LOCKOUT 0x4, BEFORE_FIRST_UNLOCK 0x10, IDENTIFICATION_LOCKOUT 0x40, CATACOMB_CORRUPTED 0x80
- `sls` has no unknown bits

Sources: `src/t2_user_readiness.py:16-26,153-198`, `src/t2_aks_transport.py:620-634`. The 0x18 status is never treated as proof; only the read-back counts.

### (d) Context question, answered

Yes. The activation secret is never sent to AKS directly. It is installed as **type-5 data in a NEW tracking context** (uid = apple_uid). That new context's own 16-byte ID is the 0x21 secret and the 0x18 credential. A second, distinct TARGET context (same uid) receives the policy-1007 authorization. Sources: `docs/T1BRIDGE_REFERENCE.md:166-173`, `linux_native/IDENTITY_PERSISTENCE.md:317-320`, `src/t2_acm_device.py:424-523`.

Why this works: create flags 6 disable ACM extraction, so the KDF consumed the raw 16-byte reference. Option 0x100 dereferences the input context and feeds in its type-5 bytes (`linux_native/IDENTITY_PERSISTENCE.md:302-309`).

## 2. Catacomb (BiometricKit) provisioning and per-boot restore

**Order relative to unlock.** For a fresh identity, no Catacomb is created before enrollment. "The first user Catacomb is an enrollment result, not an enrollment prerequisite" (`linux_native/CATACOMB_BOOTSTRAP.md:15-16`; `enrollment_research/FINDINGS.md:797-812`). `t2-touchid-provision-catacomb.py` only imports a macOS backup (compatibility mode), so it does not apply here (`src/t2-touchid-provision-catacomb.py:3,153-156`).

**BridgeXPC wrapper.** Every command is `[3, 0, inner, cap]` with inner = `<HHHH>` 0x4D42, cmd, ver, value, then data. Command 0x01 and all inventory, state and load commands use **ver=1** (`src/t2_bridge_inventory.py:170-178`). The Catacomb save commands 0x3d/0x3e/0x3f use **ver=2** with a 24-byte descriptor (`src/t2_catacomb_bridge.py:211-218`; `src/t2_enrollment_finalizer.py:364`).

### Pre-client sequence for first enrollment (`src/t2-native-enroll.py:432-463`)

1. HELO, then getBridgeVersion `[0]`. **setClientVersion is deferred** (`defer_client_version=True`) (`src/t2_bridge_connection.py:126-148`).
2. Command 0x01 protocol query (ver 1, cap 4, up to 3 tries) (`src/t2_bridge_inventory.py:217-254`).
3. Command 0x31 with `u32 0xFFFFFFFF` (master), then 0x31 with `u32 apple_uid`. Expect status 0, no output and no events (`src/t2_bridge_inventory.py:257-319`).
4. Only now send setClientVersion `[10, 2]` (`src/t2_bridge_connection.py:150-160`). **Your current flow sends setClientVersion(2) immediately, which is different from this order.**
5. Run the inventory command list **twice**; the two snapshots must be identical (`src/t2_bridge_inventory.py:109-119,328-383`):
   - 0x01 cap 4
   - 0x51 cap 400 (40-byte records: uid, uuid16, group_type, group_uuid16)
   - 0x0f cap 4
   - 0x42(uid) cap 200 (20-byte records: uid, uuid16)
   - 0x41(uid) cap 4
   - 0x38(uid) cap 16
   - 0x3a(uid) cap 33
   - 0x3c cap 4096 (8-byte records: u32 uid, u32 state; master uid = 0xFFFFFFFF)
   - 0x27(uid) cap 4

   For an empty namespace, 0x38 and 0x3a return **status 22** with zeroed output and there are no identities. 0x3c must then show exactly one record, the master (`src/t2_bridge_inventory.py:383-419`).

### Per-component save after enrollment (`linux_native/CATACOMB_BOOTSTRAP.md:38-50`; `src/t2_enrollment_persistence_operation.py:189-560`)

1. Read 0x3c twice. The selected user must have the dirty bit 0x04, and no other non-master component may be dirty. The save list is user first, then master (`src/t2_catacomb_bridge.py:43-100`; `src/t2_catacomb_protocol.py:178-212`).
2. Batch A = [user, master]. For each component:
   - 0x3d prepare (descriptor `u32 uid, u32 0, 16×0`, cap 4): returns `u32 blob_len`.
   - 0x3e complete (same descriptor, cap = blob_len): returns the secure blob, whose length must equal blob_len.
   - Stage the host file.
   - For a non-final component, send 0x3f confirm immediately (cap 0).
   - After the last component, commit the host batch atomically, then send 0x3f for the last component (`enrollment_research/FINDINGS.md:854-860,891-900`).
3. Batch B = biolockout: command 0x4a (ver 1, cap 0x1000). It returns an `HRLB`-prefixed blob of at least 16 bytes. Commit it to the host (`src/t2_biolockout_protocol.py:9-50`; `src/t2_enrollment_finalizer.py:418-436`).
4. Read back again and reconcile against the live inventory.

**What the host persists:** `master.cat`, `user_%08x.cat`, `biolockout.cat`. Each wraps a secure blob together with the account UUID, bag UUID and identity metadata (`src/t2_enrollment_finalizer.py:445-470`; `linux_native/CATACOMB_BOOTSTRAP.md:28-33`). Separately it keeps the 0x02 keybag and the 16-byte activation secret (`src/t2_activation_bundle.py:21,191-198`).

### Restore at each boot (`src/t2_native_state_restore.py:272-417`)

Order: deferred connect, 0x01, setClientVersion(2), then:

1. 0x3c, then 0x50 (group states, must be empty), then 0x42(uid).
2. On a cold bridgeOS, the master has state 1. Load it with **0x40** (data = the master secure blob, cap 0), then confirm master state 3 with 0x3c.
3. Load the user with 0x40 (user secure blob).
4. Read 0x3c again: all components must be `&3 == 3`.
5. 0x42 must return exactly the committed identities.
6. Load biolockout with **0x4b** (HRLB). If that fails, export with 0x4a; the result must be a newer HRLB. Commit it and send 0x4b again (`src/t2_native_state_restore.py:138-215`).

The unlock can come before or after this restore:
- manage: unlock first, then Bridge restore (`src/t2-touchid-manage.py:470-523`)
- add-finger: restore first, then unlock (`src/t2-native-enroll.py:477-496,1464-1532`)

A warm bridgeOS (master state 3, or a loaded user with no identities) is **not** directly restorable and needs a cold bridgeOS restart. "A Linux reboot that leaves bridgeOS warm does not satisfy either gate" (`src/t2_native_state_restore.py:31-40,340-361`; `docs/TROUBLESHOOTING.md:185-198`).

## 3. First enrollment

**Prerequisites, in order** (`src/t2-native-enroll.py:1104-1122,1305-1397`):
1. Prepare the Bridge lease as in section 2, steps 1-5.
2. Open AKS and ACM, then activate as in section 1, steps 1-15. Keep INPUT and TARGET live.
3. Run Mesa preparation (`src/t2_mesa_enrollment_preparation.py:425-511`):
   - 0x53 (cap 1): must return 1.
   - 0x02 reset (value=2): up to 3 tries.
   - 0x35 (cap 12).
   - 0x28 daemon info (cap 23: u32 components, u32 capacity, flag at byte 22).
   - If not calibrated: bridge request `[11]`, falling back to `[5]`, to get the calibration blob. Then 0x20 with that blob and value = 3 or 2 respectively.
   - 0x0c cancel any residual operation.
   - **0x31(uid) again**, only for a first enrollment. "issuing it for an existing user hides the loaded identity set" (D206, lines 444-453).
   - 0x28, then 0x3c: the user must be `&3 == 3`. Then 0x42(uid): count must be 0.
   - 0x28, then 0x3c again: must be unchanged.
   - 0x43 (28 B, `<7i>`, `[3:] == 1,1,1,1`) and 0x2e(uid) (32 B, `<8i>`, `[:3] == 1,1,1`).
4. Start enrollment with **command 0x03, wire ver = 2**. Payload is 68 bytes (`src/t2_enrollment_protocol.py:150-171`; `src/t2_enrollment_bridge.py:195-214`; `enrollment_research/FINDINGS.md:79-104`):
```
0  u32 0 (reserved)      4  u32 apple_uid
8  u32 mode = 0 (credential set)   12 u32 len = 16
16 16 B  TARGET (policy-1007 output) ctx external form
32 16 B  zero            48 20 B zero device group (v2 built-in)
```
   The credential passed here is the **TARGET** context, `consumer(output_context)` (`src/t2-native-enroll.py:1329-1363`). A nonzero start status ends the attempt as start-rejected, which requires reconciliation (`src/t2_enrollment_operation.py:136-150`).
5. Event loop. Events arrive as `[9, 0xE3FF8000, bytes, ...]`. The header is `<QIIQ>` (reserved 0, envelope, version, timestamp≠0). Status events carry `<I4xQ>` (ordinal, detail_len) (`src/t2_enrollment_protocol.py:27-28,213-241`). Ordinal handling (`:443-490`):
   - 70 or 100-355 (progress): send **0x0e** (ver 1, no data). Its status is not authoritative (`src/t2_enrollment_bridge.py:216-227`).
   - 63 finger present, 64 removed.
   - 74 remove and retry. 78/85/87/88/98 retry. 86 small coverage. 93 dirty sensor.
   - 66 cancelled, 67 failed, 68 timeout.
   - 501 or 0xE3FF800E (accessory): freeze.
   - 0xE3FF8004 statistics, 0xE3FF8009 recovery and 0xE3FF800A SKS lock-state are ignored.
6. Cancel is **0x0c** (ver 1, no data). A nonzero status poisons the session (`src/t2_enrollment_bridge.py:229-239`).
7. Completion is 0xE3FF8003. Version 1 carries 20 bytes (`uid, uuid16`). Version 2 carries at least 40 bytes. D196/D206 saw a v1 event with an extra tail. In that case, or when the uid differs (23P1072), treat it only as a "witness" and do not adopt its UUID (`src/t2_enrollment_protocol.py:243-262,338-380`).
8. Confirm with a stable same-connection double inventory: exactly one new 0x42 record, plus the matching 0x51 record (built-in group: type 0 with a zero UUID, or type 1). Then run the section 2 save and do the reverse-order ACM delete and AKS unload. Different-boot E4 re-verification is separate (`src/README.md:425-439`).

## (a) Non-retryable and poisoning steps

- **AKS 0x01 create and 0x02 export.** An ambiguous result means outcome-unknown, never retry. Export clears save state (`linux_native/IDENTITY_PERSISTENCE.md:93-97,147-149,247-252`).
- **Kernel runtime poisoning.** Any failed runtime op (load/bind/0x21/0x18/unload) disables activation until reboot (`src/t2_sep_transport.c:1667-1670,1726-1750`). 0x18 is allowed once per handle.
- **Activation attempt interrupted.** Retry only from a new boot, after an independent observation shows absent, locked or before-first-unlock. Any other state quarantines (`src/t2_aks_replacement_activation_operation.py:560-575,640-710`).
- **ACM late or ambiguous reply.** Poisoned; reboot required (`src/t2_acm_device.py:83-86`). Deleting INPUT before 0x18 invalidates the credential (D168).
- **Bridge.** Any dispatch exception, generation change, or unexpected event during Catacomb, BioLockout or enrollment poisons the lease (`src/t2_catacomb_bridge.py:154-170`; `src/t2_enrollment_bridge.py:127-193`). A rejected 0x40 is never replayed (`docs/TROUBLESHOOTING.md:199-213`).
- **0x3f confirms.** They have no inverse, and error 269 must not trigger delete-all (`enrollment_research/FINDINGS.md:854-890`).
- **0x31 on a user with identities** corrupts the visible state (D206).

## (b) Statuses

- **-5 on 0x21 or 0x18.** The verifier's final credential compare did not match. The causes seen were:
  - type-5 contexts used directly as the 0x18 credential (D162/D163)
  - the 0x21 target was the alias, or a plaintext 0x200 was used (D164/D165)
  - the same reference was used as both secret and target (D167)
  - the identity's KDF input was the raw creation reference, not the password (D170)

  Sources: `linux_native/IDENTITY_PERSISTENCE.md:181-203,302-309`.
- **-1 on 0x21.** Option 0x100 with a plaintext secret (D166), or the input context was deleted before use (D168) (same lines).
- **-3 on 0x06.** Alias or handle not found (`src/t2_aks_transport.py:526-530`).
- **Status 22 on 0x38/0x3a.** Catacomb absent.
- **Mailbox -13.** Ambiguous; does not prove rejection (`docs/MACBOOKPRO16_2.md:53-55`).
- **BiometricKit 258.** Bad auth-dict.
- **BiometricKit 269.** Bag UUID mismatch on Catacomb load.
- **0x8002 on 0x40.** Corrupt Catacomb (`docs/TROUBLESHOOTING.md:199-202`).
- **D161.** Raw password op 0x04 leaves the alias locked (`linux_native/IDENTITY_PERSISTENCE.md:153-159`).

## (c) Version notes

- All SEP evidence is for J152f bridgeOS **23P6068**. Host recovery is from macOS 24G830. Other SEP images are unanalyzed (`docs/COMPATIBILITY.md:82-90`). **Nothing in the repo covers 24P6005.**
- **23P2048** (MBP16,2 / MBA9,1) needs create **v4**: a 76-byte request instead of 88. There is no automatic fallback (`docs/MACBOOKPRO16_2.md:3,33-38`).
- Firmware 21.16.1069 sends a mixed v1 reply with a 0x50-byte header (`CHANGELOG.md:58-67`).
- 23P6068 can show master state 3 after a rejected 0x40.
- On 23P1072 the result uid can mismatch.
- Activation and enrollment sessions are 1. Create and replace use a random nonzero session (`docs/FIRST_RUN_RECOVERY.md:9-14`).
