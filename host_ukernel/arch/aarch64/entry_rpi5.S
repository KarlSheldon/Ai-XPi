.section .text.entry, "ax"
.global ukernel_entry
.extern _kernel_start
.extern _kernel_end
.extern _rela_dyn_start
.extern _rela_dyn_end
.extern _bss_start
.extern _bss_end
.extern aarch64_vectors

#ifdef RPI5_BAREMETAL_IMG
.extern rpi5_baremetal_entry

/* Standard 64-byte ARM64 Linux Image header so both Raspberry Pi 5 EEPROM
 * (kernel_2712.img) and QEMU (-kernel kernel_2712.img) boot us directly! */
ukernel_entry:
    b       rpi5_img_start          /* +0x00: branch to entry */
    .word   0                       /* +0x04: code1 */
    .quad   0x00080000              /* +0x08: text_offset */
    .quad   _image_size             /* +0x10: image_size */
    .quad   0x000000000000000A      /* +0x18: flags (LE, 4K pages, anywhere) */
    .quad   0                       /* +0x20: res2 */
    .quad   0                       /* +0x28: res3 */
    .quad   0                       /* +0x30: res4 */
    .word   0x644D5241              /* +0x38: magic "ARM\x64" */
    .word   0                       /* +0x3C: res5 */

rpi5_img_start:
    /* Mask all exceptions */
    msr     daifset, #0xF

    /* Park secondary Cortex-A76 cores (only core 0 brings up system) */
    mrs     x1, mpidr_el1
    and     x1, x1, #0xFF
    cbnz    x1, .Lpark_cpu

    /* Preserve DTB physical address (x0) in x19 */
    mov     x19, x0

    /* Compute runtime PIE base (_kernel_start) and end (_kernel_end) */
    adrp    x20, _kernel_start
    add     x20, x20, :lo12:_kernel_start
    adrp    x21, _kernel_end
    add     x21, x21, :lo12:_kernel_end

    /* Drop cleanly from EL2 (RPi5 TF-A / QEMU virt) to EL1h */
    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    cmp     x1, #2
    b.ne    .Lat_el1

    mov     x2, #(1 << 31)          /* HCR_EL2.RW = 1 (AArch64 EL1) */
    msr     hcr_el2, x2
    mrs     x2, cnthctl_el2
    orr     x2, x2, #3              /* Allow EL1 physical timer/counter */
    msr     cnthctl_el2, x2
    msr     cntvoff_el2, xzr
    mov     x2, #0x33FF
    msr     cptr_el2, x2
    mov     x2, #0x3C5              /* SPSR_EL2: EL1h, DAIF masked */
    msr     spsr_el2, x2
    adr     x2, .Lat_el1
    msr     elr_el2, x2
    eret

.Lat_el1:
    /* Enable FP/NEON in EL1 */
    mov     x2, #(3 << 20)
    msr     cpacr_el1, x2
    isb

    /* Self-relocate .rela.dyn R_AARCH64_RELATIVE (1027) against runtime base x20 */
    adrp    x3, _rela_dyn_start
    add     x3, x3, :lo12:_rela_dyn_start
    adrp    x4, _rela_dyn_end
    add     x4, x4, :lo12:_rela_dyn_end
.Lreloc_loop:
    cmp     x3, x4
    b.hs    .Lreloc_done
    ldr     x5, [x3, #0]            /* r_offset */
    ldr     x6, [x3, #8]            /* r_info */
    ldr     x7, [x3, #16]           /* r_addend */
    and     x6, x6, #0xFFFFFFFF
    cmp     x6, #1027               /* R_AARCH64_RELATIVE */
    b.ne    .Lreloc_next
    add     x5, x20, x5
    add     x7, x20, x7
    str     x7, [x5]
.Lreloc_next:
    add     x3, x3, #24
    b       .Lreloc_loop
.Lreloc_done:

    /* Install AArch64 exception vector table */
    adrp    x2, aarch64_vectors
    add     x2, x2, :lo12:aarch64_vectors
    msr     vbar_el1, x2
    isb

    /* Set 64 KiB aligned boot stack */
    adrp    x2, boot_stack_top
    add     x2, x2, :lo12:boot_stack_top
    mov     sp, x2

    /* Zero .bss */
    adrp    x3, _bss_start
    add     x3, x3, :lo12:_bss_start
    adrp    x4, _bss_end
    add     x4, x4, :lo12:_bss_end
.Lbss_loop:
    cmp     x3, x4
    b.hs    .Lbss_done
    str     xzr, [x3], #8
    b       .Lbss_loop
.Lbss_done:

    mov     x0, x19                 /* dtb_phys */
    mov     x1, x20                 /* kernel_start_pa */
    mov     x2, x21                 /* kernel_end_pa */
    bl      rpi5_baremetal_entry

.Lpark_cpu:
    wfi
    b       .Lpark_cpu

#else
.extern ukernel_main

/* void ukernel_entry(BootInfo *bi)  (x0 = BootInfo *, loaded by BOOTAA64.EFI) */
ukernel_entry:
    msr     daifset, #0xF
    mov     x19, x0

    mrs     x1, CurrentEL
    lsr     x1, x1, #2
    cmp     x1, #2
    b.ne    1f

    mov     x2, #(1 << 31)          /* HCR_EL2.RW = 1 (AArch64) */
    msr     hcr_el2, x2
    mrs     x2, cnthctl_el2
    orr     x2, x2, #3              /* Allow EL1 physical timer/counter */
    msr     cnthctl_el2, x2
    msr     cntvoff_el2, xzr
    mov     x2, #0x33FF
    msr     cptr_el2, x2
    mov     x2, #0x3C5              /* SPSR_EL2: EL1h, DAIF masked */
    msr     spsr_el2, x2
    adr     x2, 1f
    msr     elr_el2, x2
    eret

1:
    mov     x2, #(3 << 20)
    msr     cpacr_el1, x2
    isb

    adrp    x2, aarch64_vectors
    add     x2, x2, :lo12:aarch64_vectors
    msr     vbar_el1, x2
    isb

    adrp    x2, boot_stack_top
    add     x2, x2, :lo12:boot_stack_top
    mov     sp, x2

    adrp    x3, _bss_start
    add     x3, x3, :lo12:_bss_start
    adrp    x4, _bss_end
    add     x4, x4, :lo12:_bss_end
2:
    cmp     x3, x4
    b.hs    3f
    str     xzr, [x3], #8
    b       2b

3:
    mov     x0, x19
    bl      ukernel_main

4:
    wfi
    b       4b
#endif

.section .bss
.align 12
boot_stack:
    .space 65536
boot_stack_top:
