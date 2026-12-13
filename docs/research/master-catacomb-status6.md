# Master Catacomb 0x3D status 6: what t2touch documents

Source: local clone `refs/macintog_t2touch` (paths below are relative to it). `refs/macintog_t2-platform-research` is also local (`docs/sep/fingerprint-lifecycle.md`); it only summarizes t2touch and adds nothing new about the master. Nothing was run or fetched.

## 1. What protects the master component, and what 0x3D/0x3E need first

**Not documented.** t2touch never says which key, keybag, class or alias protects the master's secure data.
- **What is known about the blob.** Master and user blobs both start with an `LTFC` envelope: version 10, then the component UID at offset 8 (-1 for the master), then zeroed bytes up to offset 31. Everything after that is opaque (`enrollment_research/FINDINGS.md:1386-1393`).
- **What the host archive holds.** The host-side master archive (`master.cat`) holds only the secure blob, `CatacombEnrollmentCount` and `CatacombCurrentDate`. It has no identity list and no keybag UUID. Only user components carry the account and keybag UUIDs (`FINDINGS.md:1747-1757, 1785-1788`).
- **Alias -10.** It is never tied to the Catacomb. t2touch binds only the special alias -501 (`t2-touchid.conf.example:9`; `src/t2-keybag-load.sh:26`; `FINDINGS.md:2595-2603, 2685-2705`). The only places -10 appears are AKS kext capability gates, where handles at or below -10 need device capability 0x08 (`FINDINGS.md:2657-2659, 3438`). Nothing links -10, a "system keybag" or a "device keybag" to Catacomb.
- **"xART master" is a different thing.** The phrase in `linux_native/XART_IDENTITY.md:137-146` refers to xART's own master-request routine, not the master Catacomb.
- **Documented prerequisites for the first user/master/BioLockout generation** (`linux_native/CATACOMB_BOOTSTRAP.md:11-13`):
  - provisioned xART/gigalocker storage;
  - a committed Linux-owned AKS identity;
  - a load/unlock/UUID check on a different boot;
  - the negative UID alias;
  - an empty biometric inventory;
  - ACM authorization.

  The account UUID must be "reconciled with primary inventory" (`CATACOMB_BOOTSTRAP.md:31`).
- **What AKS 0x51 status -3 means in t2touch.** -3 is the loader's explicit empty-record answer. A timeout means xART is unavailable (`linux_native/IDENTITY_RECONCILIATION.md:143-155, 186-189`). t2touch requires two 0x51 "absent" results before create (`src/README.md:247`). After a successful create, 0x51 should return the primary identity.

  If your 0x51 returns -3 after create, your identity may not be durably committed as primary in xART. That would differ from every documented working run. This is an inference: t2touch never ties it to master prepare.

## 2. Meaning of status 6, 22, 258, 269 and 0x8002

- **6:** **No documented meaning** for a Catacomb command. t2touch's protocol layer rejects any nonzero status without interpreting it (`src/t2_catacomb_protocol.py:263-267`). The only "6" in the repo is unrelated: capture error 6 (ImageRejected), produced from status 78 (`FINDINGS.md:651`). Mapping 6 to ENXIO is plausible but appears nowhere in the repo.
- **22:** Seen once, when a match was started with flags 0x9 but without the required noBioLockout UID and 40-byte auth data. That fits "invalid argument" (`linux_native/artifacts/macos-15.7.9-24G830/static-analysis/match-flags9-capture-queue-boundary-20260903.txt:44-50`). The text never says EINVAL.
- **258:** The host-side BiometricSupport parser returns it for a wrong option class or length, before anything reaches SEP (`FINDINGS.md:93, 139`).
- **269:** Mismatch between the archived keybag UUID and the live one, also used for corrupt components. A corrupt master deletes all Catacomb files; a corrupt user removes that user and resaves the master (`FINDINGS.md:845, 1762, 869-874, 1965-1968`).
- **0x8002:** Firmware rejected a master `0x40` load. Apple's host code classifies this as a corrupt Catacomb. Afterwards an empty master can still read as state 3 (`docs/TROUBLESHOOTING.md:198-204`; `docs/RECOVERY_RELEASE_GATE.md:33-38`; `src/t2_native_state_recovery.py:867-869`).
- **0x101:** User archive rejected after a rejected master (`RECOVERY_RELEASE_GATE.md:35`).
- **Status codes for 0x3D/0x3E specifically:** none are documented anywhere.

## 3. Runs without macOS, the system keybag, and "retained" or "empty" master

**Runs without macOS**
- The main reference machine (MacBookPro16,1) was clean-wiped. Its GPT then held only an ESP and LUKS (`linux_native/APFS_XART_VOLUME.md:24-29`).
- Finder DFU Revive did not create xART on it (`linux_native/BRIDGEOS_UPDATE_XART_RECOVERY.md:242-262`).
- Later work happened "after macOS had provisioned working embedded xART state" (`linux_native/IDENTITY_RECONCILIATION.md:191-193`). Earlier, the same machine had a macOS-enrolled identity (`FINDINGS.md:5487-5496`). It is therefore **not** a never-macOS machine.
- Two contributor reports claim no macOS:
  - MacBookAir9,1: "macOS installation / exported macOS state: Neither present nor used". Enrollment and verify worked, which implies the user and master saves succeeded. Persistence after reboot was not tested (`docs/MACBOOKAIR9_1.md:24, 3-6, 81-83`).
  - MacBookPro16,2: "No macOS installation or firmware flash was required". Persistence after restart passed (`docs/MACBOOKPRO16_2.md:61-82`).
  - Neither report says whether macOS had ever been installed, or whether a DFU restore was done.
- **Not documented:** any run on a DFU-restored Mac that never had macOS. Also not documented: whether xART existed on those machines.

**System keybag, device keybag, MKB, system bag, master attach**
- None of these is mentioned as a master-Catacomb requirement. MKB appears only in ACM/PAM verification routing (`FINDINGS.md:4038-4113`).
- There is no "master attach" step. The first master is created by the ordinary save after enrollment (`FINDINGS.md:797-812`).

**"Retained master", "empty master" and "master-only surface"** (all recovery concepts, not prerequisites)
- A cold T2 shows only the master, at state 1. After an abrupt exit it can be retained at state 3 (`docs/TROUBLESHOOTING.md:133-143`; `src/t2_native_state_restore.py:31-37`).
- The recovery path:
  - starts from a stable state-3 master-only surface;
  - runs pre-client `0x31` for the master, then the user;
  - loads the saved user;
  - if bridgeOS exposes an empty loaded user, removes that user once, then **saves and confirms the dirty master alone** (`TROUBLESHOOTING.md:177-189`; `CHANGELOG.md:295-305`).
- The master-only save is implemented as protocol v2, with the 24-byte master descriptor, from a surface whose only component is master=0x07 (`src/t2_compatibility_user_rebind.py:761, 791-809, 825, 875`).
- So a master-only prepare succeeded on their hardware with v2. That is evidence against the version or descriptor shape causing your status 6.
- On loading an exported master: an exported empty-generation master was accepted, but the enrolled user was then rejected (`TROUBLESHOOTING.md:192-194`).

## 4. Other save orders

- **The canonical order is the one you already used.** Read 0x3C twice. For the user: prepare, complete, stage, then an "early" confirm. For the master: prepare, complete, stage, host commit, then the final confirm (master last). Sources:
  - `FINDINGS.md:797-806, 854-866`
  - `src/t2_enrollment_persistence_operation.py:~268-452, 545`
  - `src/t2-touchid-manage.py:1419-1483`
  - `src/t2_external_inventory_sync.py:250-295`
- **Master before user:** never used for saving. Master-first applies only to loading (`t2_native_state_restore.py:279-281, 366-391`).
- **Wire version 1 with a 4-byte descriptor:** the codec allows it, and 0x3D/0x3E/0x3F accept v1 or v2 (`t2_catacomb_protocol.py:253-260`; `FINDINGS.md:344-347`). Every live caller uses version 2. No v1 save was ever tried on T2. T2 uses v2 with 24-byte descriptors; T1 uses v1 (`t2-platform-research/docs/sep/fingerprint-lifecycle.md:79-81`).
- **Group 0x50:** used only to read state and confirm there are no groups. A dirty group aborts save planning (`t2_catacomb_protocol.py:154-206`). It never comes before the master.
- **BioLockout 0x4A:** runs **after** the user/master batch, as a separate second batch (`CATACOMB_BOOTSTRAP.md:47-48`; `FINDINGS.md:776-786`). Nothing documents it as a master prerequisite.
- **Conclusion:** no evidence that any alternative order is required.

## 5. Consequences of leaving the master dirty

- **Detection:** user-clean with master-dirty is a detectable state. t2touch treats user plus master as a pair with the master last (`FINDINGS.md:2014-2017`). Apple's save is not atomic, and earlier confirms cannot be undone (`FINDINGS.md:854-866`).
- **Restore needs the saved master:**
  - It decodes `master.cat`, loads the master with `0x40`, and requires state 3. Only then does it load the user (`src/t2_native_state_restore.py:288-303, 365-391`).
  - Apple's startup also loads the master first, then each user that SEP advertises. A user that fails to load gets no-Catacomb (`0x31`) (`FINDINGS.md:1955-1962`).
  - A user the restored master does not advertise is refused (`CHANGELOG.md:522-524`).
- **Not documented:** loading a user (`0x40`) with no saved master at all.
- **Evidence that the master and user generations must match:**
  - An empty-generation master rejected the enrolled user (`TROUBLESHOOTING.md:192-194`).
  - A stale master enrollment count paired with a fresh export "could reject the user archive after reboot" (`CHANGELOG.md:267-271`).
- **Recreating the master with `0x31(0xFFFFFFFF)` and loading the user on top:** **documented as failing.**
  - "Recreating missing components at the pre-client boundary has also failed to restore the enrollment" (`TROUBLESHOOTING.md:138-140`).
  - Pre-client admission over a retained master produced an empty loaded user (`CHANGELOG.md:295-305`).
  - `0x31` is `performNoCatacombCommand`. Sending it for an existing user hides that user's identities and leaves an empty dirty component (D206; `src/t2_mesa_enrollment_preparation.py:444-447`).
  - Expect that a cold boot without a saved master loses the enrollment. This is an inference consistent with the above.

## Bottom line

t2touch contains no meaning for status 6 and no master-specific key or keybag requirement. Its documented working sequence (v2, user then master, confirm last) is the one you used, and a master-only v2 prepare worked on their hardware. The documented differences on your side are:
- no proven xART/gigalocker provisioning, which is a stated prerequisite;
- 0x51 returning "absent" rather than a primary identity.

Both make "master secure state needs xART-backed SEP storage" the leading **hypothesis**. t2touch does not state it.
