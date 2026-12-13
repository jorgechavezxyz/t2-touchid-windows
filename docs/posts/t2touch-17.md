Another MacBookPro15,2 data point for the `master.cat` prepare failure, from an independent Windows implementation (no t2touch code in use; same BridgeXPC / BiometricKit commands). Unlike the reports above, here the prepare gets a real BiometricKit reply status rather than a transport or unclassified error, which may help narrow this down.

**Machine:** MacBookPro15,2 (iBridge2,4), bridgeOS 24P6005, Windows 10 only. macOS has never been installed on this machine; the T2 was erase-restored via DFU before this work.

**Sequence that led to the failure (all on one warm T2 session):**
- Native AKS identity created (v5, flags 6; `0x51` read "absent" twice beforehand), keybag saved, reloaded after a full power-off, and alias -501 unlocked (`sls` 0x1 -> 0x0).
- Pre-client `0x01` (non-zero status with 4-byte output, accepted), `0x31` for 0xFFFFFFFF and 501, `setClientVersion` 2. Enrollment `0x03` v2 reached 355 and the result event; exactly one identity was confirmed in `0x42`/`0x51`.
- `0x3C` read twice: master 0x7, 501 0x7.
- User 501: `0x3D` v2 (24-byte descriptor 501/0/zero) OK, `0x3E` returned a 12,965-byte blob, staged on the host, `0x3F` returned status 0. `0x3C` then read master 0x7, 501 0x3.
- **Master `0x3D` v2 (descriptor 0xFFFFFFFF/0/zero UUID, output capacity 4) returned BiometricKit status 6 with a 4-byte output.** The first attempt came right after the user confirm on the same connection. A second attempt a minute later, on a fresh connection, after re-verifying the state {501 0x3, master 0x7}, gave the same status 6. Nothing was sent after either failure.

**Read-only state after the failure (stable across Windows restarts while the T2 stays warm):**

| Read | master (0xFFFFFFFF) | user 501 |
|---|---|---|
| `0x38` Catacomb UUID | status 22, zeros | status 0 |
| `0x3A` Catacomb hash | status 22, byte 0 = 0 | status 0, byte 0 = 1 |
| `0x27` SKS state | **0x15** (DeviceLocked, BioLockout, BeforeFirstUnlock) | 0x208 after unlock (0x228 after a later re-unlock; 0x10 after a Windows restart before re-unlock) |

- `76` IsXARTAvailable = 1. `0x50` group Catacombs: 0 records.
- **AKS, with -501 loaded and unlocked:** `0x06`, `0x19` and `0x23` on -501 return status 0 (`sls` 0). The same three reads on handle 0, -4 and -1 return -3. So no device/system bag is present on this T2.
- After create, `0x51` still answers -3 immediately (no timeout).
- The enrollment and the master 0x7 / user 0x3 state survived two ordinary host restarts, because the T2 stayed warm.

**What this rules in or out on this machine:**
- Not timing or connection state, since the failure repeats on a fresh connection.
- Not save order: the user is confirmed before the master prepare.
- Not descriptor shape or wire version, which match `CatacombComponent.master()`.
- Not xART availability, and not groups.
- The master's SKS domain never leaves BeforeFirstUnlock, and the master has no Catacomb generation at all, while the user side is unlocked and healthy.
- I don't know whether status 6 means "no unlocked domain to seal with". The missing handle-0 bag is the only measurable difference I've found, but #29 (MacBookPro16,2, 24P6005, no macOS) suggests a master save can work without macOS, so it may not be the cause.

**Next step:** a full cold T2 restart, then re-enrollment and a save in the same T2 session, mirroring how the original report here eventually succeeded. I'll post the result either way.

No keybag, secret, context or blob bytes are included above; only statuses, state words, lengths and the readable SKS bits.
