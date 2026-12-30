#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT_DIR="${OUT_DIR:-$ROOT_DIR/build/aarch64-rpi5}"
OBJ_UEFI="$OUT_DIR/obj_uefi"
OBJ_RPI5="$OUT_DIR/obj_rpi5"
BOOT_DIR="$OUT_DIR/boot_fat"
KICKSTART_DIR="${KICKSTART_DIR:-/home/antigravity/AmigaDev/build/linux-full}"
SRC_USB_IMG="${SRC_USB_IMG:-$KICKSTART_DIR/AmigaOS68k-AmigaDOS-USB.img}"

for req in "$KICKSTART_DIR/kickstart31.rom" "$KICKSTART_DIR/kickstart31_ext.rom" "$SRC_USB_IMG"; do
    if [[ ! -f "$req" ]]; then
        echo "ERROR: Missing required input: $req" >&2
        exit 1
    fi
done

rm -rf "$OUT_DIR"
mkdir -p "$OBJ_UEFI" "$OBJ_RPI5" "$BOOT_DIR/EFI/BOOT" "$BOOT_DIR/boot"

echo "[1/5] Building BOOTAA64.EFI (PE32+ ARM64 UEFI bootloader)..."
clang \
    --target=aarch64-unknown-windows \
    -ffreestanding \
    -fshort-wchar \
    -fno-stack-protector \
    -fno-stack-check \
    -mno-outline-atomics \
    -O2 -Wall -Wextra \
    -I"$ROOT_DIR/boot/efi" \
    -I"$ROOT_DIR/host_ukernel/include" \
    -c "$ROOT_DIR/boot/efi/bootaa64.c" \
    -o "$OBJ_UEFI/bootaa64.obj"

lld-link \
    /subsystem:efi_application \
    /entry:efi_main \
    /machine:arm64 \
    /nodefaultlib \
    /out:"$OUT_DIR/BOOTAA64.EFI" \
    "$OBJ_UEFI/bootaa64.obj"

CC_A64="aarch64-linux-gnu-gcc"
CFLAGS_A64=(
    -mcpu=cortex-a76
    -ffreestanding
    -fPIE
    -fno-stack-protector
    -fno-asynchronous-unwind-tables
    -fno-exceptions
    -mno-outline-atomics
    -mgeneral-regs-only
    -O2 -Wall
    -I"$ROOT_DIR/host_ukernel/include"
    -I"$ROOT_DIR/cpu_m68060/include"
)

COMMON_SRCS=(
    host_ukernel/arch/aarch64/platform_rpi5.c
    host_ukernel/arch/aarch64/mm_aarch64.c
    host_ukernel/arch/x86_64/libk.c
    host_ukernel/drivers/rpi5_sdhci_virtio.c
    host_ukernel/drivers/gop_fb.c
    host_ukernel/drivers/gpu_hw_common.c
    host_ukernel/drivers/bluetooth.c
    host_ukernel/drivers/wpa2.c
    host_ukernel/drivers/wifi_drivers.c
    host_ukernel/drivers/mesa_x64_bridge.c
    host_ukernel/x64_app_host.c
    host_ukernel/ukernel_main.c
    cpu_m68060/core/cpu_060.c
    cpu_m68060/fpu/fpu_soft80.c
    cpu_m68060/fpu/fline_060.c
    cpu_m68060/mmu/mmu_060.c
    cpu_m68060/jit/jit_x86_64.c
    cpu_m68060/chipset/amiga_chipset_hle.c
    cpu_m68060/paravirt/pv_hmem.c
    cpu_m68060/paravirt/paravirt_bridge.c
)

echo "[2/5] Building ukernel_rpi5.elf (UEFI PIE ELF64 AArch64 + full MC68060 engine)..."
"$CC_A64" -mcpu=cortex-a76 -c "$ROOT_DIR/host_ukernel/arch/aarch64/entry_rpi5.S" -o "$OBJ_UEFI/entry.o"
"$CC_A64" -mcpu=cortex-a76 -c "$ROOT_DIR/host_ukernel/arch/aarch64/vectors.S"    -o "$OBJ_UEFI/vectors.o"
OBJS_UEFI=("$OBJ_UEFI/entry.o" "$OBJ_UEFI/vectors.o")
for src in "${COMMON_SRCS[@]}"; do
    obj="$OBJ_UEFI/$(echo "$src" | tr '/.' '__').o"
    "$CC_A64" "${CFLAGS_A64[@]}" -c "$ROOT_DIR/$src" -o "$obj"
    OBJS_UEFI+=("$obj")
done

ld.lld \
    -T "$ROOT_DIR/host_ukernel/linker_aarch64.ld" \
    -pie \
    --no-dynamic-linker \
    -Bsymbolic \
    -z norelro \
    --gc-sections \
    -o "$OUT_DIR/ukernel_rpi5.elf" \
    "${OBJS_UEFI[@]}"

echo "[3/5] Building kernel_2712.img (bare-metal RPi5 ARM64 Image w/ embedded Kickstart ROMs)..."
"$CC_A64" -mcpu=cortex-a76 -DRPI5_BAREMETAL_IMG -c "$ROOT_DIR/host_ukernel/arch/aarch64/entry_rpi5.S" -o "$OBJ_RPI5/entry.o"
"$CC_A64" -mcpu=cortex-a76 -c "$ROOT_DIR/host_ukernel/arch/aarch64/vectors.S" -o "$OBJ_RPI5/vectors.o"
"$CC_A64" -I"$KICKSTART_DIR" -c "$ROOT_DIR/host_ukernel/arch/aarch64/rpi5_embedded_roms.S" -o "$OBJ_RPI5/roms.o"
OBJS_RPI5=("$OBJ_RPI5/entry.o" "$OBJ_RPI5/vectors.o" "$OBJ_RPI5/roms.o")
for src in "${COMMON_SRCS[@]}"; do
    obj="$OBJ_RPI5/$(echo "$src" | tr '/.' '__').o"
    "$CC_A64" "${CFLAGS_A64[@]}" -DRPI5_BAREMETAL_IMG -c "$ROOT_DIR/$src" -o "$obj"
    OBJS_RPI5+=("$obj")
done

ld.lld \
    -T "$ROOT_DIR/host_ukernel/linker_aarch64.ld" \
    -pie \
    --no-dynamic-linker \
    -Bsymbolic \
    -z norelro \
    --gc-sections \
    -o "$OUT_DIR/kernel_2712.elf" \
    "${OBJS_RPI5[@]}"

aarch64-linux-gnu-objcopy -O binary "$OUT_DIR/kernel_2712.elf" "$OUT_DIR/kernel_2712.img"

# Verify ARM64 Linux Image magic "ARM\x64" (0x644D5241) at offset 0x38
MAGIC_HEX="$(od -An -tx4 -j56 -N4 "$OUT_DIR/kernel_2712.img" | tr -d ' \n')"
if [[ "$MAGIC_HEX" != "644d5241" ]]; then
    echo "ERROR: Invalid ARM64 Image magic in kernel_2712.img: $MAGIC_HEX (expected 644d5241)" >&2
    exit 1
fi
echo "  Verified kernel_2712.img ARM64 magic: 0x$MAGIC_HEX"

echo "[4/5] Building bootable MBR SD card image (Ai-XPi-RPi5-SD.img, 660 MiB)..."
cat > "$OUT_DIR/config.txt" <<'EOF'
# Ai-XPi — Raspberry Pi 5 (BCM2712, Cortex-A76 AArch64) Boot Configuration
# Works out of the box on Pi 5 C1 (Rev 1.0) and D0 (Rev 1.1 / 2GB) steppings.
arm_64bit=1
kernel=kernel_2712.img
kernel_address=0x80000
enable_uart=1
uart_2ndstage=1
disable_splash=1
boot_delay=0
pciex4_reset=0
framebuffer_width=1024
framebuffer_height=768
framebuffer_depth=32
[pi5]
arm_boost=1
EOF

cat > "$OUT_DIR/cmdline.txt" <<'EOF'
console=ttyAMA10,115200 root=/dev/mmcblk0p2 rootwait rw aixpi.mode=desktop
EOF

cat > "$OUT_DIR/README_RPI5.txt" <<'EOF'
Ai-XPi (Ai XBench 64 v0.7 / Ai X Rom v.07) — Raspberry Pi 5 Bootable SD Image
=============================================================================
No installer required! Flash Ai-XPi-RPi5-SD.img directly to a microSD card
(>= 1 GB) using Raspberry Pi Imager ("Use custom"), BalenaEtcher, or dd:

  sudo dd if=Ai-XPi-RPi5-SD.img of=/dev/sdX bs=4M status=progress conv=fsync

Partition 1 (FAT32, AIXPI):
  config.txt, cmdline.txt, kernel_2712.img (RPi5 bare-metal w/ embedded ROMs),
  EFI/BOOT/BOOTAA64.EFI + boot/ukernel_rpi5.elf (UEFI / QEMU virt AArch64)

Partition 2 (PFS3, AmigaSys, 592 MiB):
  Full Ai XBench 64 v0.7 workbench, Ai X Shell, AiXAsm 1.0, BP7 IDE, AiXDev,
  AmigaWeb 2.0, Klatt-80 narrator, AmigaPDF 2.0, GCC 13.3.0, ARexx, 13 Themes,
  9 IconSets, 25 Aminet .library ports, Demos, and 10 PDF manuals.
EOF

PART1_LBA=2048
PART1_SECS=131072        # 64 MiB FAT32
PART2_LBA=133120
PART2_SECS="$(parted -sm "$SRC_USB_IMG" unit s print | awk -F: '$1==2{gsub(/s/,"",$4); print $4}')"
if [[ -z "$PART2_SECS" || "$PART2_SECS" -le 0 ]]; then
    echo "ERROR: Could not detect partition 2 size from $SRC_USB_IMG" >&2
    exit 1
fi
IMG_MB=$(( (PART2_LBA + PART2_SECS + 4096 + 2047) / 2048 ))
echo "  Source AmigaSys p2: $((PART2_SECS / 2048)) MiB ($PART2_SECS sectors) -> SD image ${IMG_MB} MiB"

FAT_IMG="$OUT_DIR/boot_fat32.img"
truncate -s "$((PART1_SECS * 512))" "$FAT_IMG"
mkfs.fat -F 32 -n "AIXPI" "$FAT_IMG" >/dev/null
mmd -i "$FAT_IMG" ::/EFI ::/EFI/BOOT ::/boot
mcopy -i "$FAT_IMG" "$OUT_DIR/config.txt" "::/config.txt"
mcopy -i "$FAT_IMG" "$OUT_DIR/cmdline.txt" "::/cmdline.txt"
mcopy -i "$FAT_IMG" "$OUT_DIR/README_RPI5.txt" "::/README_RPI5.txt"
mcopy -i "$FAT_IMG" "$OUT_DIR/kernel_2712.img" "::/kernel_2712.img"
mcopy -i "$FAT_IMG" "$OUT_DIR/BOOTAA64.EFI" "::/EFI/BOOT/BOOTAA64.EFI"
mcopy -i "$FAT_IMG" "$OUT_DIR/ukernel_rpi5.elf" "::/boot/ukernel_rpi5.elf"
mcopy -i "$FAT_IMG" "$KICKSTART_DIR/kickstart31.rom" "::/boot/kickstart31.rom"
mcopy -i "$FAT_IMG" "$KICKSTART_DIR/kickstart31_ext.rom" "::/boot/kickstart31_ext.rom"

IMG="$OUT_DIR/Ai-XPi-RPi5-SD.img"
truncate -s "${IMG_MB}M" "$IMG"
parted -s "$IMG" mklabel msdos
parted -s "$IMG" mkpart primary fat32 "${PART1_LBA}s" "$((PART1_LBA + PART1_SECS - 1))s"
parted -s "$IMG" set 1 boot on
parted -s "$IMG" mkpart primary ext4 "${PART2_LBA}s" "$((PART2_LBA + PART2_SECS - 1))s"
# Set MBR Partition 1 type = 0x0C (FAT32 LBA) and Partition 2 type = 0x83 (PFS3/AmigaSys)
printf '\x0c' | dd of="$IMG" bs=1 seek=450 conv=notrunc status=none
printf '\x83' | dd of="$IMG" bs=1 seek=466 conv=notrunc status=none

echo "  Writing FAT32 boot partition (p1 @ LBA $PART1_LBA)..."
dd if="$FAT_IMG" of="$IMG" bs=512 seek="$PART1_LBA" conv=notrunc status=none
rm -f "$FAT_IMG"

PART2_MB=$(( PART2_SECS / 2048 ))
echo "  Copying full ${PART2_MB} MiB PFS3 AmigaSys partition (p2 @ LBA $PART2_LBA)..."
dd if="$SRC_USB_IMG" of="$IMG" bs=1M skip=65 seek=65 count="$PART2_MB" conv=notrunc status=none

echo "[5/5] Generating SHA-256 checksums..."
(cd "$OUT_DIR" && \
    sha256sum BOOTAA64.EFI > BOOTAA64.EFI.sha256 && \
    sha256sum ukernel_rpi5.elf > ukernel_rpi5.elf.sha256 && \
    sha256sum kernel_2712.img > kernel_2712.img.sha256 && \
    sha256sum Ai-XPi-RPi5-SD.img > Ai-XPi-RPi5-SD.img.sha256)

echo "=== Ai-XPi BUILD COMPLETE ==="
ls -lh "$OUT_DIR/BOOTAA64.EFI" "$OUT_DIR/ukernel_rpi5.elf" "$OUT_DIR/kernel_2712.img" "$OUT_DIR/Ai-XPi-RPi5-SD.img"
cat "$OUT_DIR/BOOTAA64.EFI.sha256" "$OUT_DIR/ukernel_rpi5.elf.sha256" "$OUT_DIR/kernel_2712.img.sha256" "$OUT_DIR/Ai-XPi-RPi5-SD.img.sha256"
