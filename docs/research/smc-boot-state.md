# SMC boot state: required before SEP DMA on a MacBookPro16,1

**Short version:** on a MacBookPro16,1 with bridgeOS 24P6005, the first AKS request over the registered OOL buffers never got a reply, and the T2 later panicked. Publishing the SEP boot state through the SMC first made the same request work. **Whether this has any effect on the master Catacomb status 6 is not tested.**

## What it is

t2touch's patched Linux `applesmc` publishes three SMC keys before the SEP transport is used. Windows does not: before publishing, this machine read `EFMV = fe 00..00`, `EFMS = 01`, `EFBS = 0d`.

| Step | Key | Value |
|---|---|---|
| 0 | `EFMV` (32 B) | must still be `fe` + 31 zeros, otherwise stop |
| 1 | `EFMV` | `01`, epoch major `01`, epoch minor `00`, `00`, six LE u32 bridgeOS version numbers, zeros |
| 2 | `EFMS` (1 B) | `00` |
| 3 | `EFBS` (1 B) | `11` |
| 4 | `EFMS` | poll up to 40 s; `1` = boot policy OK, `3` = reboot requested |

`T2SmcBoot` also reads `EFMV` back before step 3, which the Linux code does not do. The bridgeOS version comes from the SMBIOS BIOS version string.

## Measurements

MacBookPro16,1, bridgeOS 24P6005 (iBridge 24.16.6005.0.0,0), Windows 11 26200, test signing on. All times UTC. "Stepwise" means a modified `T2SepTransport`: one bring-up step per IOCTL, no device restart, no control NOP. That version is not part of this change.

| Run | Boot state published | Bring-up | Result |
|---|---|---|---|
| 12-21 21:33 | yes | unmodified `T2SepTransport`, `EnableTransport=1`, `pnputil /restart-device` | T2 panic, host reset; exact step unknown |
| 12-21 21:44 | no | stepwise | OOL in/out accepted; GET_CAPABILITIES: no reply. T2 panic at 21:46:14, after Windows had shut down |
| 12-21 21:51 | no | stepwise, buffers below 4 GiB | same, no reply |
| 12-21 21:59 | no | stepwise, two forced retries | OOL accepted every time; no reply 3 of 3 |
| 12-22 19:37 | no | stepwise, plus VT-d and AER reads | no reply; no new PCIe errors |
| **12-22 19:44** | **yes** (reply 1 after 47 ms) | stepwise, same driver build as the row above | **GET_CAPABILITIES answered (capabilities 2, header v2); `0x51` returned -3 twice** |

- The two panic logs collected so far both read `SEP Panic: :SEPD/MDMA`. The later failed runs were not checked for a panic.
- Bus mastering was already on, and VT-d had the SEP function in pass-through, identical to the SSD function.

## What this does and does not show

- There is **one** successful run, on one machine. It has not been repeated yet.
- The first row had the boot state and still panicked, so publishing it is not sufficient in every sequence. That run also restarted the device and sent the NOP; neither has been tested separately after publishing.
- The MacBookPro15,2 in this repository's notebook completes AKS exchanges without publishing it, so the DMA problem is not universal.
- For the master Catacomb it is only a candidate difference from the t2touch flow. In [t2touch #17](https://github.com/macintog/t2touch/issues/17), machines with boot-policy response 1 still failed the master prepare.

## Using it

1. Build with `driver\T2SmcBoot\build.cmd <output folder>`, then sign the `.sys` and a catalog with your own test certificate.
2. Install `T2SmcBoot.inf`. It takes over `ACPI\APP0001`, the SMC device, from whichever driver has it. Check which one that is first. Undo with `pnputil /delete-driver oemNN.inf /uninstall`.
3. Start from a full shutdown, with no SEP bring-up yet in this boot.
4. `smcboot` shows the current keys and exactly what would be sent. `smcboot --send` sends it. Do this **before** `T2SepTransport` registers its buffers.

Limits, enforced in the driver: only these three keys, only the fixed epoch and commit value, and one attempt per boot. Nothing is sent when the driver loads.

- **UNCERTAIN**, or any reply other than 1: stop and do not retry in that boot. A reply of 3 has been reported to need an SMC reset.
- The SMC is part of the T2, which also runs the SSD, keyboard and trackpad. Save your work first.
