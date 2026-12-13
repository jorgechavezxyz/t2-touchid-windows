Hi! I've been working on the same problem from a different angle, and some results may help with #5 (cold boot needing a macOS login) and with the "no native enrollment in Windows" limitation. Sharing findings only; no code is attached here.

**Machine:** MacBookPro15,2, bridgeOS 24P6005, Windows 10, **never had macOS** (T2 erase-restored via DFU).

**What worked from Windows alone, with no macOS keybag:**
1. **Native AKS identity and keybag creation** from Windows, over the SEP mailbox (PCI 106B:1802), following the protocol documented by [macintog/t2touch](https://github.com/macintog/t2touch). The keybag is stored on the Windows side (DPAPI).
2. **Cold-boot unlock without macOS:** after a full power-off, the saved keybag is loaded, bound to alias -501 and unlocked with an ACM-authorized secret (`sls` 0x1 -> 0x0). After that, BiometricKit enrollment works.
3. **Native fingerprint enrollment from Windows** through BiometricKit over BridgeXPC (the same NCM path you use): enrollment start, finger-on/off and continue events, through to completion. The SEP confirmed exactly one new identity for user 501.

**Not working yet:** saving the enrollment so it survives a full T2 power-off. The per-user Catacomb saves, but the shared "master" Catacomb prepare returns BiometricKit status 6. The same failure is reported on Linux in macintog/t2touch#17 (including on a 15,2). Until that's solved, a Windows-native enrollment lasts only while the T2 stays powered; ordinary Windows restarts are fine.

**Possibly relevant to #5:** on this machine an ordinary Windows restart keeps the T2 running, but the loaded and unlocked user bag is dropped; BiometricKit then reports SKS 0x10 for the user until it's unlocked again. A cold boot behaves the same way. So any Windows-side bootstrap has to re-load and re-unlock the bag on every Windows boot, not just after a power-off.

Happy to compare notes or go into the exact command shapes if that would help.
