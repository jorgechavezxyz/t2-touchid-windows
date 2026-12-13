In case it helps triage: on another MacBookPro15,2, AKS identity create succeeded on bridgeOS 24P6005, from an independent Windows implementation (not t2touch code).

- MacBookPro15,2 (iBridge2,4), bridgeOS 24P6005. macOS was never installed; the T2 was erase-restored via DFU beforehand.
- Before create, `0x51` returned -3 (absent) twice, immediately, with no timeout.
- Create used v5 with flags 6 (internal storage). It returned a valid reply, and the keybag export, save, reload after a full power-off, and UUID match all worked.
- One oddity: `0x51` still returns -3 after a successful create.

I did not see the `0x01` status -13 you report. Here `0x01` (BiometricKit pre-client, a different layer) returns a non-zero status with a 4-byte output, which t2touch also accepts. If your -13 was from AKS op 0x01, that's a different command from what I ran, so I can't compare directly.
