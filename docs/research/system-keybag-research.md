# System/device keybag hypothesis for master Catacomb status 6

Prefixes: `T/` = refs/macintog_t2touch, `P/` = refs/macintog_t2-platform-research. **Doc** = a source states it. **Inf** = my inference. Builds on master-catacomb-status6.md and xart-research.md and does not repeat them. Nothing was run.

## Verdict (short)

- **Inf:** the hypothesis "the master is sealed under alias -10, the system bag" rests on a misreading of -10. In t2touch's recovered AppleKeyStore model:
  - **-10 is not a system alias.** It is simply the per-UID special alias for UID 10.
  - **The system/device bag lives at handle 0.** Negative special aliases are `-UID` for UID >= 10. UID 0 maps to -4, and UIDs 1-9 map to -1.
  - So 0x19(-10) = -3 means only "no bag installed for UID 10". It is expected and says nothing about a system bag.
- **Doc:** no reference says what key or keybag seals the master Catacomb.
  - The host side ties only *user* components to a keybag UUID; the master carries none.
  - The SEP Mesa app (`sbio`) is a registered **xART client**.
- **Inf:** xART anti-replay storage is a more plausible master dependency than a keybag class. Your 0x51 = -3 and IsXARTAvailable = 1 both say xART answers.
- The never-macOS reports are not clean counter-evidence:
  - MBP16,2 persisted across a reboot, which requires a saved and reloaded master.
  - But neither report rules out earlier macOS use or a factory xART state.
  - Both ran 23P2048; you run 24P6005.

## 1. How Catacomb blobs are sealed (master vs user)

- **Doc: the blob format.** Both blobs are an `LTFC` v10 envelope with the component UID at +8 (-1 for the master). The rest is opaque. (T/enrollment_research/FINDINGS.md:1386-1393, cited in the earlier note.)
- **Doc: host-side keybag binding is user-only.**
  - User archives carry `CatacombUserUUID` and an optional `CatacombUserKeybagUUID`.
  - macOS fills the keybag UUID from `aks_get_bag_uuid(-UID)` (T/enrollment_research/FINDINGS.md:378-405, 1755, 1779, 5480).
  - On a mismatch with the live bag, the user load fails with 269 (FINDINGS.md:841-845).
  - The master archive holds only the secure blob, the enrollment count and a date (FINDINGS.md:1747-1757).
- **Doc: Mesa is an xART client.** bridgeOS logs show xART-client registrations for `sksm`, `scrd`, `sbio`, `sse ` and `sks ` (T/linux_native/XART_IDENTITY.md:476-480).
- **Inf:** `sbio`, the biometric SEP app, therefore uses the xART/gigalocker store directly, probably for anti-replay of Catacomb generations. This would not go through an AKS class key. Not proven.
- **Doc: the SEP keeps its own reference.** It reports a per-component Catacomb UUID and hash: 0x38 (16 bytes) and 0x3A (33 bytes, byte 0 = present). The SEP hash is not the SHA-256 of any host file (FINDINGS.md:1127-1140, 2126-2128, 2255).
- **Not documented anywhere:** which SEP app, key, AKS class or keybag alias wraps either blob. There is no mention of class D, NSFileProtectionNone or a "system bag" for Catacomb.

## 2. Alias -10 and the system keybag on t2touch machines

**What -10 is (Doc)**
- The identity/session path maps UID >= 10 to `-UID`, UID 0 to `-4`, and other low or negative values to `-1`. Handles greater than -10 are rejected by lock, unlock and unload (FINDINGS.md:2662-2672, 2880-2890).
- t2touch's kernel allows "special aliases" only in 0x80000000..0xFFFFFFF6, i.e. -10..INT32_MIN (T/src/t2_aks_protocol.h:43-47). The observer applies the same bound (T/src/t2_aks_observer.py:205-212).
- **Inf:** -10 is the boundary of the per-user alias range, i.e. UID 10. It is not a system alias.

**Where the system/device bag lives (Doc)**
- The special-bag setter (`set_device_keybag` -> `ipc_make_system_keybag`) installs a loaded bag as a global "system-owned" store entry under the negative special handle.
- It has a compatibility path that **replaces handle zero** (FINDINGS.md:2683-2700).
- Session cleanup 0x37 **preserves handle zero** (FINDINGS.md:2740-2747).
- Unloading or locking handle 0, or a special handle at or below -10, requires device capability 0x08 (FINDINGS.md:3436-3442).
- Apple's Security sources: `device_keybag_handle` = 0 on embedded platforms, and macOS uses `session_keybag_handle`. https://opensource.apple.com/source/Security/Security-59306.41.2/OSX/utilities/SecAKSWrappers.h.auto.html

**What t2touch actually queried**
- **Doc:** t2touch never queried 0x19 for -10 or for handle 0.
- 0x06 (copy bag UUID) and 0x19 (device state, DER dictionary) are run only on the configured -UID alias:
  - T/src/t2_aks_observer.py:139-250
  - T/src/t2_aks_state.py:1-45
  - T/src/README.md:1287-1291
- An absent alias returns exit code 3, which the observer treats as normal absence (t2_aks_observer.py:150-154).

**The never-macOS reports (Doc)**
- MacBookAir9,1:
  - Says "macOS installation / exported macOS state: Neither present nor used".
  - 0x51 returned -3 twice before create.
  - v5 create returned -13; v4 create succeeded.
  - Enrollment and verify succeeded.
  - **Persistence after reboot was not tested**, because the restarts happened before enrollment. (T/docs/MACBOOKAIR9_1.md:24, 38-46, 93-94)
- MacBookPro16,2:
  - Says "No macOS installation or firmware flash was required".
  - After a restart, the same fingerprint remained enrolled and verified (T/docs/MACBOOKPRO16_2.md:61-82). **Inf:** that implies a successful master save and load.
- Neither report mentions a system keybag, -10, an erasing DFU, or whether macOS had ever existed.
- **Inf:** MBP16,2 weakly refutes "the master needs a macOS-created system bag", but only if that T2 never had macOS. That is unknown. Firmware also differs (23P2048 vs 24P6005).

## 3. Who creates and loads the system/device keybag on T2 Macs

- **Doc (Apple):**
  - There are five keybag types: user, device, backup, escrow and iCloud Backup.
  - The device keybag holds class keys for device-specific data. On single-user iOS devices it is the same as the user keybag.
  - On Mac, the user keybag is stored at `~/Library/Keychains/<HW-UUID>/user.kb`.
  - The page says nothing about T2 specifics. https://support.apple.com/guide/security/keybags-for-data-protection-sec6483d5760/web
- **Doc (Apple FileVault page):**
  - On T2, all FileVault key handling is in the Secure Enclave.
  - With FileVault off, the volume key is protected by the UID alone, with an anti-replay mechanism.
  - Keybags and xART are not named. https://support.apple.com/guide/security/volume-encryption-with-filevault-sec4c6dc1b6e/web
- **Doc (t2touch):**
  - macOS `applekeystored` loads a bag through a positive handle.
  - It installs `-UID` via the special-bag setter, unlocks `-UID`, then unloads the positive handle (FINDINGS.md:2770-2780).
  - `aks_get_system(uid)` is userclient selector 0x0e. Not-present is `0xe00002f0`.
  - `aks_get_bag_uuid` is 0x17 and `aks_get_lock_state` is 0x07 (FINDINGS.md:2905-2912).
  - These are macOS **userclient selectors**, not raw endpoint-7 operation numbers (FINDINGS.md:2645-2650).
- **Not found:**
  - which component creates or loads a handle-0 device bag on T2 (macOS at boot vs bridgeOS from its own NAND);
  - any raw endpoint-7 operation for "create/load system bag".
  - `/private/var/db/SystemKey` is not mentioned in any reference.
- **Inf:** on Intel macOS, host Data Protection is mostly per-volume (APFS). Biometric binding is per-UID alias (-UID). Nothing points to a host-loaded device bag being a Mesa prerequisite.

## 4. Status 6 and master-prepare preconditions; decoding the SKS state

- **Status 6:** still undocumented in every reference (see the earlier note). No `kBKCatacombNotReady`-style name exists in the references.
- **Doc: SKS lock-state bits.** These come from the biometrickitd formatter on 24G830 and are build-specific (FINDINGS.md:2909-2920; T/src/t2_user_readiness.py:16-37):

  | Bit | Value | Name |
  |---|---|---|
  | 0 | 0x1 | DeviceLocked |
  | 1 | 0x2 | PasscodeLockout |
  | 2 | 0x4 | BioLockout |
  | 3 | 0x8 | UnlockTokenPresent |
  | 4 | 0x10 | BeforeFirstUnlock |
  | 5 | 0x20 | PasscodeValidated |
  | 6 | 0x40 | IdentificationLockout |
  | 7 | 0x80 | CatacombCorrupted |
  | 8 | 0x100 | unnamed |
  | 9 | 0x200 | ApplePayTokenPresent |
  | 10 | 0x400 | RemoteUnlocked |

  - In the event path, bit 0x80 triggers a template sync and mask 0x22 triggers a BioLockout save (FINDINGS.md:2843-2852).
  - BiometricKit cmd 0x27 (uid u32 in, 4 bytes out) reads this state (T/src/t2_bridge_inventory.py:110-118).
- **Decoding your values:**
  - **0x15** = DeviceLocked + BioLockout + BeforeFirstUnlock. This matches a fresh alias before the password unlock.
  - **0x208** = UnlockTokenPresent + ApplePayTokenPresent. The user is unlocked and the CatacombCorrupted bit is **clear**.
  - t2touch treats 0x208 as "ready", because only bits 0, 1, 2, 4, 6 and 7 block (t2_user_readiness.py:187-197).
  - **Inf:** the user context is healthy, so status 6 is not a lock or "corrupt" signal on the user side.
- **Other documented preconditions** are already covered in the earlier notes:
  - user confirmed before master;
  - v2 with the 24-byte master descriptor;
  - a 4-byte output;
  - the CATACOMB_BOOTSTRAP prerequisites, including "provisioned xART/gigalocker" and ACM authorization.
- Nothing in the references requires a master enrollment count above 0 or an ACM context on 0x3D.

## 5. Low-risk read-only probes, in order

**BiometricKit (BridgeXPC)**
- Run each probe twice and compare the results.
- **0x38** Catacomb UUID and **0x3A** Catacomb hash:
  - input: uid u32 LE, once for 0xFFFFFFFF (master) and once for 501;
  - output: 16 bytes and 33 bytes;
  - status 22 with all zeros means "no Catacomb" (T/src/t2_bridge_inventory.py:115-116, 383-395; FINDINGS.md:2126-2128).
  - If the master UUID or hash is absent while the user's is present, the master has no SEP-side generation yet. Compare the result before and after a 0x3D attempt.
- **0x27** SKS state:
  - input: uid u32, for 501 and for 0xFFFFFFFF;
  - output: 4 bytes;
  - check bit 0x80.
- **0x3C** state (8-byte records; master uid 0xFFFFFFFF) and **0x50** state (28-byte records). Dirty bit is 0x04.
- **0x0F** max capacity (4 bytes), **0x41** free capacity (uid in, 4 bytes), **0x42** per-user identities (uid in, 20-byte records).
- **0x51** global identities: 40-byte records; protocol v2 needs **0x01** = 2.

**AKS endpoint 7**
- **0x06** copy_keybag_uuid. Request (16 bytes): u32 0, u64 session=1, u32 handle.
- **0x19** get_device_state, v1 form. Arguments: handle and 0 (t2_aks_observer.py:178-188). The reply is a DER dictionary with `lock_state`, `state`, `generation_state` and the user UUID (t2_aks_state.py).
- **0x23** get_configuration. Same 16-byte request shape as 0x06; returns an opaque blob (t2_aks_protocol.h:289-316).
- Run all three on -501 for a baseline.
- **Optional, untested by t2touch:** the same three on **handle 0**, to test the actual "device bag" hypothesis.
  - **Inf:** a present handle 0 would be surprising on a Windows-only host.
  - These calls are read-only. t2touch's allowlist never sent them, so treat any odd reply as data only.
  - Querying -4 (UID 0) and -1 is similarly read-only.
- Do **not** probe 0x51 sub-ops 1 or 2, or 0x37/0x79/0x0d. They mutate state (P/docs/sep/aks-identity-and-authorization.md:165; FINDINGS.md:2740-2747).

**Interpreting the results (Inf)**
- If handle 0 is absent and 0x38/0x3A(master) show no master generation, the system-bag theory is still unproven. Look instead at:
  - the xART namespace (the OS UUID publication by bridgeOS multiboot);
  - your post-create 0x51 = -3 anomaly. t2touch shows 0x51 can still fail when xART publication is deferred (T/linux_native/IDENTITY_RECONCILIATION.md:191-202).
- If handle 0 exists and is locked, the hypothesis gains weight.

Sources (web): https://support.apple.com/guide/security/keybags-for-data-protection-sec6483d5760/web ; https://support.apple.com/guide/security/volume-encryption-with-filevault-sec4c6dc1b6e/web ; https://opensource.apple.com/source/Security/Security-59306.41.2/OSX/utilities/SecAKSWrappers.h.auto.html
