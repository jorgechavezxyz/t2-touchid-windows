# xART / gigalocker on Intel T2: research notes for the Windows SEP driver

Path prefixes: `T/` = `refs/macintog_t2touch`, `P/` = `refs/macintog_t2-platform-research`, `K/` = `refs/kaiT2en_KaiT2en-Fedora`. "Doc" means a source states it. "Inf" means my own inference. Most T2 facts come from one project (macintog), which reverse-engineered bridgeOS 23P6068 on a MacBookPro16,1 (J152f). Nobody has checked them against 24P6005 or J680 (MBP15,2).

## Bottom line (read first)

- **Doc:** On Intel T2 the xART backing store lives on the T2's own embedded NAND. The x86 SSD does not hold it, and the x86 host does not serve it. The bridgeOS AppleSEPManager acts as xART **master** (`xarm`). x86 macOS acts only as a **slave** (`xars`) on PCI endpoint 16.
- **Doc:** Op 0x51 returns `-3` only when the xART storage read *succeeded* and no primary record matched. On a T2 with no xART, 0x51 **timed out** (no reply).
- **Inf:** So your prompt `-3` is evidence *against* "xART missing" on your machine. A DFU (erase) restore probably created xART on the T2 NAND. Check this first with BiometricKit command 76 `IsXARTAvailable` (see §4) before building anything.
- Option A (Windows serves xART over PCI 1802) is not viable. The master channel is internal to the T2 (bridgeOS ↔ SEP), and the x86 endpoint 16 lands in an unrelated `AMDM` loop.

## 1. What xART is, where it lives, who serves it, which channel

- **Gigalocker:** the SEP's durable-record container. It is a 6 MiB file (`0x600000`) named `<HOST-UUID>.gl` in `/private/xarts` on the bridgeOS side. AKS keybag-identity records (class 10), USER-xART/SEP-xART lockers and similar data live inside it. (T/linux_native/XART_IDENTITY.md:26-37, 54-58; P/docs/storage/sep-persistence-and-nvme.md:45-48)
- **Backing volume (Doc):** an APFS volume named `xART`, role `0x100`, 10 MiB. It sits *inside the T2's embedded APFS container*: bridgeOS `/dev/disk0s1` → synthesized `disk1`, observed as `disk1s3`. (T/linux_native/BRIDGEOS_UPDATE_XART_RECOVERY.md:9-26, 49-60; T/linux_native/BRIDGEOS_DIAGNOSTICS.md:96-104)
  - The embedded controller is PCI `106b:2002`, internal to the T2. The x86 ANS2 is `106b:2005`.
  - An xART-role volume on the host SSD is invisible to bridgeOS. The authors tested this: a valid role-0x100 container with a `.gl` file on the host GPT changed nothing. (T/linux_native/APFS_XART_VOLUME.md:195-221; P/docs/storage/sep-persistence-and-nvme.md:108-112)
- **Who serves it (Doc):** bridgeOS kernel AppleSEPManager / `AppleSEPXART`.
  - The provider name `xarm` gives the master role: it checks in and serves SEP-driven gigalocker requests.
  - `xars` gives the slave role: it uses the request path and does not own the backing store.
  - The Intel macOS kext calls endpoint 16 `xartSEPSlaveEP`. (T/linux_native/XART_IDENTITY.md:83-96)
  - Master readiness needs two things in either order: master check-in and the backing path being known (`_setGigalockerAvailable`). After that, `gl_initialize` marks the store available. (XART_IDENTITY.md:98-103)
  - `xartstoraged` is an 8-byte stub. The real logic is in `seputil` and AppleSEPManager. (XART_IDENTITY.md:114-116)
- **What the x86 host does (Doc):**
  - The Intel `AppleSEPXART` has only three `_xmsgSend` callers: erase one session, erase all sessions, fetch known sessions.
  - The OS-UUID publication (xars cmd 8) is made *inside bridgeOS* by `multiboot` via AppleSEPManager selector `0x28`. It is not made from x86. (XART_IDENTITY.md:575-580)
  - A raw x86 endpoint-16 message reaches the SEP `AMDM` control loop, which accepts only commands 2–4 and returns `0x2d` otherwise. (XART_IDENTITY.md:545-588; P/docs/storage/sep-persistence-and-nvme.md:67-91)
- **Channel:** the master traffic runs between the T2 ARM core and the SEP through bridgeOS's own SEP mailbox. It does not use PCI 1802 and does not use RemoteXPC.
  - **Doc:** none of the 27 RemoteXPC services advertised to the x86 host exposes an xART creator or server. (T/linux_native/REMOTE_XART_SERVICE_BOUNDARY.md:9-72)
- **Apple Silicon contrast (Doc):** there the AP's macOS kernel *is* the master. Asahi's SEP notes list endpoint 0x10 `xars`, 0x12 SKS ("needs xART manager running") and 0x13 "xART manager". They give a partial locker format: a 0x22-byte header with UUID, length and CRC, then the wrapped payload. Observed message types are 0 = fetch, 5 = locker response, 7 = not-found error, 0x13 = init. https://github.com/AsahiLinux/docs/blob/main/docs/hw/soc/sep.md
  - m1n1 can read the gigalocker from the role-0x100 volume (`rust/src/apfs.rs`, `P_READ_GIGALOCKER` in `src/proxy.h`): https://github.com/AsahiLinux/m1n1
- **Inf:** on T2, bridgeOS plays the role that macOS plays on Apple Silicon.

## 2. Wire protocol for xART master requests

- **Doc (partial):** the master dispatcher handles SEP-driven opcodes `0,1,5,6,7,14,29,30,31` against the registered OOL buffers. Opcodes 5 and 7 reject requests until gigalocker-available is set. (XART_IDENTITY.md:77-81, 105-108)
- **Opcode 5 (Doc):** a durable record read. It calls `gl_rec_find`:
  - a missing record returns success with found=false;
  - a backing read error's low byte is copied into the reply status.
  - Records are `0x9000`-byte pages, each with a `0x22`-byte header. (XART_IDENTITY.md:212-220, 259-264)
- **Slave framing (Doc):** a 4-word mailbox message with endpoint in byte 0, tag in byte 1, opcode/status in byte 2 and OOL length in byte 3. The reply replaces byte 2 with status. Separate 32 KiB send and receive OOL buffers are used. (XART_IDENTITY.md:17-20, 547-560)
- **Internal SEP path (Doc):** `sks` resolves fourcc `xART` and sends internal command `0x271b`. The xART app maps that to master opcode 5 through its master-request routine. (XART_IDENTITY.md:118-139)
- **Not documented anywhere I found:** the full opcode semantics (write, flush, check-in), record/UUID addressing beyond the header, and the reply bodies. No open-source implementation of the T2 master exists. t2touch deliberately removed its endpoint-16 code (XART_IDENTITY.md:581-588). apple-bce/apple-ibridge have nothing on xART. Asahi has only notes and a read-only m1n1 reader.

## 3. t2touch's conclusions on feasibility and roles

- **Linux must keep the slave role (Doc).** The authors say Linux must not "invent a second gigalocker master" (XART_IDENTITY.md:93-96). They also say the 0x51 analysis does not "authorize creating a host-side substitute for the bridgeOS-owned master" (XART_IDENTITY.md:141-146).
- **Feasibility (Doc):** a missing embedded xART is a "physical provisioning blocker". No normal-mode RemoteXPC creator exists. (REMOTE_XART_SERVICE_BOUNDARY.md:54-72)
  - Only Ramrod's restore path runs `create_apfs_filesystems` plus `seputil --gigalocker-init`.
  - Normal boot's `init_data_protection` is attach-only (`create=false`). (BRIDGEOS_UPDATE_XART_RECOVERY.md:40-76; XART_IDENTITY.md:42-67)
- **0x51 behaviour (Doc):**
  - Op 0x51 sub-op 0 runs the lazy class-10 loader through xART opcode 5.
  - Storage status `-3` is treated as a valid empty list. Any other failure is "unavailable".
  - A primary record means state 1 with flag `0x10` set; if none matches, the reply is `-3`.
  - On the unprovisioned reference, 0x51 **timed out** with zero messages. That means "unavailable xART durable read, not durable absence". (T/linux_native/IDENTITY_RECONCILIATION.md:79-93, 165-202; P/docs/sep/aks-identity-and-authorization.md:143-168)
- **Linux-only machines that work (Doc):** MacBookAir9,1 and MacBookPro16,2, with no macOS present, got `-3` twice before creation and then completed create, enroll and verify, including the user+master Catacomb save. (T/docs/MACBOOKAIR9_1.md:24, 38-41, 61-66; T/docs/MACBOOKPRO16_2.md:164-184)
  - **Inf:** those T2s still had a factory or earlier xART on their NAND.
  - Catacomb bootstrap listed "Provisioned xART/gigalocker storage" as a prerequisite. (T/linux_native/CATACOMB_BOOTSTRAP.md:9-13)

## 4. Linking xART to your two symptoms

**(a) 0x51 = -3 after a successful create**
- **Doc:** `-3` comes back only after the storage transaction completed. An absent xART gives a timeout instead (IDENTITY_RECONCILIATION.md:189-190).
- **Inf:** your xART master is probably attached and answering.
- Remaining explanations (all Inf; none is documented):
  1. The create left a live identity whose durable class-10 record was not committed, or not committed with state 1 and primary flag 0x10. The doc maps create `account_uuid` to record `uuid` (IDENTITY_RECONCILIATION.md:101-117), but does not show when the record is flushed or flagged primary.
  2. Sub-ops 1/2 of 0x51 mutate state (P/.../aks-identity-and-authorization.md:165). One of them may be "set primary".
  3. Create flags: t2touch uses original flags 6 (internal 0x4100) for internal storage (T/linux_native/SELECTOR_76.md:270-282). Other flags may not produce a primary record.
- Nothing documented ties `-3` after create to missing xART.

**(b) Master Catacomb prepare (0x3D, v2, descriptor FFFFFFFF/0/0) → status 6**
- **Doc:** there is no documented meaning for BiometricKit status 6, and I found no "ENXIO / gigalocker unavailable" symptom anywhere.
- Darwin errno 6 is ENXIO, but whether BiometricKit statuses are errno values is *unknown*.
- **Doc:** BiometricKit queries `IsXARTAvailable` in bridgeOS logs (BRIDGEOS_DIAGNOSTICS.md:102-104). It is BiometricKit command **76** (in 0, out 1 byte) (K/t2-services/t2-touchid/protocols/t2-biometrickit/src/proto.rs:72). **This is your cheapest discriminator.**
- Other documented requirements you should rule out before blaming xART:
  - **Save order (Doc):** macOS and t2touch prepare→complete→**confirm** each non-final component before preparing the next. The final (master) component is confirmed after the host commit (T/enrollment_research/FINDINGS.md:893-898; T/src/t2_enrollment_persistence_operation.py:260-275, 448-452, 545).
    - **Inf:** preparing master while the user save is still unconfirmed could plausibly be rejected.
  - **Dirty state (Doc):** read state with `0x3c` (8-byte records; master = UID 0xFFFFFFFF) or v2 `0x50` (28-byte records), and look for dirty bit 0x04. The master is appended whenever anything is dirty. Your descriptor matches t2touch's `CatacombComponent.master()` = (0xFFFFFFFF, 0, zero UUID). (FINDINGS.md:2125-2136, 799-808; T/src/t2_catacomb_protocol.py:71-72, 175-205)
  - Prepare needs exactly 4 output bytes (FINDINGS.md:2800-2804).

## 5. How xART gets created; DFU restore

- **Doc:** only the restore ramdisk creates it.
  - `restored_update` → `create_apfs_filesystems` runs `newfs_apfs -s 10485760 -A -D -o role=x -v xART <embedded container>` when the DeviceTree says xART is supported and none exists.
  - Ramrod then runs `seputil --gigalocker-init`. (BRIDGEOS_UPDATE_XART_RECOVERY.md:28-65)
- **Doc:** normal bridgeOS software update forces `CreateFilesystemPartitions=false`, so it cannot create xART (same file, 78-127).
- **Doc:** a non-erasing Finder DFU **Revive** did *not* create xART on the reference Mac (same file, 242-268).
- **Doc:** a later temporary macOS install *did* result in a working xART (disk1s3 mounted, gigalocker fetches). The exact creation moment was not captured. (BRIDGEOS_DIAGNOSTICS.md:94-111; P/docs/storage/sep-persistence-and-nvme.md:104-106)
- **Doc:** an erasing DFU **Restore** is named "the remaining known vendor operation that may select filesystem creation", but it was untested (BRIDGEOS_UPDATE_XART_RECOVERY.md:261-264).
- **Inf:** your Mac had an erasing DFU restore. The Erase identity rebuilds the T2's internal filesystems, so it very likely created xART. This fits your prompt `-3`.
- Neither recoveryOS nor any host-side action can create xART on demand. The authors checked RemoteXPC, MobileStorage (entitlement-gated) and multiboot (REMOTE_XART_SERVICE_BOUNDARY.md; BRIDGEOS_UPDATE_XART_RECOVERY.md:278-284).
- `mobile_obliterator` destroys xART and gigalockers. Do not touch it.

## 6. Options for the Windows driver

**Step 0 (do first):** confirm the state over BridgeXPC/bkremoted.
- Run `IsXARTAvailable` (cmd 76).
- Read Catacomb state with 0x3c/0x50.
- Optionally collect the bridgeOS os_log, grepping `xART`, `gigalocker`, `disk1s3`.
- If xART reports available, drop the xART hypothesis and debug the save sequence and primary flag (§4).

**(A) Serve xART from Windows on the SEP mailbox**
- Known: the master role lives in bridgeOS, and x86 endpoint 16 reaches AMDM.
- Unknowns: the full protocol, and whether the SEP would ever route master requests to x86.
- Risks: high. It conflicts with bridgeOS's own master and risks inconsistent durable state.
- Verdict: **not viable** on T2.

**(B) One-time macOS install, then remove macOS**
- Known: xART lives on the T2 NAND, so it should survive wiping the host SSD (Inf, consistent with the Air9,1 and 16,2 Linux-only reports).
- Known: this route produced working xART on the reference Mac.
- Unknowns: which step created it; whether a later DFU restore deletes it; and whether the per-OS xART namespaces matter. bridgeOS multiboot publishes the boot volume-group or partition UUID (XART_IDENTITY.md:7-24), and Windows would get a different one.
- Risks: time, and a destructive SSD repartition.
- Verdict: worthwhile only if Step 0 shows xART unavailable.

**(C) Other**
- (C1) A two-host erasing DFU Restore with Apple Configurator. **Inf:** this probably creates xART, and you may already have done it.
- (C2) Fix the protocol-level causes in §4:
  - confirm the user component before preparing master;
  - check the dirty bits;
  - examine create flags and 0x51 sub-ops for "make primary";
  - compare against t2touch's exact create v4/v5 body. (T/docs/MACBOOKPRO16_2.md:141-145; https://github.com/macintog/t2-platform-research/blob/423d2b056b69764876097818b3efc74319a7f944/docs/sep/aks-create-v4-j214k.md)
