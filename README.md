# Ai-XPi — Ai XBench 64 v0.7 (Raspberry Pi 5 / BCM2712 Fork)

> **Source-Only GitHub Repository:** This repository contains **source code, headers, build scripts, and documentation only**. The ready-to-flash `Ai-XPi-RPi5-SD.img` (`660 MiB`), `kernel_2712.img`, `BOOTAA64.EFI`, `ukernel_rpi5.elf`, and `Ai-XPi-src.tar.gz` are published in the **Ai-XPi** Google Drive folder.

**Ai-XPi** is the **Raspberry Pi 5 (BCM2712, ARM Cortex-A76 AArch64)** fork of **[KarlSheldon/AI-X](https://github.com/KarlSheldon/AI-X)**, synced with the latest **Ai XBench 64 v0.7** / **Ai X Rom v.07** / **Ai X Shell** codebase (Kickstart `40.68` / Workbench `40.42` compatibility).

---

## Included Applications & Subsystems (Synced with Main X64)

- **Dual-Mode RPi5 Boot:** Ready-to-flash MBR microSD image (`config.txt`, `cmdline.txt`, bare-metal `kernel_2712.img` w/ embedded Kickstart ROMs + UEFI `BOOTAA64.EFI` / `ukernel_rpi5.elf` sharing the same 592 MiB PFS3 `AmigaSys` partition).
- **Desktop & Shell:** 13-Theme Live Engine, 9 Icon Sets, `AmiDock`, `MagicMenu`, `TaskManager`, 16 Commodities, 29+ Prefs editors, `toolbar.library` v47.1, 107 AmigaDOS commands, ARexx 1.15.
- **Web, Internet & Productivity:** **`AmigaWeb 2.0`** (CSS2.1/3 engine, IFC/Flex/Grid/Float/2-pass Table, lazy 8-face FreeType, `aw_fast_ascii.h`, GIF/BMP/ICO/`data:image/`, HTTP/1.1 keep-alive, QuickJS/Wasm3/Lua 5.4), `AminetSearch 1.0`, `AmiWork`, `AmigaFTP60`, `AmiTelnet`, `AmigaWebIRC`, `AmiJS`, `AmigaMarkdown`, `AmigaJSON`, `GDRIVE:`, **`AmigaPDF 2.0`**, **`AiXHelp 1.0`**.
- **Development, Speech & Demos:** GCC 13.3.0 (C/C++/Fortran/Obj-C/Obj-C++, **128/128** POSIX/glibc compliance), `AiXDev 1.0` + `amigaconv` (7 legacy toolchains), **`AiXAsm 1.0`**, Borland/Free Pascal (`bpc`/`BP7IDE`), NDK 3.2R4, **25** Aminet `.library` ports (incl. `wbstart`, `mpega`, StormMesa `agl`/`aglu`/`aglut`, `Listtree.mcc`), **Klatt-80 5-formant** `narrator.device` / `SPEAK:` / `Say`, `MultiView` + 120 DataTypes (upgraded Web DataTypes), `BoingBall`, `BOBsDemo`, `PascalSprites`.

---

## Building from Source (Ubuntu 24.04 / Linux)

### 1. Install Dependencies
```bash
sudo apt-get update && sudo apt-get install -y \
  clang lld gcc-aarch64-linux-gnu binutils-aarch64-linux-gnu \
  mtools dosfstools parted qemu-system-aarch64 qemu-efi-aarch64 python3 python3-pil
```

### 2. Build SD Image, Bare-Metal Kernel & UEFI Bootloader
Requires `kickstart31.rom`, `kickstart31_ext.rom`, and `AmigaOS68k-AmigaDOS-USB.img` (built from `KarlSheldon/AI-X`, default `KICKSTART_DIR=/home/antigravity/AmigaDev/build/linux-full`).
```bash
git clone https://github.com/KarlSheldon/Ai-XPi.git
cd Ai-XPi
bash scripts/build_aix_pi.sh
```
Outputs inside `build/aarch64-rpi5/`: `Ai-XPi-RPi5-SD.img`, `kernel_2712.img`, `ukernel_rpi5.elf`, `BOOTAA64.EFI`, `config.txt`, `cmdline.txt`, and `.sha256` files.

### 3. Verify in QEMU AArch64 (Bare-Metal + Graphical UEFI)
```bash
python3 scripts/test_aix_pi_qemu.sh
```

### 4. Flash to Raspberry Pi 5 microSD Card (>= 1 GB)
Use Raspberry Pi Imager (*Use custom*), BalenaEtcher, or:
```bash
sudo dd if=build/aarch64-rpi5/Ai-XPi-RPi5-SD.img of=/dev/sdX bs=4M status=progress conv=fsync
```
See [`docs/RASPBERRY_PI_5_BOOT.md`](docs/RASPBERRY_PI_5_BOOT.md), [`README_AI_XPI.md`](README_AI_XPI.md), and [`docs/pdf/`](docs/pdf/) for full details.
