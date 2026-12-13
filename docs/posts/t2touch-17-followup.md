Follow-up, as promised: a cold-restart retry did **not** change the result on this MacBookPro15,2 (bridgeOS 24P6005, never had macOS).

**What I did:**
- Shut down, held the power button 10 s while off, and booted cold. The SEP mailbox boot status confirmed a T2 restart.
- Pre-client `0x31` for 0xFFFFFFFF and 501 both returned status 0. `0x3C` before enrollment read **master 0x3, 501 0x7**; master SKS 0x15.
- Unlocked -501, then ran a fresh enrollment to 355. Exactly one new identity was confirmed.
- After enrollment: master 0x7, 501 0x7. Master `0x38`/`0x3A` returned status 22; master SKS still **0x15**; user SKS 0x208.
- User `0x3D`, `0x3E` (15,932 bytes) and `0x3F` all returned status 0.
- **Master `0x3D` v2 again returned BiometricKit status 6.**

So on this machine the master prepare failure reproduces across a full cold T2 restart and a fresh enrollment. The master's SKS domain stays at DeviceLocked, BioLockout and BeforeFirstUnlock throughout, while the user domain unlocks normally.

If anyone with a working master save on 24P6005 (for example the #29 machine) could share their master `0x27` SKS value right after enrollment and before the save, that would show whether 0x15 is normal at that point or the difference that matters here.
