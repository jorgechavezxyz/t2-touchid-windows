# T2 Touch ID on Windows: Phase 1 feasibility report

Date: 2026-12-11. Method: shallow clones of 7 repos (read their docs and source layout), plus a web read of T2-Ubuntu#223 and t2linux/kernel. The only thing run on the test Mac was a read-only PnP device listing. Nothing was installed and no hardware was probed.

## 0. What the test Mac (MacBookPro15,2, Windows 10) already exposes
| Device | Windows state | Role |
|---|---|---|
| PCI `106B:1802` | "System Device", **no driver** | SEP mailbox (BAR4). This is the only route to AppleKeyStore (AKS) and ACM |
| USB `05AC:8233` | "NCM Composite Device", OK | T2 CDC-NCM link. BridgeXPC/RemoteXPC runs over it (link-local IPv6). The sensor (`sbio`) and BiometricKit live in bridgeOS and are reachable **only** this way |
| PCI `106B:1801` | Apple USB VHCI | Keyboard, trackpad, Touch Bar (`05AC:8302`, already used by TouchBarService) |

The Touch Bar's USB composite device is **not** on the Touch ID path. Touch ID needs two channels: an NCM network driver plus a BridgeXPC client for the sensor and templates, and a SEP mailbox driver for keybag (AKS) and authorization (ACM).

## 1. The references

| Ref | Achieves (tested / claimed) | HW path | Enrollment without macOS? | Template storage | License |
|---|---|---|---|---|---|
| **Osaul4ik/apple-t2-touchid-windows** | RC1. Windows Hello **verify/unlock** with fingers enrolled in macOS, plus sleep/resume. The author reports it tested on real hardware (models not listed). | KMDF `T2TouchIdTransport` (PCI 1802 SEP mailbox: AKS) + `T2NCM` (NDIS miniport over 05AC:8233) + UMDF2 WBDF sensor driver + engine adapter + `T2SepBootstrap` service | **No.** It needs macOS: you copy `user.kb` from macOS, the macOS password goes into a DPAPI vault, and it explicitly states there is "no native Windows enrollment". | Templates stay in SEP / the macOS Catacomb. The host holds the macOS keybag and the password, DPAPI-encrypted (a sensitive secret on disk). | **GPL-2.0-only**. NOTICE says it reuses only protocol facts from jmurth1234 |
| **macintog/t2touch** | **Native enroll, delete, purge, verify** (fprintd/PAM). Full end-to-end on MacBookPro16,1 only. 16,2 by contributor report, needing a create-v4 quirk. | Kernel `t2_sep_transport` (PCI 1802 mailbox DMA, allow-listed AKS/ACM ops) + BridgeXPC/BiometricKit over CDC-NCM | **Yes**, the only one that does. It creates a *Linux-owned SEP identity* (AKS create selector 0x76) and keeps the keybag and activation bundle on the host. | Matching happens in SEP. The **Catacomb** (SEP-sealed template archive) and BioLockout record are **host-persisted** (`/var/lib/t2-touchid`) and restored to SEP on each boot. The activation bundle is plaintext private material, protected only by file permissions. | **GPL-2.0-only** (a fork of jmurth). It imports pymobiledevice3 (**GPLv3**), and the authors flag that compatibility as unresolved. |
| **jmurth1234/t2-touchid-linux** (+ `enrollment_research`) | Verify via fprintd/PAM, hardware-tested on 16,2. **Verification also reproduced on MacBookPro15,2 (bridgeOS 23P350), which is our model.** One Linux enroll proven; **delete never tested on hardware**. | Same two channels (SEP mailbox kernel module + BridgeXPC over NCM) | Partly. It enrolls **into the macOS user's identity**, which needs the exported macOS keybag + password. A later macOS boot **removed** the Linux-enrolled finger, because macOS reconciled SEP to its own Catacomb. | Separate host Catacomb for each OS. That causes divergence. | **GPL-2.0-only** |
| **macintog/t2-platform-research** | Documentation only: AKS/ACM/BridgeXPC/Catacomb formats, xART/gigalocker persistence, board matrix. Mostly static analysis of bridgeOS 23P6068 plus observations on 16,1. | n/a | Documents the native path that t2touch uses | Explains xART/gigalocker: SEP keeps per-OS namespaces, keyed by the boot partition/APFS volume-group UUID | **MIT** (docs) |
| **kaiT2en/KaiT2en-Fedora** | `t2-touchid` Rust daemon: **verify only**, with fingers enrolled in macOS ("this daemon never enrolls"). Also a `t2sep` SEP mailbox module, marked **not shipped**. | BridgeXPC over the CDC-NCM link, then libfprint's virtual device. Its README confirms "Touch ID does not go through" the SEP mailbox; the sensor is reachable only via BridgeXPC. | No | SEP / macOS | Kernel modules GPL-2.0. Userspace (`t2-bridgexpc`, `t2-biometrickit` crates) **GPL-3.0-or-later with §7 additional terms**. Logo/trademark is excluded. |
| **gmglbn-0/nixos-kait2en** | NixOS packaging of the KaiT2en stack. Touch ID = "bridges macOS-enrolled fingerprints". | Same as KaiT2en | No (README: "enroll in macOS") | Same | No LICENSE file found at the root; treat as all rights reserved until clarified |
| **AdityaGarg8/t2-ubuntu-repo** | APT repo shipping prebuilt .debs, including a `t2-touchid` package ("use fingerprints enrolled in macOS"). No source of its own. | n/a | No | n/a | Repo has no license; the packaged software carries its upstream license |
| **t2linux/kernel** | Patched kernel trees (5.15/5.16 branches; the README doesn't mention SEP or Touch ID). Provides apple-bce, VHCI, NCM link support. **No Touch ID driver seen.** | BCE/VHCI | n/a | n/a | GPL-2.0 (standard kernel; COPYING not read directly) |
| **t2linux/T2-Ubuntu#223** | An open issue by one user (Nov 2026) claiming a working Touch ID bridge on 16,1 / Ubuntu 24.04 using macOS-enrolled fingers via RemoteXPC on the NCM link. **No independent verification, no maintainer reply.** | CDC-NCM, IPv6 link-local, RemoteXPC | No | macOS | n/a (just an issue) |

**Bottom line from the references.** "Verify with macOS-enrolled fingers" is reproduced independently by four projects and works on our exact model on Linux. "Native enrollment without macOS" exists in exactly one project, t2touch, and is end-to-end proven on **one** model (16,1, bridgeOS 23P6068). It is **not tested on MacBookPro15,2** or on its bridgeOS build.

## 2. Feasibility verdict
- **Windows Hello verify with macOS-enrolled fingers: feasible now.** It has already been demonstrated (Osaul4ik). The catch is that it needs macOS plus a copy of the macOS keybag and password.
- **Native enroll/delete/persist on Windows without macOS: technically feasible, high risk, unproven on our hardware.** All protocol pieces are documented (t2touch + platform-research). We would have to re-implement them on Windows, and AKS/ACM layouts differ by bridgeOS build: create-v4 vs. v5 already differ between 16,1 and 16,2. Expect per-model and per-firmware qualification work.
- **"Coexist safely with macOS" plus native enrollment: currently NOT achievable with known techniques.** t2touch observed that after it ran, macOS **deleted the account's Touch ID fingers and replaced its keybag and login keychain**; the old keychain no longer opens (issue t2touch#16). jmurth saw macOS drop the Linux-enrolled finger. The project's own installer refuses to run if any APFS/HFS+ volume exists. The goals "native enrollment" and "safe dual boot" conflict today.
- **"Keep the Secure Enclave's guarantees": partially.** Matching stays in SEP and raw templates never leave it. But the host must persist the sealed Catacomb plus keybag/activation material, and Windows has no Apple secure-boot chain. Host compromise (admin/SYSTEM) gets those materials. The honest framing is "comparable to other Windows Hello fingerprint sensors without ESS", not "Secure Enclave-equivalent".

## 3. Windows architecture (recommended)
1. **T2 NCM network driver** (KMDF/NetAdapter or NDIS miniport) on `05AC:8233`, giving IPv6 link-local to bridgeOS. Check first whether Windows' inbox `UsbNcm.sys` (Win10 2004+) binds with an INF-only match; if it does, no custom network driver is needed. That is the first experiment and is low risk.
2. **SEP mailbox driver** (KMDF, kernel mode; it needs DMA/MMIO, so UMDF can't do it) on PCI `106B:1802`. It must expose **only** an allow-list of AKS/ACM opcodes via IOCTL to one LocalSystem service (restrictive SDDL). Note: SEP pins the registered DMA addresses until reboot and the driver can't be unloaded safely, so updates need a reboot.
3. **Biometric service** (user mode, LocalSystem, C++ or C#): the BridgeXPC/RemoteXPC client, BiometricKit commands (enroll 0x03 / continue 0x0e / match / delete / identity list 0x42), Catacomb + BioLockout persistence, and a crash-safe journal (t2touch's design). Storage under `%ProgramData%`, ACL'd to SYSTEM, secrets DPAPI-machine-protected or TPM-sealed. The MacBookPro15,2 has no TPM (Apple's firmware exposes none), so DPAPI it is.
4. **WBF integration: UMDF2 WBDI sensor driver + engine adapter + storage adapter** (the "advanced" adapter model, where matching happens on the device). The engine adapter forwards capture/match to the service; SEP returns the identity UUID; the storage adapter maps Windows SID to SEP identity UUID. **Windows Hello enrollment** (Settings → Fingerprint → Add) drives the WBF enroll calls, which the engine adapter implements via the SEP multi-touch enroll loop. That gives native enroll/delete through Windows' own UI.
5. **Signing.** WBF sensor drivers can't be loaded by Windows Hello's secure path unless signed. Development needs **test signing** (`bcdedit /set testsigning on`), which forces Secure Boot off. On this Mac, Startup Security Utility must allow it; changing that needs macOS Recovery, which this machine lacks, so check the current setting first. Public release needs EV cert + Microsoft attestation signing (HLK isn't required for attestation, but it is for a biometric logo). Without that, users must run test mode. Note: Windows Hello may refuse non-ESS sensors on Win11 devices that have ESS, which doesn't apply here.
6. **OpenBootCamp integration later**: the tray app is only a client of the service (status, enroll shortcut). No driver logic goes into the .NET 4.8 app.

Alternative considered: a credential provider instead of WBF. It is simpler (no WBDI), but you lose native Windows Hello enrollment UI and per-app Hello (`UserConsentVerifier`), and it has to handle passwords itself. Rejected as the primary path; possibly a fallback if WBF signing blocks us.

## 4. Code reuse and licenses
- OpenBootCamp's license decides this. Check its LICENSE before reusing any code.
- **Osaul4ik (GPL-2.0-only)** is the best Windows base (NCM miniport, SEP KMDF transport, WBF adapters, bootstrap). Reusing it makes the Touch ID component GPL-2.0-only. That is fine if it ships as a **separate program/driver package** that OpenBootCamp talks to over IPC/IOCTL (an aggregation, not a derived work). It is not fine to link GPL code into a non-GPL OpenBootCamp.
- **t2touch / jmurth (GPL-2.0-only)**: Python/C. They are a protocol and state-machine reference; we'd re-implement in C++, and GPL-2.0 would still apply if we port code closely. Do **not** pull in their pymobiledevice3 (GPLv3) dependency; it is incompatible with GPL-2.0-only.
- **KaiT2en Rust crates (GPL-3.0+ with §7 terms)**: incompatible with GPL-2.0-only code in one binary. Use as reading material only, unless the whole Touch ID component goes GPL-3.0.
- **t2-platform-research (MIT)**: freely usable. It is the cleanest source of protocol facts.
- **nixos-kait2en, t2-ubuntu-repo**: nothing to reuse (packaging; nixos has no license).
- Recommendation: make the Touch ID component **GPL-2.0-only**, fork Osaul4ik (keeping its NOTICE), and implement enrollment from the MIT research docs plus clean-room reading of t2touch.

## 5. Risks
1. **Dual-boot data loss (severe, observed).** Native enrollment creates a second SEP identity/Catacomb. macOS reacted by wiping Touch ID and **replacing the keybag and login keychain**, which loses saved passwords. Our test Mac has no macOS, so this is safe here, but OpenBootCamp's users are Boot Camp users, who *by definition* dual-boot. Native enrollment must hard-refuse when APFS/HFS+ is present (as t2touch does), unless a later "verify-only" mode is chosen.
2. **SEP-state lockout.** t2touch reports that after a cold reset, recovery could not restore existing fingers (fresh enrollment worked). Wrong AKS/ACM calls could corrupt the gigalocker/xART state. The worst plausible case is a T2 restore via Apple Configurator 2 from another Mac (DFU). That is likely recoverable, but it is a real, expensive risk. Not observed as a permanent brick in any reference.
3. **Firmware/model variance.** Layouts are verified on bridgeOS 23P6068/23P2048. Our 15,2's build is unknown (jmurth's 15,2 had 23P350), and a bridgeOS update would come only via macOS or Boot Camp updates. Each model/firmware needs gating plus allow-listing.
4. **Unload-unsafe kernel driver.** SEP keeps DMA registrations, so a buggy KMDF driver means a BSOD or a reboot loop. Test only with a restore point and an easy driver rollback (safe mode).
5. **Test signing / Secure Boot.** It weakens platform security; we need the user's decision, and possibly a Startup Security change.
6. **Security of host-held material.** Keybag/activation bundle + Catacomb on NTFS. Admin can extract them, and it is unclear whether they can be replayed on another Mac (they are SEP-sealed and likely bound to the device's UID key, so probably not).
7. **Coexistence with TouchBarService**: it uses a separate device (8302 vs 8233/1802). Low risk, but both rely on the T2 staying awake; check sleep/resume.
8. **Legal**: interoperability RE of Apple protocols. Don't redistribute Apple binaries or firmware.

## 6. Step-by-step plan (each step needs approval before touching hardware)
1. **Read-only recon** (no driver install): read the bridgeOS version (`ioreg` is unavailable, but SMBIOS / the Boot Camp registry may have it); check the Startup Security / Secure Boot state; check whether inbox `UsbNcm` matches the 8233 NCM data interface; check whether bridgeOS answers on link-local IPv6 if NCM comes up.
2. **NCM bring-up** (needs approval: binding a driver, possibly an INF only). Then a user-mode RemoteXPC/BridgeXPC probe that only **lists** services and identities (BiometricKit 0x0f capacity, 0x42 identity list). Mutates nothing.
3. **SEP mailbox driver** (needs approval + test signing): NOP handshake and capability query only (kaiT2en's `t2sep` safety pattern). Then AKS read-only state.
4. **Native identity creation + one enrollment** on this macOS-free machine, with journaling, against the 15,2 firmware. Requires qualifying the create layout (v4/v5) first; abort on any mismatch.
5. **Persistence**: Catacomb save/restore across reboot and cold boot, and a delete test.
6. **WBF adapters** (UMDF2 sensor + engine + storage), then Windows Hello enroll/verify/delete through Settings.
7. **Hardening**: SDDL, DPAPI, fail-closed, sleep/resume, macOS-present detection that refuses native mode.
8. **Packaging + signing decision**, then the OpenBootCamp IPC client.

## Recommendation
Proceed, but **descope**: (a) target native enrollment **only on Macs without macOS**, with a hard refusal if Apple volumes are present; (b) treat "safe dual-boot with native enrollment" as an open research problem, not a deliverable. Optionally offer a verify-only mode for dual-boot users, Osaul4ik-style, though that needs the macOS keybag+password and carries its own risk. Start with steps 1–2, which are low risk and need no kernel driver or test signing, to confirm that the bridgeOS link and the BiometricKit inventory work on this 15,2. Then decide on step 3.

Decisions needed from the user: OpenBootCamp's license / whether a GPL-2.0 sidecar component is acceptable; whether test signing (Secure Boot off) is acceptable on the test Mac; approval for step 1 (read-only) and step 2 (binding the NCM driver).

## 7. Step 1 recon results (2026-12-11, read-only, non-admin)
- **Firmware**: SMBIOS `2103.160.2.0.0 (iBridge: 24.16.6005.0.0)`, dated 2026-08-19. The references cite bridgeOS builds such as 23P6068, 23P2048 and 23P350; how "iBridge 24.16.6005" maps to those build numbers is unknown. Treat this as an unqualified firmware. Every protocol layout must be re-verified before any mutating call.
- **Secure Boot**: `UEFISecureBootEnabled = 0`, so test signing is possible without changing Startup Security. `testsigning` is not currently on.
- **BitLocker appears active** (`FVEBOOT` is in the boot options). Changing BCD/test signing will likely trigger a BitLocker recovery prompt. **Back up the recovery key, or suspend BitLocker, before any bcdedit change.**
- **Boot Camp deliberately parks both Touch ID devices**: `oem60.inf` (Apple Boot Camp 6.1.8100.0) installs `NullDeviceInstall` for `USB\VID_05AC&PID_8233` and `PCI\VEN_106B&DEV_1802`. Because the composite has a null driver, Windows never enumerates the NCM interfaces (no children, no network adapter).
- **The inbox `UsbNcm` driver is present** in the DriverStore (`usbncm.inf`, Win10 19045), but it only matches `USB\MS_COMP_WINNCM`; its CDC class-02/sub-0D match is commented out. For step 2, (a) bind 8233 to the generic composite driver (`usbccgp`), then (b) apply a small INF that maps the NCM function (`VID_05AC&PID_8233&MI_xx`) to the inbox UsbNcm install section. No custom network driver is needed if UsbNcm accepts Apple's NCM. This is still unsigned-INF territory (a catalog is required), which needs test signing or a self-signed catalog plus a trusted cert. Rolling back means restoring oem60's null driver.
- **OpenBootCamp is MIT** (`LICENSE.txt`). So a GPL-2.0 Touch ID component must ship as a **separate** driver/service package that OpenBootCamp talks to over IPC. Do not link it into OpenBootCamp or copy GPL code into it.

### Revised next step (needs approval: it changes a driver binding)
Step 2a: re-bind `05AC:8233` from the null driver to `usbccgp` and observe which interfaces appear (class/subclass of each MI). Do it after a restore point and with the BitLocker key at hand. Reversible via Device Manager → Roll back / `pnputil`.

## 8. Step 2a result: 05AC:8233 rebound to usbccgp (2026-12-11 22:40)
- Change: the parent driver went from `oem60.inf` (Boot Camp null) to `usb.inf`/`usbccgp`, via UpdateDriverForPlugAndPlayDevices restricted to `USB\VID_05AC&PID_8233`. No reboot needed. Nothing else on the system was affected.
- **No new restore point was created.** Windows throttles restore points to one per 24 h; one already existed from the last 24 h. The script misread that warning as success.
- Interfaces found. This is a standard CDC-NCM layout:
  - `MI_00` "NCM Control": class 02 / subclass 0D / prot 00
  - `MI_01` "NCM Data": class 0A / subclass 00 / prot 01
  - Both currently show "Error" (no driver). That is expected.
- No network adapter yet, and no traffic sent to the T2.
- **Rollback**: Device Manager → USB Composite Device (05AC:8233) → Update driver → choose "NCM Composite Device" (Apple Boot Camp, oem60). Or run the same API with `C:\Windows\INF\oem60.inf`.
- **Next (2b)**: the inbox UsbNcm driver expects one function that holds both interfaces. usbccgp splits them per interface, apparently because the device has no IAD (to be confirmed from the descriptor). Options: (1) make usbccgp group MI_00+MI_01 into one function, then give it an INF that maps to UsbNcm (needs a catalog, so test signing or a self-signed cert); (2) bind the whole 8233 device directly to UsbNcm instead of usbccgp; (3) use Osaul4ik's T2NCM miniport (GPL-2.0, test-signed). Try (2) first; it is the smallest change.

## 9. Step 2b result: T2 link is up with the inbox driver, no test signing (2026-12-11 22:42)
- Method: SetupAPI "pick from list" (the same thing Device Manager does). The device class was set to Net, then Microsoft's signed `usbncm.inf` ("UsbNcm Host Device") was installed on the **whole** `USB\VID_05AC&PID_8233` device, with `DI_FLAGSEX_ALLOWEXCLUDEDDRVS`. **No custom INF, no catalog, no test signing, no BCD/BitLocker change.** Option (2) worked.
- Result: adapter "Ethernet 2", UsbNcm Host Device, Up, MAC `AC-DE-48-00-11-22`. Host link-local `fe80::5c88:989a:f690:75ec%27`, plus an APIPA IPv4 address.
- **bridgeOS answers**: `ping fe80::aede:48ff:fe33:4455%27` gives 3/3 replies at 1–2 ms. The neighbor MAC is `AC-DE-48-33-44-55`, which matches the addresses reported on Linux (T2-Ubuntu#223, jmurth).
- Only ICMP was sent. No RemoteXPC/BridgeXPC traffic yet.
- So Osaul4ik's custom T2NCM miniport is **not needed** on this machine; the inbox UsbNcm is enough.
- **Rollback**: `UpdateDriverForPlugAndPlayDevices(USB\VID_05AC&PID_8233, C:\Windows\INF\oem60.inf, FORCE)`, which restores the Boot Camp null driver. Or use Device Manager → Update driver → pick "NCM Composite Device".
- Side effects to watch: Windows treats it as an unidentified (Public) network, which is harmless. Also check sleep/resume and that TouchBarService is unaffected.
- **Next step (2c, read-only)**: a RemoteXPC handshake to list the services bridgeOS advertises, find the BiometricKit port, then query capacity (0x0f) and the identity list (0x42). No enrollment, deletion or Secure Enclave mailbox use. Needs a small user-mode client: write it fresh from the MIT research docs, or borrow Osaul4ik's GPL-2.0 Discovery/BridgeXpc code, keeping it in the separate GPL component.

## 10. Step 2c result: read-only BiometricKit probe (2026-12-11)
Tool: `probe/T2BioProbe.cs` (GPL-2.0-only, C# 5, built with the inbox .NET 4 `csc.exe`; no SDK needed). It sends only the RemoteXPC peer-info handshake, a BridgeXPC HELO, getBridgeVersion, setClientVersion (connection-local), and the query commands 0x01, 0x0F and 0x51.
- **bridgeOS**: `24P6005`, OSVersion 11.0, ProductType `iBridge2,4`. This is newer than every build the references qualified (23P6068, 23P2048, 23P350). BridgeXPC version 39, the same as the research.
- The **RSD** (RemoteXPC service directory) is on TCP 59602 and advertises 30 services. They include `com.apple.eos.BiometricKit` (49205 this boot), `com.apple.eos.LASecureIO`, `com.apple.xpc.remote.multiboot`, `com.apple.xpc.remote.mobile_obliteration` and `com.apple.RestoreRemoteServices.restoreserviced`. **Never call obliteration, restore or multiboot.**
- **BiometricKit** (`bkremoted`): getBridgeVersion returns 3; setClientVersion(2) returns OK.
  - `0x0F` max capacity: **5** fingerprints.
  - `0x51` global identity list: status 0 with the nil sentinel, so **no fingerprints are enrolled**. That is expected on a Mac that has never had macOS.
  - `0x01` protocol version: status `0xE00002C2` with an empty output. This needs follow-up: t2touch tolerates a non-zero status here and retries; the command may require a prepared session.
  - No service events.
- Note: the earlier raw port scan missed 49205. Its 400 ms TcpClient check was unreliable. Use RSD discovery, not scanning.
- **Implication**: the full sensor path (NCM, then RSD, then bkremoted) works on Windows 10 with **no custom driver**. Native enrollment still needs the SEP mailbox driver (PCI 1802) for AKS identity creation/ACM authorization. That is the first kernel-mode, test-signed and stateful step (step 3), and the protocol layouts for 24P6005 are unverified.

## 11. Step 3 plan: SEP mailbox driver (PCI 106B:1802). Plan only, nothing done yet
### What it is
- The SEP mailbox lives in **BAR4** of `106B:1802`. Registers: inbox status `0x108`, outbox status `0x10C`, inbox data `0x810`, outbox data `0x820`. Inbox-empty is bit 17; outbox-full is bit 16.
- Endpoints: **0** is control, **7** is AKS (AppleKeyStore: keybag identity), **10** is ACM (authorization contexts). Large payloads go through two **16 KiB OOL DMA buffers** (in/out) that are registered with control messages 2 and 3. DMA is 44-bit and 4 KiB aligned.
- **Irreversible within a boot**: SEP keeps the registered DMA addresses and has no unregister command. Once registered, the driver must stay loaded and its buffers pinned until reboot (kaiT2en and t2touch both enforce this). Unloading or crashing after registration means SEP can DMA into freed memory, so reboot immediately if that happens.
- Today Boot Camp binds a null driver to 1802 (oem60), so nothing on Windows uses it. Rollback means re-binding oem60.

### Code base
Fork **Osaul4ik `driver/T2TouchIdTransport`** (KMDF, GPL-2.0-only), with the following changes:
- Strip it to a **stage-gated** design that follows **kaiT2en `t2sep`**. By default it maps BAR4, reads the status registers and sends nothing.
- Replace its IOCTL surface with **t2touch's allow-list model**. The transport can send only specific AKS ops and ACM commands, with exact request-shape checks. There is no raw "send anything" IOCTL.
- Device interface ACL: SYSTEM only (SDDL `D:P(A;;GA;;;SY)`). The future biometric service is the only client.
- Do **not** port the IOP start writes (`start_sep`). On Windows, SEP is already running, started by firmware/bridgeOS.

### Prerequisites (decisions/installs for you)
1. **Build tools**: Visual Studio 2022 + the Windows Driver Kit. Neither is installed (no `Windows Kits\10\bin`). That is about 10 GB; you would install it yourself or approve a `winget` install.
2. **Test signing**: first back up the BitLocker recovery key, then run `manage-bde -protectors -disable C: -RebootCount 1`, then `bcdedit /set testsigning on`, then reboot. The desktop then shows a "Test Mode" watermark. Revert with `bcdedit /set testsigning off`.
3. Create a self-signed code-signing certificate and add it to LocalMachine Root and TrustedPublisher. Remove it when finished.

### Sub-stages (each one is a separate go/no-go and is logged)
| Stage | Sends to SEP | Reversible | Pass criterion |
|---|---|---|---|
| **3a passive** | nothing; BAR4 map and register reads only | yes (unbind) | sane BAR size (≥ 0x10000); status regs not `0xFFFFFFFF` |
| **3b control NOP** | one endpoint-0 NOP (Apple's side-effect-free ping) | yes | well-formed reply with a matching tag |
| **3c OOL registration** | SET_OOL_IN/OUT (control 2 and 3) | **no, until reboot** | both acknowledged; driver pins itself |
| **3d AKS read-only** | AKS capabilities, get-configuration, get-device-state, copy-keybag-UUID (if no identity exists, this should report none) | yes (reads) | decodes with the 24P6005 layouts; any mismatch means stop |
| **3e ACM preflight** | one transient ACM context create and destroy | context-only | clean lifecycle |
| **3f identity create** (later, separate approval) | AKS selector `0x76` create (v4 or v5 layout, to be qualified first) | **persistent SEP state** | out of scope for step 3; becomes step 4 |

### Firmware risk handling
- bridgeOS **24P6005 is unqualified**. Before 3d, compare every request and response layout against t2touch's decoders. Any length or version mismatch aborts without retrying.
- The mobile_obliteration, restore and multiboot services and the AKS mutating ops other than step 4's create are permanently **not** in the allow-list.

### Failure modes and recovery
- **BSOD or hang in 3a–3c**: boot into Safe Mode, then `pnputil /remove-device` and re-bind oem60. The SEP state is unchanged because 3a–3c don't alter persistent state.
- **SEP stops answering** (timeouts): reboot. Note that a T2 reset happens on a full shutdown, not always on a warm reboot. Use a full shutdown, wait 10 s, then power on.
- **Worst case** (SEP or bridgeOS wedged across power cycles): a T2 restore via Apple Configurator 2 from another Mac. That is not expected from read-only stages.

### Effort estimate
Fork + trim + stage gates: about 1–2 days of code. Building needs VS/WDK. Each stage needs about one reboot. The probe-style user-mode client for 3b–3e reuses the C# code from step 2c.

## 12. Stage 3a driver written and built, NOT installed (2026-12-11)
- Source: `outputs\T2 TouchID\driver\T2SepProbe\` (`T2SepProbe.c`, `.inf`, `.vcxproj`). It is GPL-2.0-only and written fresh, using register facts from the MIT research.
- Behavior:
  - It reads BAR4 from PCI config 0x20 via BUS_INTERFACE_STANDARD and matches it against the assigned memory resources. It requires a size of at least 0x10000.
  - It maps BAR4 with MmMapIoSpaceEx and makes **exactly two status reads** (inbox status 0x108, outbox status 0x10C).
  - It writes the results as volatile registry values under the device's `Device Parameters\T2SepProbe` key: Stage, Bar4Low/High, Bar4Length, InboxStatus, OutboxStatus, Error.
  - It does **no** BAR writes and **no** DATA-register reads, and it has no DMA, bus mastering, interrupts or IOCTLs. Unloading is safe (it only unmaps).
- Build: KMDF 1.15, WDK 10.0.26100, /W4 /WX clean. Package: `bin\T2SepProbe\{T2SepProbe.sys, .inf, t2sepprobe.cat}`.
- Signing: a self-signed `CN=OpenBootCamp T2 Test Signing` cert (thumbprint <test-cert-thumbprint>…FFD4) in **CurrentUser\My**, with a non-exportable key. Both files are signed with SHA-256, and the public cert is exported as `OpenBootCampT2Test.cer`. It is **not** trusted machine-wide yet.

### Install procedure (needs approval; changes boot config)
1. Save the BitLocker recovery key: `manage-bde -protectors -get C:` (admin).
2. `manage-bde -protectors -disable C: -RebootCount 1`
3. `bcdedit /set testsigning on`
4. Import `OpenBootCampT2Test.cer` into LocalMachine `Root` and `TrustedPublisher`.
5. Reboot. The desktop shows a "Test Mode" watermark.
6. `pnputil /add-driver T2SepProbe.inf /install`, which replaces the Boot Camp null driver on 106B:1802.
7. Read the results: `HKLM\SYSTEM\CurrentControlSet\Enum\PCI\VEN_106B&DEV_1802...\<inst>\Device Parameters\T2SepProbe`.
8. Rollback: `pnputil /delete-driver oemNN.inf /uninstall`, re-bind oem60 (Boot Camp), remove the cert, run `bcdedit /set testsigning off`, then reboot.

## 13. Stage 3a install, part 1 done (2026-12-11 23:09). Waiting for a reboot
- BitLocker C: was On (FullyEncrypted, 1 recovery password). The key was shown only in the elevated window; the user saved it. BitLocker is **suspended for 1 reboot**.
- `testsigning Yes`. The test cert <test-cert-thumbprint>…FFD4 is in LocalMachine Root + TrustedPublisher.
- After the reboot, run `outputs\T2 TouchID\tools\install3a.ps1` elevated. It runs pnputil, installs on 106B:1802 and prints the registry results, logging to `tools\install3a.log`.
- 23:09:54: install3a ran **before** any reboot (last boot was 13:29). The package was published as **oem77.inf** and bound to 106B:1802, but the device shows **Code 52** (signature not verified, because test signing isn't active until a reboot). The driver did not load and nothing touched the SEP. BitLocker is still suspended for the next reboot. After rebooting, the driver loads automatically; read the results from the registry key.

## 14. Stage 3a result: PASS (boot 2026-12-11 23:10:46, TESTSIGNING active)
- 106B:1802 runs T2SepProbe (oem77.inf) with problem code 0. The Error value is 0.
- **BAR4 = 0x00000000C1220000, length 0x10000 (64 KiB)**. This exactly meets the minimum the references expect.
- **Inbox status = 0x00020001**: bit 17 is set, so the inbox is empty and ready to accept a message.
- **Outbox status = 0x00020001**: bit 16 is clear, so there is no pending SEP message; bit 17 is set (empty).
- Bit 0 is set in both, meaning unknown (possibly an enable/valid flag). Record it and compare against the references before 3b.
- The values are not `0xFFFFFFFF`, so the SEP mailbox is alive and idle, and nothing is queued that a later NOP could collide with.
- The NCM adapter "Ethernet 2" survived the reboot and is Up (the UsbNcm binding is persistent).
- BitLocker suspension was for one reboot, so protection should have resumed automatically. To confirm (admin): `manage-bde -status C:`.
- Next: stage 3b, a single endpoint-0 control NOP. It needs a new driver build with a NOP-once path, plus approval.

## 15. Stage 3b driver built (v0.3.2.0), NOT run
- `T2SepProbe.c` gains a NOP path, gated by `Device Parameters\EnableNop == 1`. The INF forces it to **0** on every install.
- Sequence:
  1. Wait for outbox bit 16 to clear (100 ms max).
  2. Write the 4-word message `{tag<<8, 0, 0, 0}`. The last write posts it.
  3. Poll for inbox bit 17 to clear (2 s max), then read 4 words. The last read pops the message.
  4. Accept the reply only if endpoint 0 and tag 1 match. Skip at most 32 unrelated messages, recording the first one skipped.
  5. Publish the 4 reply words, the skip count, the wait time and status before/after. Word 1 is the result, and 0 means OK.
- The status reading is consistent with kaiT2en: inbox bit 17 set = **empty**, outbox bit 16 = **full**. So 3a's `0x00020001` means the inbox is empty and the outbox is free.
- Error codes: `0xBA5E0010` outbox busy; `0xBA5E0011` reply timeout; `0xBA5E0012` flood; `0xBA5E0013` non-zero result.
- Build is /W4 /WX clean. It is signed with the same test cert, and the signatures now validate as **Valid** because the cert is trusted.
- Run with `tools\run3b.ps1` (elevated, no reboot needed). It updates the package, sets the gate to 1, restarts the device, prints the results and sets the gate back to 0.
- Caveat: while the gate is 1, every device start (including resume) re-sends the NOP. The script closes the gate right away.

## 16. Stage 3b result: PASS (2026-12-11 23:14, package oem78.inf)
- Before: inbox and outbox status were both 0x00020001 (inbox empty, outbox free).
- One NOP was sent. The reply came within the first poll (<1 ms), with **no unrelated messages skipped**.
  - W0 = `0x00010100`: endpoint 0, tag 1 (matches), byte 2 = 0x01 (likely the reply/ack opcode). Bit 15 (error) is clear.
  - **W1 = 0, so result OK.** W2 = 0. W3 = `0x00100100`, meaning unknown; record it for comparison with kaiT2en logs.
- After: both status registers read `0x00021101`. Bit 17 is still set (inbox empty) and bit 16 is clear (outbox free). Bits 8 and 12 are newly set; these are probably FIFO read/write pointer or counter fields that advanced with one message each way. This is unexplained but benign-looking. Check after the next reboot whether they reset.
- The gate was closed again (EnableNop = 0). The device has problem code 0. The SEP answered its control channel from Windows.
- Nothing persistent was changed. No DMA has been registered yet.
- **Next, stage 3c, is the first step that can't be undone within a boot.** It allocates two 16 KiB contiguous buffers below 2^44, sends SET_OOL_IN/OUT (control messages 2 and 3), and from then on the driver must stay loaded until reboot (no unload, no device disable).

## 17. Stage 3c driver built (v0.3.3.0), NOT run
- New gate `EnableOol` (the INF forces it to 0). When it is 1:
  1. Send the NOP first, and continue only if the NOP result is 0 (kaiT2en's precondition).
  2. Create a KMDF DMA enabler (ScatterGather64) and two 16 KiB common buffers, 4 KiB aligned and zeroed. Each must sit below 2^44; otherwise it aborts before posting anything.
  3. Send SET_OOL_IN (opcode 2, tag 1), then SET_OOL_OUT (opcode 3, tag 2). The message format follows kaiT2en: `w0 = ep0 | tag<<8 | op<<16 | 7<<24`, `w1 = addr>>12`, `w2 = 0x4000`. Each must be accepted (reply result 0) before the next.
  4. As soon as SET_OOL_IN is **posted** (even if its result is unknown), the driver calls `WdfDeviceSetStaticStopRemove(FALSE)`. PnP stop and remove are then refused, so the buffers are never freed while SEP may use them. Disabling or updating the driver then needs a reboot. This mirrors kaiT2en's `__module_get`.
- Published values: the buffer logical addresses, per-opcode codes and reply words, OolPinned and OolResult.
- Run: `tools\run3c.ps1` (elevated). It updates the package (gates are 0, so passive), sets EnableOol to 1, restarts the device, prints the results and sets the gate back to 0.
- Open questions:
  - Sleep/resume: does SEP keep the registration across S3/modern standby? Avoid sleeping the machine until this is tested.
  - The new bits 8 and 12 seen in the 3b status registers.
- Build is /W4 /WX clean, signed, and the signatures validate as Valid.

## 18. Stage 3c result: PASS (2026-12-11 23:17, package oem79.inf). REBOOT REQUIRED before any driver change
- The pre-check NOP returned result 0.
- OOL IN is at logical `0x1_0D7C9000` and OOL OUT at `0x2_1C7FC000`. Both are 16 KiB, 4 KiB aligned and far below 2^44.
- SET_OOL_IN reply: W0 `0x07010100` (ep 0, tag 1, ack 0x01, target ep 7), **W1 = 0 (accepted)**.
- SET_OOL_OUT reply: W0 `0x07010200` (ep 0, tag 2, ack, ep 7), **W1 = 0 (accepted)**.
- OolPinned = 1, so PnP stop/remove is refused until reboot. The device has problem code 0. The gate is back to 0.
- **Status bits explained**: bits 8–11 and 12–15 behave like message counters (sent and received, 4 bits each).
  - After 3b they were 1/1 (`0x..11..`).
  - They survived the device restart (they are hardware state, not per driver load).
  - After 3c they are 4/4 (`0x00024401`): 1 NOP + 1 earlier NOP + 2 control messages = 4 each way.
  - Bit 17 still shows the inbox empty and bit 16 the outbox free. So the earlier unexplained bits were benign counters (inference; check whether they reset after a reboot).
- **Do not sleep/hibernate** until resume behavior is tested. Do not disable or update the 1802 driver without rebooting.
- With the transport now proven (MMIO mailbox, control channel, DMA registration for AKS endpoint 7), Windows has reached the same transport point as kaiT2en `t2sep register_ool=1`.
- Next, stage 3d: one read-only AKS request over endpoint 7 using the OOL buffers. This needs the AKS v1/v2 header formats (Osaul4ik `akstore.c`, t2touch `t2_aks_*`) checked against 24P6005. The first candidate is the **AKS capabilities query** (kaiT2en `probe_capabilities`, "read-only").

## 19. Stage 3d driver built (v0.3.4.0), NOT run
- New gate `EnableAks` (the INF forces it to 0). When it is 1, the driver does NOP, then OOL registration, then **one AKS GET_CAPABILITIES (op 0x4d)** on endpoint 7. That is the request kaiT2en documents as read-only.
- Request (0x5c bytes in OOL IN):
  - `u32 0x48`
  - AKS header: digest[16], version 1, usec_time, flags 0, clock_id 0, platform[0x20] = 0
  - body: `u32 result 0, u64 selector 1, u32 blob 0`
- Digest: the first 16 bytes of SHA-256 over header[16..] plus the body (kernel BCrypt).
- Mailbox: `w0 = 7 | 0x4d<<8 | 1<<16`, `w1 = 0x5c<<16`. The reply must match ep 7, op 0x4d and byte2 = 1. The reply length is `w1>>16`.
- Reply checks: length ≥ 0x5c, header size 0x48, version 1, **digest verified**, status 0. Then it publishes the u64 capabilities. Both OOL buffers are zeroed afterwards.
- AKS-layout risk on 24P6005: the layout was taken from kaiT2en (firmware unknown). A mismatch shows up as an error code (`0xBA5E0031`–`0034`). The request makes no state change in any case.
- Run flow (the device is pinned by 3c in the current boot):
  1. `tools\stage3d-install.ps1` (elevated) stages the package.
  2. Reboot. The new driver loads passive.
  3. `tools\run3d.ps1` (elevated). It first prints the passive boot state, which also checks whether the counters reset. It refuses if the device is already pinned. Then it sets the gate, restarts the device, prints the results and closes the gate.
- Build is /W4 /WX clean, signed and Valid.
- 23:20: v0.3.4.0 staged as **oem81.inf**. pnputil reported a reboot was needed, as expected because 3c pinned the device. After rebooting, run `tools\run3d.ps1` elevated.

## 20. Stage 3d result: PASS. First AKS exchange from Windows (boot 23:20:50, run 23:22:56, oem81.inf)
- **The counters did NOT reset across the Windows reboot.** After boot the status was still `0x00024401` (4/4). The T2/SEP keeps running through a warm host reboot; it is not reset.
  - Consequence: the OOL addresses registered in the previous boot stayed registered with SEP while Windows freed and reused that memory, until this boot's driver re-registered. SEP shouldn't DMA without a request, but this is a real hazard window for any future service. **Always re-register at the earliest point in boot, before anything else touches the SEP.**
  - Also, SEP **accepted re-registration with new addresses**, so registration is replaceable, not one-time.
- NOP result 0. OOL registration result 0 (pinned).
- AKS GET_CAPABILITIES:
  - Reply W0 `0x0001CD07`: ep 7, op byte `0xCD` = 0x4d with bit 7 set (the reply flag), byte2 = 1.
  - W1 `0x005C0000`, so the reply length is 0x5c.
  - The header size is 0x48 and the version 1. **The SHA-256 digest verified.** AKS status is 0.
  - **Capabilities = `0x0000000000000002`.**
- Status after: `0x00028801`, i.e. 8/8 messages (NOP, IN, OUT, AKS, plus the previous 4).
- Gate closed. Problem code 0. Device pinned until the next reboot.
- **Conclusion for step 3**: Windows now has a working, integrity-checked AKS request path to the SEP on bridgeOS 24P6005. The kaiT2en AKS v1 framing matches this firmware.
- Remaining stage 3e (one transient ACM context create/destroy on endpoint 10) and step 4 (identity create) need the t2touch AKS/ACM layouts, especially create v4 vs v5. Step 4 is the first **persistent** SEP change.

## 21. Stage 3e driver built (v0.3.5.0), NOT run
- New gate `EnableAcm` (the INF forces it to 0). When it is 1, it runs the whole 3d sequence, then:
  1. Allocates a **second OOL pair for ACM endpoint 10** and registers it with control tags 3 and 4 (t2touch `register_acm`).
  2. **Creates one tracked context**: request `"DRCS" 24 00 00 01 | u32 501` (12 bytes). The mailbox is `w0 = 10 | 1<<8 | len<<16`; the reply matches ep 10 with byte1 = 1, and its length is `w0>>16`. The expected reply is 21 bytes: context[16] | u32 payload | flag(0/1).
  3. **Always deletes it** if any context came back: `"DRCS" 02 00 00 01 | context[16]`, expecting a 0-byte reply. This is t2touch's `lifecycle_test`.
- It publishes codes, lengths, response info, payload and flag, plus whether the context was non-zero. **The context bytes themselves are never written out.** Buffers are zeroed afterwards.
- User ID 501 is t2touch's default Apple user ID. Whether an ACM context is valid for a uid that has no macOS account is one thing this test reveals.
- Risk: the ACM context is transient and SEP-runtime only. Worst case, a leaked context lives until the next T2 reset, and the T2 does **not** reset on a host reboot (see 3d), so a full power-off is needed.
- Run flow is the same as 3d: run `tools\stage3e-install.ps1` elevated, reboot, then run `tools\run3e.ps1` elevated.
- Build is /W4 /WX clean, signed and Valid.
- 23:25: v0.3.5.0 staged as **oem82.inf**; reboot pending. Then run `tools\run3e.ps1` elevated.

## 22. Stage 3e result: PASS. STEP 3 COMPLETE (boot 23:27:25, run 23:29:48, oem82.inf)
- Boot state was passive with the counters at 8/8 (again no reset on host reboot).
- NOP, AKS OOL and AKS capabilities (=0x2, digest OK) all passed again.
- ACM OOL pair (ep 10, tags 3/4): both accepted.
- **ACM create (tracking, uid 501)**: code 0, **21-byte reply**, info 0. The context is non-zero, **payload 0x00009C28**, flag 0. The shape matches t2touch exactly, so SEP issues ACM contexts for uid 501 on a Mac that has never run macOS.
- **ACM delete**: code 0, 0-byte reply, info 0. **The context was cleaned up.**
- Status after is `0x00020001`. The counters wrapped from 8/8 by +8 to 0/0, which confirms they are **4-bit** sent/received counters.
- Gate closed. Problem code 0. Pinned until reboot.

### Step 3 summary
From Windows 10 on MacBookPro15,2 with bridgeOS 24P6005, with test signing on and no macOS, we now have:
- the T2 NCM link via inbox UsbNcm;
- BiometricKit read-only queries (capacity 5, 0 identities);
- a SEP mailbox driver with the control channel, AKS and ACM DMA registration;
- an integrity-checked AKS query;
- a full transient ACM context lifecycle.

Every primitive the native-enrollment path needs is reachable, and no persistent SEP state has been changed yet.

### Step 4 needs its own detailed plan before any code
Step 4 is the Linux-owned identity creation (AKS selector 0x76) and the **first persistent SEP mutation**.
- Qualify the **create body version (v4 vs v5)** for 24P6005. The references give v5 for 23P6068 and v4 for 23P2048, and 24P6005 is newer than both.
- Define the persistence of the saved keybag plus the 16-byte creation input (t2touch `IDENTITY_PERSISTENCE.md`), DPAPI-protected on Windows.
- Recovery: t2touch could not restore fingers after a cold reset, so define the rollback and the "fresh enrollment" path first.
- Move from the registry-gate probe driver to a proper transport with an IOCTL allow-list and a SYSTEM-only service, because identity creation needs the multi-step AKS+ACM transaction with journaling, which can't sensibly run inside PrepareHardware.

## 23. Step 4 plan: Windows-owned SEP identity, first enrollment, persistence. PLAN ONLY
Sources: t2-platform-research `docs/sep/{aks-identity-and-authorization, aks-create-v4-j214k, fingerprint-lifecycle}.md` (MIT) and t2touch `src/t2_aks_*`, `t2_acm_*`, `t2_enrollment_*` (GPL-2.0).

### What step 4 must achieve
There are three separate persistent layers:
- **A. AKS identity.** It is created once and is the first persistent SEP change. Its outputs:
  - a live handle;
  - the **saved keybag** (export, op 0x02);
  - the **16-byte ACM external reference** used as the creation input. This is a bearer secret that the SEP cannot give back.
- **B. Activation each boot.** Load the keybag (0x03), verify its UUID (0x06), then bind the alias (0x0d). Next create an ACM input context with the saved 16 bytes as type-5 data and externalize it, then create the policy target. Then authorize with 0x21 (option 0x100), transition with 0x18, and tear down.
- **C. Biometric state.** Enroll via BridgeXPC (start 0x03, continue 0x0e, cancel 0x0c) and build the host **Catacomb** (user, master, BioLockout). Restore it each boot (0x40 master, then user, then BioLockout).

If A's keybag or 16-byte secret is lost, that identity can't be reactivated. If C is lost, the fingerprints are lost (t2touch: "recovery could not restore fingers after a cold reset; fresh enrollment worked").

### Architecture change (required before 4b)
The registry-gated probe can't run multi-step, journaled transactions. Replace it with:
1. **`T2SepTransport.sys` (KMDF).**
   - It registers OOL for AKS and ACM **as the very first thing at boot**. This closes the stale-address window found in 3d.
   - It pins itself and exposes one device interface with SDDL `SY` only.
   - IOCTLs form an **allow-list of exact request shapes** (port t2touch's `t2_aks_*_allowed` / `t2_acm_command_allowed`). It has no raw channel.
   - Allowed AKS ops: caps, config, device state, primary-identity read (0x51 sub 0), create (0x01), export (0x02), load (0x03), UUID (0x06), alias bind (0x0d), verify (0x21), transition (0x18). Allowed ACM ops: create/delete/externalize/identity-secret/policy.
   - Separate kill-switch registry values per mutating op, default off.
2. **`T2TouchIdService` (C++, LocalSystem).** It owns the AKS/ACM sessions, the BridgeXPC client (port the C# probe logic), the transaction journal and persistence. It is the only client of the transport.
3. **Storage**: `%ProgramData%\OpenBootCamp\TouchID\`, ACL SYSTEM-only.
   - The keybag plus the 16-byte secret go in **one atomically written file**, DPAPI machine-scope with entropy. Write it as temp file, then flush, then ReplaceFile.
   - Journals: intent, sent, response, committed.
   - Catacomb generations.
   - Off-box backup: export an encrypted bundle for the user to keep (a USB stick), because DPAPI dies with a Windows reinstall.

### Sub-steps, each a separate go/no-go
| | Action | Persistent SEP change? |
|---|---|---|
| **4a** | Transport + service, read-only: AKS config/device-state, **primary identity read (expect status -3 = absent)**, BiometricKit 0x42/0x51/0x3c inventory for uid 501 | no |
| **4b** | Qualify the create layout for 24P6005 (below) | no |
| **4c** | **Create identity**: journal intent, generate account UUID, ACM context, then create (0x01), export (0x02), and atomically persist keybag+secret, then verify with a primary read | **YES (irreversible)** |
| **4d** | Reboot, then activation (B) from the persisted files alone. Verify the primary identity again. Then repeat after a **full power-off** (T2 reset) | no |
| **4e** | First enrollment through the service CLI: duplicate check, then capture loop, terminal result, Catacomb build and commit, then reconcile (0x51 shows 1 identity) | **YES** |
| **4f** | Restore after reboot and after power-off, then a positive and a negative match | no |
| **4g** | Delete that finger, then reconcile to empty, then re-enroll | YES |
| then | Step 5: WBF engine/sensor/storage adapters on top of the service; Windows Hello enroll/verify/delete | |

### 4b: qualifying the create body on bridgeOS 24P6005 (the crux)
- Known: v5 on 23P6068 (88-byte minimal body) and v4 on 23P2048 (76 bytes). On 23P2048, a v5 request is **rejected by the codec before creation** (status −13).
- 24P6005 is newer than both, so v5 (or a later version) is likely. We can't assume it.
- Options:
  1. **Static check (recommended)**: get the public bridgeOS 24P6005 restore image from Apple's update catalog. Extract the SEP `sks` app locally, apply the research's method (`docs/method/sep-artifacts.md`), and confirm the op-1 codec's version check and field order. Firmware is analyzed locally only and never redistributed. This needs your OK because it involves downloading Apple firmware.
  2. **Empirical**: send the **v5** minimal body first. If the codec rejects it (−13), the research's codec-ordering evidence says no creation happened; then analyze before trying anything else. Never send v4 to firmware that may decode v5, since the decoder behavior for a too-short body there is unknown.
  3. Combine them: do 1, then 2 with the statically confirmed layout.
- Abort rules: any status other than the analyzed −13/−3/0 stops everything. **Never retry a create** after an ambiguous result (timeout after posting). Reconcile with a primary read first.

### Risks specific to step 4
- **An orphaned identity** (created, but keybag or secret not persisted) is unrecoverable for that identity. Mitigate by persisting the export before anything else, using the journal, and checking free disk space beforehand.
- **Stuck state needing a T2 restore**: unlikely from these ops, but the fallback (Apple Configurator from another Mac) is the same as before.
- **Dual-boot**: not applicable on this Mac (no macOS). For OpenBootCamp users, the installer must refuse native mode when APFS/HFS+ is present (t2touch's rule).
- **uid 501**: must match what BiometricKit uses for enrollment. Confirm with 4a inventory (0x42 for 501).

### Decisions for you
1. Approve building the **transport + service** (4a, read-only)?
2. For 4b: allow downloading bridgeOS 24P6005 from Apple's catalog for **local static analysis** (option 1)?
3. Accept that **4c is irreversible** and that losing the saved files later means re-creating or replacing the identity (t2touch has a replacement path, `t2_aks_identity_replacement.py`, which is also unproven on this firmware)?

Effort: transport + service + 4a is about 3–5 days of code. 4b depends on the analysis. 4c–4g is about a week, plus reboots and power cycles at each stage.

## 24. Step 4a built (T2SepTransport v0.4.1.0 + t2sepctl), NOT installed or run

- `driver\T2SepTransport\` (GPL-2.0-only KMDF, /W4 /WX clean, test-signed). Replaces T2SepProbe on `PCI\VEN_106B&DEV_1802`.
  - Gate `EnableTransport` (INF default 0). When 1, at device start: NOP -> AKS OOL (tags 1/2) -> pin -> GET_CAPABILITIES v1 -> header version = 2 if caps >= 2 (t2touch rule; this box reported caps 0x2, so later ops use the 0x50 v2 header with calendar seconds). Reply envelope check follows t2touch (v1 accepts 0x48 or 0x50 header; v2 only 0x50) plus digest check.
  - `\\.\T2SepTransport`, SDDL SY+BA, exclusive open, sequential queue (serializes mailbox).
  - IOCTL allow-list, exact shapes only: 0x4d caps, 0x51 primary identity, 0x19 device state and 0x23 configuration (negative special alias only). No create/load/unlock/delete/ACM reachable.
- `tools\t2sepctl\t2sepctl.exe`: `info | caps | primary | state <alias> | config <alias>`. Prints status words and lengths only, never bodies.
- `tools\stage4a-install.ps1` (pnputil add+install; takes over next boot) then `tools\run4a.ps1` after reboot (gate 1, restart device, info/caps/primary, gate back to 0).
- Expected: InitCode 0, HeaderVersion 2, primary -> result -3 (absent). New risk: first ever v2-header exchange on this box; failure shows as CapsCode/transport 0xBA5E0053 (envelope) or a SEP status, with no state change.
- BiometricKit read-only queries (0x42/0x51/0x3c) stay in T2BioProbe for now; the C++ service is deferred until 4c needs journaling.

## 25. Step 4a staged (2026-12-11 23:39, package oem83.inf). REBOOT REQUIRED, then tools\run4a.ps1 elevated

## 26. Step 4a result: PASS with one open question (boot 23:41:40, run 23:43, oem83.inf)

- Bring-up: NOP 0, OOL in/out 0, pinned, caps (v1) status 0, caps 0x2 -> HeaderVersion 2, InitCode 0. Status 0x00024401. ProblemCode 0.
- IOCTL path works: `info` ready=1; `caps` via IOCTL again 0x2, digest OK.
- `primary` (0x51, v2 header): mailbox reply status byte = **-3**, no body. t2touch expects "absent" as a *successful* reply whose 8-byte body holds -3. Here -3 came as the mailbox status instead. Most likely the same meaning (no primary identity) reported on the other path, but unproven. Side effect: no v2 reply envelope was parsed yet, so v2 envelope + digest handling is still untested.
- Next read-only check to settle both: retry 0x51 with the v1 header (one-line driver change), and/or query 0x19 device state for a special alias, which should return a v2 body.

## 27. Step 4a.2 built (T2SepTransport v0.4.2.0), NOT installed
- IOCTL request `Reserved[0] = 1` forces the v1 AKS header (still allow-list only). `t2sepctl -v1 <cmd>`.
- `tools\run4a2.ps1`: bring-up, then primary (v2), primary (v1), state -10, config -10. All read-only. Stage with `stage4a-install.ps1` (same INF path), reboot, run.
- Staged 2026-12-11 as oem84.inf. REBOOT REQUIRED, then tools\run4a2.ps1 elevated.

## 28. Step 4a.2 result (boot 23:46:39, run 23:48, oem84.inf)
- Bring-up identical to 4a (InitCode 0, caps 0x2, HeaderVersion 2, ProblemCode 0). Boot status 0x00026601: counters again carried over from the previous boot.
- primary v2: mailbox status -3. primary **v1**: also -3, so the header version is not the cause. state -10 and config -10: -3.
- Meaning: t2touch's `t2-aks-tool.c` (copy-keybag-uuid, op 0x06) treats a *mailbox* status of -3 as `present=false`. So -3 on the mailbox is AKS "not found": no primary identity (0x51), no keybag behind alias -10 (0x19/0x23). Consistent with a SEP that has never had a Windows/Linux identity. Treat 0x51 "absent" as confirmed by two independent paths (body -3 in t2touch's expectation, mailbox -3 here).
- Still untested: a *successful* v2-header reply (envelope 0x50 + digest). The first success-path v2 reply will come in 4c/4d; the driver already rejects malformed ones with 0xBA5E0053/54 and no state change.
- STEP 4a COMPLETE. Next is 4b (confirm the identity-create codec for 24P6005), which needs the user's decision on downloading the public bridgeOS image for local static analysis.

## 29. Step 4b: bridgeOS 24P6005 SEP firmware is ENCRYPTED. Static analysis blocked.
- (Details of the firmware inspection are omitted from the public notebook. No Apple firmware or firmware-derived data is included in this repository.)
## 30. Step 4c built (T2SepTransport v0.4.3.0 + t2sepctl provision). User approved irreversible create (2026-12-12): test machine, no data, has another Mac + Apple Configurator for DFU restore.

Sources re-read (t2touch, GPL-2.0-only; re-implemented, not copied): `linux_native/IDENTITY_PERSISTENCE.md`, `IDENTITY_RECONCILIATION.md`, `XART_IDENTITY.md`, `src/t2_aks_identity_create.py`, `t2_acm_protocol.py`, `t2_acm_device.py`, `t2_aks_provisioning_transport.py`.

Key facts that shaped 4c:
- t2touch's provisioning transport accepts **mailbox status -3** from 0x51 as "absent" (`mailbox-status:-3`); the SEP loader treats storage status -3 as a valid empty list. Our 4a/4a.2 result therefore meets their precondition. Their wiped machine instead *timed out* on 0x51 (xART durable storage unavailable); ours answers immediately, so durable storage looks available here.
- Create v5 body (88 bytes): `u32 5 | u64 session | u32 0x4100 | i32 -1 | blob(ACM external form 16) | blob() | blob(account uuid 16) | blob() | u64 6 | u64 0 | blob()`. Requires AKS header v2 (we negotiated v2). Response: `u32 5 | i32 live_handle | blob(OTI+KEK)`; failure is the mailbox status byte.
- The reloadable object is a SEPARATE op 0x02 export (`u32 1 | u64 session | i32 handle | blob()` -> `u32 1 | blob(saved keybag)`), which must not be retried.
- item1 = ACM context externalized after: create-tracking 0x24 (uid) -> set type-5 data 0x28 -> externalize 0x13. With flags 6 the SEP feeds the **raw 16-byte external form** into the KDF, so those 16 bytes are the activation secret and MUST be saved with the keybag (t2touch learned this the hard way: D137 discarded it and the identity became unusable).

Driver (one fixed kernel transaction, `T2SEP_IOCTL_PROVISION`, gate `EnableProvision`, also registers ACM OOL tags 3/4):
1. 0x51 twice with the create session; both must be absent (mailbox -3 or body -3) else abort, nothing sent.
2. ACM 0x24 (uid 501, expect 21 bytes) -> 0x28 type-5 32-byte random secret -> 0x13 externalize (each must reply len 0, info 0).
3. External form copied to the result BEFORE create; one-shot flag set; create v5 sent ONCE with a 30 s timeout. Request OOL wiped right after the reply; KEK bytes wiped in kernel, only their length returned.
4. Export once (30 s), saved keybag copied out (<=16000).
5. 0x06 UUID of the live bag; 0x05 unload; ACM context always deleted.
Never retries; ambiguous outcomes are reported (codes 0xBA5E0060..66).

Client `t2sepctl provision --i-accept-irreversible`:
- `C:\ProgramData\OpenBootCamp\TouchID`, protected DACL SYSTEM + Administrators.
- Refuses forever if `provision-journal.txt` exists.
- Write-ahead: DPAPI(machine) type-5 secret + INTENT line (session, account uuid) flushed before the IOCTL.
- After: `activation-secret.dpapi` (16-byte external form) and `user.kb.dpapi` written first, then RESULT line (codes, lengths, sha256 of keybag, sha256/128 of activation secret, bag UUID). Secrets never printed.
- `t2sepctl preview-create` prints the 88-byte layout; verified against t2touch's v5 codec offsets.
- Known limit: DPAPI machine scope is lost on a Windows reinstall (acceptable on this test machine; off-box backup comes later).

Run: `tools\stage4a-install.ps1` (same INF path) -> reboot -> `tools\run4c.ps1` elevated.
- Staged 2026-12-12 as oem85.inf (pnputil did not print 'reboot needed', but the device is pinned until reboot, so the new driver only takes over after one). Then tools\run4c.ps1 elevated.

## 31. Step 4c result: IDENTITY CREATED (boot 02:34:31, create 2026-12-12T10:36:14Z, oem85.inf). FIRST PERMANENT SEP CHANGE.
- Bring-up: InitCode 0, caps 0x2, HeaderVersion 2, ACM OOL 0, ProvisionArmed 1, ProblemCode 0.
- Pre-check 0x51 (session 1): mailbox -3. In-transaction absence: 1,1 (mailbox -3 both).
- ACM create/secret/externalize: 0; ACM delete: 0.
- **Create v5: transport 0, SEP status 0, body 176 bytes, live handle 1, OTI+KEK 162 bytes.** 162 matches t2touch's D137 observation exactly, which is strong evidence the v5 format is right on 24P6005. This is also the first success-path **v2 reply envelope**: digest verified.
- **Export: status 0, saved keybag 1540 bytes**, sha256 `<digest>...77636e`.
- 0x06 live bag UUID valid: `<keybag-uuid>` (keybag UUID; distinct from the account UUID `55060c11-8bb6-444c-aa3e-436fc59be7bc`, as expected).
- Unload ok. Session `<digest>`.
- Saved (DPAPI machine, SYSTEM+BA folder): `activation-secret.dpapi` (16-byte external form; sha256/128 `<digest>...089d99`), `user.kb.dpapi`, `identity-secret.dpapi`, `provision-journal.txt`.
- **Open question:** 0x51 primary read afterwards still returns mailbox -3. Most likely the new identity is durable but not flagged *primary* (record flag 0x10; 0x51 has separate mutating suboperations 1/2, and t2touch never documents a post-create primary read). Not evidence of failure, and it must NOT trigger another create. Persistence is proven only by 4d.
- Next: 4d = after a reboot (and later a full power-off), load `user.kb` with op 0x03, confirm 0x06 returns the same bag UUID, unload with 0x05. Needs a new fixed driver transaction; read-only with respect to durable state.

## 32. Step 4d built (T2SepTransport v0.4.4.0 + t2sepctl reload), NOT run
- New fixed transaction `T2SEP_IOCTL_RELOAD`, gate `EnableReload` (default 0): op 0x03 load (`u32 0 | u64 1 | blob(keybag)` -> `u32 0 | u32 handle`, shape from t2touch `t2_aks_load_keybag_request_allowed`/`_response_valid`), 0x06 UUID, a read-only 0x51 while loaded (informational), 0x05 unload. 30 s load timeout. A further load in the same boot is refused unless the previous unload was confirmed. No create, export, unlock or delete is reachable.
- `t2sepctl reload` decrypts `user.kb.dpapi`, compares the returned UUID with the journal's BAG-UUID, appends a RELOAD line to the journal.
- `tools\run4d.ps1 -Tag reboot` (after an ordinary reboot) and later `-Tag poweroff` (after a full shutdown + power-on). Stage with `stage4a-install.ps1`.
- Staged 2026-12-12 as oem86.inf. REBOOT, then tools\run4d.ps1 -Tag reboot (elevated); later a full power-off, then -Tag poweroff.

## 33. Step 4d result, ordinary reboot: PASS (boot 02:43:15, run 10:45:09Z, oem86.inf)
- Bring-up clean (InitCode 0, HeaderVersion 2, ProblemCode 0).
- Load 0x03: status 0, handle 1. 0x06 UUID `<keybag-uuid>` = creation BAG-UUID (match YES). Unload ok. Keybag sha256 unchanged.
- 0x51 primary: still mailbox -3 before, during and after the load. So "not primary" is stable and independent of the loaded bag; it does not block reloading.
- Caveat: a host reboot does NOT restart bridgeOS (mailbox counters carry over), so this proves the saved keybag is valid for this SEP session, not yet that it survives a T2 restart. The full power-off run (`run4d.ps1 -Tag poweroff`) is the real persistence test.

## 34. Step 4d result, full power-off: PASS (shutdown 02:45:54 "power off" event 1074, boot 02:47:59, run 10:50:45Z)
- Boot-state mailbox status 0x00020001 (counters at their initial value, unlike the ordinary-reboot boot's carried-over 0x00022201), consistent with bridgeOS having restarted. Caveat: the counters are 4-bit and have wrapped to this value before, so the evidence for a T2 restart is the Windows power-off event plus the 2-minute gap plus the reset counters, not the counters alone.
- Load: status 0, handle 1; UUID `<keybag-uuid>...614` match YES; unload ok; keybag sha256 unchanged.
- 0x51 primary remains -3 throughout.
- Conclusion: the Windows-saved keybag is accepted by the SEP after a T2 power cycle; identity creation (4c) and its persistence (4d) are done. What is NOT proven: that the SEP holds a durable class-10 record for this identity (0x51 only reports primary identities). Unlock (ACM login, op 0x18 path) is also not yet exercised; it belongs to 4e.
- STEP 4d COMPLETE. Next: plan 4e (unlock the loaded identity, BiometricKit Catacomb provisioning, first fingerprint enrollment).

## 35. Step 4e plan: unlock, Bridge preparation, first enrollment, Catacomb save. PLAN ONLY

Source: `t2touch-4e-extraction.md` (same folder; research-agent extraction of t2touch with file:line citations), spot-checked against `src/t2_aks_protocol.h`. **Correction to the extraction:** op 0x21 verify is **64 bytes** (`32 + 16 + 16`, validator at t2_aks_protocol.h:707), not 56. Verified exactly: 0x18 is 48 bytes (`u32 0 | u64 1 | i32 alias | u32 0 | u64 0x100 | u32 16 | INPUT[16]`, :185-205); alias = `-apple_uid` = **-501** (t2_aks_replacement_activation_operation.py:200). All layouts come from bridgeOS 23P6068: unverified on 24P6005.

### What 4e must do, in order
**A. Activate (unlock) the Windows identity** (D178/D179 variant, session 1, alias -501):
1. 0x03 load saved keybag -> handle; 0x06 twice -> UUID must equal `<keybag-uuid>...614`.
2. 0x0d bind: `u32 0 | u64 1 | u32 handle | i32 -501 | u32 0` (24 B).
3. Observe alias: 0x06(-501), 0x19(-501), 0x06(-501): expect "locked".
4. 0x23 configuration for -501 (body discarded). Must precede ACM.
5. INPUT context: ACM 0x24(uid 501) -> 0x28 type-5 = the 16-byte **activation secret** -> 0x13.
6. TARGET context: ACM 0x24(uid 501) -> 0x03 policy "TouchIdEnrollment" preflight=1 (expect unsatisfied, requirement type 1) -> 0x13.
7. 0x21 (64 B): `u32 1 | u64 1 | i32 load_handle | u32 16 | INPUT | u32 16 | TARGET | u64 0x100` -> 12 B, first u32 == 1.
8. Policy 0x03 on TARGET preflight=0 -> must be satisfied.
9. 0x18 (48 B) with INPUT as credential, alias -501 -> 20 B, first u32 0. **Once per handle.**
10. Read back 0x06/0x19/0x06: ready = 0x19 `sls` has none of 0x1,0x2,0x4,0x10,0x40,0x80.
11. Keep INPUT+TARGET live for enrollment; afterwards delete TARGET, then INPUT, then 0x05 unload (alias stays unlocked).

**B. Bridge preparation (BiometricKit, BridgeXPC).** Our probe's order is wrong: t2touch sends getBridgeVersion -> 0x01 -> 0x31(0xFFFFFFFF master) -> 0x31(501) -> **then** setClientVersion(2). Then the inventory set twice, results must be identical: 0x01, 0x51, 0x0f, 0x42, 0x41, 0x38, 0x3a, 0x3c, 0x27. Empty namespace = status 22 on 0x38/0x3a, only master in 0x3c.

**C. First enrollment (user touches the sensor ~10-15 times).** Mesa prep 0x53(=1), 0x02 reset(2), 0x35, 0x28 (+calibration 0x20 only if reported unloaded), 0x0c clear, 0x31(501), 0x3c/0x42(count 0), 0x43, 0x2e. Start 0x03 (wire ver 2, 68 B, carries TARGET). Events: 70 / 100-355 -> send 0x0e; 63/64 finger on/off; 74,78,85-88,93,98 prompts; 66/67/68 terminal; cancel 0x0c. Completion event 0xE3FF8003, but **confirm only via a stable double 0x42/0x51 read showing exactly one identity.**

**D. Catacomb save (host persistence of fingerprint state).** 0x3c twice (user dirty bit 0x04); for user then master: 0x3d prepare (ver 2) -> 0x3e complete -> blob; 0x3f confirm for the user immediately; commit host files; then 0x3f for the master; then 0x4a -> HRLB (BioLockout) blob. Persist: user + master Catacombs, HRLB, alongside keybag + activation secret (DPAPI, same folder).

### Windows design
- **Kernel (T2SepTransport v0.5):** two fixed transactions, gate `EnableActivate`:
  - `ACTIVATE`: does A1-A10 exactly, keeps INPUT, TARGET and the handle live, and returns TARGET (16 B) to the caller, because enrollment start must carry it. Refuses a second 0x18 in the same boot.
  - `RELEASE`: deletes TARGET, then INPUT, then unloads.
  - Poison until reboot on any unexpected status, no retries.
- **User mode:** one C# .NET 4.8 tool (`T2TouchIdTool`, matches OpenBootCamp's stack). It reuses the probe's BridgeXPC/RemoteXPC code and calls the driver through DeviceIoControl, so ACTIVATE, the Bridge connection and enrollment share one process and one TARGET lifetime. The C `t2sepctl` stays as the low-level tool.
- **Journal:** every mutating step is written ahead to `provision-journal.txt`; Catacomb blobs are DPAPI-protected and committed before the master 0x3f.

### Sub-steps (each needs your OK, stage -> reboot -> run)
| Step | What | Mutates? |
|---|---|---|
| 4e-1 | ACTIVATE + read-back + RELEASE (no BiometricKit) | Alias lock state, until the T2 restarts. Non-retryable within one boot |
| 4e-2 | Corrected Bridge pre-client order + double inventory, read-only | 0x31 admission of user 501 (t2touch treats it as safe before the first enrollment) |
| 4e-3 | 4e-1 + 4e-2 + Mesa prep + enrollment of one finger + double 0x42/0x51 | **Yes: first fingerprint** |
| 4e-4 | Catacomb save (0x3d/0x3e/0x3f, 0x4a) + host commit | **Yes: 0x3f confirms have no inverse** |
Then 4f: per-boot restore (0x40 master/user, 0x4b HRLB) after a cold power cycle, plus a match and non-match test.

### Risks
- **Format drift on 24P6005.** Every layout here is from 23P6068. The 4c result (162-byte KEK matching D137) is encouraging, but not proof for 0x21/0x18/Mesa.
- **-5 on 0x21/0x18.** It means the credential compare failed: wrong context, alias used as the target, or the same reference used twice. It can't be retried in that boot; it needs a power cycle.
- **Warm bridgeOS.** An ordinary Windows reboot does not restart the T2 (4d showed carried-over counters). Saved Catacombs may refuse to load "warm", so restore tests need a full power-off.
- **Partial enrollment or Catacomb save.** The fingerprint could exist on the SEP while the host files are missing. The journal and the ordering (commit before the master 0x3f) limit this; worst case is the DFU restore the user already accepted.
- **No macOS reference on this machine.** Nothing to compare against, but also nothing to break.

Effort: kernel ACTIVATE/RELEASE + 4e-1: about 1 day. C# tool with Bridge order + 4e-2: about 1-2 days. Enrollment + Catacomb (4e-3/4e-4): 2-3 days, with power cycles.

## 36. Step 4e-1 built (T2SepTransport v0.5.0.0 + t2sepctl activate), NOT staged
- New IOCTLs `ACTIVATE` (0x805) and `RELEASE` (0x806), gate `EnableActivate` (default 0). The ACM mailbox is now also registered when only this gate is set; `ActivateArmed` is published.
- ACTIVATE runs once per boot (`ActivateAttempted` is never cleared). It is refused while a bag may still be loaded. In order:
  1. 0x03 load.
  2. 0x06(handle) twice; both must equal the journal BAG-UUID.
  3. 0x0d bind, then 0x06/0x19/0x06 on alias -501. `sls` is parsed from the DER and the raw dictionary (up to 512 B) is returned.
  4. Stop unless `sls` contains only 0x1/0x10 (locked, before first unlock). If it is already ready, only unload.
  5. 0x23 configuration.
  6. INPUT: ACM 0x24(501), 0x28 type-5 = activation secret, 0x13.
  7. TARGET: ACM 0x24(501), policy "TouchIdEnrollment" preflight=1 (must be result 0 with requirement type 1), 0x13.
  8. 0x21 (64 B) must return 12 B with first word 1.
  9. Policy preflight=0 must be satisfied.
  10. 0x18 (48 B) must return 20 B with first word 0.
  11. Read-back: `sls` has none of 0x1/0x2/0x4/0x10/0x40/0x80 and the alias UUIDs match.
- **Failure path:** any failure deletes TARGET, then INPUT, then unloads immediately. On success the driver keeps all three live until RELEASE (needed later by enrollment), and ReleaseHardware releases them as a best effort.
- **Client:** `t2sepctl activate` writes an ACTIVATE-INTENT line first, then the ACTIVATE result, then calls RELEASE and logs it. It prints the first 64 bytes of each state dictionary as hex. The activation secret and context IDs are never printed.
- **Script:** `tools\run4e1.ps1`. Run it after a FULL power-off. It aborts before activating unless InitCode 0, HeaderVersion 2 and ActivateArmed 1. Afterwards it reads `state -501` and closes the gates.
- **What "success" proves:** the Windows identity can be unlocked without macOS. The unlock lasts until the T2 restarts and creates no fingerprint state.
- **If it fails:** 0x21/0x18 cannot be retried until the next T2 power cycle. A -5 means the credential compare failed (see the extraction's status list).
- Staged 2026-12-12 as oem87.inf. FULL power-off (Shut down, wait ~10 s, power on), then tools\run4e1.ps1 (elevated).

## 37. Step 4e-1 result: PASS — Windows identity unlocked without macOS (power-off 03:11:23, boot 03:12:55, run 11:14:39Z, oem87.inf)
- Cold T2: boot mailbox status 0x00020001. Bring-up: InitCode 0, HeaderVersion 2, AcmOolCode 0, ActivateArmed 1.
- Before load: alias -501 state 0x19 = mailbox -3 (absent, as expected before bind).
- Load: status 0, handle 1. UUID matched on both reads. Bind: 0.
- Observation 0: alias UUID reads OK and matched, state dictionary 120 B, **sls = 0x1** (DEVICE_LOCKED only; BEFORE_FIRST_UNLOCK was not set).
- 0x23 configuration: status 0, 127-byte blob (discarded).
- ACM: INPUT and TARGET created. Preflight result 0 with requirement type 1, as expected.
- 0x21 verify: status 0, 12 B, first word 1.
- Policy: satisfied (1).
- 0x18 transition: status 0, 20 B, first word 0.
- Observation 1: UUIDs matched, **sls = 0x0** (ready). Dictionary 121 B.
- RELEASE: target delete 0, input delete 0, unload 0.
- After release, 0x19(-501) still answers (status 0, 121 B), so the alias stays loaded and unlocked after the handle unload, matching t2touch.
- 0x51 primary is still -3.
- DER check: the key is encoded as UTF8String `0c 03 "sls"` with value `02 01 xx`, so the kernel scanner is correct on 24P6005.
- **Conclusion:** the full D178/D179 activation sequence works unchanged on bridgeOS 24P6005. The 64-byte 0x21 is correct (the extraction's 56 was wrong). STEP 4e-1 COMPLETE.
- **Next:** 4e-2. Fix the BiometricKit pre-client order (0x01, 0x31 master, 0x31 501, then setClientVersion 2), then take a double inventory. It needs the alias unlocked first, so it should run in the same boot as an activation, which means a combined driver plus a user-mode tool.

## 38. Step 4e-2 built (T2TouchIdTool inventory), NOT run. No driver change: oem87 (v0.5.0.0) is used as installed
- `tools\T2TouchIdTool\T2TouchIdTool.cs`: GPL-2.0-only, C# 5, built with the inbox .NET 4 csc (`build.cmd`, `/warnaserror`) and test-signed. It reuses our own probe's BPlist/BridgeXPC/RSD code and finds the NCM interface automatically.
- **Order (per t2touch `t2_bridge_connection.py` / `t2_bridge_inventory.py`):**
  1. HELO, then getBridgeVersion.
  2. 0x01 (ver 1, no data, capacity 4), up to 3 tries until a 4-byte answer.
  3. 0x31 with u32 0xFFFFFFFF, then 0x31 with u32 501 (capacity 0, must return status 0).
  4. setClientVersion(min(bridge version, 2)).
  5. Inventory twice: 0x01, 0x51, 0x0F, 0x42(uid), 0x41(uid), 0x38(uid), 0x3A(uid), 0x3C, 0x27(uid).
  6. Driver ACTIVATE, then the inventory twice again, then RELEASE (in a finally block).
- **Journal:** lines go to `provision-journal.txt` (INVENTORY-INTENT, PRECLIENT..., INVENTORY-BEFORE/AFTER, ACTIVATE, RELEASE, SERVICE-EVENTS).
  - Identity lists are logged as record counts only.
  - Catacomb UUID and hash are logged as lengths only.
  - Catacomb state (0x3C) is logged as its first 48 bytes in hex.
- **Struct offsets** (request 16044 B, result 1132 B, release 24 B, IOCTLs 0x22E014/0x22E018) were checked against the C header with a compiled offsetof dump.
- **Mutation:** 0x31 "performNoCatacombCommand" selects empty master and user components for this bkremoted session. t2touch treats it as safe while the user has no identities (D206 warns about using it on a user who has some). The activation unlock lasts until the T2 restarts.
- **Run:** full power-off, then `tools\run4e2.ps1` (elevated).
- **Expected on an empty namespace:**
  - protocol 2;
  - 0 global and 0 user records;
  - max 5;
  - status 22 on 0x38/0x3A;
  - 0x3C showing only the master record;
  - both snapshots identical.

## 39. Step 4e-2 result: PASS with one open question (power-off 03:21:19, boot 03:23:30, run 11:25:40Z)
- **Connection:** BiometricKit on port 49235, bridge version 3, BridgeXPC 39. getBridgeVersion was accepted.
- **Pre-client 0x01:** status 0xE00002C2 (kIOReturnBadArgument) with a 4-byte output of 0. That is the same status the 2c probe saw, so it is NOT caused by the old order. t2touch tolerates a non-zero status here (`allow_nonzero`) and treats a successful, well-formed 0x51 as the proof of protocol v2.
- **0x31 master and 0x31 user 501:** both status 0, no output, no events. setClientVersion(2) returned [0].
- **Inventory:** identical across all four snapshots (two before the unlock, two after).
  - global 0 records, user 0 records, max 5, **free 3** (per-user limit).
  - 0x38 Catacomb UUID: status 0, 16 B; 0x3A hash: status 0, 33 B. These are NOT status 22: after 0x31 the empty components exist in this bkremoted session.
  - 0x3C state (16 B) = `{uid 0xFFFFFFFF, state 3}`, `{uid 501, state 7}`: master loaded, user loaded plus dirty bit 0x04 (the fresh empty component, not yet saved).
  - **0x27 SKS lock state for 501 = 0x15** (DEVICE_LOCKED | BIO_LOCKOUT | BEFORE_FIRST_UNLOCK), **unchanged after the AKS alias -501 went 0x1 -> 0x0**. No SKS state event (0xE3FF800A) arrived.
- **ACTIVATE:** identical to 4e-1 (sls 0x1 -> 0x0), RELEASE all 0. Afterwards the alias stays unlocked.
- **Open question for 4e-3:** bkremoted's SKS view of user 501 does not reflect the AKS unlock. Possibilities:
  - (a) the SKS state is updated only through an event/notification path we didn't trigger;
  - (b) BIO_LOCKOUT stays set until a BioLockout (HRLB) record exists, which normally comes only after the first enrollment's Catacomb save;
  - (c) SKS state for a never-enrolled user isn't meaningful.
  t2touch's Mesa preparation does not gate on the 0x27 value. Its enrollment start (0x03) is authorised by the policy-1007 TARGET context, so 4e-3 will reveal whether 0x15 blocks enrollment. The enroll start status would show that before any template is created.
- STEP 4e-2 COMPLETE.

## 40. Step 4e-3 built (T2SepTransport v0.5.1.0 + T2TouchIdTool enroll), NOT staged
- **Driver v0.5.1.0:**
  - ACTIVATE now returns the live TARGET context (16 B) at the end of the result (result size 1148). It is used only as the enrollment-start credential.
  - If the alias is already ready (warm T2), ACTIVATE still builds INPUT/TARGET and runs 0x21 plus the policy check, but skips 0x23 and never sends 0x18 again. This matches t2touch's retained-ready path.
  - Nothing else changed.
- **`T2TouchIdTool enroll`**, per t2touch `t2_mesa_enrollment_preparation.py`, `t2_enrollment_protocol.py` and `t2_enrollment_bridge.py`:
  1. Pre-client, then a stable double inventory. Refuses if user 501 already has records.
  2. ACTIVATE.
  3. Mesa preparation:
     - 0x53 must be 1.
     - 0x02 reset (ver 1, value 2), up to 3 tries.
     - 0x35 (12 B).
     - 0x28 (23 B; calibration flag at byte 22).
     - If not calibrated: bridge [11] or [5], then 0x20 with value 3 or 2.
     - 0x0C, then 0x31(501).
     - 0x28/0x3C (user state & 3 == 3), then 0x42 must be 0.
     - 0x28/0x3C again, unchanged.
     - 0x43 [3:] == 1,1,1,1 and 0x2E [:3] == 1,1,1.
  4. **Start:** 0x03 wire ver 2, 68 B (`0, 501, mode 0, 16, TARGET, 0x00 x16, group 0x00 x20`).
  5. **Event loop:** [9, 0xE3FF8000, bytes(<QIIQ> header + payload)].
     - Status 63/64 and the retry prompts are printed.
     - 70 and 100-355 send 0x0E (ver 1). Progress is (s-100)*100/255.
     - 66/67/68 end the loop.
     - The result event 0xE3FF8003 is only a witness.
     - Statistics, SKS and recovery events are logged and ignored.
     - Anything unmapped freezes the loop and triggers a cancel (0x0C).
     - Esc cancels.
     - Timeouts: 90 s idle, 6 min total.
  6. **Confirmation:** exactly one 0x42 record for 501, with a matching built-in 0x51 record, stable over two reads. Only a SHA-256/64 fingerprint of the record is logged.
  7. RELEASE (in a finally block, with a cancel first if the enrollment was still active).
- **No Catacomb save.** The new template lives only in the SEP until the T2 restarts. A full power-off before 4e-4 discards it, which also serves as the rollback.
- **Run:** stage, full power-off, then `tools\run4e3.ps1`. It runs interactively in the elevated window and prompts for finger touches.
- Staged 2026-12-12 as oem88.inf. FULL power-off, then tools\run4e3.ps1 (elevated, interactive).

## 41. Step 4e-3 result: PASS — first fingerprint enrolled from Windows (power-off 03:31:24, boot 03:35:16, run 11:36:52Z-11:37:22Z, oem88.inf)
- **Pre-client and inventory:** same as 4e-2 (sks 0x15, user 0 records, free 3).
- **ACTIVATE:** same as 4e-1 (sls 0x1 -> 0x0), Live=1, TARGET handed to the tool.
- **Mesa:**
  - ready 1 and reset 0;
  - daemon info: components 5, capacity 20, **calibrated 1**, so no calibration load was needed;
  - Catacomb state master 3, user 7;
  - 0 identities;
  - system and user policy both 1.
- **Start:** 0x03 v2 returned status 0. Wire v2 and the 68-byte layout are correct on 24P6005.
- **Events:**
  - Right after the start, 29 sensor-recovery events (0xE3FF8009) with ordinal 17 arrived (sensor warm-up). They were ignored, as t2touch does.
  - Then touch cycles: 63, a progress status, 74 then 64. Progress went 23, 47, 69, 94, 96%.
  - Then several 86s (small coverage), followed by 3 SKS events (uid 0, state 0), then 355 (100%) and the result event.
  - Every progress or 70 status got a 0x0E continue.
  - About 6 good touches in about 24 s.
- **Result event 0xE3FF8003:** v2, 56-byte payload, **uid field 0** (not 501). As t2touch notes for some builds, the event's owner is not authoritative and is treated as a witness only.
- **Confirmation:** passed on two stable reads. User 501 has exactly one 0x42 record, and it matches one built-in 0x51 record (identity sha256/64 `<digest>`).
- **Inventory after:**
  - global 1, user 1, free 2;
  - Catacomb state: **master 7, user 7** (both dirty, unsaved);
  - **sks 0x208** (UNLOCK_TOKEN_PRESENT | APPLE_PAY_TOKEN_PRESENT bits). The earlier 0x15 (locked, biolockout, BFU) cleared once a template existed, which answers the 4e-2 open question: 0x15 does not block enrollment.
- **Release:** all 0. The alias stays unlocked.
- **NOT persisted.** The template exists only in the SEP until the T2 restarts. Step 4e-4 (Catacomb save) must run in this same T2 session. An ordinary reboot keeps the T2 running, but sleep is untested and a power-off discards the template.
- STEP 4e-3 COMPLETE.

## 42. Step 4e-4 built (T2TouchIdTool save), NOT run. No driver change, no reboot needed
- **Order** (t2touch `t2_enrollment_persistence_operation.py` / `t2_enrollment_finalizer.py` / `t2-touchid-manage.py` sync):
  - Batch 1:
    1. user 501: 0x3D prepare (ver 2, descriptor `<II16s>` = 501, 0, zero UUID, cap 4) -> length; 0x3E complete (ver 2, cap = length) -> secure blob.
    2. Stage it, then **0x3F confirm (user, early)**.
    3. Master (0xFFFFFFFF): prepare and complete, then stage.
    4. **Host commit** (both renamed into place).
    5. **0x3F confirm (master, final)**.
  - Batch 2: 0x4A (ver 1, cap 0x1000), then an `HRLB` blob, staged and committed.
- **Host files:** `user_000001f5.cat.dpapi`, `master.cat.dpapi`, `biolockout.cat.dpapi` (raw SEP secure blobs, DPAPI machine scope). t2touch wraps them in macOS archive encodings, but its restore loads only `secure_data` via 0x40 (`t2_native_state_restore.py:126-131, 368, 389`), so the raw blobs are what 4f needs.
- **Pre-client for an existing user:** 0x01 and setClientVersion only, **no 0x31** (D206).
- **Guards before anything is sent:**
  - none of the three files exists yet;
  - the live identity's sha256/64 equals the journal's confirmed enrollment (`<digest>`);
  - two identical 0x3C reads showing exactly {master, user 501}, both loaded (&3 == 3), with the user dirty (0x04).
- **Read-back:** 0x3C twice must be clean (no 0x04 on either), loaded, identical, and the identity unchanged.
- **Run:** `tools\run4e4.ps1`, elevated, in the same T2 session as 4e-3. No driver gates are needed.

## 43. Step 4e-4 result: PARTIAL — user saved and confirmed, master prepare refused (11:40:34Z, same T2 session as 4e-3)
- **Pre-checks passed:** identity sha256/64 `<digest>` matched, Catacomb state master=0x7, 501=0x7 (both loaded and dirty).
- **User 501:**
  - 0x3D v2 was accepted; 0x3E v2 returned a 12,965-byte secure blob, sha256 `<sha256>`.
  - It was staged as `user_000001f5.cat.dpapi.staged` (13,190 bytes). **0x3F confirm: status 0 (irreversible, done).**
- **Master:** 0x3D v2 (descriptor 0xFFFFFFFF, 0, zero UUID) returned **status 6** with a 4-byte output. The tool stopped. Nothing was committed, and the master was neither confirmed nor its BioLockout exported.
- **t2touch reference:** it does not document status 6. Its recovery path for this exact case (user early-confirmed, master pending) resumes at the next component on a fresh connection, but only after a fresh state read shows the user clean and the master still dirty (`enrollment_research/README.md` around line 158).
- **Hypotheses to test, read-only first:**
  - (a) The user confirm changed the master state (e.g. it is no longer dirty), so prepare has nothing to export.
  - (b) A per-connection or one-transaction-at-a-time rule.
  - (c) The master component descriptor or wire version differs on 24P6005.
- **Next:** a read-only `T2TouchIdTool status` (`tools\runstatus.ps1`): 0x01, setClientVersion, 0x3C twice, the identity check and the inventory. No 0x31, no writes.
- **The fingerprint still exists only in the SEP. Do not power off.** The staged user blob is kept on disk.

## 44. Status read (11:41:56Z) and save-resume built
- **Read-only status, on a fresh connection with no 0x31:**
  - Catacomb state is **master=0x7, 501=0x3**, stable across two reads. The user is now clean and the master still dirty.
  - The identity is still `<digest>`.
  - Inventory: 1 user and 1 global record, free 2, sks 0x208, no events.
- **What this settles:**
  - This is exactly t2touch's resumable early-confirm state. Hypothesis (a) is ruled out.
  - The master descriptor equals t2touch's `CatacombComponent.master()` (0xFFFFFFFF, 0, zero UUID, `<II16s>`), so (c) is unlikely.
  - Leading hypothesis (b): the master prepare was sent the same millisecond the user confirm returned, on the same connection.
- **`T2TouchIdTool save-resume`** (`tools\run4e4b.ps1`):
  - **Guards:**
    - the journal shows the user export and its status-0 confirm;
    - the staged user file decrypts to the journalled sha256 (`<digest>...`);
    - the master and BioLockout files are absent;
    - on a fresh connection (no 0x31), the identity matches and the state is exactly {501 0x3, master 0x7} twice.
  - **Then:**
    1. master 0x3D/0x3E, one attempt; a refusal stops with nothing changed;
    2. stage the master;
    3. commit the user and master;
    4. **0x3F master (irreversible)**;
    5. 0x4A HRLB, then commit it;
    6. read back: both 0x3, identity unchanged.

## 45. save-resume (11:43:25Z): master prepare refused again, status 6, on a fresh connection
- All guards passed: the staged user blob matched the journal, the identity matched, and the state was {501 0x3, master 0x7} on two stable reads.
- **Master 0x3D v2 again returned status 6 (4-byte output). Nothing else was sent.** No commit, no master confirm, no 0x4A. The state is unchanged from section 44.
- Timing and the per-connection hypothesis are ruled out.
- **New leading hypothesis:** the master component depends on a system/device keybag that does not exist on a never-macOS Mac. AKS alias -10 read absent (-3) in 4a.2, and BiometricKit status 6 may be errno ENXIO.
- A research agent is checking t2touch and the platform research; output goes to `master-catacomb-status6.md`.
- **If the T2 powers off now:**
  - the enrolled template and both dirty/confirmed states are lost (the SEP Catacomb state is per-session);
  - the staged user blob stays on disk;
  - re-enrollment would be needed;
  - no DFU is expected, since the AKS identity and keybag are unaffected.

## 46. Research on master status 6 (`master-catacomb-status6.md`)
- t2touch documents **no meaning for status 6** and no master-specific keybag. Alias -10 is never tied to the Catacomb.
- Our save order, wire version 2 and 24-byte master descriptor match t2touch's working save. Their recovery path even saved a dirty master on its own with the same shape. Format is therefore unlikely to be the cause.
- t2touch's stated prerequisites for the first save include **provisioned xART/gigalocker storage** and a committed identity reconciled with the primary inventory. On every documented working run, macOS had provisioned xART first. No run on a never-macOS or DFU-restored Mac is documented.
- **Two things separate us from every working run:** xART/gigalocker provisioning is unproven here, and 0x51 still answers "absent" after create.
- **Leading hypothesis (inference, not documented):** the master Catacomb's secure state needs SEP storage backed by xART. On Macs, the xART backing store is an APFS volume on the internal SSD that macOS serves to the SEP. On this never-macOS Mac, nothing serves it.
- **Consequences:**
  - Restore needs a saved master: it loads the master with 0x40 and requires state 3 before the user.
  - Recreating the master with 0x31 and loading the user on top is documented as failing.
  - So without a master save, the enrollment cannot survive a T2 power cycle.
- **Open design question:** does Windows have to provide the xART storage service that macOS normally provides (SEP xART endpoint plus a backing store), or can xART be provisioned some other way, such as a one-time macOS install that is then removed? Either would need its own research step before any more device commands.

## 47. Local xART check (read-only, no T2 commands)
- The internal SSD (APPLE SSD AP0256, 233.8 GB, GPT) holds only Windows partitions: ESP 300 MB, MSR 16 MB, NTFS C: 238,507 MB, WinRE 546 MB.
- **There is no APFS container (no APFS GPT type) and therefore no xART volume.** On a Mac that had macOS, the xART role volume would be in the APFS container.
- The 2c RSD list (30 services) recorded no xART-named RemoteXPC service. On Intel the SEP's xART requests are expected to reach the host through the SEP mailbox (macOS AppleSEPXART), not RemoteXPC. The agent is checking this; see `xart-research.md`.

## 48. xART research (`xart-research.md`): the "missing xART" hypothesis is weakened
- **Where xART lives (t2touch, documented on 16,1 / bridgeOS 23P6068):** an APFS `xART` volume (role 0x100, 10 MiB) on the **T2's own embedded NAND**, not on the host SSD. It holds the gigalocker `<HOST-UUID>.gl`. bridgeOS is the xART **master**; x86 macOS is only a slave (endpoint 16, erase/fetch). The master traffic crosses neither PCI 1802 nor RemoteXPC. Our empty host SSD (section 47) therefore says nothing about xART.
- **It is created only by an erasing restore** (`newfs_apfs -o role=x`, then `seputil --gigalocker-init`). A Revive or software update does not create it. Our DFU erase restore probably created it (inference).
- **0x51 evidence:** on a T2 *without* xART, t2touch saw 0x51 **time out**. -3 needs a completed storage read that found no primary record. **Our immediate -3 suggests xART is present and working.** The open question becomes why create left no primary record (state 1 + flag 0x10). That is a separate, non-blocking issue: unlock and enrollment work.
- **Option A (Windows serves xART) is not viable:** the master role is inside the T2, and x86 endpoint 16 reaches an unrelated SEP loop.
- **Save order:** we already confirm the user before preparing the master, as macOS and t2touch do, so order is not the cause.
- **Remaining candidate (inference):** bridgeOS keeps per-OS xART namespaces keyed by the boot volume-group/partition UUID, published by `multiboot` (selector 0x28). On a Windows-only Mac nothing may have published one, which could block the master. This is not testable without `multiboot`, which stays forbidden.
- **Next, read-only:** BiometricKit **76 `IsXARTAvailable`** (no input, 1-byte output, per KaiT2en `proto.rs:72`) and **0x50 group Catacomb state** (ver 1, value 0, cap 10 records). Both are reads in t2touch. If xART reads available and there are no groups, xART is ruled out and the master status 6 needs another explanation.

## 49. Read-only xART check (11:56:09Z): xART is AVAILABLE, so it is ruled out
- `status` now also sends BiometricKit 76 (ver 1, value 0, cap 1) and 0x50 (ver 1, value 0, cap 280).
- **76 IsXARTAvailable: status 0, 1 byte = 0x01 (available).**
- **0x50 group Catacombs: status 0, 0 records** (no groups).
- Unchanged: master 0x7 / 501 0x3 stable, identity `<digest>`, inventory as in section 44.
- **Conclusion:** neither xART availability nor groups explains the master prepare status 6.
- **Leading remaining hypothesis (inference):** the master Catacomb is not tied to a user, so the SEP may seal it with a **system/device keybag class** instead of user 501's keybag. On this Mac the system alias -10 has no keybag (AKS 0x19 for -10 returned -3 in 4a.2). The user Catacomb, sealed under -501, saved fine. On every t2touch machine macOS (factory or later) had created a system keybag. This is not yet documented anywhere.
- **Next (research only, no device commands):**
  - Check whether any reference documents alias -10 / system keybag state on t2touch machines, especially the never-macOS MacBookAir9,1 and MacBookPro16,2 reports.
  - Check whether AKS has a host-callable op to create or load a system/device bag.
  - Check what macOS's boot does with it (`AppleKeyStore` system bag load at boot, `/private/var/db/SystemKey`, etc.).

## 50. System-keybag research (`system-keybag-research.md`)
- **Premise corrected:** in t2touch's AKS model, alias -10 is just UID 10's alias (UIDs 10 and up map to -UID), so our 0x19(-10) = -3 means "no bag for UID 10", not "no system bag". The device/system bag is **handle 0** (Apple's `device_keybag_handle`). Nobody has queried handle 0 on a T2.
- No reference identifies what seals either Catacomb blob. Only the user archive carries a keybag UUID; the master archive has none. The biometric SEP app `sbio` is an xART client.
- SKS 0x208 = UnlockTokenPresent + ApplePayTokenPresent, with CatacombCorrupted clear, so the user side is healthy. Status 6 is still undocumented.
- MacBookPro16,2 (bridgeOS 23P2048) persisted across a restart, so it saved a master. Whether that Mac ever had macOS is unknown.
- **Proposed read-only probes:**
  - BiometricKit 0x38 / 0x3A (Catacomb UUID/hash) and 0x27 (SKS) for uid 0xFFFFFFFF and 501.
  - AKS 0x06 / 0x19 / 0x23 on -501 as a baseline, then on handle 0, -4 and -1. Those handles were never sent by t2touch: read-only, but untested.

## 51. Probe 1 (12:02:21Z, read-only BiometricKit, ver 1 value 0, 4-byte uid in)
| uid | 0x38 Catacomb UUID | 0x3A Catacomb hash | 0x27 SKS |
|---|---|---|---|
| master 0xFFFFFFFF | **status 22 (0x16)**, 16 B, byte0 0 | **status 22**, 33 B, byte0 0 (absent) | **0x15** = DeviceLocked + BioLockout + BeforeFirstUnlock |
| user 501 | status 0, 16 B | status 0, byte0 1 (present) | 0x208 = UnlockToken + ApplePayToken |
- **The master has no Catacomb generation on the SEP side** (t2touch: status 22 with zeros means no Catacomb), **and its SKS state is locked, before first unlock.** The user 501 SKS is unlocked.
- **Interpretation (inference):** the master's secure storage is tied to a lock domain that has never been unlocked. The user domain unlocked through our -501 keybag; the master domain did not. This fits the device/system-bag hypothesis (handle 0 absent or locked), and fits master prepare returning status 6 because there is nothing unlocked to seal with.
- **Next discriminator:** probe 2, the AKS reads on handle 0 / -4 / -1 (0x06, 0x19, 0x23). This needs a new read-only driver IOCTL, then staging and an ordinary restart (the T2 stays warm, so the enrollment survives).

## 52. Step 4e-5 built (keybag probe), NOT staged
- **Driver v0.5.2.0** (info 0x0005020F, INF DriverVer 0.5.2.0): adds the gate `EnableProbe` (INF default 0).
  - With it set, the allow-list also accepts exactly: 0x06 (16 B: 0, session 1, handle), 0x23 (16 B, same shape) and 0x19 (24 B: 1, session 1, handle, 0, 0), only for handles **-501, 0, -4, -1**. All three are read-only queries.
  - Nothing else changed. Built with MSBuild Release x64; the .sys and .cat are test-signed (Valid).
- **t2sepctl:**
  - New `probe` command: for each handle, 0x06 (prints the bag UUID), 0x19 (prints only `sls`; the blob is not printed) and 0x23 (blob length only).
  - Built with /W4 /WX and signed.
- **Scripts:**
  - `tools\stage4e5-install.ps1` runs pnputil /add-driver /install.
  - `tools\run4e5.ps1`, after an ordinary restart: sets EnableTransport=1 and EnableProbe=1 with the other gates at 0, restarts the device, runs info and probe, closes the gates, then runs `T2TouchIdTool status`.
- **An ordinary restart keeps the T2 warm,** so the enrollment and the master 0x7 / user 0x3 state should survive. The status read at the end verifies that.
- **Staged 12:07Z as oem89.inf** (reboot needed). Next: ordinary Restart, then run4e5.ps1 elevated.

## 53. Step 4e-5 result (17:16Z, after an ordinary restart; driver oem89 v0.5.2.0): inconclusive
- Bring-up OK (InitCode 0, header v2).
- **Every probe returned SEP status -3 (absent), including the -501 baseline:** 0x06, 0x19 and 0x23 on handles -501, 0, -4 and -1. No transport errors.
- Gates were closed afterwards.
- **BiometricKit after the restart:**
  - Enrollment survived: identity `<digest>`, catacomb master 0x7 / 501 0x3, xART 1, no groups.
  - The master 0x38/0x3A are still absent (22), and the master SKS is still 0x15.
  - **User 501 SKS is now 0x10 (BeforeFirstUnlock)** instead of 0x208. The Windows restart (host reset, driver bring-up) dropped the loaded/unlocked -501 bag, though the T2 kept the Mesa state.
- **Interpretation:** -3 on -501 means "no bag loaded under that alias right now", so -3 on handle 0 / -4 / -1 cannot be read as "no system bag exists". The baseline is invalid without a loaded bag.
- **Proposed 4e-5b:** one boot running `activate` (load the keybag, bind -501, verify/unlock, release, which leaves the alias unlocked) followed immediately by `probe`. -501 should then answer, giving a valid comparison for handle 0. This needs EnableActivate + EnableProbe together, with no driver change.

## 54. Step 4e-5b result (20:37Z, warm T2, ordinary restart): valid comparison
- **Activate:** code 0, step 12. Load handle 1, UUID match, bind 0, sls 0x1 -> 0x0, preflight 0/type 1, verify first 1, policy 1, transition 0. Release all 0.
- **Probe:**
  - **-501: 0x06 status 0, UUID <keybag-uuid>; 0x19 status 0, sls 0x0 (unlocked); 0x23 status 0, 127 bytes.**
  - **Handle 0, -4 and -1: SEP -3 (absent) on all three ops.**
- **Conclusion (documented by our own probe):** while our bag is loaded and unlocked, there is **no device/system bag on handle 0** (nor -4 or -1). This is consistent with the never-unlocked master SKS 0x15 and the master prepare status 6. It is still correlation, not proof that the master Catacomb needs handle 0.
- **BiometricKit:**
  - Enrollment intact: master 0x7 / 501 0x3, identity `<digest>`.
  - User SKS is now **0x228** (0x208 + bit 0x20, unnamed in t2touch's table) after the unlock.
  - Master SKS is unchanged at 0x15.
- **Next question:** how a device bag on handle 0 is normally created and loaded. On macOS it is AppleKeyStore at boot, from a system keybag file. Whether a host can create or load one through endpoint 7, and what the load request looks like, is unknown. Research only; creating a device bag would be a new irreversible-class action.

## 55. User research + verified t2touch issues (#17, #29, #34, read 2026-12-12)
- **#17 (open):** MacBookPro16,3, 24P6005, Linux-only, macOS removed.
  - The user Catacomb prepare, complete and confirm succeeded; the **master.cat prepare failed** (logged as transport-error / outcome-unknown, no status number).
  - **The same signature was reported on a MacBookPro15,2** (ksajan, Nov 13/14).
  - The original reporter **later succeeded**: a full shutdown with a 10 s power-button hold, patched recovery that closed the failed attempt as no-change, then a **second enrollment** that saved and survived a reboot.
  - The maintainer says the master.cat question is still open (undiagnosed). Support is moving to fprintd/libfprint.
- **#29:** MacBookPro16,2, **24P6005**, never macOS, t2touch `5934b05`. Persistence after reboot **and shutdown PASS**. So a master save does work on 24P6005 without macOS installed. Whether it had macOS earlier in its life is unknown.
- **#34:** MacBookPro15,2, failed earlier, at AKS create (not relevant to the master).
- **Assessment:**
  - The system-keybag hypothesis is weakened. Linux-only machines on the same bridgeOS saved a master, and #17's fix came from a fresh attempt after a cold T2 restart, not from macOS.
  - The master failure looks first-attempt/state-dependent and is shared with Linux (15,2 and 16,3), cause unknown.
  - Our status 6 is a real BiometricKit reply status (Bridge reply, not host-translated), which is more specific than t2touch's "unclassified".
- **Candidate test (4e-6):**
  - Full shutdown (T2 cold), cold boot, activate, re-enroll, then save in the same T2 session, with the same guards.
  - Before it: move the staged user file aside into an archive folder (not delete).
  - Cost: this test enrollment is lost. Risk: the user component gets confirmed again with no master, the same as now.
- **Not doing:** posting to GitHub (needs the user's go-ahead and wording), or any keybag creation.

## 56. Findings shared publicly (user-authorized, posted as the author, 2026-12-12)
- t2touch #17 comment (MacBookPro15,2, master prepare status 6, state table): https://github.com/macintog/t2touch/issues/17#issuecomment-7659634028
- t2touch #34 comment (identity create works on 15,2 / 24P6005): https://github.com/macintog/t2touch/issues/34#issuecomment-7659634328
- New issue on Osaul4ik/apple-t2-touchid-windows (GPL-2.0 Windows project that requires a macOS keybag; native enrollment and cold-boot unlock findings): https://github.com/Osaul4ik/apple-t2-touchid-windows/issues/6
- Drafts are in `posts/`. No secrets, bag UUIDs or digests were posted. No PR was opened: t2touch's maintainer closed outside PRs as superseded and is moving to fprintd, and our code is not ready to share.
- Promised follow-up on #17: post the 4e-6 cold-restart result.
- Ignored: a spam comment on Osaul4ik #5 that references an untrusted download.

## 57. Step 4e-6 plan: cold-restart re-enroll and save (mirrors t2touch #17's eventual success)
- **No code changes.** The tool's guards already fit:
  - enroll refuses if user 501 has identities, and sends 0x31 only on the empty path (D206);
  - save uses the last confirmed enrollment fingerprint and refuses if any target file exists.
- **Steps:**
  1. `prep4e6.ps1` (elevated): move `user_000001f5.cat.dpapi.staged` into `attempt1-20261212\` and journal it. Nothing is deleted.
  2. **Full power-off:** Shut down, then hold the power button for 10 s while off (SMC reset, as in #17). Boot Windows.
  3. `run4e3.ps1` (elevated, interactive): bring-up with the activate gate, enroll (touch prompts), confirm, release.
  4. `runstatus.ps1`: read-only master/user SKS, 0x38/0x3A and 0x3C after a fresh enrollment.
  5. `run4e4.ps1`: the full save (user prepare, complete, stage, confirm; then master prepare, complete, stage; host commit; master confirm; then 0x4A).
- **Outcomes:**
  - Master saves: then test 4f (cold restore).
  - Status 6 again: same state as now; report it on #17.
- **The only irreversible step** is the user 0x3F confirm again, which has the same consequence as before.
- **Prep done (20:55Z):** the staged user file was moved to `attempt1-20261212\` (13,190 B) and the journal was updated. Waiting for the full power-off and SMC hold.

## 58. Step 4e-6 result (20:58–20:59Z, cold T2 after Shut down plus a 10 s power-button hold): master prepare status 6 again
- **Cold boot:** boot status 0x00020001. Before load, 0x51 returned -3 and alias -501 returned -3.
- **Pre-client:** 0x31 for 0xFFFFFFFF and 501 both status 0. Inventory empty; ccState **master 0x3, 501 0x7** before enrollment; SKS 0x15.
- **Activate** code 0 (sls 0x1 -> 0x0). Mesa calibrated=0 (calibration source 3, 58,695 B, status 0).
- **Enrollment** reached 355. Confirmed identity `<digest>` (new). Release OK. The alias stays unlocked; 0x51 is still -3.
- **Status:** master 0x7 / 501 0x7. Master 0x38/0x3A status 22; master SKS **0x15**; user SKS 0x208.
- **Save:** user exported 15,932 B (sha256 <digest>...) and staged (16,150 B); **user 0x3F status 0**. **Master 0x3D: status 6, 4 B.** Stopped; nothing else was sent.
- **Conclusion:** reproducible across a full cold T2 restart. Unlike #17's reporter, a fresh attempt after an SMC-style reset did not help here. The master SKS domain is 0x15 both before and after enrollment.
- The state is the same as after attempt 1. The new staged user file is kept (attempt 2).
- Follow-up posted on t2touch #17: https://github.com/macintog/t2touch/issues/17#issuecomment-7659755186

## 59. Work session: services list and 4e-7 probes (21:00–21:03Z, same T2 session as 4e-6)
- **`T2TouchIdTool services`** (RSD handshake only) lists 30 services.
  - Log-related: `com.apple.sysdiagnose.remote` (+ `.trusted`), `com.apple.osanalytics.logTransfer`, `com.apple.recoverylogd.bridge`, `com.apple.corecaptured.remoteservice`.
  - **No live syslog/os_trace relay.** The request formats are undocumented, so this is not pursued without research.
- **4e-7** (no 0x31; state {501 0x3, master 0x7} verified twice):
  - **0x4A BioLockout export: status 6** (4096 bytes, zeros). Nothing was staged.
  - **Master 0x3D wire v1, 4-byte descriptor: status 6**, value 0.
  - The state is unchanged afterwards.
- **Conclusion:** status 6 covers **both non-user components** (master Catacomb and BioLockout), in either wire version. Only the per-user component works.
- This points at a device-level (uid 0xFFFFFFFF, SKS 0x15) domain that never unlocks, not at the master descriptor or format.
- **#29's success on 24P6005 means some state unlocks that domain on Linux-only machines.** We don't know what it is. Candidates: a prior macOS first-unlock that left device-level state on the T2, or a step that t2touch's flow does and ours does not.

## 60. Match test, per-boot unlock, Windows Hello plan (21:04–21:15Z)
- **BitLocker:** C: is Fully Encrypted, Protection On (resumed).
- **Match test 1** (KaiT2en-style header: flags 0, credential set 0xFFFFFFFF, plus raw records):
  - start status 0;
  - the touches produced status streams (63/64 plus 53, 55, 70, 72, 90, 91, 95);
  - **no 0xE3FF8002 result event**; every try timed out.
- **Match test 2** (t2touch match_init v1: flags 1 = unlock, uid 501, no selection):
  - start status 0, **no events at all** (not even finger-on) across 6 tries.
  - **Not working yet.** t2touch's match flow includes more steps (a retained bridgeOS transaction, `notify [12, ...]` release, presence, slot gating) that need offline study before more touch tests.
- **Per-boot unlock built:** `T2TouchIdTool unlock` (activate plus release, journaled as BOOT-UNLOCK).
  - `tools\install-bootunlock.ps1`: copies the signed exe to Program Files\OpenBootCamp\TouchID, sets gates EnableTransport=1 / EnableActivate=1 permanently, and registers the SYSTEM startup task "\OpenBootCamp\OpenBootCamp TouchID Unlock".
  - `tools\remove-bootunlock.ps1` undoes it.
  - **Install was blocked by the session's auto-mode permission check**, so it is not installed.
- **Windows Hello plan:** `windows-hello-plan.md`. Shortest path: reuse or upstream Osaul4ik's GPL-2.0 WBF layer, with our native unlock replacing their macOS-keybag bootstrap.
- **Boot unlock installed (21:19Z):** the exe is in Program Files (signature Valid), gates EnableTransport=1 and EnableActivate=1, and the task '\OpenBootCamp\OpenBootCamp TouchID Unlock' is Ready (SYSTEM, at startup + 20 s). Verify after the next restart: the journal should show a BOOT-UNLOCK line with code 0.
- **First reboot check (boot 15:11):**
  - The driver came up armed (InitCode 0, ActivateArmed 1), but the startup task **never fired** (Last Result 267011 = has not run).
  - A manual `schtasks /Run` returned 0 but left no journal line.
  - Running `T2TouchIdTool unlock` directly as admin worked (code 0, sls 0x1 -> 0x0, release OK).
- **Re-registered the task** with a boot trigger (+20 s) **and** a logon trigger, plus StartWhenAvailable. Enabled the Task Scheduler operational log for diagnosis. Re-test on the next restart.
- **Second reboot check (boot 15:17): PASS.**
  - The logon trigger ran `unlock` at 15:18:47 (code 0, sls 0x1 -> 0x0, release OK).
  - The boot trigger fired at 15:19:06 and got 0xBA5E0061 (one per boot), as designed.
  - Unlock now treats 0xBA5E0061 as success (exit 0). Rebuilt and reinstalled.
  - With the 20 s delay, the boot trigger fires after a fast sign-in; either trigger is sufficient.
