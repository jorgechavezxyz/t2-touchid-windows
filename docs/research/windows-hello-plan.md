# Windows Hello for T2 Touch ID: plan (2026-12-12)

## Goal
Windows Hello fingerprint sign-in backed by the T2's own matcher. Templates never leave the SEP, and Windows only learns "user 501's enrolled finger matched".

## Architecture options
Windows Biometric Framework (WBF) has three adapter types (sensor, engine, storage) plus a WBDI driver.

1. **Sensor adapter + engine adapter + storage adapter** (user-mode DLLs loaded by WbioSrvc):
   - **Sensor adapter:** no raw image path. Capture is "start the SEP match and wait for the result".
   - **Engine adapter:** "match-on-chip" style. It reports the SEP's verdict and maps the matched SEP identity to a WBF template GUID.
   - **Storage adapter:** stores only the mapping (SEP identity record to Windows SID + sub-factor). No biometric data.
2. **What Osaul4ik/apple-t2-touchid-windows does (GPL-2.0):** a UMDF2 WBDI sensor driver plus an engine adapter talking BridgeXPC. That proves Windows Hello accepts this "verdict-only" model on T2 hardware.
   - Reusing their WBF layer (license-compatible, GPL-2.0) and replacing their macOS-keybag bootstrap with our native unlock is the shortest path.
   - Collaborating upstream (their issue #6) could avoid a fork.

## Preconditions that are already met
- Native identity, keybag, per-boot unlock (BOOT-UNLOCK task, pending install) and enrollment.
- The match request format is known: t2touch match_init v1 is flags=1 (unlock), user ID, 60 reserved bytes; the result event is 0xE3FF8002 (`runmatch.ps1` test, 2026-12-12).

## Still blocked or open
- **Enrollment does not survive a full T2 power-off:** the master Catacomb prepare returns status 6 (report sections 43–59). Windows Hello would work only until a cold shutdown, after which re-enrollment is needed.
- **Enrollment from Windows Hello settings:** WBF enrollment calls would drive the SEP enroll flow (0x03), which is known.
- **Security review:**
  - WBF trust boundary: SYSTEM-only access to the driver and the DPAPI state.
  - Anti-replay: the verdict must come from a fresh BridgeXPC event on the T2 link, not a host-forgeable value.
  - ESS/VBS (Enhanced Sign-in Security) is unsupported on this hardware.

## Steps
1. Install the per-boot unlock task and verify after an ordinary restart and after a cold boot.
2. Read Osaul4ik's WBF adapters (`driver/T2TouchIdBio`, `T2TouchIdEngineAdapter`) for the interface contract, then decide between reuse/upstreaming and our own minimal adapters.
3. Prototype the engine adapter's verify path with the match command above.
4. Map enrollment to 0x03, with WBF sub-factor = finger index.
5. Signing: test-signed now. Production would need EV/attestation signing (OpenBootCamp release question).
