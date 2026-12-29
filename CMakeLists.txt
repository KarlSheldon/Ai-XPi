cmake_minimum_required(VERSION 3.20)
project(AmigaOS68k C)

option(BUILD_HOST_TESTS "Build host unit tests (cpu_m68060, filesystems)" ON)
option(BUILD_UEFI_TARGET "Build BOOTX64.EFI, ukernel.elf, and .kmod drivers" ON)
option(BUILD_M68K_OS "Build 68060 Kickstart 3.1 + Kernel + AmigaDOS + ARexx + Tests" ON)
option(BUILD_USB_IMAGE "Assemble GPT UEFI USB boot image" ON)

set(CMAKE_C_STANDARD 11)

# 1. Host unit tests & tools (works natively with MSVC on Windows 11 AND Clang/GCC on Linux!)
if(BUILD_HOST_TESTS)
    enable_testing()
    add_executable(test_m68060
        cpu_m68060/core/cpu_060.c
        cpu_m68060/fpu/fpu_soft80.c
        cpu_m68060/fpu/fline_060.c
        cpu_m68060/mmu/mmu_060.c
        cpu_m68060/jit/jit_x86_64.c
        cpu_m68060/paravirt/pv_hmem.c
        host_ukernel/mm/mem_map.c
        host_ukernel/drivers/gpu_hw_common.c
        tests/cpu_m68060/test_m68060.c
    )
    target_include_directories(test_m68060 PRIVATE cpu_m68060/include host_ukernel/include)
    if(UNIX)
        target_link_libraries(test_m68060 PRIVATE m)
    endif()
    add_test(NAME mc68060_cpu_fpu_mmu COMMAND test_m68060)

    add_executable(test_m68060_jit
        cpu_m68060/core/cpu_060.c
        cpu_m68060/fpu/fpu_soft80.c
        cpu_m68060/fpu/fline_060.c
        cpu_m68060/mmu/mmu_060.c
        cpu_m68060/jit/jit_x86_64.c
        tests/cpu_m68060/test_m68060_jit.c
    )
    target_include_directories(test_m68060_jit PRIVATE cpu_m68060/include)
    if(UNIX)
        target_link_libraries(test_m68060_jit PRIVATE m)
    endif()
    add_test(NAME mc68060_jit_equiv_and_bench COMMAND test_m68060_jit)

    add_executable(test_chipset_hle
        cpu_m68060/chipset/amiga_chipset_hle.c
        tests/cpu_m68060/test_chipset_hle.c
    )
    target_include_directories(test_chipset_hle PRIVATE cpu_m68060/include)
    add_test(NAME amiga_chipset_hle COMMAND test_chipset_hle)

    add_executable(run_68060_host
        cpu_m68060/core/cpu_060.c
        cpu_m68060/fpu/fpu_soft80.c
        cpu_m68060/fpu/fline_060.c
        cpu_m68060/mmu/mmu_060.c
        cpu_m68060/jit/jit_x86_64.c
        tests/cpu_m68060/run_68060_host.c
    )
    target_include_directories(run_68060_host PRIVATE cpu_m68060/include)
    if(UNIX)
        target_compile_definitions(run_68060_host PRIVATE _FILE_OFFSET_BITS=64)
    endif()

    add_executable(fs_host_tool
        filesystems/partition/part_engine.c
        filesystems/pfs3/pfs3_fs.c
        filesystems/amigafs/amigafs.c
        filesystems/modules/fat_fs.c
        filesystems/modules/ext_fs.c
        filesystems/modules/exfat_fs.c
        filesystems/modules/ntfs_fs.c
        filesystems/modules/hfsplus_fs.c
        filesystems/modules/other_fs.c
        tests/filesystems/fs_host_tool.c
    )
    target_include_directories(fs_host_tool PRIVATE filesystems/include)
    if(UNIX)
        target_compile_definitions(fs_host_tool PRIVATE _FILE_OFFSET_BITS=64)
    endif()
    add_test(NAME multifs_and_partitions COMMAND fs_host_tool selftest)

    add_executable(test_workbench_subsystems
        kickstart/libs/utility_lib.c
        kickstart/libs/keymap_locale_lib.c
        kickstart/libs/iffparse_lib.c
        kickstart/libs/icon_lib.c
        kickstart/libs/font_amiga_bullet.c
        kickstart/libs/font_ttf_otf.c
        kickstart/libs/graphics_layers.c
        m68k_kernel/rtg/rtg_cgx_p96.c
        m68k_kernel/audio/ahi_device.c
        m68k_kernel/midi/midi_subsystem.c
        kickstart/libs/printer_pdf.c
        m68k_kernel/printer/printer_vendors.c
        m68k_kernel/scanner/dt_pic_encoders.c
        m68k_kernel/scanner/scanner_vendors.c
        kickstart/libs/datatypes_lib.c
        kickstart/libs/datatypes_web.c
        kickstart/libs/dt_retro_platforms.c
        kickstart/libs/dt_pc_unix_platforms.c
        kickstart/libs/dt_audio_codecs.c
        kickstart/libs/dt_video_codecs.c
        kickstart/libs/dt_archive_codecs.c
        filesystems/partition/part_engine.c
        filesystems/pfs3/pfs3_fs.c
        filesystems/amigafs/amigafs.c
        filesystems/modules/fat_fs.c
        filesystems/modules/ext_fs.c
        filesystems/modules/exfat_fs.c
        filesystems/modules/ntfs_fs.c
        filesystems/modules/hfsplus_fs.c
        filesystems/modules/other_fs.c
        filesystems/modules/dt_diskimage.c
        kickstart/libs/commodities_lib.c
        kickstart/libs/amigaguide_lib.c
        kickstart/libs/math_libs.c
        kickstart/libs/boopsi_core.c
        kickstart/libs/mui_core.c
        kickstart/libs/mui_layout_draw.c
        kickstart/libs/mui_widgets.c
        kickstart/libs/mui_lists.c
        kickstart/libs/mui_mcc.c
        kickstart/libs/ext_compat_libs.c
        kickstart/libs/reaction_classes.c
        kickstart/libs/os32_gfx_ext.c
        kickstart/libs/os32_libs_ext.c
        kickstart/libs/narrator_synth.c
        m68k_kernel/gui/win_toolbar_core.c
        m68k_kernel/gui/gels_bobs_engine.c
        m68k_kernel/gui/gfx_screen_sprite_engine.c
        m68k_kernel/gui/classact_ext.c
        m68k_kernel/gui/theme_engine.c
        m68k_kernel/gui/iconset_engine.c
        workbench/prefs/wb_prefs_iff.c
        tests/workbench/test_workbench_subsystems.c
    )
    target_include_directories(test_workbench_subsystems PRIVATE
        kickstart/include workbench/include filesystems/include m68k_kernel/include)
    find_program(HOST_PY3 NAMES python3 python REQUIRED)
    add_custom_target(wb_assets_gen ALL
        COMMAND ${HOST_PY3} ${CMAKE_SOURCE_DIR}/image/build_wb_assets.py ${CMAKE_BINARY_DIR}/wb_assets
        DEPENDS image/build_wb_assets.py image/build_iconsets.py
    )
    add_test(NAME workbench_subsystems COMMAND test_workbench_subsystems ${CMAKE_BINARY_DIR}/wb_assets)

    add_executable(test_tcpip_stack
        m68k_kernel/net/tcpip_stack.c
        tests/net/test_tcpip_stack.c
    )
    target_include_directories(test_tcpip_stack PRIVATE m68k_kernel/include)
    target_compile_definitions(test_tcpip_stack PRIVATE K68_NET_HOST_TEST)
    add_test(NAME tcpip_bsdsocket_stack COMMAND test_tcpip_stack)

    add_executable(test_wifi_wpa
        host_ukernel/drivers/wpa2.c
        host_ukernel/drivers/wifi_drivers.c
        tests/net/test_wifi_wpa.c
    )
    target_include_directories(test_wifi_wpa PRIVATE host_ukernel/include)
    target_compile_definitions(test_wifi_wpa PRIVATE WPA2_HOST_TEST WIFI_HOST_TEST)
    add_test(NAME wifi_wpa_drivers COMMAND test_wifi_wpa)

    add_executable(test_aixasm
        apps/aixasm/aixasm_syntax.c
        apps/aixasm/aixasm_hunk.c
        apps/aixasm/aixasm_asm.c
        apps/aixasm/aixasm_disasm.c
        apps/aixasm/aixasm_dbg.c
        apps/aixasm/aixasm_mon.c
        apps/aixasm/aixasm_gemini.c
        cpu_m68060/core/cpu_060.c
        cpu_m68060/fpu/fline_060.c
        cpu_m68060/fpu/fpu_soft80.c
        cpu_m68060/mmu/mmu_060.c
        tests/aixasm/test_aixasm.c
    )
    target_include_directories(test_aixasm PRIVATE apps/aixasm cpu_m68060/include)
    add_test(NAME aixasm_68060_suite COMMAND test_aixasm ${CMAKE_SOURCE_DIR})

    add_executable(elf2hunk ndk/tools/elf2hunk.c)
    add_executable(flexcat ndk/tools/flexcat.c)
    if(UNIX)
        add_executable(bpc_host
            pascal/compiler/pas_lexer.c
            pascal/compiler/pas_types.c
            pascal/compiler/pas_parser.c
            pascal/compiler/pas_codegen.c
            pascal/compiler/pas_driver.c
        )
        target_include_directories(bpc_host PRIVATE pascal/compiler)
        target_compile_options(bpc_host PRIVATE -O2 -Wall)
    endif()

    if(MSVC)
        foreach(_t test_m68060 test_m68060_jit test_chipset_hle run_68060_host fs_host_tool test_workbench_subsystems test_tcpip_stack elf2hunk flexcat)
            target_compile_definitions(${_t} PRIVATE _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE)
            target_compile_options(${_t} PRIVATE /W3 /wd4244 /wd4267)
        endforeach()
    endif()
endif()

# 2. UEFI BOOTX64.EFI + Bare-metal x86_64 ukernel.elf + sample_drv.kmod
if(BUILD_UEFI_TARGET)
    find_program(CLANG_EXE clang REQUIRED)
    find_program(LLD_LINK_EXE lld-link REQUIRED)
    find_program(LD_LLD_EXE ld.lld REQUIRED)

    set(BOOTX64_OBJ ${CMAKE_BINARY_DIR}/bootx64.obj)
    set(BOOTX64_EFI ${CMAKE_BINARY_DIR}/BOOTX64.EFI)
    add_custom_command(
        OUTPUT ${BOOTX64_EFI}
        COMMAND ${CLANG_EXE} --target=x86_64-unknown-windows -ffreestanding -fno-stack-protector
                -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -fshort-wchar -O2 -Wall
                -c ${CMAKE_SOURCE_DIR}/boot/efi/bootx64.c -o ${BOOTX64_OBJ}
        COMMAND ${LLD_LINK_EXE} /subsystem:efi_application /entry:efi_main /nodefaultlib
                /dynamicbase:no /out:${BOOTX64_EFI} ${BOOTX64_OBJ}
        DEPENDS boot/efi/bootx64.c boot/efi/efi_types.h host_ukernel/include/bootinfo.h
    )
    add_custom_target(bootx64_efi ALL DEPENDS ${BOOTX64_EFI})

    set(SAMPLE_KMOD ${CMAKE_BINARY_DIR}/sample_drv.kmod)
    set(GFX_KMOD ${CMAKE_BINARY_DIR}/gfx_rtg.kmod)
    set(INTEL_KMOD ${CMAKE_BINARY_DIR}/gpu_intel.kmod)
    set(AMD_KMOD ${CMAKE_BINARY_DIR}/gpu_amd.kmod)
    set(NV_KMOD ${CMAKE_BINARY_DIR}/gpu_nvidia.kmod)
    set(AC97_KMOD ${CMAKE_BINARY_DIR}/audio_ac97.kmod)
    set(PRN_KMOD ${CMAKE_BINARY_DIR}/printer_spool.kmod)
    set(KMOD_FLAGS --target=x86_64-unknown-elf -ffreestanding -mno-red-zone
                   -mno-sse -mno-sse2 -mno-mmx -mgeneral-regs-only -fno-pic
                   -fno-stack-protector -O2 -Wall -I${CMAKE_SOURCE_DIR}/host_ukernel/include)
    add_custom_command(
        OUTPUT ${SAMPLE_KMOD}
        COMMAND ${CLANG_EXE} ${KMOD_FLAGS} -c ${CMAKE_SOURCE_DIR}/host_ukernel/drivers/sample_kmod.c -o ${SAMPLE_KMOD}
        DEPENDS host_ukernel/drivers/sample_kmod.c
    )
    add_custom_command(
        OUTPUT ${GFX_KMOD}
        COMMAND ${CLANG_EXE} ${KMOD_FLAGS} -c ${CMAKE_SOURCE_DIR}/host_ukernel/drivers/kmods/gfx_rtg_kmod.c -o ${GFX_KMOD}
        DEPENDS host_ukernel/drivers/kmods/gfx_rtg_kmod.c host_ukernel/include/ukernel.h host_ukernel/include/gpu_hw.h
    )
    add_custom_command(
        OUTPUT ${INTEL_KMOD}
        COMMAND ${CLANG_EXE} ${KMOD_FLAGS} -c ${CMAKE_SOURCE_DIR}/host_ukernel/drivers/kmods/gpu_intel_kmod.c -o ${INTEL_KMOD}
        DEPENDS host_ukernel/drivers/kmods/gpu_intel_kmod.c host_ukernel/include/ukernel.h host_ukernel/include/gpu_hw.h
    )
    add_custom_command(
        OUTPUT ${AMD_KMOD}
        COMMAND ${CLANG_EXE} ${KMOD_FLAGS} -c ${CMAKE_SOURCE_DIR}/host_ukernel/drivers/kmods/gpu_amd_kmod.c -o ${AMD_KMOD}
        DEPENDS host_ukernel/drivers/kmods/gpu_amd_kmod.c host_ukernel/include/ukernel.h host_ukernel/include/gpu_hw.h
    )
    add_custom_command(
        OUTPUT ${NV_KMOD}
        COMMAND ${CLANG_EXE} ${KMOD_FLAGS} -c ${CMAKE_SOURCE_DIR}/host_ukernel/drivers/kmods/gpu_nvidia_kmod.c -o ${NV_KMOD}
        DEPENDS host_ukernel/drivers/kmods/gpu_nvidia_kmod.c host_ukernel/include/ukernel.h host_ukernel/include/gpu_hw.h
    )
    add_custom_command(
        OUTPUT ${AC97_KMOD}
        COMMAND ${CLANG_EXE} ${KMOD_FLAGS} -c ${CMAKE_SOURCE_DIR}/host_ukernel/drivers/kmods/audio_ac97_kmod.c -o ${AC97_KMOD}
        DEPENDS host_ukernel/drivers/kmods/audio_ac97_kmod.c host_ukernel/include/ukernel.h
    )
    add_custom_command(
        OUTPUT ${PRN_KMOD}
        COMMAND ${CLANG_EXE} ${KMOD_FLAGS} -c ${CMAKE_SOURCE_DIR}/host_ukernel/drivers/kmods/printer_spool_kmod.c -o ${PRN_KMOD}
        DEPENDS host_ukernel/drivers/kmods/printer_spool_kmod.c host_ukernel/include/ukernel.h
    )
    add_custom_target(sample_kmod ALL DEPENDS ${SAMPLE_KMOD} ${GFX_KMOD} ${INTEL_KMOD} ${AMD_KMOD} ${NV_KMOD} ${AC97_KMOD} ${PRN_KMOD})

    set(UK_SRCS
        host_ukernel/arch/x86_64/entry.S
        host_ukernel/arch/x86_64/isr.S
        host_ukernel/arch/x86_64/libk.c
        host_ukernel/arch/x86_64/gdt_idt.c
        host_ukernel/arch/x86_64/acpi_apic_smp.c
        host_ukernel/mm/mm.c
        host_ukernel/mm/mem_map.c
        host_ukernel/sched/sched_ipc.c
        host_ukernel/kmod/kmod_loader.c
        host_ukernel/drivers/serial_rtc.c
        host_ukernel/drivers/gop_fb.c
        host_ukernel/drivers/gpu_hw_common.c
        host_ukernel/drivers/pci_blk_hid.c
        host_ukernel/drivers/nvme.c
        host_ukernel/drivers/ahci.c
        host_ukernel/drivers/xhci_usb.c
        host_ukernel/drivers/ps2_hid.c
        host_ukernel/drivers/hda_printer.c
        host_ukernel/drivers/usb_midi.c
        host_ukernel/drivers/usb_scanner.c
        host_ukernel/drivers/usb_serial.c
        host_ukernel/drivers/net_e1000_virtio.c
        host_ukernel/drivers/bluetooth.c
        host_ukernel/drivers/wpa2.c
        host_ukernel/drivers/wifi_drivers.c
        host_ukernel/x64_app_host.c
        host_ukernel/drivers/mesa_x64_bridge.c
        host_ukernel/ukernel_main.c
        cpu_m68060/core/cpu_060.c
        cpu_m68060/fpu/fpu_soft80.c
        cpu_m68060/fpu/fline_060.c
        cpu_m68060/mmu/mmu_060.c
        cpu_m68060/jit/jit_x86_64.c
        cpu_m68060/paravirt/paravirt_bridge.c
        cpu_m68060/paravirt/pv_hmem.c
        cpu_m68060/chipset/amiga_chipset_hle.c
    )
    file(GLOB UK_HDRS
        ${CMAKE_SOURCE_DIR}/host_ukernel/include/*.h
        ${CMAKE_SOURCE_DIR}/cpu_m68060/include/*.h
    )
    set(UK_OBJS "")
    foreach(src ${UK_SRCS})
        string(REPLACE "/" "_" objname ${src})
        set(obj ${CMAKE_BINARY_DIR}/uk_${objname}.o)
        add_custom_command(
            OUTPUT ${obj}
            COMMAND ${CLANG_EXE} --target=x86_64-unknown-elf -ffreestanding -mcmodel=kernel
                    -mno-red-zone -mno-sse -mno-sse2 -mno-mmx -mgeneral-regs-only -fno-pic
                    -fno-stack-protector -O2 -Wall
                    -I${CMAKE_SOURCE_DIR}/host_ukernel/include
                    -I${CMAKE_SOURCE_DIR}/cpu_m68060/include
                    -c ${CMAKE_SOURCE_DIR}/${src} -o ${obj}
            DEPENDS ${CMAKE_SOURCE_DIR}/${src} ${UK_HDRS}
        )
        list(APPEND UK_OBJS ${obj})
    endforeach()
    set(UKERNEL_ELF ${CMAKE_BINARY_DIR}/ukernel.elf)
    add_custom_command(
        OUTPUT ${UKERNEL_ELF}
        COMMAND ${LD_LLD_EXE} -T ${CMAKE_SOURCE_DIR}/host_ukernel/linker.ld ${UK_OBJS} -o ${UKERNEL_ELF}
        DEPENDS ${UK_OBJS} host_ukernel/linker.ld
    )
    add_custom_target(ukernel_elf ALL DEPENDS ${UKERNEL_ELF})
endif()

# 3. 68060 Kickstart 3.1 + Unified Kernel + AmigaDOS 3.1 + ARexx + Plugins + Storage Tools
if(BUILD_M68K_OS)
    find_program(M68K_GCC m68k-linux-gnu-gcc REQUIRED)
    find_program(M68K_OBJCOPY m68k-linux-gnu-objcopy REQUIRED)
    find_program(PYTHON3_EXE python3 REQUIRED)

    set(KS_SRCS
        m68k_kernel/boot/entry.S
        m68k_kernel/boot/kmain.c
        m68k_kernel/mm/libk68_mm.c
        m68k_kernel/mm/k68_hmem.c
        m68k_kernel/sched/exec_core.c
        m68k_kernel/vfs/console_blk_vfs.c
        m68k_kernel/vfs/container_vfs.c
        m68k_kernel/vfs/hmem_rad.c
        m68k_kernel/vfs/gdrive_vfs.c
        m68k_kernel/net/tcpip_stack.c
        m68k_kernel/posix/posix_loaders.c
        kickstart/libs/utility_lib.c
        kickstart/libs/keymap_locale_lib.c
        kickstart/libs/iffparse_lib.c
        kickstart/libs/icon_lib.c
        kickstart/libs/font_amiga_bullet.c
        kickstart/libs/font_ttf_otf.c
        kickstart/libs/graphics_layers.c
        m68k_kernel/rtg/rtg_cgx_p96.c
        m68k_kernel/audio/ahi_device.c
        m68k_kernel/midi/midi_subsystem.c
        kickstart/libs/intuition_lib.c
        m68k_kernel/gui/win_toolbar_core.c
        m68k_kernel/gui/gels_bobs_engine.c
        m68k_kernel/gui/gfx_screen_sprite_engine.c
        m68k_kernel/gui/classact_ext.c
        m68k_kernel/gui/theme_engine.c
        m68k_kernel/gui/iconset_engine.c
        kickstart/libs/boopsi_core.c
        kickstart/libs/mui_core.c
        kickstart/libs/mui_layout_draw.c
        kickstart/libs/mui_widgets.c
        kickstart/libs/mui_lists.c
        kickstart/libs/mui_mcc.c
        workbench/prefs/wb_mui_prefs.c
        kickstart/libs/gadtools_asl.c
        kickstart/libs/printer_pdf.c
        m68k_kernel/printer/printer_vendors.c
        m68k_kernel/scanner/dt_pic_encoders.c
        m68k_kernel/scanner/scanner_vendors.c
        kickstart/libs/datatypes_lib.c
        kickstart/libs/datatypes_web.c
        kickstart/libs/dt_retro_platforms.c
        kickstart/libs/dt_pc_unix_platforms.c
        kickstart/libs/dt_audio_codecs.c
        kickstart/libs/dt_video_codecs.c
        kickstart/libs/dt_archive_codecs.c
        kickstart/libs/commodities_lib.c
        kickstart/libs/amigaguide_lib.c
        kickstart/libs/workbench_lib.c
        kickstart/libs/dos_lib.c
        m68k_kernel/dos/dos_aminet_handlers.c
        kickstart/libs/math_libs.c
        kickstart/libs/ext_compat_libs.c
        kickstart/libs/reaction_classes.c
        kickstart/libs/os32_gfx_ext.c
        kickstart/libs/os32_intuition_ext.c
        kickstart/libs/os32_libs_ext.c
        kickstart/libs/narrator_synth.c
        kickstart/libs/sys_libs_devices.c
        kickstart/libs/lvo_trampolines.S
        workbench/desktop/workbench_desktop.c
        workbench/utilities/wb_utilities.c
        workbench/utilities/wb_tools.c
        workbench/utilities/wb_commodities.c
        workbench/utilities/wb_commodities_ext.c
        workbench/utilities/wb_scanner.c
        workbench/prefs/wb_prefs_iff.c
        workbench/prefs/wb_prefs.c
        workbench/prefs/wb_prefs_devices.c
        workbench/prefs/wb_prefs_mesa.c
        filesystems/partition/part_engine.c
        filesystems/pfs3/pfs3_fs.c
        filesystems/amigafs/amigafs.c
        filesystems/modules/fat_fs.c
        filesystems/modules/ext_fs.c
        filesystems/modules/exfat_fs.c
        filesystems/modules/ntfs_fs.c
        filesystems/modules/hfsplus_fs.c
        filesystems/modules/other_fs.c
        filesystems/modules/dt_diskimage.c
        arexx/engine/arexx.c
        arexx/engine/arexx_bifs.c
        arexx/engine/rexxsyslib.c
        arexx/engine/arexx_ports.c
        plugins/manager/plugins.c
        tools/storage_tools.c
        amigados/shell/amigados.c
        amigados/shell/amigados_cmds.c
    )
    file(GLOB KS_HDRS
        ${CMAKE_SOURCE_DIR}/kickstart/include/*.h
        ${CMAKE_SOURCE_DIR}/kickstart/include/*/*.h
        ${CMAKE_SOURCE_DIR}/workbench/include/*.h
        ${CMAKE_SOURCE_DIR}/amigados/shell/*.h
        ${CMAKE_SOURCE_DIR}/m68k_kernel/include/*.h
        ${CMAKE_SOURCE_DIR}/filesystems/include/*.h
    )
    set(KS_OBJS "")
    foreach(src ${KS_SRCS})
        string(REPLACE "/" "_" objname ${src})
        set(obj ${CMAKE_BINARY_DIR}/ks_${objname}.o)
        add_custom_command(
            OUTPUT ${obj}
            COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-stack-protector
                    -fno-builtin -ffunction-sections -fdata-sections -Wall -DPFS3_FREESTANDING
                    -I${CMAKE_SOURCE_DIR}/kickstart/include
                    -I${CMAKE_SOURCE_DIR}/workbench/include
                    -I${CMAKE_SOURCE_DIR}/m68k_kernel/include
                    -I${CMAKE_SOURCE_DIR}/filesystems/include
                    -c ${CMAKE_SOURCE_DIR}/${src} -o ${obj}
            DEPENDS ${CMAKE_SOURCE_DIR}/${src} ${KS_HDRS}
        )
        list(APPEND KS_OBJS ${obj})
    endforeach()

    set(KS_ELF ${CMAKE_BINARY_DIR}/kickstart31.elf)
    set(KS_ROM ${CMAKE_BINARY_DIR}/kickstart31.rom)
    set(KS_EXT ${CMAKE_BINARY_DIR}/kickstart31_ext.rom)
    add_custom_command(
        OUTPUT ${KS_ROM} ${KS_EXT}
        COMMAND ${M68K_GCC} -m68060 -nostdlib -Wl,--build-id=none -Wl,--gc-sections -T ${CMAKE_SOURCE_DIR}/m68k_kernel/kickstart31.ld
                ${KS_OBJS} -lgcc -o ${KS_ELF}
        COMMAND ${M68K_OBJCOPY} -O binary -j .vectors -j .text -j .data --pad-to=0x01000000 --gap-fill=0xFF ${KS_ELF} ${KS_ROM}
        COMMAND ${M68K_OBJCOPY} -O binary -j .extrom --pad-to=0x00F80000 --gap-fill=0xFF ${KS_ELF} ${KS_EXT}
        DEPENDS ${KS_OBJS} m68k_kernel/kickstart31.ld
        VERBATIM
    )
    add_custom_target(kickstart31_roms ALL DEPENDS ${KS_ROM} ${KS_EXT})

    # Amiga Hunk LVO test & m68k POSIX ELF32 test
    set(HUNK_TEST ${CMAKE_BINARY_DIR}/hunk_lvo_test)
    add_custom_command(
        OUTPUT ${HUNK_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_hunk_test.py ${HUNK_TEST}
        DEPENDS tests/amigados_arexx/mk_hunk_test.py
    )
    set(POSIX_ELF ${CMAKE_BINARY_DIR}/posix_test.elf)
    add_custom_command(
        OUTPUT ${POSIX_ELF}
        COMMAND ${M68K_GCC} -m68060 -O2 -ffreestanding -nostdlib
                -T ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/posix_test.ld
                ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/posix_test.c -o ${POSIX_ELF}
        DEPENDS tests/amigados_arexx/posix_test.c tests/amigados_arexx/posix_test.ld
    )
    set(WB_LVO_TEST ${CMAKE_BINARY_DIR}/wb_lvo_test)
    add_custom_command(
        OUTPUT ${WB_LVO_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_wb_lvo_test.py ${WB_LVO_TEST}
        DEPENDS tests/amigados_arexx/mk_wb_lvo_test.py
    )
    set(BSD_LVO_TEST ${CMAKE_BINARY_DIR}/bsdsocket_lvo_test)
    add_custom_command(
        OUTPUT ${BSD_LVO_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_bsdsocket_test.py ${BSD_LVO_TEST}
        DEPENDS tests/amigados_arexx/mk_bsdsocket_test.py
    )
    set(AMIGA32_LVO_TEST ${CMAKE_BINARY_DIR}/amiga32_lvo_test)
    add_custom_command(
        OUTPUT ${AMIGA32_LVO_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_amiga32_lvo_test.py ${AMIGA32_LVO_TEST}
        DEPENDS tests/amigados_arexx/mk_amiga32_lvo_test.py
    )
    set(REXX_LVO_TEST ${CMAKE_BINARY_DIR}/rexx_lvo_test)
    add_custom_command(
        OUTPUT ${REXX_LVO_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_rexx_lvo_test.py ${REXX_LVO_TEST}
        DEPENDS tests/amigados_arexx/mk_rexx_lvo_test.py
    )
    set(REXX_CLASS_TEST ${CMAKE_BINARY_DIR}/rexx_class_test)
    add_custom_command(
        OUTPUT ${REXX_CLASS_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_rexx_class_test.py ${REXX_CLASS_TEST}
        DEPENDS tests/amigados_arexx/mk_rexx_class_test.py
    )
    set(SETCPU_TEST ${CMAKE_BINARY_DIR}/setcpu_test)
    add_custom_command(
        OUTPUT ${SETCPU_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_setcpu_test.py ${SETCPU_TEST}
        DEPENDS tests/amigados_arexx/mk_setcpu_test.py
    )
    # On-disk clean-room Aminet Hunk shared libraries (0 B ROM cost)
    set(AMINET_LIBS_DIR ${CMAKE_BINARY_DIR}/aminet_libs)
    set(AMINET_LIB_LD ${CMAKE_SOURCE_DIR}/ndk/libamiga/amiga_hunk.ld)
    set(AMINET_LIB_COMMON ${CMAKE_SOURCE_DIR}/libs/aminet/aminet_lib_common.h)
    set(AMINET_LIB_SPECS
        "powerpacker.library:powerpacker_lib.c:"
        "xpkmaster.library:xpkmaster_lib.c:"
        "asyncio.library:asyncio_lib.c:"
        "identify.library:identify_lib.c:"
        "render.library:render_lib.c:"
        "guigfx.library:guigfx_lib.c:"
        "popupmenu.library:popupmenu_lib.c:"
        "screennotify.library:screennotify_lib.c:"
        "ptreplay.library:ptreplay_lib.c:"
        "rexxtricks.library:rexxtricks_lib.c:"
        "rexxsupport.library:rexxsupport_lib.c:"
        "rexxmathlib.library:rexxmathlib_lib.c:"
        "rexxdossupport.library:rexxdossupport_lib.c:"
        "rexxreqtools.library:rexxreqtools_lib.c:"
        "ixemul.library:ixemul_lib.c:"
        "Compressors/xpkNONE.library:xpk_sublibs.c:-DXPK_SUB_NONE"
        "Compressors/xpkSQSH.library:xpk_sublibs.c:-DXPK_SUB_SQSH"
        "Compressors/xpkNUKE.library:xpk_sublibs.c:-DXPK_SUB_NUKE"
        "amigavector.library:amigavector_lib.c:"
        "warp3d.library:warp3d_lib.c:"
        "amigasoundfx.library:amigasoundfx_lib.c:"
        "poseidon.library:poseidon_lib.c:"
        "toolbar.library:toolbar_lib.c:"
        "classact.library:classact_lib.c:"
        "wbstart.library:wbstart_lib.c:"
        "mpega.library:mpega_lib.c:"
        "agl.library:agl_lib.c:"
        "aglu.library:aglu_lib.c:"
        "aglut.library:aglut_lib.c:"
        "gtlayout.library:gtlayout_lib.c:"
        "inovamusic.library:inovamusic_lib.c:"
        "candogfx.library:candogfx_lib.c:"
        "cando.library:cando_lib.c:"
        "fifo.library:fifo_lib.c:"
        "filesysbox.library:filesysbox_lib.c:"
        "usergroup.library:usergroup_lib.c:"
        "codesets.library:codesets_lib.c:"
        "z.library:z_lib.c:"
        "zlib.library:zlib_lib.c:"
        "xfdmaster.library:xfdmaster_lib.c:"
        "xadmaster.library:xadmaster_lib.c:"
        "iff.library:iff_lib.c:"
        "newicon.library:newicon_lib.c:"
        "boards.library:boards_lib.c:"
        "disassembler.library:disassembler_lib.c:"
        "cdplayer.library:cdplayer_lib.c:"
        "ttengine.library:ttengine_lib.c:"
        "triton.library:triton_lib.c:"
        "bgui.library:bgui_lib.c:"
        "amigaini.library:amigaini_lib.c:"
        "jpeg.library:jpeg_lib.c:"
    )
    set(AMINET_LIB_DEPS "")
    foreach(_spec ${AMINET_LIB_SPECS})
        string(REPLACE ":" ";" _parts "${_spec}")
        list(GET _parts 0 _rel_out)
        list(GET _parts 1 _src_name)
        list(GET _parts 2 _def_flag)
        get_filename_component(_base_name "${_rel_out}" NAME_WE)
        set(_elf_out "${AMINET_LIBS_DIR}/${_base_name}.elf")
        set(_lib_out "${AMINET_LIBS_DIR}/${_rel_out}")
        get_filename_component(_lib_dir "${_lib_out}" DIRECTORY)
        if(_def_flag)
            add_custom_command(
                OUTPUT "${_lib_out}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${_lib_dir}"
                COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-pie -fno-common
                        -fno-stack-protector -fno-jump-tables -nostdlib -Wl,-q -T ${AMINET_LIB_LD}
                        -I${CMAKE_SOURCE_DIR}/libs/aminet ${_def_flag}
                        ${CMAKE_SOURCE_DIR}/libs/aminet/${_src_name} -lgcc -o "${_elf_out}"
                COMMAND $<TARGET_FILE:elf2hunk> "${_elf_out}" "${_lib_out}"
                DEPENDS libs/aminet/${_src_name} ${AMINET_LIB_COMMON} libs/aminet/zlib_core.h libs/aminet/stormmesa_internal.h ${AMINET_LIB_LD} elf2hunk
            )
        else()
            add_custom_command(
                OUTPUT "${_lib_out}"
                COMMAND ${CMAKE_COMMAND} -E make_directory "${_lib_dir}"
                COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-pie -fno-common
                        -fno-stack-protector -fno-jump-tables -nostdlib -Wl,-q -T ${AMINET_LIB_LD}
                        -I${CMAKE_SOURCE_DIR}/libs/aminet
                        ${CMAKE_SOURCE_DIR}/libs/aminet/${_src_name} -lgcc -o "${_elf_out}"
                COMMAND $<TARGET_FILE:elf2hunk> "${_elf_out}" "${_lib_out}"
                DEPENDS libs/aminet/${_src_name} ${AMINET_LIB_COMMON} libs/aminet/zlib_core.h libs/aminet/stormmesa_internal.h ${AMINET_LIB_LD} elf2hunk
            )
        endif()
        list(APPEND AMINET_LIB_DEPS "${_lib_out}")
    endforeach()
    set(AMINET_LIBS_TEST ${CMAKE_BINARY_DIR}/aminet_libs_test)
    add_custom_command(
        OUTPUT ${AMINET_LIBS_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_aminet_libs_test.py
                ${AMINET_LIBS_TEST} $<TARGET_FILE:elf2hunk> ${CMAKE_SOURCE_DIR}
        DEPENDS tests/amigados_arexx/mk_aminet_libs_test.py ${AMINET_LIB_COMMON} ${AMINET_LIB_LD} elf2hunk
    )
    set(WAVE3_DEV_TEST ${CMAKE_BINARY_DIR}/wave3_dev_test)
    add_custom_command(
        OUTPUT ${WAVE3_DEV_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_wave3_dev_test.py
                ${WAVE3_DEV_TEST} $<TARGET_FILE:elf2hunk> ${CMAKE_SOURCE_DIR}
        DEPENDS tests/amigados_arexx/mk_wave3_dev_test.py ${AMINET_LIB_COMMON} ${AMINET_LIB_LD} elf2hunk
    )
    # On-disk clean-room 68k Hunk redirection .device drivers (0 B ROM cost)
    set(REDIR_DEVS_DIR ${CMAKE_BINARY_DIR}/redir_devs)
    set(REDIR_DEV_COMMON ${CMAKE_SOURCE_DIR}/devs/amiga_dev_common.h)
    set(REDIR_DEV_SPECS
        "usbparallel.device:usbparallel_dev.c"
        "usbserial.device:usbserial_dev.c"
        "netserial.device:netserial_dev.c"
    )
    set(REDIR_DEV_DEPS "")
    foreach(_rspec ${REDIR_DEV_SPECS})
        string(REPLACE ":" ";" _rparts "${_rspec}")
        list(GET _rparts 0 _drel)
        list(GET _rparts 1 _dsrc)
        get_filename_component(_dbase "${_drel}" NAME_WE)
        set(_delf "${REDIR_DEVS_DIR}/${_dbase}.elf")
        set(_dout "${REDIR_DEVS_DIR}/${_drel}")
        add_custom_command(
            OUTPUT "${_dout}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${REDIR_DEVS_DIR}"
            COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-pie -fno-common
                    -fno-stack-protector -fno-jump-tables -nostdlib -Wl,-q -T ${AMINET_LIB_LD}
                    -I${CMAKE_SOURCE_DIR}/devs
                    ${CMAKE_SOURCE_DIR}/devs/${_dsrc} -lgcc -o "${_delf}"
            COMMAND $<TARGET_FILE:elf2hunk> "${_delf}" "${_dout}"
            DEPENDS devs/${_dsrc} ${REDIR_DEV_COMMON} ${AMINET_LIB_LD} elf2hunk
        )
        list(APPEND REDIR_DEV_DEPS "${_dout}")
    endforeach()
    set(PORT_REDIR_TEST ${CMAKE_BINARY_DIR}/port_redir_test)
    add_custom_command(
        OUTPUT ${PORT_REDIR_TEST}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/tests/amigados_arexx/mk_port_redir_test.py
                ${PORT_REDIR_TEST} $<TARGET_FILE:elf2hunk> ${CMAKE_SOURCE_DIR}
        DEPENDS tests/amigados_arexx/mk_port_redir_test.py ${REDIR_DEV_COMMON} ${AMINET_LIB_LD} elf2hunk
    )
    set(GUEST_TEST_DEPS ${HUNK_TEST} ${WB_LVO_TEST} ${BSD_LVO_TEST} ${AMIGA32_LVO_TEST} ${REXX_LVO_TEST} ${REXX_CLASS_TEST} ${SETCPU_TEST} ${AMINET_LIBS_TEST} ${WAVE3_DEV_TEST} ${PORT_REDIR_TEST} ${AMINET_LIB_DEPS} ${REDIR_DEV_DEPS} ${POSIX_ELF})
    set(GLIBC_TEST_DEPS "")
    if(EXISTS "${CMAKE_SOURCE_DIR}/build/m68k-sysroot/lib/libc.so.6")
        set(GLT_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/glibc_compliance_test.c)
        set(GLT_PLUGIN_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/glt_plugin.c)
        set(GLT_STATIC ${CMAKE_BINARY_DIR}/glibc_compliance_test_static)
        set(GLT_DYN ${CMAKE_BINARY_DIR}/glibc_compliance_test_dyn)
        set(GLT_PLUGIN_SO ${CMAKE_BINARY_DIR}/libglt_plugin.so)
        set(GLT_SYSROOT "${CMAKE_SOURCE_DIR}/build/m68k-sysroot")
        add_custom_command(
            OUTPUT ${GLT_STATIC}
            COMMAND ${M68K_GCC} -m68060 --sysroot=${GLT_SYSROOT}
                    -B${GLT_SYSROOT}/usr/lib -L${GLT_SYSROOT}/usr/lib -L${GLT_SYSROOT}/lib
                    -isystem ${GLT_SYSROOT}/usr/include
                    -U_TIME_BITS -U_FILE_OFFSET_BITS
                    -O2 -static -DSTATIC_BUILD ${GLT_SRC} -lm -lpthread -lrt -ldl -o ${GLT_STATIC}
            DEPENDS ${GLT_SRC}
        )
        add_custom_command(
            OUTPUT ${GLT_DYN}
            COMMAND ${M68K_GCC} -m68060 --sysroot=${GLT_SYSROOT}
                    -B${GLT_SYSROOT}/usr/lib -L${GLT_SYSROOT}/usr/lib -L${GLT_SYSROOT}/lib
                    -isystem ${GLT_SYSROOT}/usr/include
                    -U_TIME_BITS -U_FILE_OFFSET_BITS
                    -O2 ${GLT_SRC} -lm -lpthread -lrt -ldl -o ${GLT_DYN}
            DEPENDS ${GLT_SRC}
        )
        add_custom_command(
            OUTPUT ${GLT_PLUGIN_SO}
            COMMAND ${M68K_GCC} -m68060 --sysroot=${GLT_SYSROOT}
                    -B${GLT_SYSROOT}/usr/lib -L${GLT_SYSROOT}/usr/lib -L${GLT_SYSROOT}/lib
                    -isystem ${GLT_SYSROOT}/usr/include
                    -U_TIME_BITS -U_FILE_OFFSET_BITS
                    -O2 -fPIC -shared ${GLT_PLUGIN_SRC} -o ${GLT_PLUGIN_SO}
            DEPENDS ${GLT_PLUGIN_SRC}
        )
        set(GLIBC_TEST_DEPS ${GLT_STATIC} ${GLT_DYN} ${GLT_PLUGIN_SO})
        list(APPEND GUEST_TEST_DEPS ${GLIBC_TEST_DEPS})
    endif()
    if(EXISTS "${CMAKE_SOURCE_DIR}/build/m68k-sysroot/lib/libxml2.so.2")
        find_program(M68K_SYSLIB_CXX m68k-linux-gnu-g++ REQUIRED)
        set(SL_SYSROOT "${CMAKE_SOURCE_DIR}/build/m68k-sysroot")
        set(SL_CPP_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/test_cpp_stdlib.cpp)
        set(SL_COMP_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/test_compression.c)
        set(SL_TLS_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/test_tls_crypto.c)
        set(SL_XML_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/test_libxml2.c)

        set(SL_LIBSTDCXX ${CMAKE_BINARY_DIR}/test_libstdcxx)
        set(SL_LIBCXX ${CMAKE_BINARY_DIR}/test_libcxx)
        set(SL_COMP ${CMAKE_BINARY_DIR}/test_compression)
        set(SL_OSSL ${CMAKE_BINARY_DIR}/test_openssl)
        set(SL_LRSSL ${CMAKE_BINARY_DIR}/test_libressl)
        set(SL_GNUTLS ${CMAKE_BINARY_DIR}/test_gnutls)
        set(SL_XML2 ${CMAKE_BINARY_DIR}/test_libxml2)

        set(SL_COMMON_FLAGS -m68060 -O2 --sysroot=${SL_SYSROOT}
            -B${SL_SYSROOT}/usr/lib -L${SL_SYSROOT}/usr/lib -L${SL_SYSROOT}/lib
            -Wl,-rpath-link,${SL_SYSROOT}/lib -Wl,-rpath-link,${SL_SYSROOT}/usr/lib)

        add_custom_command(
            OUTPUT ${SL_LIBSTDCXX}
            COMMAND ${M68K_SYSLIB_CXX} -std=c++23 ${SL_COMMON_FLAGS}
                    ${SL_CPP_SRC} -lpthread -latomic -o ${SL_LIBSTDCXX}
            DEPENDS ${SL_CPP_SRC}
        )
        add_custom_command(
            OUTPUT ${SL_LIBCXX}
            COMMAND ${M68K_SYSLIB_CXX} -std=c++20 ${SL_COMMON_FLAGS}
                    -nostdinc++ -isystem ${SL_SYSROOT}/usr/include/c++/v1
                    ${SL_CPP_SRC}
                    -nodefaultlibs -lc++ -lc++abi -lpthread -latomic -lm -lgcc_s -lgcc -lc -lgcc_s -lgcc
                    -o ${SL_LIBCXX}
            DEPENDS ${SL_CPP_SRC}
        )
        add_custom_command(
            OUTPUT ${SL_COMP}
            COMMAND ${M68K_GCC} ${SL_COMMON_FLAGS}
                    ${SL_COMP_SRC} -lz -lzstd -llzma -lpthread -o ${SL_COMP}
            DEPENDS ${SL_COMP_SRC}
        )
        add_custom_command(
            OUTPUT ${SL_OSSL}
            COMMAND ${M68K_GCC} ${SL_COMMON_FLAGS}
                    -DTEST_OPENSSL ${SL_TLS_SRC}
                    -lssl -lcrypto -lz -lpthread -latomic -o ${SL_OSSL}
            DEPENDS ${SL_TLS_SRC}
        )
        add_custom_command(
            OUTPUT ${SL_LRSSL}
            COMMAND ${M68K_GCC} -m68060 -O2 --sysroot=${SL_SYSROOT}
                    -B${SL_SYSROOT}/usr/lib
                    -I${SL_SYSROOT}/usr/libressl/include
                    -L${SL_SYSROOT}/usr/libressl/lib -L${SL_SYSROOT}/lib
                    -Wl,-rpath-link,${SL_SYSROOT}/lib
                    -DTEST_LIBRESSL ${SL_TLS_SRC}
                    -ltls -lssl -lcrypto -lpthread -o ${SL_LRSSL}
            DEPENDS ${SL_TLS_SRC}
        )
        add_custom_command(
            OUTPUT ${SL_GNUTLS}
            COMMAND ${M68K_GCC} ${SL_COMMON_FLAGS}
                    -DTEST_GNUTLS ${SL_TLS_SRC}
                    -lgnutls -lgnutls-openssl -lpthread -o ${SL_GNUTLS}
            DEPENDS ${SL_TLS_SRC}
        )
        add_custom_command(
            OUTPUT ${SL_XML2}
            COMMAND ${M68K_GCC} ${SL_COMMON_FLAGS}
                    -I${SL_SYSROOT}/usr/include/libxml2
                    ${SL_XML_SRC} -lxml2 -lz -llzma -lm -lpthread -o ${SL_XML2}
            DEPENDS ${SL_XML_SRC}
        )
        set(SL_NCURSES_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/test_ncurses.c)
        set(SL_NCURSES ${CMAKE_BINARY_DIR}/test_ncurses)
        add_custom_command(
            OUTPUT ${SL_NCURSES}
            COMMAND ${M68K_GCC} ${SL_COMMON_FLAGS}
                    ${SL_NCURSES_SRC}
                    -lpanelw -lmenuw -lformw -lncursesw -lpthread
                    -o ${SL_NCURSES}
            DEPENDS ${SL_NCURSES_SRC}
        )
        set(SL_MESA3D_SRC ${CMAKE_SOURCE_DIR}/tests/posix_gnu/test_mesa3d.c)
        set(SL_MESA3D ${CMAKE_BINARY_DIR}/test_mesa3d)
        add_custom_command(
            OUTPUT ${SL_MESA3D}
            COMMAND ${M68K_GCC} ${SL_COMMON_FLAGS}
                    ${SL_MESA3D_SRC}
                    -lEGL -lGL -lvulkan -lm
                    -o ${SL_MESA3D}
            DEPENDS ${SL_MESA3D_SRC}
        )
        list(APPEND GUEST_TEST_DEPS
            ${SL_LIBSTDCXX} ${SL_LIBCXX} ${SL_COMP}
            ${SL_OSSL} ${SL_LRSSL} ${SL_GNUTLS} ${SL_XML2} ${SL_NCURSES} ${SL_MESA3D})
    endif()
    add_custom_target(guest_tests ALL DEPENDS ${GUEST_TEST_DEPS})

    # Clean-room NDK runtime libraries (Hunk & POSIX-hybrid) + m68k FlexCat/elf2hunk + SYS:NDK stage
    find_program(M68K_AR m68k-linux-gnu-ar REQUIRED)
    set(NDK_CRT0 ${CMAKE_BINARY_DIR}/crt0_amiga.o)
    set(NDK_AMIGA_OBJ ${CMAKE_BINARY_DIR}/amiga_lib.o)
    set(NDK_LIBAMIGA ${CMAKE_BINARY_DIR}/libamiga.a)
    set(NDK_BRIDGE_OBJ ${CMAKE_BINARY_DIR}/amiga_elf_bridge.o)
    set(NDK_LIBAMIGA_ELF ${CMAKE_BINARY_DIR}/libamiga_elf.a)
    add_custom_command(
        OUTPUT ${NDK_CRT0}
        COMMAND ${M68K_GCC} -m68060 -c ${CMAKE_SOURCE_DIR}/ndk/libamiga/crt0_amiga.S -o ${NDK_CRT0}
        DEPENDS ndk/libamiga/crt0_amiga.S
    )
    add_custom_command(
        OUTPUT ${NDK_LIBAMIGA}
        COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-pie -fno-common -fno-stack-protector
                -c ${CMAKE_SOURCE_DIR}/ndk/libamiga/amiga_lib.c -o ${NDK_AMIGA_OBJ}
        COMMAND ${M68K_AR} rcs ${NDK_LIBAMIGA} ${NDK_AMIGA_OBJ}
        DEPENDS ndk/libamiga/amiga_lib.c
    )
    add_custom_command(
        OUTPUT ${NDK_LIBAMIGA_ELF}
        COMMAND ${M68K_GCC} -m68060 -O2 -D__AMIGAOS68K_POSIX__
                -I${CMAKE_SOURCE_DIR}/ndk/include_ext
                -c ${CMAKE_SOURCE_DIR}/ndk/libamiga/amiga_elf_bridge.c -o ${NDK_BRIDGE_OBJ}
        COMMAND ${M68K_AR} rcs ${NDK_LIBAMIGA_ELF} ${NDK_BRIDGE_OBJ}
        DEPENDS ndk/libamiga/amiga_elf_bridge.c ndk/include_ext/amigaos68k/amiga_lvo.h
    )
    set(NDK_AUTO_OBJ ${CMAKE_BINARY_DIR}/autoinit_lib.o)
    set(NDK_LIBAUTO ${CMAKE_BINARY_DIR}/libauto.a)
    set(NDK_NIX_OBJ ${CMAKE_BINARY_DIR}/nix_compat.o)
    set(NDK_LIBNIX ${CMAKE_BINARY_DIR}/libnix_amiga.a)
    set(NDK_CAMUI_OBJ ${CMAKE_BINARY_DIR}/classact_mui_stubs.o)
    set(NDK_LIBCLASSACT ${CMAKE_BINARY_DIR}/libclassact.a)
    set(NDK_LIBMUI ${CMAKE_BINARY_DIR}/libmui.a)
    add_custom_command(
        OUTPUT ${NDK_LIBAUTO}
        COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-pie -fno-common -fno-stack-protector
                -c ${CMAKE_SOURCE_DIR}/ndk/libamiga/autoinit_lib.c -o ${NDK_AUTO_OBJ}
        COMMAND ${M68K_AR} rcs ${NDK_LIBAUTO} ${NDK_AUTO_OBJ}
        DEPENDS ndk/libamiga/autoinit_lib.c
    )
    add_custom_command(
        OUTPUT ${NDK_LIBNIX}
        COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-pie -fno-common -fno-stack-protector
                -c ${CMAKE_SOURCE_DIR}/ndk/libamiga/nix_compat.c -o ${NDK_NIX_OBJ}
        COMMAND ${M68K_AR} rcs ${NDK_LIBNIX} ${NDK_NIX_OBJ}
        DEPENDS ndk/libamiga/nix_compat.c
    )
    add_custom_command(
        OUTPUT ${NDK_LIBCLASSACT} ${NDK_LIBMUI}
        COMMAND ${M68K_GCC} -m68060 -Os -ffreestanding -fno-pic -fno-pie -fno-common -fno-stack-protector
                -c ${CMAKE_SOURCE_DIR}/ndk/libamiga/classact_mui_stubs.c -o ${NDK_CAMUI_OBJ}
        COMMAND ${M68K_AR} rcs ${NDK_LIBCLASSACT} ${NDK_CAMUI_OBJ}
        COMMAND ${M68K_AR} rcs ${NDK_LIBMUI} ${NDK_CAMUI_OBJ}
        DEPENDS ndk/libamiga/classact_mui_stubs.c
    )
    set(NDK_BIN_DEPS ${NDK_CRT0} ${NDK_LIBAMIGA} ${NDK_LIBAMIGA_ELF} ${NDK_LIBAUTO} ${NDK_LIBNIX} ${NDK_LIBCLASSACT} ${NDK_LIBMUI})
    if(EXISTS "${CMAKE_SOURCE_DIR}/build/m68k-sysroot/usr/lib/libc.a")
        set(NDK_SYSROOT "${CMAKE_SOURCE_DIR}/build/m68k-sysroot")
        set(ELF2HUNK_M68K ${CMAKE_BINARY_DIR}/elf2hunk_m68k)
        set(FLEXCAT_M68K ${CMAKE_BINARY_DIR}/flexcat_m68k)
        add_custom_command(
            OUTPUT ${ELF2HUNK_M68K}
            COMMAND ${M68K_GCC} -m68060 --sysroot=${NDK_SYSROOT}
                    -B${NDK_SYSROOT}/usr/lib -L${NDK_SYSROOT}/usr/lib -L${NDK_SYSROOT}/lib
                    -isystem ${NDK_SYSROOT}/usr/include
                    -U_TIME_BITS -U_FILE_OFFSET_BITS
                    -Os -static ${CMAKE_SOURCE_DIR}/ndk/tools/elf2hunk.c -o ${ELF2HUNK_M68K}
            DEPENDS ndk/tools/elf2hunk.c
        )
        add_custom_command(
            OUTPUT ${FLEXCAT_M68K}
            COMMAND ${M68K_GCC} -m68060 --sysroot=${NDK_SYSROOT}
                    -B${NDK_SYSROOT}/usr/lib -L${NDK_SYSROOT}/usr/lib -L${NDK_SYSROOT}/lib
                    -isystem ${NDK_SYSROOT}/usr/include
                    -U_TIME_BITS -U_FILE_OFFSET_BITS
                    -Os -static ${CMAKE_SOURCE_DIR}/ndk/tools/flexcat.c -o ${FLEXCAT_M68K}
            DEPENDS ndk/tools/flexcat.c
        )
        list(APPEND NDK_BIN_DEPS ${ELF2HUNK_M68K} ${FLEXCAT_M68K})
    endif()
    file(GLOB_RECURSE NDK_EXT_FILES ${CMAKE_SOURCE_DIR}/ndk/include_ext/*.h)
    file(GLOB_RECURSE NDK_EXAMPLE_FILES ${CMAKE_SOURCE_DIR}/ndk/examples/*)
    set(NDK_HOST_TOOL_DEPS "")
    if(BUILD_HOST_TESTS)
        set(NDK_HOST_TOOL_DEPS elf2hunk flexcat)
    endif()
    set(NDK_STAMP ${CMAKE_BINARY_DIR}/.stamp_ndk_stage)
    add_custom_command(
        OUTPUT ${NDK_STAMP}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/ndk/build_ndk.py
                --repo-root ${CMAKE_SOURCE_DIR}
                --stage-dir ${CMAKE_BINARY_DIR}/ndk_stage
                --build-dir ${CMAKE_BINARY_DIR}
                --m68k-gcc ${M68K_GCC}
        COMMAND ${CMAKE_COMMAND} -E touch ${NDK_STAMP}
        DEPENDS ndk/build_ndk.py ndk/tools/ndk-gcc ndk/libamiga/amiga_hunk.ld
                ${NDK_BIN_DEPS} ${NDK_HOST_TOOL_DEPS} ${NDK_EXT_FILES} ${NDK_EXAMPLE_FILES}
    )
    add_custom_target(ndk_stage ALL DEPENDS ${NDK_STAMP})
endif()

# 4. Bootable GPT UEFI USB Image
if(BUILD_USB_IMAGE AND BUILD_UEFI_TARGET AND BUILD_M68K_OS AND BUILD_HOST_TESTS)
    set(USB_IMG ${CMAKE_BINARY_DIR}/AmigaOS68k-AmigaDOS-USB.img)
    set(SYSROOT_ARG "")
    if(EXISTS "${CMAKE_SOURCE_DIR}/build/m68k-sysroot/lib/libc.so.6")
        set(SYSROOT_ARG "--sysroot" "${CMAKE_SOURCE_DIR}/build/m68k-sysroot")
    endif()
    # Native MC68060 AmigaWeb browser (linked dynamically to glibc, statically to Wave C ports)
    set(AMIGAWEB_BIN "")
    if(EXISTS "${CMAKE_SOURCE_DIR}/build/m68k-sysroot/usr/lib/libcurl.a")
        set(AW_SYSROOT "${CMAKE_SOURCE_DIR}/build/m68k-sysroot")
        set(AMIGAWEB_BIN ${CMAKE_BINARY_DIR}/amigaweb)
        file(GLOB AW_SRCS ${CMAKE_SOURCE_DIR}/browser/amigaweb/*.c)
        find_program(M68K_STRIP m68k-linux-gnu-strip REQUIRED)
        add_custom_command(
            OUTPUT ${AMIGAWEB_BIN}
            COMMAND ${M68K_GCC} -m68060 -O2 -g0 -std=gnu11 -Wall
                    -ffunction-sections -fdata-sections
                    -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE
                    -D__AMIGAOS68K_POSIX__ -Dd_m3HasWASI=0 -Dd_m3HasUVWASI=0 -Dd_m3HasMetaWASI=0
                    --sysroot=${AW_SYSROOT}
                    -B${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/lib
                    -Wl,-rpath-link,${AW_SYSROOT}/lib -Wl,-rpath-link,${AW_SYSROOT}/usr/lib
                    -Wl,--gc-sections
                    -isystem ${AW_SYSROOT}/usr/include
                    -I${AW_SYSROOT}/usr/include/freetype2
                    -I${CMAKE_SOURCE_DIR}/ndk/include_ext
                    -I${CMAKE_SOURCE_DIR}/browser/amigaweb
                    ${AW_SRCS} ${NDK_LIBAMIGA_ELF}
                    -Wl,--start-group
                    -lcurl -lnghttp2 -lmbedtls -lmbedx509 -lmbedcrypto
                    -lbrotlidec -lbrotlicommon
                    -llexbor_static -lqjs -lm3 -llua
                    -lfreetype -lpng16 -ljpeg -lwebpdecoder -lz -lGLESv2
                    -Wl,--end-group
                    -lm -lpthread -latomic -ldl
                    -o ${AMIGAWEB_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIGAWEB_BIN} ${AMIGAWEB_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIGAWEB_BIN}.unstripped
            DEPENDS ${AW_SRCS} ${CMAKE_SOURCE_DIR}/browser/amigaweb/aw_common.h ${CMAKE_SOURCE_DIR}/browser/amigaweb/aw_url.h ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amigaweb_m68k ALL DEPENDS ${AMIGAWEB_BIN})

        set(GDRIVED_BIN ${CMAKE_BINARY_DIR}/gdrived)
        add_custom_command(
            OUTPUT ${GDRIVED_BIN}
            COMMAND ${M68K_GCC} -m68060 -Os -g0 -std=gnu11 -Wall
                    -ffunction-sections -fdata-sections
                    -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE
                    --sysroot=${AW_SYSROOT}
                    -B${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/lib
                    -Wl,-rpath-link,${AW_SYSROOT}/lib -Wl,-rpath-link,${AW_SYSROOT}/usr/lib
                    -Wl,--gc-sections
                    -isystem ${AW_SYSROOT}/usr/include
                    -I${CMAKE_SOURCE_DIR}/m68k_kernel/include
                    ${CMAKE_SOURCE_DIR}/tools/gdrived/gdrived.c
                    -Wl,--start-group
                    -lcurl -lnghttp2 -lmbedtls -lmbedx509 -lmbedcrypto
                    -lbrotlidec -lbrotlicommon
                    -lz
                    -Wl,--end-group
                    -lm -lpthread -latomic -ldl
                    -o ${GDRIVED_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${GDRIVED_BIN} ${GDRIVED_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${GDRIVED_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/tools/gdrived/gdrived.c ${CMAKE_SOURCE_DIR}/m68k_kernel/include/gdrive_ipc.h
        )
        add_custom_target(gdrived_m68k ALL DEPENDS ${GDRIVED_BIN})

        set(BP7_CRT_OBJ_A ${CMAKE_BINARY_DIR}/bp7_crt_amiga.o)
        set(BP7_RTL_OBJ_A ${CMAKE_BINARY_DIR}/bp7_rtl_amiga.o)
        set(BP7_RTL_AMIGA ${CMAKE_BINARY_DIR}/libbp7rtl_amiga.a)
        add_custom_command(
            OUTPUT ${BP7_RTL_AMIGA}
            COMMAND ${M68K_GCC} -m68060 -c ${CMAKE_SOURCE_DIR}/pascal/rtl/bp7_crt_m68k.S -o ${BP7_CRT_OBJ_A}
            COMMAND ${M68K_GCC} -m68060 -Os -std=c11 -Wall -ffreestanding -fno-pic -fno-pie -fno-common -fno-stack-protector
                    -DBP7_TARGET_AMIGA -I${CMAKE_SOURCE_DIR}/pascal/rtl
                    -c ${CMAKE_SOURCE_DIR}/pascal/rtl/bp7_rtl.c -o ${BP7_RTL_OBJ_A}
            COMMAND ${M68K_AR} rcs ${BP7_RTL_AMIGA} ${BP7_CRT_OBJ_A} ${BP7_RTL_OBJ_A}
            DEPENDS pascal/rtl/bp7_crt_m68k.S pascal/rtl/bp7_rtl.h pascal/rtl/bp7_rtl.c
        )

        set(BP7_CRT_OBJ_P ${CMAKE_BINARY_DIR}/bp7_crt_posix.o)
        set(BP7_RTL_OBJ_P ${CMAKE_BINARY_DIR}/bp7_rtl_posix.o)
        set(BP7_RTL_POSIX ${CMAKE_BINARY_DIR}/libbp7rtl_posix.a)
        add_custom_command(
            OUTPUT ${BP7_RTL_POSIX}
            COMMAND ${M68K_GCC} -m68060 -c ${CMAKE_SOURCE_DIR}/pascal/rtl/bp7_crt_m68k.S -o ${BP7_CRT_OBJ_P}
            COMMAND ${M68K_GCC} -m68060 -O2 -std=gnu11 -Wall -U_TIME_BITS -U_FILE_OFFSET_BITS
                    -DBP7_TARGET_POSIX -D__AMIGAOS68K_POSIX__
                    --sysroot=${AW_SYSROOT} -isystem ${AW_SYSROOT}/usr/include
                    -I${CMAKE_SOURCE_DIR}/ndk/include_ext -I${CMAKE_SOURCE_DIR}/pascal/rtl
                    -c ${CMAKE_SOURCE_DIR}/pascal/rtl/bp7_rtl.c -o ${BP7_RTL_OBJ_P}
            COMMAND ${M68K_AR} rcs ${BP7_RTL_POSIX} ${BP7_CRT_OBJ_P} ${BP7_RTL_OBJ_P}
            DEPENDS pascal/rtl/bp7_crt_m68k.S pascal/rtl/bp7_rtl.h pascal/rtl/bp7_rtl.c
        )
        add_custom_target(bp7_rtl_m68k ALL DEPENDS ${BP7_RTL_AMIGA} ${BP7_RTL_POSIX})

        set(BP7_SDK_SRCS
            ${CMAKE_SOURCE_DIR}/pascal/sdk/bp7_sdk_gfx.c
            ${CMAKE_SOURCE_DIR}/pascal/sdk/bp7_sdk_gfx2d3d.c
            ${CMAKE_SOURCE_DIR}/pascal/sdk/bp7_sdk_audio.c
            ${CMAKE_SOURCE_DIR}/pascal/sdk/bp7_sdk_net_rexx.c
            ${CMAKE_SOURCE_DIR}/pascal/sdk/bp7_sdk_sys_io.c
        )
        set(BP7_SDK_AMIGA ${CMAKE_BINARY_DIR}/libbp7sdk_amiga.a)
        set(BP7_SDK_POSIX ${CMAKE_BINARY_DIR}/libbp7sdk_posix.a)
        set(BP7_SDK_OBJS_A "")
        set(BP7_SDK_OBJS_P "")
        foreach(SDK_SRC ${BP7_SDK_SRCS})
            get_filename_component(SDK_STEM ${SDK_SRC} NAME_WE)
            set(OBJ_A ${CMAKE_BINARY_DIR}/${SDK_STEM}_amiga.o)
            set(OBJ_P ${CMAKE_BINARY_DIR}/${SDK_STEM}_posix.o)
            add_custom_command(
                OUTPUT ${OBJ_A}
                COMMAND ${M68K_GCC} -m68060 -Os -std=c11 -Wall -ffreestanding -fno-pic -fno-pie -fno-common -fno-stack-protector
                        -ffunction-sections -fdata-sections
                        -DBP7_TARGET_AMIGA -I${CMAKE_SOURCE_DIR}/pascal/rtl -I${CMAKE_SOURCE_DIR}/pascal/sdk
                        -c ${SDK_SRC} -o ${OBJ_A}
                DEPENDS ${SDK_SRC} ${CMAKE_SOURCE_DIR}/pascal/sdk/bp7_sdk_common.h ${CMAKE_SOURCE_DIR}/pascal/rtl/bp7_rtl.h
            )
            add_custom_command(
                OUTPUT ${OBJ_P}
                COMMAND ${M68K_GCC} -m68060 -O2 -std=gnu11 -Wall -U_TIME_BITS -U_FILE_OFFSET_BITS
                        -ffunction-sections -fdata-sections
                        -DBP7_TARGET_POSIX -D__AMIGAOS68K_POSIX__
                        --sysroot=${AW_SYSROOT} -isystem ${AW_SYSROOT}/usr/include
                        -I${CMAKE_SOURCE_DIR}/ndk/include_ext -I${CMAKE_SOURCE_DIR}/pascal/rtl -I${CMAKE_SOURCE_DIR}/pascal/sdk
                        -c ${SDK_SRC} -o ${OBJ_P}
                DEPENDS ${SDK_SRC} ${CMAKE_SOURCE_DIR}/pascal/sdk/bp7_sdk_common.h ${CMAKE_SOURCE_DIR}/pascal/rtl/bp7_rtl.h
            )
            list(APPEND BP7_SDK_OBJS_A ${OBJ_A})
            list(APPEND BP7_SDK_OBJS_P ${OBJ_P})
        endforeach()
        add_custom_command(
            OUTPUT ${BP7_SDK_AMIGA}
            COMMAND ${CMAKE_COMMAND} -E remove -f ${BP7_SDK_AMIGA}
            COMMAND ${M68K_AR} rcs ${BP7_SDK_AMIGA} ${BP7_SDK_OBJS_A}
            DEPENDS ${BP7_SDK_OBJS_A}
        )
        add_custom_command(
            OUTPUT ${BP7_SDK_POSIX}
            COMMAND ${CMAKE_COMMAND} -E remove -f ${BP7_SDK_POSIX}
            COMMAND ${M68K_AR} rcs ${BP7_SDK_POSIX} ${BP7_SDK_OBJS_P}
            DEPENDS ${BP7_SDK_OBJS_P}
        )
        add_custom_target(bp7_sdk_m68k ALL DEPENDS ${BP7_SDK_AMIGA} ${BP7_SDK_POSIX})

        set(BPC_BIN ${CMAKE_BINARY_DIR}/bpc)
        set(BPC_SRCS
            ${CMAKE_SOURCE_DIR}/pascal/compiler/pas_lexer.c
            ${CMAKE_SOURCE_DIR}/pascal/compiler/pas_types.c
            ${CMAKE_SOURCE_DIR}/pascal/compiler/pas_parser.c
            ${CMAKE_SOURCE_DIR}/pascal/compiler/pas_codegen.c
            ${CMAKE_SOURCE_DIR}/pascal/compiler/pas_driver.c
        )
        add_custom_command(
            OUTPUT ${BPC_BIN}
            COMMAND ${M68K_GCC} -m68060 -O2 -g0 -std=gnu11 -Wall
                    -ffunction-sections -fdata-sections
                    -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE
                    --sysroot=${AW_SYSROOT}
                    -B${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/lib
                    -Wl,-rpath-link,${AW_SYSROOT}/lib -Wl,-rpath-link,${AW_SYSROOT}/usr/lib
                    -Wl,--gc-sections
                    -isystem ${AW_SYSROOT}/usr/include
                    -I${CMAKE_SOURCE_DIR}/pascal/compiler
                    ${BPC_SRCS}
                    -o ${BPC_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${BPC_BIN} ${BPC_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${BPC_BIN}.unstripped
            DEPENDS ${BPC_SRCS} ${CMAKE_SOURCE_DIR}/pascal/compiler/pas_common.h
        )
        add_custom_target(bpc_m68k ALL DEPENDS ${BPC_BIN})

        set(BP_IDE_BIN ${CMAKE_BINARY_DIR}/bp)
        add_custom_command(
            OUTPUT ${BP_IDE_BIN}
            COMMAND ${M68K_GCC} -m68060 -O2 -g0 -std=gnu11 -Wall
                    -ffunction-sections -fdata-sections
                    -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE
                    -D__AMIGAOS68K_POSIX__
                    --sysroot=${AW_SYSROOT}
                    -B${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/lib
                    -Wl,-rpath-link,${AW_SYSROOT}/lib -Wl,-rpath-link,${AW_SYSROOT}/usr/lib
                    -Wl,--gc-sections
                    -isystem ${AW_SYSROOT}/usr/include
                    -I${CMAKE_SOURCE_DIR}/ndk/include_ext
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/pascal/ide/bp_ide.c ${NDK_LIBAMIGA_ELF}
                    -o ${BP_IDE_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${BP_IDE_BIN} ${BP_IDE_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${BP_IDE_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/pascal/ide/bp_ide.c ${CMAKE_SOURCE_DIR}/pascal/ide/bp_font_cp437.h ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(bp_ide_m68k ALL DEPENDS ${BP_IDE_BIN})

        # AmigaWork incorporated & adapted native MC68060 apps
        find_program(M68K_CXX m68k-linux-gnu-g++ REQUIRED)
        set(AW_C_FLAGS -m68060 -Os -g0 -std=gnu11 -Wall -ffunction-sections -fdata-sections
            -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE
            -D__AMIGAOS68K_POSIX__
            --sysroot=${AW_SYSROOT}
            -B${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/lib
            -Wl,-rpath-link,${AW_SYSROOT}/lib -Wl,-rpath-link,${AW_SYSROOT}/usr/lib
            -Wl,--gc-sections
            -isystem ${AW_SYSROOT}/usr/include
            -I${CMAKE_SOURCE_DIR}/ndk/include_ext
            -I${CMAKE_SOURCE_DIR}/pascal/ide)

        set(AWIRC_BIN ${CMAKE_BINARY_DIR}/amigawebirc)
        add_custom_command(
            OUTPUT ${AWIRC_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigawebirc/amigawebirc.c ${NDK_LIBAMIGA_ELF}
                    -Wl,--start-group -lmbedtls -lmbedx509 -lmbedcrypto -Wl,--end-group
                    -lpthread -latomic -ldl
                    -o ${AWIRC_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AWIRC_BIN} ${AWIRC_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AWIRC_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amigawork/amigawebirc/amigawebirc.c ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amigawebirc_m68k ALL DEPENDS ${AWIRC_BIN})

        set(AMITELNET_BIN ${CMAKE_BINARY_DIR}/amitelnet)
        add_custom_command(
            OUTPUT ${AMITELNET_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/apps/amigawork/amitelnet
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amitelnet/main.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amitelnet/telnet.c
                    ${NDK_LIBAMIGA_ELF}
                    -o ${AMITELNET_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMITELNET_BIN} ${AMITELNET_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMITELNET_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amigawork/amitelnet/main.c ${CMAKE_SOURCE_DIR}/apps/amigawork/amitelnet/telnet.c ${CMAKE_SOURCE_DIR}/apps/amigawork/amitelnet/telnet.h ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amitelnet_m68k ALL DEPENDS ${AMITELNET_BIN})

        set(AMIGAFTP60_BIN ${CMAKE_BINARY_DIR}/amigaftp60)
        set(AMIGAFTP60_SRCS
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/client.cpp
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/common.cpp
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/files.cpp
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/ftp_gui.cpp
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/main.cpp
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/net.cpp
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/server.cpp
            ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/transfer.cpp
        )
        add_custom_command(
            OUTPUT ${AMIGAFTP60_BIN}
            COMMAND ${M68K_CXX} -m68060 -Os -g0 -std=c++17 -Wall -ffunction-sections -fdata-sections
                    -U_TIME_BITS -U_FILE_OFFSET_BITS -U_FORTIFY_SOURCE
                    -D__AMIGAOS68K_POSIX__
                    --sysroot=${AW_SYSROOT}
                    -B${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/usr/lib -L${AW_SYSROOT}/lib
                    -Wl,-rpath-link,${AW_SYSROOT}/lib -Wl,-rpath-link,${AW_SYSROOT}/usr/lib
                    -Wl,--gc-sections
                    -isystem ${AW_SYSROOT}/usr/include/c++/13
                    -isystem ${AW_SYSROOT}/usr/include/c++/13/m68k-linux-gnu
                    -isystem ${AW_SYSROOT}/usr/include
                    -I${CMAKE_SOURCE_DIR}/ndk/include_ext
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    -I${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src
                    ${AMIGAFTP60_SRCS} ${NDK_LIBAMIGA_ELF}
                    -o ${AMIGAFTP60_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIGAFTP60_BIN} ${AMIGAFTP60_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIGAFTP60_BIN}.unstripped
            DEPENDS ${AMIGAFTP60_SRCS} ${CMAKE_SOURCE_DIR}/apps/amigawork/amigaftp60/src/ftp_gui.hpp ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amigaftp60_m68k ALL DEPENDS ${AMIGAFTP60_BIN})

        set(AMIJS_BIN ${CMAKE_BINARY_DIR}/amijs)
        add_custom_command(
            OUTPUT ${AMIJS_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS} -Wno-unused-function -Wno-misleading-indentation
                    -I${CMAKE_SOURCE_DIR}/apps/amigawork/amijs
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amijs/one.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amijs/main.c
                    ${NDK_LIBAMIGA_ELF}
                    -lm
                    -o ${AMIJS_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIJS_BIN} ${AMIJS_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIJS_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amigawork/amijs/one.c ${CMAKE_SOURCE_DIR}/apps/amigawork/amijs/main.c ${CMAKE_SOURCE_DIR}/apps/amigawork/amijs/mujs.h ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amijs_m68k ALL DEPENDS ${AMIJS_BIN})

        set(AMIWORK_BIN ${CMAKE_BINARY_DIR}/amiwork)
        add_custom_command(
            OUTPUT ${AMIWORK_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/apps/amigawork/amiwork
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amiwork/amiwork.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amiwork/github.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amiwork/editor.c
                    ${NDK_LIBAMIGA_ELF}
                    -Wl,--start-group -lcurl -lnghttp2 -lmbedtls -lmbedx509 -lmbedcrypto -lbrotlidec -lbrotlicommon -lz -Wl,--end-group
                    -lm -lpthread -latomic -ldl
                    -o ${AMIWORK_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIWORK_BIN} ${AMIWORK_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIWORK_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amigawork/amiwork/amiwork.c ${CMAKE_SOURCE_DIR}/apps/amigawork/amiwork/github.c ${CMAKE_SOURCE_DIR}/apps/amigawork/amiwork/editor.c ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amiwork_m68k ALL DEPENDS ${AMIWORK_BIN})

        set(AMIGAMARKDOWN_BIN ${CMAKE_BINARY_DIR}/amigamarkdown)
        add_custom_command(
            OUTPUT ${AMIGAMARKDOWN_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigamarkdown/amigamarkdown.c ${NDK_LIBAMIGA_ELF}
                    -o ${AMIGAMARKDOWN_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIGAMARKDOWN_BIN} ${AMIGAMARKDOWN_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIGAMARKDOWN_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amigawork/amigamarkdown/amigamarkdown.c ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amigamarkdown_m68k ALL DEPENDS ${AMIGAMARKDOWN_BIN})

        set(AMIGAJSON_BIN ${CMAKE_BINARY_DIR}/amigajson)
        add_custom_command(
            OUTPUT ${AMIGAJSON_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigajson/amigajson.c ${NDK_LIBAMIGA_ELF}
                    -o ${AMIGAJSON_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIGAJSON_BIN} ${AMIGAJSON_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIGAJSON_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amigawork/amigajson/amigajson.c ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amigajson_m68k ALL DEPENDS ${AMIGAJSON_BIN})

        set(AMIGAPDF_BIN ${CMAKE_BINARY_DIR}/amigapdf)
        add_custom_command(
            OUTPUT ${AMIGAPDF_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/amigapdf.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/pdf_core.c
                    ${NDK_LIBAMIGA_ELF} -lz
                    -o ${AMIGAPDF_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIGAPDF_BIN} ${AMIGAPDF_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIGAPDF_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/amigapdf.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/pdf_core.h
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/pdf_core.c
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amigapdf_m68k ALL DEPENDS ${AMIGAPDF_BIN})

        set(AIXHELP_BIN ${CMAKE_BINARY_DIR}/aixhelp)
        add_custom_command(
            OUTPUT ${AIXHELP_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/aixhelp/aixhelp.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/pdf_core.c
                    ${NDK_LIBAMIGA_ELF} -lz
                    -o ${AIXHELP_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AIXHELP_BIN} ${AIXHELP_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AIXHELP_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/aixhelp/aixhelp.c
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/pdf_core.h
                    ${CMAKE_SOURCE_DIR}/apps/amigawork/amigapdf/pdf_core.c
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(aixhelp_m68k ALL DEPENDS ${AIXHELP_BIN})

        set(AMIDOCK_BIN ${CMAKE_BINARY_DIR}/amidock)
        add_custom_command(
            OUTPUT ${AMIDOCK_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/amidock/amidock.c ${NDK_LIBAMIGA_ELF}
                    -o ${AMIDOCK_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIDOCK_BIN} ${AMIDOCK_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIDOCK_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/amidock/amidock.c ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amidock_m68k ALL DEPENDS ${AMIDOCK_BIN})

        set(SYSSPEED_BIN ${CMAKE_BINARY_DIR}/sysspeed)
        add_custom_command(
            OUTPUT ${SYSSPEED_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/sysspeed/sysspeed.c ${NDK_LIBAMIGA_ELF}
                    -o ${SYSSPEED_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${SYSSPEED_BIN} ${SYSSPEED_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${SYSSPEED_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/sysspeed/sysspeed.c ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(sysspeed_m68k ALL DEPENDS ${SYSSPEED_BIN})

        set(AMINETSEARCH_BIN ${CMAKE_BINARY_DIR}/aminetsearch)
        add_custom_command(
            OUTPUT ${AMINETSEARCH_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/aminetsearch/aminetsearch.c ${NDK_LIBAMIGA_ELF}
                    -Wl,--start-group -lcurl -lnghttp2 -lmbedtls -lmbedx509 -lmbedcrypto -lbrotlidec -lbrotlicommon -lz -Wl,--end-group
                    -lm -lpthread -latomic -ldl
                    -o ${AMINETSEARCH_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMINETSEARCH_BIN} ${AMINETSEARCH_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMINETSEARCH_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/aminetsearch/aminetsearch.c ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(aminetsearch_m68k ALL DEPENDS ${AMINETSEARCH_BIN})

        set(AIXDEV_BIN ${CMAKE_BINARY_DIR}/aixdev)
        add_custom_command(
            OUTPUT ${AIXDEV_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/apps/aixdev
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_main.c
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_syntax.c
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_converter.c
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_project.c
                    ${NDK_LIBAMIGA_ELF}
                    -o ${AIXDEV_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AIXDEV_BIN} ${AIXDEV_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AIXDEV_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev.h
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_main.c
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_syntax.c
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_converter.c
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_project.c
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(aixdev_m68k ALL DEPENDS ${AIXDEV_BIN})

        set(AMIGACONV_BIN ${CMAKE_BINARY_DIR}/amigaconv)
        add_custom_command(
            OUTPUT ${AMIGACONV_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS} -DAMIGACONV_STANDALONE
                    -I${CMAKE_SOURCE_DIR}/apps/aixdev
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_converter.c
                    -o ${AMIGACONV_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIGACONV_BIN} ${AMIGACONV_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIGACONV_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev.h
                    ${CMAKE_SOURCE_DIR}/apps/aixdev/aixdev_converter.c
        )
        add_custom_target(amigaconv_m68k ALL DEPENDS ${AMIGACONV_BIN})

        set(AIXASM_BIN ${CMAKE_BINARY_DIR}/aixasm)
        add_custom_command(
            OUTPUT ${AIXASM_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS} -DAIXASM_HAS_CURL
                    -I${CMAKE_SOURCE_DIR}/apps/aixasm
                    -I${CMAKE_SOURCE_DIR}/cpu_m68060/include
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_main.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_syntax.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_hunk.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_asm.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_disasm.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_dbg.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_mon.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_gemini.c
                    ${CMAKE_SOURCE_DIR}/cpu_m68060/core/cpu_060.c
                    ${CMAKE_SOURCE_DIR}/cpu_m68060/fpu/fline_060.c
                    ${CMAKE_SOURCE_DIR}/cpu_m68060/fpu/fpu_soft80.c
                    ${CMAKE_SOURCE_DIR}/cpu_m68060/mmu/mmu_060.c
                    ${NDK_LIBAMIGA_ELF}
                    -Wl,--start-group -lcurl -lnghttp2 -lmbedtls -lmbedx509 -lmbedcrypto -lbrotlidec -lbrotlicommon -lz -Wl,--end-group
                    -lm -lpthread -latomic -ldl
                    -o ${AIXASM_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AIXASM_BIN} ${AIXASM_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AIXASM_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm.h
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_main.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_syntax.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_hunk.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_asm.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_disasm.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_dbg.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_mon.c
                    ${CMAKE_SOURCE_DIR}/apps/aixasm/aixasm_gemini.c
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(aixasm_m68k ALL DEPENDS ${AIXASM_BIN})

        set(BOINGBALL_BIN ${CMAKE_BINARY_DIR}/boingball)
        add_custom_command(
            OUTPUT ${BOINGBALL_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/demos/boingball.c ${NDK_LIBAMIGA_ELF}
                    -o ${BOINGBALL_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${BOINGBALL_BIN} ${BOINGBALL_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${BOINGBALL_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/demos/boingball.c ${CMAKE_SOURCE_DIR}/pascal/ide/bp_font_cp437.h ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(boingball_m68k ALL DEPENDS ${BOINGBALL_BIN})

        set(BOBSDEMO_BIN ${CMAKE_BINARY_DIR}/bobsdemo)
        add_custom_command(
            OUTPUT ${BOBSDEMO_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/demos/bobsdemo.c ${NDK_LIBAMIGA_ELF}
                    -o ${BOBSDEMO_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${BOBSDEMO_BIN} ${BOBSDEMO_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${BOBSDEMO_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/demos/bobsdemo.c ${CMAKE_SOURCE_DIR}/pascal/ide/bp_font_cp437.h ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(bobsdemo_m68k ALL DEPENDS ${BOBSDEMO_BIN})

        set(PASCALSPRITES_BIN ${CMAKE_BINARY_DIR}/pascalsprites)
        set(BP7_STAGE_DIR ${CMAKE_BINARY_DIR}/bp7_host_stage)
        add_custom_command(
            OUTPUT ${PASCALSPRITES_BIN}
            COMMAND ${CMAKE_COMMAND} -E rm -rf ${BP7_STAGE_DIR}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${BP7_STAGE_DIR}/lib
            COMMAND ${CMAKE_COMMAND} -E create_symlink ${CMAKE_SOURCE_DIR}/pascal/units ${BP7_STAGE_DIR}/units
            COMMAND ${CMAKE_COMMAND} -E create_symlink ${CMAKE_SOURCE_DIR}/pascal/include ${BP7_STAGE_DIR}/include
            COMMAND ${CMAKE_COMMAND} -E copy ${BP7_RTL_POSIX} ${BP7_SDK_POSIX} ${BP7_STAGE_DIR}/lib/
            COMMAND $<TARGET_FILE:bpc_host>
                    --bp7=${BP7_STAGE_DIR}
                    --ndk=${CMAKE_BINARY_DIR}/ndk_stage
                    --sysroot=${AW_SYSROOT}
                    --as=/usr/bin/m68k-linux-gnu-as
                    --ld=/usr/bin/m68k-linux-gnu-ld
                    --elf2hunk=${CMAKE_BINARY_DIR}/elf2hunk
                    -Mtp -Tposix
                    ${CMAKE_SOURCE_DIR}/pascal/examples/pascal_sprite_demo.pas
                    -o ${PASCALSPRITES_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${PASCALSPRITES_BIN} ${PASCALSPRITES_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${PASCALSPRITES_BIN}.unstripped
            DEPENDS bpc_host ${BP7_RTL_POSIX} ${BP7_SDK_POSIX} ${NDK_STAMP}
                    ${CMAKE_SOURCE_DIR}/pascal/examples/pascal_sprite_demo.pas
        )
        add_custom_target(pascalsprites_m68k ALL DEPENDS ${PASCALSPRITES_BIN})

        set(MEMACS_BIN ${CMAKE_BINARY_DIR}/memacs)
        add_custom_command(
            OUTPUT ${MEMACS_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/apps/memacs
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/memacs/me_core.c
                    ${CMAKE_SOURCE_DIR}/apps/memacs/me_cmds.c
                    ${CMAKE_SOURCE_DIR}/apps/memacs/me_gui.c
                    ${NDK_LIBAMIGA_ELF}
                    -o ${MEMACS_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${MEMACS_BIN} ${MEMACS_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${MEMACS_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/memacs/me.h
                    ${CMAKE_SOURCE_DIR}/apps/memacs/me_core.c
                    ${CMAKE_SOURCE_DIR}/apps/memacs/me_cmds.c
                    ${CMAKE_SOURCE_DIR}/apps/memacs/me_gui.c
                    ${CMAKE_SOURCE_DIR}/pascal/ide/bp_font_cp437.h
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(memacs_m68k ALL DEPENDS ${MEMACS_BIN})

        set(WBMENUEDIT_BIN ${CMAKE_BINARY_DIR}/wbmenuedit)
        add_custom_command(
            OUTPUT ${WBMENUEDIT_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/wbmenuedit/wbmenuedit.c
                    ${NDK_LIBAMIGA_ELF}
                    -o ${WBMENUEDIT_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${WBMENUEDIT_BIN} ${WBMENUEDIT_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${WBMENUEDIT_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/wbmenuedit/wbmenuedit.c
                    ${CMAKE_SOURCE_DIR}/pascal/ide/bp_font_cp437.h
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(wbmenuedit_m68k ALL DEPENDS ${WBMENUEDIT_BIN})

        set(AMIGITHUB_BIN ${CMAKE_BINARY_DIR}/amigithub)
        add_custom_command(
            OUTPUT ${AMIGITHUB_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    -I${CMAKE_SOURCE_DIR}/apps/github
                    -I${CMAKE_SOURCE_DIR}/pascal/ide
                    ${CMAKE_SOURCE_DIR}/apps/github/gh_core.c
                    ${CMAKE_SOURCE_DIR}/apps/github/gh_gui.c
                    ${NDK_LIBAMIGA_ELF}
                    -Wl,--start-group -lcurl -lnghttp2 -lmbedtls -lmbedx509 -lmbedcrypto -lbrotlidec -lbrotlicommon -lz -Wl,--end-group
                    -lm -lpthread -latomic -ldl
                    -o ${AMIGITHUB_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${AMIGITHUB_BIN} ${AMIGITHUB_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${AMIGITHUB_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/github/gh.h
                    ${CMAKE_SOURCE_DIR}/apps/github/gh_core.c
                    ${CMAKE_SOURCE_DIR}/apps/github/gh_gui.c
                    ${CMAKE_SOURCE_DIR}/pascal/ide/bp_font_cp437.h
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(amigithub_m68k ALL DEPENDS ${AMIGITHUB_BIN})

        set(MESA3DDEMO_BIN ${CMAKE_BINARY_DIR}/mesa3ddemo)
        add_custom_command(
            OUTPUT ${MESA3DDEMO_BIN}
            COMMAND ${M68K_GCC} ${AW_C_FLAGS}
                    ${CMAKE_SOURCE_DIR}/apps/mesa3d/mesa3ddemo.c
                    ${NDK_LIBAMIGA_ELF}
                    -lEGL -lGL -lvulkan -lm -lpthread -ldl
                    -o ${MESA3DDEMO_BIN}.unstripped
            COMMAND ${M68K_STRIP} --strip-unneeded -o ${MESA3DDEMO_BIN} ${MESA3DDEMO_BIN}.unstripped
            COMMAND ${CMAKE_COMMAND} -E remove -f ${MESA3DDEMO_BIN}.unstripped
            DEPENDS ${CMAKE_SOURCE_DIR}/apps/mesa3d/mesa3ddemo.c
                    ${NDK_LIBAMIGA_ELF}
        )
        add_custom_target(mesa3ddemo_m68k ALL DEPENDS ${MESA3DDEMO_BIN})

        set(AMIGAWORK_BINS ${AWIRC_BIN} ${AMITELNET_BIN} ${AMIGAFTP60_BIN} ${AMIJS_BIN} ${AMIWORK_BIN} ${AMIGAMARKDOWN_BIN} ${AMIGAJSON_BIN} ${AMIGAPDF_BIN} ${AIXHELP_BIN} ${AMIDOCK_BIN} ${SYSSPEED_BIN} ${AMINETSEARCH_BIN} ${AIXDEV_BIN} ${AMIGACONV_BIN} ${AIXASM_BIN} ${BOINGBALL_BIN} ${BOBSDEMO_BIN} ${PASCALSPRITES_BIN} ${MEMACS_BIN} ${WBMENUEDIT_BIN} ${AMIGITHUB_BIN} ${MESA3DDEMO_BIN})
    else()
        set(GDRIVED_BIN "")
        set(BP7_RTL_AMIGA "")
        set(BP7_RTL_POSIX "")
        set(BP7_SDK_AMIGA "")
        set(BP7_SDK_POSIX "")
        set(BPC_BIN "")
        set(BP_IDE_BIN "")
        set(AMIGAWORK_BINS "")
    endif()

    add_custom_command(
        OUTPUT ${USB_IMG}
        COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/image/mkusbimg.py ${CMAKE_BINARY_DIR} ${USB_IMG} ${SYSROOT_ARG}
        DEPENDS ${BOOTX64_EFI} ${UKERNEL_ELF} ${SAMPLE_KMOD} ${GFX_KMOD} ${AC97_KMOD} ${PRN_KMOD} ${KS_ROM} ${KS_EXT} ${HUNK_TEST} ${WB_LVO_TEST} ${BSD_LVO_TEST} ${AMIGA32_LVO_TEST} ${REXX_LVO_TEST} ${REXX_CLASS_TEST} ${SETCPU_TEST} ${AMINET_LIBS_TEST} ${WAVE3_DEV_TEST} ${PORT_REDIR_TEST} ${AMINET_LIB_DEPS} ${REDIR_DEV_DEPS} ${POSIX_ELF} ${GLIBC_TEST_DEPS} ${NDK_STAMP} ${AMIGAWEB_BIN} ${GDRIVED_BIN} ${BP7_RTL_AMIGA} ${BP7_RTL_POSIX} ${BP7_SDK_AMIGA} ${BP7_SDK_POSIX} ${BPC_BIN} ${BP_IDE_BIN} ${AMIGAWORK_BINS} fs_host_tool image/mkusbimg.py image/build_wb_assets.py
    )
    add_custom_target(usb_image ALL DEPENDS ${USB_IMG})

    find_program(QEMU_IMG_EXE qemu-img)
    if(QEMU_IMG_EXE)
        set(VBOX_NAME "AmigaOS68k-Workbench32")
        set(VBOX_OVA "${CMAKE_BINARY_DIR}/${VBOX_NAME}.ova")
        set(VBOX_VDI "${CMAKE_BINARY_DIR}/${VBOX_NAME}.vdi")
        set(VBOX_ZIP "${CMAKE_BINARY_DIR}/${VBOX_NAME}-VBoxVM.zip")
        add_custom_command(
            OUTPUT ${VBOX_OVA} ${VBOX_VDI} ${VBOX_ZIP}
            COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/image/mkvbox.py ${USB_IMG} ${CMAKE_BINARY_DIR}
                    --name ${VBOX_NAME} --ram-mb 2048 --cpus 2
                    --readme ${CMAKE_SOURCE_DIR}/docs/VIRTUALBOX_VM.md
            DEPENDS ${USB_IMG} image/mkvbox.py docs/VIRTUALBOX_VM.md
        )
        add_custom_target(vbox_vm ALL DEPENDS ${VBOX_OVA} ${VBOX_VDI} ${VBOX_ZIP})

        set(LIVE_ISO "${CMAKE_BINARY_DIR}/${VBOX_NAME}.iso")
        set(VMWARE_ZIP "${CMAKE_BINARY_DIR}/${VBOX_NAME}-VMware.zip")
        set(QCOW2_IMG "${CMAKE_BINARY_DIR}/${VBOX_NAME}.qcow2")
        add_custom_command(
            OUTPUT ${LIVE_ISO} ${VMWARE_ZIP} ${QCOW2_IMG}
            COMMAND ${PYTHON3_EXE} ${CMAKE_SOURCE_DIR}/image/mkformats.py ${CMAKE_BINARY_DIR} ${USB_IMG}
                    ${CMAKE_BINARY_DIR}/${VBOX_NAME}
                    --readme ${CMAKE_SOURCE_DIR}/docs/VM_FORMATS.md
            DEPENDS ${USB_IMG} image/mkformats.py docs/VM_FORMATS.md
        )
        add_custom_target(vm_formats ALL DEPENDS ${LIVE_ISO} ${VMWARE_ZIP} ${QCOW2_IMG})
    endif()
endif()
