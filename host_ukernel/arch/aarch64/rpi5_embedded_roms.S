.section .rodata
.align 12
.global g_emb_ks_rom_start
.global g_emb_ks_rom_end
g_emb_ks_rom_start:
    .incbin "kickstart31.rom"
g_emb_ks_rom_end:

.align 12
.global g_emb_ks_ext_start
.global g_emb_ks_ext_end
g_emb_ks_ext_start:
    .incbin "kickstart31_ext.rom"
g_emb_ks_ext_end:
