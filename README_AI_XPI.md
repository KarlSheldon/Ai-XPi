# Ai-XPi — Raspberry Pi 5 (BCM2712) Fork

**Ai-XPi** is the second architecture fork of **Ai X** (`Ai XBench 64 v0.7` / `Ai X Shell` / `Ai X Rom v.07`), compiled for **Raspberry Pi 5 (BCM2712, ARM Cortex-A76 AArch64)** as a **ready-to-flash bootable microSD card image** with no installer required.

## Ready-to-Flash SD Card Image

Flash `Ai-XPi-RPi5-SD.img` (`660 MiB`) directly onto any microSD card (1 GB or larger):

- **Raspberry Pi Imager:** Choose OS → *Use custom* → select `Ai-XPi-RPi5-SD.img` → Write.
- **BalenaEtcher:** Flash from file → select `Ai-XPi-RPi5-SD.img` → Flash.
- **Linux / macOS CLI:**
  ```bash
  sudo dd if=Ai-XPi-RPi5-SD.img of=/dev/sdX bs=4M status=progress conv=fsync
  ```

Insert the card into a Raspberry Pi 5 and power on — it boots straight into the full OS with zero setup wizard or installer.

## SD Card Partition Layout (MBR)

| Partition | Type | Label | Start LBA | Size | Contents |
|---|---|---|---:|---:|---|
| 1 | `0x0C` FAT32 LBA (boot) | `AIXPI` | `2048` | `64 MiB` | `config.txt`, `cmdline.txt`, `kernel_2712.img` (w/ embedded Kickstart ROMs), `EFI/BOOT/BOOTAA64.EFI`, `boot/ukernel_rpi5.elf`, `boot/kickstart31*.rom` |
| 2 | `0x83` PFS3 | `AmigaSys` | `133120` | `592 MiB` | Full `Ai XBench 64 v0.7` workbench, `Ai X Shell`, `AiXAsm 1.0`, `BP7 IDE`, `AiXDev`, `AmigaWeb 2.0`, Klatt-80 narrator, `AmigaPDF 2.0`, GCC 13.3.0, ARexx, 13 themes, 9 icon sets, 25 Aminet `.library` ports, demos, and 10 PDF manuals |

## Building from Source

```bash
bash scripts/build_aix_pi.sh
```

Produces inside `build/aarch64-rpi5/`:
- `Ai-XPi-RPi5-SD.img` (+ `.sha256`) — ready-to-flash MBR SD card image
- `kernel_2712.img` (+ `.sha256`) — bare-metal ARM64 Image for Raspberry Pi 5 EEPROM bootloader
- `ukernel_rpi5.elf` (+ `.sha256`) — PIE ELF64 kernel for UEFI (`BOOTAA64.EFI` / QEMU `virt`)
- `BOOTAA64.EFI` (+ `.sha256`) — PE32+ AArch64 UEFI bootloader

## Verification & Scope

- **Live-verified in QEMU AArch64 (`cortex-a76`):** Both bare-metal `kernel_2712.img` (Stage-1 MMU + embedded ROMs + `VirtIO-BLK`) and graphical UEFI `BOOTAA64.EFI` boot the **exact same** `Ai-XPi-RPi5-SD.img` directly into `Ai X Rom v.07` / `Ai X Shell` / `Ai XBench 64 v0.7` with `MMU_FAULTS=0`.
- **Compiled for physical Raspberry Pi 5 silicon (not yet hardware-tested):** VideoCore VII mailbox framebuffer (`0x107C013880`), Debug UART PL011 (`0x107D001000`), BCM2712 SDHCI PIO SD card (`0x1000FFF000`), and `config.txt` tuned for C1/D0 steppings. See [docs/RASPBERRY_PI_5_BOOT.md](docs/RASPBERRY_PI_5_BOOT.md) for the full Phase 1 vs Phase 2 table.
