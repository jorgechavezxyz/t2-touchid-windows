# T2 Touch ID on Windows: native research and tooling

Experimental research into **Touch ID on Intel Macs with the Apple T2 chip running Windows, with no macOS**. It includes a test-signed KMDF driver for the Secure Enclave mailbox, command-line tools, step scripts, and a full lab notebook of every probe and result.

> **Status: research, not a product.** Nothing here gives you Windows Hello sign-in yet. Read [Safety](#safety) before running anything. Several steps cannot be undone, and the worst case is a DFU restore of the T2 from another Mac.

Test machine: MacBookPro15,2 (iBridge2,4), bridgeOS 24P6005, Windows 10 22H2. macOS was never installed; the T2 was erase-restored via DFU.

## What works from Windows alone

| Capability | Status |
|---|---|
| SEP mailbox transport (PCI `106B:1802`, AKS endpoint 7, ACM endpoint 10) from a KMDF driver | Working |
| Native AppleKeyStore identity creation (create v5, flags 6) and keybag export | Working |
| Keybag reload and alias `-501` unlock after a full power-off (ACM-authorized) | Working |
| Automatic unlock at every Windows boot (SYSTEM scheduled task) | Working |
| BiometricKit over BridgeXPC (T2 NCM link, RemoteXPC service discovery) | Working |
| **Native fingerprint enrollment from Windows** | Working: the SEP confirms one new identity |
| Saving the per-user Catacomb (`0x3D`/`0x3E`/`0x3F`) | Working |
| Saving the **master** Catacomb and the BioLockout record | **Fails: BiometricKit status 6** |
| Fingerprint match verdict | **Open:** captures complete, but no verdict event yet |
| Windows Hello integration | Planned ([docs/research/windows-hello-plan.md](docs/research/windows-hello-plan.md)) |

## Key open problem

Everything tied to a specific user works. Everything **device-level** is refused:
- the master Catacomb prepare;
- the BioLockout export;
- (probably) the unlock-type match verdict.

On this machine the device-level SKS state (user `0xFFFFFFFF`) stays at **0x15** (DeviceLocked | BioLockout | BeforeFirstUnlock), while user 501 unlocks normally. No device keybag is present on handle 0. Linux-only T2 Macs running [t2touch](https://github.com/macintog/t2touch) can save the master on the same bridgeOS ([issue #29](https://github.com/macintog/t2touch/issues/29)), and the same failure is reported there ([issue #17](https://github.com/macintog/t2touch/issues/17)). What unlocks the device-level domain on those machines is unknown.

Full details, measurements and the reasoning are in the notebook, [docs/LAB-NOTEBOOK.md](docs/LAB-NOTEBOOK.md). Sections 43–60 cover the persistence investigation.

## Related research

Other T2 findings from Windows (Touch Bar without Test Mode, keyboard backlight, trackpad pressure and haptics, SMC and power) are in **[t2-mac-research](https://github.com/jorgechavezxyz/t2-mac-research)**.

## Layout

| Path | What |
|---|---|
| `driver/T2SepTransport/` | KMDF driver: SEP mailbox, AKS/ACM transport, a fixed allow-list, one-shot provisioning, reload, activate/release and probe paths behind registry gates (all off by default) |
| `driver/T2SepProbe/` | Earlier read-only mailbox probe driver (stage 3) |
| `driver/T2SmcBoot/` | KMDF driver: publishes the SEP boot state through the SMC, once per boot and only on request ([notes](docs/research/smc-boot-state.md)) |
| `tools/smcboot/` | Client for `T2SmcBoot`: dry run by default, `--send` to publish |
| `tools/t2sepctl/` | C client for the driver (`info`, `caps`, `primary`, `state`, `config`, `provision`, `reload`, `activate`, `probe`) |
| `tools/T2TouchIdTool/` | C# (.NET 4.8) BiometricKit/BridgeXPC tool (`inventory`, `enroll`, `save`, `save-resume`, `status`, `services`, `probe-master`, `match`, `unlock`) |
| `scripts/` | The exact PowerShell step scripts used for each experiment (`runNN.ps1`, `stageNN-install.ps1`), plus `install-bootunlock.ps1` / `remove-bootunlock.ps1` |
| `docs/LAB-NOTEBOOK.md` | Chronological record of every step, approval point, result and decision |
| `docs/research/` | Reference research notes (t2touch extraction, xART, system keybag, master status 6, Windows Hello plan) |
| `docs/posts/` | Text of the comments posted to upstream projects |

## Building

- **Driver:** Visual Studio 2022 + WDK 10.0.26100, `msbuild driver\T2SepTransport\T2SepTransport.vcxproj /p:Configuration=Release /p:Platform=x64`. Sign the `.sys` and `.cat` with **your own** test certificate. Requires test signing.
- **T2SmcBoot and smcboot:** `driver\T2SmcBoot\build.cmd <output folder>`. Sign it the same way.
- **t2sepctl:** `cl /W4 /WX /O2 /D_CRT_SECURE_NO_WARNINGS t2sepctl.c bcrypt.lib crypt32.lib advapi32.lib` from a VS x64 prompt.
- **T2TouchIdTool:** `tools\T2TouchIdTool\build.cmd` (inbox .NET Framework 4 `csc`).

State is kept in `C:\ProgramData\OpenBootCamp\TouchID` (ACL: SYSTEM + Administrators), protected with DPAPI machine scope. It is never part of this repository.

## Safety

- **Irreversible SEP operations exist here:**
  - identity creation (`t2sepctl provision`);
  - Catacomb confirms (`0x3F`), which have no inverse;
  - enrollment.
  
  Each is a separate, explicitly acknowledged step. Run them only on a test machine you can DFU-restore from another Mac with Apple Configurator.
- **Never** call `mobile_obliteration`, `restoreserviced` or `multiboot`. The tools don't.
- **Dual boot:** do not use this on a Mac that also runs macOS. t2touch [issue #16](https://github.com/macintog/t2touch/issues/16) documents macOS replacing keybags and Touch ID data. Our identity also uses Apple user ID 501, which collides with macOS's first user.
- **Test signing weakens Windows platform security.** BitLocker may ask for your recovery key after boot-configuration changes.
- No Apple firmware, keys, keybags, secrets, Catacomb blobs or device identifiers are in this repository. Measurements are recorded as statuses, lengths and redacted digests only.

## Credits and license

- Protocol knowledge comes from [macintog/t2touch](https://github.com/macintog/t2touch) and [macintog/t2-platform-research](https://github.com/macintog/t2-platform-research). Their code was **re-implemented, not copied**.
- `driver/T2SmcBoot` is the exception: it is **ported** from t2touch's patched Linux `applesmc` (GPL-2.0-only), via [nichols2124/TouchID-Linux](https://github.com/nichols2124/TouchID-Linux). Its copyright notices are in the source.
- Facts (not code) were cross-checked against KaiT2en (GPL-3.0-or-later) and [Osaul4ik/apple-t2-touchid-windows](https://github.com/Osaul4ik/apple-t2-touchid-windows).
- Licensed **GPL-2.0-only** (see `LICENSE`). Not affiliated with Apple or Microsoft.
