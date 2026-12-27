#!/usr/bin/env python3
"""Live QEMU AArch64 (Cortex-A76) verification for Ai-XPi:
Test 1: Bare-metal kernel_2712.img direct boot (-kernel) + Ai-XPi-RPi5-SD.img (VirtIO-MMIO)
Test 2: Graphical UEFI boot via AAVMF (-device ramfb) of the EXACT SAME Ai-XPi-RPi5-SD.img
"""
import os
import select
import shutil
import socket
import subprocess
import sys
import time

try:
    from PIL import Image
except ImportError:
    Image = None

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
OUT_DIR = os.path.join(REPO_ROOT, "build", "aarch64-rpi5")
KERNEL_IMG = os.path.join(OUT_DIR, "kernel_2712.img")
SD_IMG = os.path.join(OUT_DIR, "Ai-XPi-RPi5-SD.img")
PNG_DIR = (
    "/home/antigravity/.gemini/jetski/brain/"
    "v1/default/jetski_remote_agents_3p_devbox/d8bd53ff-e5ed-4be8-92d2-afbf225f6b5d"
)


class ArmQemu:
    def __init__(self, cmd, tag):
        self.tag = tag
        self.mon = f"/tmp/qemu_aixpi_{tag}.sock"
        self.log = []
        self.p = subprocess.Popen(
            cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT
        )

    def read_until(self, needle, timeout_s=120):
        acc = ""
        start = time.time()
        while time.time() - start < timeout_s:
            if needle in acc:
                return acc, True
            r, _, _ = select.select([self.p.stdout], [], [], 0.25)
            if r:
                ch = os.read(self.p.stdout.fileno(), 4096)
                if not ch:
                    break
                txt = ch.decode(errors="replace")
                acc += txt
                self.log.append(txt)
                sys.stdout.write(txt)
                sys.stdout.flush()
        return acc, (needle in acc)

    def send(self, line):
        for c in (line + "\n"):
            self.p.stdin.write(c.encode())
            self.p.stdin.flush()
            time.sleep(0.015)

    def run(self, line, expects=(), timeout_s=45):
        self.send(line)
        out, ok = self.read_until("1.SYS:>", timeout_s)
        if not ok:
            return False, f"timeout waiting for 1.SYS:> after '{line}'", out
        for e in expects:
            if e not in out:
                return False, f"missing '{e}' after '{line}'", out
        return True, "", out

    def screenshot(self, name):
        ppm = f"/tmp/aixpi_{self.tag}_{name}.ppm"
        png = os.path.join(PNG_DIR, f"{name}.png")
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(10)
        s.connect(self.mon)
        time.sleep(0.2)
        s.recv(4096)
        s.sendall(f"screendump {ppm}\n".encode())
        time.sleep(1.0)
        s.close()
        if Image and os.path.exists(ppm):
            Image.open(ppm).save(png)
            os.remove(ppm)
            print(f"\n[SCREENSHOT] Saved {png}")
            return True
        return False

    def full_log(self):
        return "".join(self.log)

    def mmu_faults(self):
        return self.full_log().count("[68060 MMU FAULT]")

    def close(self):
        try:
            self.p.terminate()
            self.p.wait(timeout=5)
        except Exception:
            try:
                self.p.kill()
            except Exception:
                pass
        if os.path.exists(self.mon):
            os.remove(self.mon)


def test_baremetal_kernel():
    print("\n================ TEST 1: Bare-Metal kernel_2712.img + SD Card ================")
    cmd = [
        "qemu-system-aarch64",
        "-M", "virt", "-cpu", "cortex-a76", "-m", "2G", "-smp", "4",
        "-nographic", "-no-reboot",
        "-kernel", KERNEL_IMG,
        "-drive", f"if=none,id=aixpi_sd0,file={SD_IMG},format=raw,snapshot=on",
        "-device", "virtio-blk-device,drive=aixpi_sd0",
    ]
    q = ArmQemu(cmd, "bare")
    fails = 0
    try:
        out, ok = q.read_until("1.SYS:>", timeout_s=240)
        if not ok:
            print("\nFAIL [Test 1]: Did not reach 1.SYS:> prompt!")
            return 1
        for tok in ("[VIRTIO-BLK]", "[68060] Cold boot!", "Ai X Rom v.07", "AmigaSys"):
            if tok not in out:
                print(f"FAIL [Test 1]: Missing boot token '{tok}'")
                fails += 1

        checks = [
            ("Version", ("Kickstart",), 45),
            ("Avail", ("Available",), 45),
            ("Dir SYS:Examples/Asm", ("hello_dos.asm",), 45),
            ("/usr/bin/aixasm --assemble /sys/Examples/Asm/hello_dos.asm -o /tmp/pi_hello", ("ASM OK",), 60),
            ("/tmp/pi_hello", ("Hello from AiXAsm 1.0 MC68060 Assembler!",), 45),
        ]
        for c, exps, to in checks:
            ok_c, msg, _ = q.run(c, exps, to)
            if not ok_c:
                print(f"FAIL [Test 1]: {msg}")
                fails += 1

        mmu = q.mmu_faults()
        print(f"\n[TEST 1] MMU_FAULTS={mmu} failures={fails}")
        return 1 if (mmu > 0 or fails > 0) else 0
    finally:
        q.close()


def test_uefi_graphical():
    print("\n================ TEST 2: Graphical UEFI SD Card Boot (AAVMF + ramfb) ================")
    vars_fd = "/tmp/AAVMF_VARS_aixpi.fd"
    shutil.copy2("/usr/share/AAVMF/AAVMF_VARS.fd", vars_fd)
    mon_sock = "/tmp/qemu_aixpi_uefi.sock"
    if os.path.exists(mon_sock):
        os.remove(mon_sock)
    cmd = [
        "qemu-system-aarch64",
        "-M", "virt", "-cpu", "cortex-a76", "-m", "2G", "-smp", "4",
        "-drive", "if=pflash,format=raw,readonly=on,file=/usr/share/AAVMF/AAVMF_CODE.fd",
        "-drive", f"if=pflash,format=raw,file={vars_fd}",
        "-device", "ramfb",
        "-drive", f"if=none,id=aixpi_sd0,file={SD_IMG},format=raw,snapshot=on",
        "-device", "virtio-blk-device,drive=aixpi_sd0",
        "-monitor", f"unix:{mon_sock},server,nowait",
        "-serial", "stdio", "-display", "none", "-no-reboot",
    ]
    q = ArmQemu(cmd, "uefi")
    fails = 0
    try:
        out, ok = q.read_until("Ai XBench 64 v0.7 active!", timeout_s=240)
        if not ok:
            print("\nFAIL [Test 2]: Did not reach 'Ai XBench 64 v0.7 active!'")
            return 1
        out2, ok2 = q.read_until("1.SYS:>", timeout_s=90)
        if not ok2:
            print("\nFAIL [Test 2]: Did not reach 1.SYS:> prompt after Workbench banner")
            return 1
        time.sleep(2.0)
        if not q.screenshot("aix_pi_qemu_workbench"):
            print("FAIL [Test 2]: Failed to save aix_pi_qemu_workbench.png")
            fails += 1
        full = out + out2
        for tok in ("Ai-XPi", "[EFI] Kernel loaded at:", "[VIRTIO-BLK]", "AmigaSys"):
            if tok not in full:
                print(f"FAIL [Test 2]: Missing token '{tok}'")
                fails += 1
        mmu = q.mmu_faults()
        print(f"\n[TEST 2] MMU_FAULTS={mmu} failures={fails}")
        return 1 if (mmu > 0 or fails > 0) else 0
    finally:
        q.close()
        if os.path.exists(vars_fd):
            os.remove(vars_fd)


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "all"
    rc = 0
    if mode in ("all", "bare"):
        rc |= test_baremetal_kernel()
    if mode in ("all", "uefi"):
        rc |= test_uefi_graphical()
    print(f"\n=== Ai-XPi QEMU SUITE RESULT: {'PASS' if rc == 0 else 'FAIL'} ===")
    return rc


if __name__ == "__main__":
    sys.exit(main())
