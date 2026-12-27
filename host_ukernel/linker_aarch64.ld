ENTRY(ukernel_entry)

SECTIONS
{
    /* Linked relative to 0 (PIE ELF64); bootaa64.c relocates cleanly to ANY RAM base
     * (e.g. 0x40000000 on QEMU virt OR 0x800000000/0x10000000000 on Apple Silicon M4/M5/M6). */
    . = 0x00000000;
    _kernel_start = .;

    .text ALIGN(4096) : {
        KEEP(*(.text.entry))
        *(.text*)
    }

    .rodata ALIGN(4096) : {
        *(.rodata*)
    }

    .dynamic ALIGN(4096) : {
        *(.dynamic)
    }

    .rela.dyn ALIGN(8) : {
        _rela_dyn_start = .;
        *(.rela.dyn)
        _rela_dyn_end = .;
    }

    .data ALIGN(4096) : {
        *(.data*)
        *(.got*)
    }

    .bss ALIGN(4096) : {
        _bss_start = .;
        *(.bss*)
        *(COMMON)
        _bss_end = .;
    }

    _kernel_end = .;
    _image_size = ABSOLUTE(_kernel_end - _kernel_start);
    /DISCARD/ : {
        *(.eh_frame*)
        *(.comment*)
        *(.note*)
    }
}
