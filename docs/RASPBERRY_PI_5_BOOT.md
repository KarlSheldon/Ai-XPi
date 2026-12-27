# Raspberry Pi 5 (BCM2712) Boot Architecture & Hardware Guide

## 1. Boot Flow (No Installer Required)

**Ai-XPi** supports **two** boot paths from the exact same `Ai-XPi-RPi5-SD.img`:

1. **Physical Raspberry Pi 5 (EEPROM → `kernel_2712.img`):**
   - The Pi 5 SPI EEPROM bootloader reads FAT32 partition 1 (`AIXPI`), parses `config.txt` (`arm_64bit=1`, `kernel=kernel_2712.img`, `kernel_address=0x80000`, `pciex4_reset=0`), and jumps directly into the 64-byte ARM64 Linux `Image` header at offset `0x00` of `kernel_2712.img`.
   - `entry_rpi5.S` parks secondary Cortex-A76 cores, drops EL2 → EL1, enables FP/NEON, self-relocates `.rela.dyn` (`R_AARCH64_RELATIVE`), zeroes `.bss`, and calls `rpi5_baremetal_entry()`.
   - `platform_rpi5.c` probes the FDT, switches UART to BCM2712 Debug UART (`0x107D001000`), requests a 1024×768 32-bpp framebuffer via the VideoCore VII Property Mailbox (`0x107C013880`), builds a Stage-1 identity page table (Normal WB-RA-WA RAM, Normal-NC framebuffer via 2 MiB L2 split, Device-nGnRnE for `0x10_00000000` BCM2712 & `0x1F_00000000` RP1), enables MMU + caches (`SCTLR_EL1.A=0`), attaches the embedded `kickstart31.rom` + `kickstart31_ext.rom`, and enters `ukernel_main()`.
   - `rpi5_sdhci_virtio.c` detects `arch_is_rpi5() == true` and initializes the BCM2712 SDHCI 3.0 PIO driver (`0x1000FFF000`), mounting MBR partition 2 (`AmigaSys`, PFS3) as `DH0:` / `SYS:`.

2. **QEMU AArch64 `virt` / UEFI (`BOOTAA64.EFI` → `ukernel_rpi5.elf`):**
   - AAVMF/EDK2 executes `EFI/BOOT/BOOTAA64.EFI`, which loads `\boot\ukernel_rpi5.elf`, `\boot\kickstart31.rom`, and `\boot\kickstart31_ext.rom`, captures GOP framebuffer + DTB + memory map, exits boot services, and calls `ukernel_entry()`.
   - `rpi5_sdhci_virtio.c` probes VirtIO-MMIO (`0x0A000000..0x0A003E00`, v1 & v2), registers `vda`, and boots the full `AmigaSys` PFS3 volume.

## 2. BCM2712 Hardware Map Used by Ai-XPi

| Subsystem | Physical Address | Implementation |
|---|---|---|
| ARM PL011 Debug UART | `0x107D001000` (`0x09000000` QEMU) | `host_ukernel/arch/aarch64/platform_rpi5.c` |
| VideoCore VII Property Mailbox | `0x107C013880` | `platform_rpi5.c` (1024×768 XRGB8888, `GET_ARM_MEMORY`) |
| BCM2712 SDHCI 3.0 (microSD) | `0x1000FFF000` | `host_ukernel/drivers/rpi5_sdhci_virtio.c` (PIO 400 kHz → 25 MHz) |
| RP1 Southbridge Window | `0x1F00000000` | Mapped Device-nGnRnE; Phase 2 brings up USB/MACB/Audio |
| ARM Generic Timer | `CNTFRQ_EL0` / `CNTVCT_EL0` | `platform_rpi5.c` |
| Power / Reset (PSCI) | `SMC #0` (Pi 5) / `HVC #0` (QEMU) | `acpi_poweroff()` / `acpi_reboot()` |

## 3. Honest Verification Matrix

| Feature | Status | Notes |
|---|---|---|
| ARM64 `kernel_2712.img` + `"ARM\x64"` header + PIE self-reloc | Verified (QEMU `cortex-a76`) | Ready for Pi 5 EEPROM `kernel_address=0x80000` |
| Stage-1 Identity MMU + Normal-NC FB split + caches | Verified (QEMU `cortex-a76`) | Unaligned trap disabled (`SCTLR_EL1.A=0`) |
| Full pure-C11 MC68060 CPU/FPU/MMU + `PV_HMEM` | Verified (QEMU `cortex-a76`) | Runs `Ai X Rom v.07`, `Ai X Shell`, `Ai XBench 64 v0.7`, `AiXAsm` |
| VirtIO-MMIO v1/v2 block driver & PFS3 `AmigaSys` boot | Verified (QEMU `cortex-a76`) | Mounts `DH0:` (`AmigaSys`) & `DH1:` (`AIXPI`) |
| Graphical UEFI boot (`BOOTAA64.EFI` + `ukernel_rpi5.elf`) | Verified (QEMU `cortex-a76` + AAVMF) | Same `Ai-XPi-RPi5-SD.img` |
| VideoCore VII Mailbox FB, Debug UART, BCM2712 SDHCI | Compiled — pending real Pi 5 test | Verified against BCM2712 public register maps |
| RP1 USB-HID, RP1 MACB Ethernet, Wi-Fi/BT fw, HDMI audio, `jit_arm64` | Phase 2 roadmap | Not yet implemented |
| Pi 5 C1 (Rev 1.0) & D0 (Rev 1.1 / 2 GB) `config.txt` | Included | EEPROM handles stepping DTB; `pciex4_reset=0` set |

## 4. Flashing & Serial Console Debugging

1. Flash `Ai-XPi-RPi5-SD.img` to a microSD card (≥ 1 GB).
2. Connect the 3-pin **Raspberry Pi Debug Probe** to the Pi 5 JST-SH UART header (`115200 8N1`).
3. Connect HDMI-0 to a 1080p/768p display.
4. Power on — serial output displays `[ARCH] AArch64 SoC: Raspberry Pi 5 ...`, `[SDHCI] Registered sd0 ...`, `[68060] Cold boot!`, and the `Ai X Shell` prompt `1.SYS:>`.
