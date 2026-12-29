#!/usr/bin/env python3
r"""
Assembles AmigaOS68k-AmigaDOS-USB.img (GPT UEFI bootable USB image):
  Partition 1 (64 MiB, FAT32 ESP, EF00):
    \EFI\BOOT\BOOTX64.EFI
    \boot\ukernel.elf
    \boot\kickstart31.rom
    \boot\kickstart31_ext.rom
    \boot\kmods\sample_drv.kmod
  Partition 2 (64 MiB, Amiga PFS3 'AmigaSys' SYS:/ /):
    S/Startup-Sequence, S/User-Startup, C/, LIBS/, DEVS/, L/,
    Plugins/*.plugin, REXX/*.rexx, Tests/{hunk_lvo_test, posix_test.elf}, ENVARC/
"""
import argparse, math, os, shutil, subprocess, sys, tempfile

def dir_size_mb(path):
    total = 0
    for root, dirs, files in os.walk(path, followlinks=False):
        for fn in files:
            fp = os.path.join(root, fn)
            if not os.path.islink(fp):
                try:
                    total += os.path.getsize(fp)
                except OSError:
                    pass
    return total / (1024.0 * 1024.0)

def copy_tree_symlinks(src, dst):
    for root, dirs, files in os.walk(src, followlinks=False):
        rel = os.path.relpath(root, src)
        droot = dst if rel == "." else os.path.join(dst, rel)
        os.makedirs(droot, exist_ok=True)
        for d in dirs:
            sp = os.path.join(root, d)
            dp = os.path.join(droot, d)
            if os.path.islink(sp):
                if os.path.lexists(dp):
                    os.unlink(dp)
                os.symlink(os.readlink(sp), dp)
        for fn in files:
            if rel == "." and fn.startswith(".stamp_"):
                continue
            sp = os.path.join(root, fn)
            dp = os.path.join(droot, fn)
            if os.path.lexists(dp):
                if os.path.isdir(dp) and not os.path.islink(dp):
                    shutil.rmtree(dp)
                else:
                    os.unlink(dp)
            if os.path.islink(sp):
                os.symlink(os.readlink(sp), dp)
            else:
                shutil.copy2(sp, dp)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("build_dir")
    ap.add_argument("out_img")
    ap.add_argument("--sysroot", default=None)
    args = ap.parse_args()

    build_dir = args.build_dir
    out_img   = args.out_img
    sysroot   = args.sysroot
    fs_tool   = os.path.join(build_dir, "fs_host_tool")

    esp_mb = 64
    esp_lba = 2048
    esp_secs = esp_mb * 2048
    sys_lba = esp_lba + esp_secs

    with tempfile.TemporaryDirectory() as td:
        # 1. Build FAT32 ESP
        esp_img = os.path.join(td, "esp.img")
        with open(esp_img, "wb") as f:
            f.truncate(esp_mb * 1024 * 1024)
        subprocess.check_call(["mkfs.vfat", "-F", "32", "-n", "ESP", esp_img], stdout=subprocess.DEVNULL)
        for sub in ["::/EFI", "::/EFI/BOOT", "::/boot", "::/boot/kmods"]:
            subprocess.check_call(["mmd", "-i", esp_img, sub])
        subprocess.check_call(["mcopy", "-i", esp_img, os.path.join(build_dir, "BOOTX64.EFI"), "::/EFI/BOOT/BOOTX64.EFI"])
        subprocess.check_call(["mcopy", "-i", esp_img, os.path.join(build_dir, "ukernel.elf"), "::/boot/ukernel.elf"])
        subprocess.check_call(["mcopy", "-i", esp_img, os.path.join(build_dir, "kickstart31.rom"), "::/boot/kickstart31.rom"])
        subprocess.check_call(["mcopy", "-i", esp_img, os.path.join(build_dir, "kickstart31_ext.rom"), "::/boot/kickstart31_ext.rom"])
        for km in ["sample_drv.kmod", "gfx_rtg.kmod", "gpu_intel.kmod", "gpu_amd.kmod", "gpu_nvidia.kmod", "audio_ac97.kmod", "printer_spool.kmod"]:
            kmp = os.path.join(build_dir, km)
            if os.path.isfile(kmp):
                subprocess.check_call(["mcopy", "-i", esp_img, kmp, f"::/boot/kmods/{km}"])
        startup_nsh = os.path.join(td, "startup.nsh")
        with open(startup_nsh, "wb") as nf:
            nf.write(b"\\EFI\\BOOT\\BOOTX64.EFI\r\n")
        subprocess.check_call(["mcopy", "-i", esp_img, startup_nsh, "::/startup.nsh"])

        # 2. Populate PFS3 AmigaSys rootfs skeleton (canonical mixed-case AmigaOS 3.1/3.2 layout)
        sys_dir = os.path.join(td, "sys")
        for d in [
            "S", "C", "Libs", "Devs", "L", "Plugins", "REXX", "Rexxc", "Tests",
            "Classes", "Locale", "Storage", "Expansion", "System", "Tools",
            "Utilities", "Prefs", "WBStartup", "Fonts", "MUI", "MUI/Libs",
            "MUI/Libs/mui", "MUI/Demos", "MUI/Docs", "Demos", "NDK", "bin", "etc",
            "tmp", "root", "usr/local/bin"
        ]:
            os.makedirs(os.path.join(sys_dir, d), exist_ok=True)

        if sysroot and os.path.isdir(sysroot):
            copy_tree_symlinks(sysroot, sys_dir)
            ca_full = os.path.join(sys_dir, "etc", "ssl", "certs", "ca-certificates.crt")
            ca_fast = os.path.join(sys_dir, "etc", "ssl", "certs", "ca-fast.crt")
            if os.path.isfile(ca_full):
                import re as _re
                pem = open(ca_full, "r", encoding="utf-8", errors="replace").read()
                certs = _re.findall(r"-----BEGIN CERTIFICATE-----.*?-----END CERTIFICATE-----", pem, _re.S)
                wanted_kw = (
                    "ISRG Root X1", "ISRG Root X2",
                    "GTS Root R1", "GTS Root R2", "GTS Root R3", "GTS Root R4",
                    "GlobalSign Root CA", "GlobalSign Root R46", "GlobalSign Root E46",
                    "DigiCert Global Root CA", "DigiCert Global Root G2", "DigiCert Global Root G3",
                    "AAA Certificate Services",
                    "SSL.com TLS ECC Root CA 2022", "SSL.com TLS RSA Root CA 2022", "SSL.com Root Certification Authority",
                    "USERTrust RSA", "USERTrust ECC",
                    "Amazon Root CA 1", "Amazon Root CA 2", "Amazon Root CA 3", "Amazon Root CA 4",
                    "COMODO", "Sectigo", "DigiCert TLS",
                    "Starfield Services Root", "Go Daddy Root Certificate Authority - G2",
                    "Baltimore CyberTrust Root",
                    "Microsoft RSA Root Certificate Authority 2017",
                )
                fast_certs = []
                for cert_pem in certs:
                    pr = subprocess.run(["openssl", "x509", "-noout", "-subject"],
                                        input=cert_pem.encode("utf-8"), capture_output=True)
                    subj = pr.stdout.decode("utf-8", errors="replace")
                    if any(k in subj for k in wanted_kw):
                        fast_certs.append(cert_pem)
                if len(fast_certs) >= 10:
                    payload = "\n".join(fast_certs) + "\n"
                    with open(ca_fast, "w", encoding="utf-8") as cf:
                        cf.write(payload)
                    print(f"[mkusbimg] Generated /etc/ssl/certs/ca-fast.crt ({len(fast_certs)} roots, {len(payload) // 1024} KiB)")

        with open(os.path.join(sys_dir, "S", "Startup-Sequence"), "w") as f:
            f.write(
                "; Ai XBench 64 v0.7 / Ai X Rom v.07 Startup-Sequence (Kickstart/Workbench 3.1/3.2 + AmigaDOS compatible)\n"
                "SetPatch QUIET\n"
                "If NOT EXISTS RAM:T\n  MakeDir RAM:T\nEndIf\n"
                "If NOT EXISTS RAM:Clipboards\n  MakeDir RAM:Clipboards\nEndIf\n"
                "If NOT EXISTS RAM:ENV\n  MakeDir RAM:ENV\nEndIf\n"
                "If NOT EXISTS RAM:ENV/Sys\n  MakeDir RAM:ENV/Sys\nEndIf\n"
                "Copy >NIL: ENVARC: RAM:ENV ALL NOREQ\n"
                "Assign MUI: SYS:MUI\n"
                "Assign LIBS: SYS:Classes ADD\n"
                "Assign LIBS: MUI:Libs ADD\n"
                "Assign NDK: SYS:NDK\n"
                "Assign INCLUDE: NDK:Include_H\n"
                "Assign INCLUDE_I: NDK:Include_I\n"
                "Assign AUTODOCS: NDK:Autodocs\n"
                "BindDrivers\n"
                "LoadMonDrvs\n"
                "Mount >NIL: DEVS:DOSDrivers/#?\n"
                "AddBuffers >NIL: DH0: 30\n"
                "AddDataTypes REFRESH QUIET\n"
                "IPrefs\n"
                "ConClip\n"
                "Path SYS:C SYS:System SYS:Utilities SYS:Tools SYS:Prefs SYS:Rexxc SYS:REXX SYS:Tests SYS:S NDK:Tools ADD\n"
                "If EXISTS S:User-Startup\n"
                "  Execute S:User-Startup\n"
                "EndIf\n"
                "LoadWB\n"
            )
        with open(os.path.join(sys_dir, "S", "User-Startup"), "w") as f:
            f.write("; User-Startup\n")
        with open(os.path.join(sys_dir, "S", "Shell-Startup"), "w") as f:
            f.write("; Ai X Shell Startup Script\nPrompt \"%N.%S> \"\nAlias ll List ALL\nAlias cls Echo \"*E[2J*E[H\" NOLINE\n")
        with open(os.path.join(sys_dir, "S", "Ed-Startup"), "w") as f:
            f.write("; AmigaOS68k Ed Startup\n")
        for sname, sbody in [
            ("SPat", ".key com/a,pat/a,opt1,opt2\n.bra {\n.ket }\nList {pat} FILES NOHEAD LFORMAT \"{com} *\"%s%s*\" {opt1} {opt2}\" TO T:spat_{$$}.tmp\nExecute T:spat_{$$}.tmp\nDelete >NIL: T:spat_{$$}.tmp\n"),
            ("DPat", ".key com/a,pat/a,opt1,opt2\n.bra {\n.ket }\nList {pat} DIRS NOHEAD LFORMAT \"{com} *\"%s%s*\" {opt1} {opt2}\" TO T:dpat_{$$}.tmp\nExecute T:dpat_{$$}.tmp\nDelete >NIL: T:dpat_{$$}.tmp\n"),
            ("PCD",  ".key dir\n.bra {\n.ket }\nSet _pcd_cur \"`CD`\"\nIf \"{dir}\" EQ \"\"\n  If EXISTS ENV:OLDCD\n    CD \"$OLDCD\"\n  EndIf\nElse\n  CD \"{dir}\"\nEndIf\nSetEnv OLDCD \"$_pcd_cur\"\nUnSet _pcd_cur\n"),
        ]:
            sp = os.path.join(sys_dir, "S", sname)
            with open(sp, "w") as f:
                f.write(sbody)
            os.chmod(sp, 0o755)
        with open(os.path.join(sys_dir, "etc", "hostname"), "w") as f:
            f.write("amiga060\n")
        with open(os.path.join(sys_dir, "etc", "os-release"), "w") as f:
            f.write("NAME=\"AmigaOS68k POSIX+Exec\"\nVERSION=\"3.2.47\"\nID=amigaos68k\nARCH=m68k\n")
        with open(os.path.join(sys_dir, "etc", "profile"), "w") as f:
            f.write(
                "export NDK=/sys/NDK\n"
                "export INCLUDE=/sys/NDK/Include_H\n"
                "export PATH=/usr/local/bin:/usr/bin:/bin:/sbin:/usr/sbin:/sys/NDK/Tools:$PATH\n"
                "export HOME=/root\n"
                "export TMPDIR=/tmp\n"
                "export TERM=vt100\n"
                "export SHELL=/bin/bash\n"
                "export LC_ALL=C\n"
            )

        # Populate clean-room Workbench 3.1/3.2 Fonts (Bitmap/Intellifont/TTF/OTF), GlowIcons, DataTypes, Samples & Apps!
        wb_script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "build_wb_assets.py")
        subprocess.check_call([sys.executable, wb_script, sys_dir])

        # Populate GNU-adapted SYS:NDK and install FlexCat/elf2hunk/ndk-gcc into C: and /usr/local/bin
        ndk_stage = os.path.join(build_dir, "ndk_stage")
        if os.path.isdir(ndk_stage):
            copy_tree_symlinks(ndk_stage, os.path.join(sys_dir, "NDK"))
            for tname in ["FlexCat", "elf2hunk", "ndk-gcc"]:
                tp = os.path.join(ndk_stage, "Tools", tname)
                if os.path.isfile(tp):
                    for dst_dir in [os.path.join(sys_dir, "C"), os.path.join(sys_dir, "usr", "local", "bin")]:
                        dp = os.path.join(dst_dir, tname)
                        shutil.copy2(tp, dp)
                        os.chmod(dp, 0o755)
            print(f"[mkusbimg] Staged SYS:NDK ({dir_size_mb(ndk_stage):.1f} MiB)")
            ex_dir = os.path.join(ndk_stage, "Examples", "AmigaOS68k")
            for src_rel, dst_rel, mode in [
                ("DemoGauge.mcc", "MUI/Libs/mui/DemoGauge.mcc", 0o644),
                ("11_mui_showcase", "MUI/Demos/MUIShowcase", 0o755),
                ("13_amiga_wb_reaction_app", "Tools/ReActionDemo", 0o755),
            ]:
                sp = os.path.join(ex_dir, src_rel)
                if os.path.isfile(sp):
                    dp = os.path.join(sys_dir, dst_rel)
                    os.makedirs(os.path.dirname(dp), exist_ok=True)
                    shutil.copy2(sp, dp)
                    os.chmod(dp, mode)
            mg = os.path.join(ndk_stage, "Docs", "MUI.guide")
            if os.path.isfile(mg):
                dp = os.path.join(sys_dir, "MUI", "Docs", "MUI.guide")
                os.makedirs(os.path.dirname(dp), exist_ok=True)
                shutil.copy2(mg, dp)

        # 3 Sample AMPL OS Plugins
        with open(os.path.join(sys_dir, "Plugins", "hello_cmd.plugin"), "w") as f:
            f.write("AMPL\nNAME=HelloCmd\nVERSION=1.0\nKIND=DOS\nCMD=HelloPlug\nEXEC=Echo \"[Plugin HelloCmd] Dynamic AMPL DOS plugin active!\"\n")
        with open(os.path.join(sys_dir, "Plugins", "iff_meta.plugin"), "w") as f:
            f.write("AMPL\nNAME=IFFMeta\nVERSION=1.0\nKIND=DATATYPE\nCMD=IFFInfo\nEXEC=Echo \"[Plugin IFFMeta] EA IFF-85 ILBM/8SVX DataType ready!\"\n")
        with open(os.path.join(sys_dir, "Plugins", "rexx_math.plugin"), "w") as f:
            f.write("AMPL\nNAME=RexxMath\nVERSION=1.0\nKIND=AREXX\nCMD=RxSquare\nEXEC=SAY 'ARexx Plugin OK! 12*12=' || 12*12\n")
        with open(os.path.join(sys_dir, "Plugins", "web_accel.plugin"), "w") as f:
            f.write("AMPL\nNAME=WebAccel\nVERSION=1.2\nKIND=WEB\nCMD=WebCacheInfo\nEXEC=Echo \"[Plugin WebAccel] AmigaWeb 1.2 DataTypes+GlyphCache+RAD active!\"\n")

        # Sample ARexx scripts
        with open(os.path.join(sys_dir, "REXX", "test_ipc.rexx"), "w") as f:
            f.write(
                "/* ARexx Exec MsgPort IPC & BIF test */\n"
                "SAY 'ARexx Ports: ' || SHOW('P')\n"
                "SAY 'ARexx Libs: ' || SHOW('L')\n"
                "A = 10 + 32\n"
                "SAY 'ARexx Math: 10+32=' || A || ' HEX=' || D2X(A)\n"
                "SAY 'ARexx UPPER: ' || UPPER('amigaos68k')\n"
                "ADDRESS COMMAND 'Echo [AREXX-IPC] Sent via Exec MsgPort to COMMAND!'\n"
                "SAY '[AREXX] PASS!'\n"
            )
        rexx_scripts = {
            "sysinfo.rexx": (
                "/* Query live AmigaOS 68k subsystems via ARexx */\n"
                "OPTIONS RESULTS\n"
                "ADDRESS WORKBENCH 'VERSION'; SAY 'WB=' || RESULT\n"
                "ADDRESS WORKBENCH 'GETATTR PORTS.COUNT'; SAY 'PORTS=' || RESULT\n"
                "ADDRESS HIGHMEM 'INFO'; SAY 'HMEM=' || RESULT\n"
                "ADDRESS DATATYPES 'COUNT'; SAY 'DT=' || RESULT\n"
                "ADDRESS COMMODITIES 'COUNT'; SAY 'CX=' || RESULT\n"
                "ADDRESS AUDIO 'STATUS'; SAY 'AUDIO=' || RESULT\n"
                "ADDRESS MIDI 'STATUS'; SAY 'MIDI=' || RESULT\n"
                "ADDRESS SCANNER 'STATUS'; SAY 'SCAN=' || RESULT\n"
                "ADDRESS PRINTER 'GET'; SAY 'PRN=' || RESULT\n"
                "SAY '[SYSINFO] PASS'\n"
            ),
            "theme_switch.rexx": (
                "/* Live Workbench theme switcher via ARexx */\n"
                "OPTIONS RESULTS\n"
                "PARSE ARG preset\n"
                "IF preset = '' THEN preset = 'OS32'\n"
                "ADDRESS PREFS 'THEME ' || preset\n"
                "SAY 'THEME=' || RESULT\n"
                "ADDRESS WORKBENCH 'GETATTR THEME.STYLE'\n"
                "SAY 'STYLE=' || RESULT\n"
            ),
            "commodity_ctl.rexx": (
                "/* Query and toggle Commodities via ARexx */\n"
                "OPTIONS RESULTS\n"
                "ADDRESS COMMODITIES 'COUNT'; SAY 'CX_COUNT=' || RESULT\n"
                "ADDRESS COMMODITIES 'LIST'; SAY 'CX_LIST=' || RESULT\n"
                "SAY '[CXCTL] PASS'\n"
            ),
            "browser_open.rexx": (
                "/* Control AmigaWeb 1.5 via AMIGAWEB.1 ARexx port */\n"
                "OPTIONS RESULTS\n"
                "PARSE ARG url\n"
                "IF url ~= '' THEN ADDRESS AMIGAWEB.1 'OPENURL ' || url\n"
                "ADDRESS AMIGAWEB.1 'VERSION'; SAY 'AW_VER=' || RESULT\n"
                "ADDRESS AMIGAWEB.1 'GETURL'; SAY 'AW_URL=' || RESULT\n"
            ),
            "helper_math.rexx": (
                "/* External ARexx function helper: helper_math(a, b) -> a * b */\n"
                "PARSE ARG a, b\n"
                "IF a = '' THEN a = 0\n"
                "IF b = '' THEN b = 1\n"
                "RETURN a * b\n"
            ),
            "net_diag.rexx": (
                "/* Query NET, CLOCK.1, STORAGE ports and rexxdossupport/rexxreqtools BIFs */\n"
                "OPTIONS RESULTS\n"
                "ADDRESS NET 'STATUS'; SAY 'NET=' || RESULT\n"
                "ADDRESS CLOCK.1 'DATE'; c_dt = RESULT\n"
                "ADDRESS CLOCK.1 'TIME'; c_tm = RESULT\n"
                "ADDRESS CLOCK.1 'TIMESTAMP'; c_ts = RESULT\n"
                "SAY 'CLOCK=' || c_dt c_tm c_ts\n"
                "ADDRESS STORAGE 'VOLUMES'; SAY 'VOLS=' || RESULT\n"
                "ADDRESS STORAGE 'ASSIGNS'; SAY 'ASGN=' || RESULT\n"
                "sv = SETVAR('RX_DIAG_TMP', 'hello_rexx')\n"
                "gv = GETVAR('RX_DIAG_TMP')\n"
                "dv = DELETEVAR('RX_DIAG_TMP')\n"
                "ap = ADDPART('SYS:REXX', 'sysinfo.rexx')\n"
                "pp = PATHPART(ap); fp = FILEPART(ap)\n"
                "mp = MATCHPATTERN('#?.rexx', fp)\n"
                "SAY 'DOSBIF=' || sv gv dv pp fp mp\n"
                "rq = RTEZREQUEST('ARexx diag check', 'OK', 'Diag', 'NOUI')\n"
                "rs = RTGETSTRING('amiga_def')\n"
                "rl = RTGETLONG(42)\n"
                "rf = RTFILEREQUEST('SYS:REXX', 'net_diag.rexx', 'Pick', 'NOUI')\n"
                "SAY 'RTBIF=' || rq rs rl rf\n"
                "SAY 'LIBS=' || SHOW('L')\n"
                "IF gv = 'hello_rexx' & dv = 1 & mp = 1 & rq = 1 & rs = 'amiga_def' & rl = 42 THEN SAY '[NETDIAG] PASS'\n"
            ),
            "amigawork_ctl.rexx": (
                "/* Inspect live AmigaWork / BP7IDE / AmigaWeb ARexx ports */\n"
                "OPTIONS RESULTS\n"
                "PARSE ARG target\n"
                "IF target ~= '' THEN DO\n"
                "  IF SHOW('P', target) THEN DO\n"
                "    ADDRESS VALUE target\n"
                "    'VERSION'; SAY target || ' VER=' || RESULT\n"
                "    'HELP'; SAY target || ' HELP=' || RESULT\n"
                "  END\n"
                "  ELSE SAY target || ' NOT RUNNING'\n"
                "  EXIT 0\n"
                "END\n"
                "ports = 'AMIGAWEB.1 AMIWORK.1 AMIGAJSON.1 AMIGAPDF.1 AMIGAMD.1 AMITELNET.1 AMIGAFTP.1 AMIGAWEBIRC.1 BPIDE.1'\n"
                "found = 0\n"
                "DO i = 1 TO WORDS(ports)\n"
                "  p = WORD(ports, i)\n"
                "  IF SHOW('P', p) THEN DO\n"
                "    ADDRESS VALUE p; 'VERSION'\n"
                "    SAY p || '=' || RESULT\n"
                "    found = found + 1\n"
                "  END\n"
                "END\n"
                "SAY 'ACTIVE_APPS=' || found\n"
            ),
        }
        for sname, sbody in rexx_scripts.items():
            with open(os.path.join(sys_dir, "REXX", sname), "w") as f:
                f.write(sbody)

        # Copy Amiga Hunk LVO test & m68k POSIX ELF test binaries
        shutil.copy2(os.path.join(build_dir, "hunk_lvo_test"), os.path.join(sys_dir, "Tests", "hunk_lvo_test"))
        for extra_t in ["wb_lvo_test", "bsdsocket_lvo_test", "amiga32_lvo_test", "rexx_lvo_test", "rexx_class_test", "setcpu_test", "aminet_libs_test", "wave3_dev_test", "port_redir_test"]:
            tp = os.path.join(build_dir, extra_t)
            if os.path.exists(tp):
                shutil.copy2(tp, os.path.join(sys_dir, "Tests", extra_t))
        # Stage clean-room on-disk Aminet Hunk shared libraries (0 B ROM cost)
        al_dir = os.path.join(build_dir, "aminet_libs")
        if os.path.isdir(al_dir):
            os.makedirs(os.path.join(sys_dir, "Libs", "Compressors"), exist_ok=True)
            copied_al = 0
            for root_d, _, files in os.walk(al_dir):
                for fn in files:
                    if not fn.endswith(".library"):
                        continue
                    sp = os.path.join(root_d, fn)
                    rel = os.path.relpath(sp, al_dir)
                    dp = os.path.join(sys_dir, "Libs", rel)
                    os.makedirs(os.path.dirname(dp), exist_ok=True)
                    shutil.copy2(sp, dp)
                    os.chmod(dp, 0o644)
                    copied_al += 1
            print(f"[mkusbimg] Staged {copied_al} on-disk Aminet Hunk .library files in SYS:Libs/")
        # Stage custom 68k Hunk redirection .device drivers (0 B ROM cost)
        rd_dir = os.path.join(build_dir, "redir_devs")
        if os.path.isdir(rd_dir):
            os.makedirs(os.path.join(sys_dir, "Devs"), exist_ok=True)
            copied_rd = 0
            for fn in sorted(os.listdir(rd_dir)):
                if not fn.endswith(".device"):
                    continue
                sp = os.path.join(rd_dir, fn)
                dp = os.path.join(sys_dir, "Devs", fn)
                shutil.copy2(sp, dp)
                os.chmod(dp, 0o644)
                copied_rd += 1
            print(f"[mkusbimg] Staged {copied_rd} on-disk 68k Hunk .device driver(s) in SYS:Devs/")
        shutil.copy2(os.path.join(build_dir, "posix_test.elf"), os.path.join(sys_dir, "Tests", "posix_test.elf"))
        for gt in ["glibc_compliance_test_static", "glibc_compliance_test_dyn", "libglt_plugin.so",
                   "test_libstdcxx", "test_libcxx", "test_compression",
                   "test_openssl", "test_libressl", "test_gnutls", "test_libxml2", "test_ncurses",
                   "test_mesa3d"]:
            gp = os.path.join(build_dir, gt)
            if os.path.exists(gp):
                shutil.copy2(gp, os.path.join(sys_dir, "Tests", gt))
        aw_bin = os.path.join(build_dir, "amigaweb")
        if os.path.isfile(aw_bin):
            aw_dst = os.path.join(sys_dir, "usr", "bin", "amigaweb")
            os.makedirs(os.path.dirname(aw_dst), exist_ok=True)
            shutil.copy2(aw_bin, aw_dst)
            os.chmod(aw_dst, 0o755)
            print(f"[mkusbimg] Staged /usr/bin/amigaweb ({os.path.getsize(aw_dst) // 1024} KiB)")
        for aw_app in ("amigawebirc", "amitelnet", "amigaftp60", "amijs", "amiwork",
                       "amigamarkdown", "amigajson", "amigapdf", "aixhelp", "amidock", "sysspeed",
                       "aminetsearch", "aixdev", "amigaconv", "aixasm",
                       "boingball", "bobsdemo", "pascalsprites", "memacs", "wbmenuedit",
                       "amigithub", "mesa3ddemo"):
            sp = os.path.join(build_dir, aw_app)
            if os.path.isfile(sp):
                dp = os.path.join(sys_dir, "usr", "bin", aw_app)
                os.makedirs(os.path.dirname(dp), exist_ok=True)
                shutil.copy2(sp, dp)
                os.chmod(dp, 0o755)
                print(f"[mkusbimg] Staged /usr/bin/{aw_app} ({os.path.getsize(dp) // 1024} KiB)")
        _pas_spr_src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                                    "pascal", "examples", "pascal_sprite_demo.pas")
        if os.path.isfile(_pas_spr_src):
            _demo_dir = os.path.join(sys_dir, "Demos")
            os.makedirs(_demo_dir, exist_ok=True)
            shutil.copy2(_pas_spr_src, os.path.join(_demo_dir, "pascal_sprite_demo.pas"))
            print("[mkusbimg] Staged SYS:Demos/pascal_sprite_demo.pas")
        if os.path.isfile(os.path.join(sys_dir, "usr", "bin", "aixasm")):
            ub = os.path.join(sys_dir, "usr", "bin")
            for sym_nm in ("asm60", "disasm60", "aixmon", "hunkview"):
                sp = os.path.join(ub, sym_nm)
                if os.path.lexists(sp):
                    os.unlink(sp)
                os.symlink("aixasm", sp)
        if os.path.isfile(os.path.join(sys_dir, "usr", "bin", "memacs")):
            ub = os.path.join(sys_dir, "usr", "bin")
            for sym_nm in ("MEmacs", "emacs", "uemacs"):
                sp = os.path.join(ub, sym_nm)
                if os.path.lexists(sp):
                    os.unlink(sp)
                os.symlink("memacs", sp)
        if os.path.isfile(os.path.join(sys_dir, "usr", "bin", "wbmenuedit")):
            ub = os.path.join(sys_dir, "usr", "bin")
            for sym_nm in ("WBMenuPrefs", "MenuEditor"):
                sp = os.path.join(ub, sym_nm)
                if os.path.lexists(sp):
                    os.unlink(sp)
                os.symlink("wbmenuedit", sp)
        if os.path.isfile(os.path.join(sys_dir, "usr", "bin", "amigithub")):
            ub = os.path.join(sys_dir, "usr", "bin")
            for sym_nm in ("GitHub", "AiXGitHub", "AmiGitHub", "ghgui"):
                sp = os.path.join(ub, sym_nm)
                if os.path.lexists(sp):
                    os.unlink(sp)
                os.symlink("amigithub", sp)
        if os.path.isfile(os.path.join(sys_dir, "usr", "bin", "mesa3ddemo")):
            ub = os.path.join(sys_dir, "usr", "bin")
            for sym_nm in ("Mesa3DDemo", "gldemo", "vkdemo"):
                sp = os.path.join(ub, sym_nm)
                if os.path.lexists(sp):
                    os.unlink(sp)
                os.symlink("mesa3ddemo", sp)
        if os.path.isfile(os.path.join(sys_dir, "usr", "bin", "git")):
            c_dir = os.path.join(sys_dir, "C")
            os.makedirs(c_dir, exist_ok=True)
            git_c = os.path.join(c_dir, "git")
            if os.path.lexists(git_c):
                os.unlink(git_c)
            os.symlink("/usr/bin/git", git_c)
        # Stage 68060 assembly system includes (.i) and example sources
        _repo_root_asm = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        asm_inc_src = os.path.join(_repo_root_asm, "ndk", "include_asm")
        if os.path.isdir(asm_inc_src):
            for rel_dst in (("NDK", "Include_I"), ("Include", "Asm")):
                dst_inc = os.path.join(sys_dir, *rel_dst)
                copy_tree_symlinks(asm_inc_src, dst_inc)
            print("[mkusbimg] Staged 68060 assembly includes -> SYS:NDK/Include_I/ & SYS:Include/Asm/")
        asm_ex_src = os.path.join(_repo_root_asm, "apps", "aixasm", "examples")
        if os.path.isdir(asm_ex_src):
            dst_ex = os.path.join(sys_dir, "Examples", "Asm")
            copy_tree_symlinks(asm_ex_src, dst_ex)
            print("[mkusbimg] Staged 68060 assembly examples -> SYS:Examples/Asm/")
        rexx_dir = os.path.join(sys_dir, "REXX")
        os.makedirs(rexx_dir, exist_ok=True)
        with open(os.path.join(rexx_dir, "aixasm_demo.rexx"), "w", encoding="utf-8", newline="\n") as rf:
            rf.write(
                "/* AiXAsm 1.0 ARexx Automation Demo */\n"
                "OPTIONS RESULTS\n"
                "IF SHOW('P', 'AIXASM.1') THEN DO\n"
                "  ADDRESS 'AIXASM.1'\n"
                "  'STATUS'; SAY 'AiXAsm status:' RESULT\n"
                "  'ASSEMBLE'; SAY 'Assemble:' RESULT\n"
                "  'PROFILE'; SAY 'Profile:' RESULT\n"
                "  'AISEARCH 68060 pOEP pairing'; SAY 'AI:' RESULT\n"
                "END\n"
                "ELSE DO\n"
                "  ADDRESS COMMAND\n"
                "  '/usr/bin/aixasm --rexx-cmd \"STATUS\"'; SAY 'AiXAsm status:' RESULT\n"
                "  '/usr/bin/aixasm --rexx-cmd \"ASSEMBLE\"'; SAY 'Assemble:' RESULT\n"
                "  '/usr/bin/aixasm --rexx-cmd \"PROFILE\"'; SAY 'Profile:' RESULT\n"
                "  '/usr/bin/aixasm --rexx-cmd \"AISEARCH 68060 pOEP pairing\"'; SAY 'AI:' RESULT\n"
                "END\n"
                "EXIT 0\n"
            )
        # Stage all 10 PDF manuals + catalog.txt for AiXHelp & AmigaPDF
        _repo_root_pdf = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        pdf_src_dir = os.path.join(_repo_root_pdf, "docs", "pdf")
        if os.path.isdir(pdf_src_dir):
            pdf_dst_dir = os.path.join(sys_dir, "Documentation", "PDF")
            os.makedirs(pdf_dst_dir, exist_ok=True)
            pdf_cnt = 0
            for pfn in sorted(os.listdir(pdf_src_dir)):
                if pfn.endswith(".pdf") or pfn == "catalog.txt":
                    shutil.copy2(os.path.join(pdf_src_dir, pfn), os.path.join(pdf_dst_dir, pfn))
                    if pfn.endswith(".pdf"):
                        pdf_cnt += 1
            print(f"[mkusbimg] Staged {pdf_cnt} PDF manuals + catalog.txt -> SYS:Documentation/PDF/")
        gd_bin = os.path.join(build_dir, "gdrived")
        if os.path.isfile(gd_bin):
            gd_dst = os.path.join(sys_dir, "usr", "sbin", "gdrived")
            os.makedirs(os.path.dirname(gd_dst), exist_ok=True)
            shutil.copy2(gd_bin, gd_dst)
            os.chmod(gd_dst, 0o755)
            print(f"[mkusbimg] Staged /usr/sbin/gdrived ({os.path.getsize(gd_bin) // 1024} KiB)")

        repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        bpc_bin = os.path.join(build_dir, "bpc")
        bp_ide_bin = os.path.join(build_dir, "bp")
        if os.path.isfile(bpc_bin):
            ub = os.path.join(sys_dir, "usr", "bin")
            os.makedirs(ub, exist_ok=True)
            shutil.copy2(bpc_bin, os.path.join(ub, "bpc"))
            os.chmod(os.path.join(ub, "bpc"), 0o755)
            for sym_nm in ["tpc", "fpc"]:
                sp = os.path.join(ub, sym_nm)
                if os.path.lexists(sp):
                    os.unlink(sp)
                os.symlink("bpc", sp)
            print(f"[mkusbimg] Staged /usr/bin/bpc (+ tpc, fpc symlinks, {os.path.getsize(bpc_bin) // 1024} KiB)")
        if os.path.isfile(bp_ide_bin):
            ub = os.path.join(sys_dir, "usr", "bin")
            os.makedirs(ub, exist_ok=True)
            shutil.copy2(bp_ide_bin, os.path.join(ub, "bp"))
            os.chmod(os.path.join(ub, "bp"), 0o755)
            fp_sym = os.path.join(ub, "fp")
            if os.path.lexists(fp_sym):
                os.unlink(fp_sym)
            os.symlink("bp", fp_sym)
            print(f"[mkusbimg] Staged /usr/bin/bp (+ fp symlink, {os.path.getsize(bp_ide_bin) // 1024} KiB)")
        bp7_dst = os.path.join(sys_dir, "usr", "share", "bp7")
        bp7_lib_dst = os.path.join(bp7_dst, "lib")
        os.makedirs(bp7_lib_dst, exist_ok=True)
        for lib_nm in ["libbp7rtl_amiga.a", "libbp7rtl_posix.a", "libbp7sdk_amiga.a", "libbp7sdk_posix.a"]:
            lp = os.path.join(build_dir, lib_nm)
            if os.path.isfile(lp):
                shutil.copy2(lp, os.path.join(bp7_lib_dst, lib_nm))
        for sub_nm in ["include", "units", "examples"]:
            sd = os.path.join(repo_root, "pascal", sub_nm)
            if os.path.isdir(sd):
                copy_tree_symlinks(sd, os.path.join(bp7_dst, sub_nm))

        # Size PFS3 partition AFTER populating sys_dir (sysroot + wb_assets + SYS:NDK)
        sr_mb = dir_size_mb(sys_dir)
        raw_mb = max(96, int(math.ceil(sr_mb * 1.45)) + 64)
        sys_mb = ((raw_mb + 15) // 16) * 16
        sys_secs = sys_mb * 2048
        total_mb = 2 + esp_mb + sys_mb + 2
        print(f"[mkusbimg] Total populated sys_dir: {sr_mb:.1f} MiB -> PFS3 partition {sys_mb} MiB (image {total_mb} MiB)")

        # 3. Assemble final GPT USB disk image
        with open(out_img, "wb") as f:
            f.truncate(total_mb * 1024 * 1024)
        subprocess.check_call([
            "sgdisk", "-o",
            "-n", f"1:{esp_lba}:+{esp_mb}M", "-t", "1:EF00", "-c", "1:ESP",
            "-n", f"2:{sys_lba}:+{sys_mb}M", "-t", "2:8300", "-c", "2:AmigaSys",
            out_img
        ], stdout=subprocess.DEVNULL)
        with open(out_img, "r+b") as out, open(esp_img, "rb") as src:
            out.seek(esp_lba * 512)
            out.write(src.read())

        # Format & populate PFS3 partition 2 directly inside the GPT disk image!
        subprocess.check_call([
            fs_tool, "mkpfs3", out_img, str(sys_lba), str(sys_secs), "AmigaSys", sys_dir
        ])
    print(f"Built bootable GPT UEFI USB image: {out_img} ({os.path.getsize(out_img) // (1024*1024)} MiB)")

if __name__ == "__main__":
    main()
