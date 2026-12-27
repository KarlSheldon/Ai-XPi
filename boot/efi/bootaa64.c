#include "efi_types.h"
#include "../../host_ukernel/include/bootinfo.h"

/* Ai-X Mac AArch64 UEFI Bootloader (BOOTAA64.EFI)
 * Boots via:
 *   - Apple Silicon M4 / M5 / M6: iBoot -> m1n1 -> U-Boot UEFI -> BOOTAA64.EFI
 *   - QEMU AArch64 virt:          AAVMF (EDK2) -> BOOTAA64.EFI
 * Strictly AAPCS64, freestanding, zero CRT.
 */

static void mem_zero(void *dst, EFI_UINTN n) {
    uint8_t *p = (uint8_t *)dst;
    while (n--) *p++ = 0;
}

static void mem_copy(void *dst, const void *src, EFI_UINTN n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
}

static int guid_eq(const EFI_GUID *a, const EFI_GUID *b) {
    if (a->Data1 != b->Data1 || a->Data2 != b->Data2 || a->Data3 != b->Data3) return 0;
    for (int i = 0; i < 8; i++) if (a->Data4[i] != b->Data4[i]) return 0;
    return 1;
}

static int is_reclaimable_type(uint32_t t) {
    return (t == BI_MEM_CONVENTIONAL || t == BI_MEM_LOADER_CODE ||
            t == BI_MEM_LOADER_DATA || t == BI_MEM_BS_CODE || t == BI_MEM_BS_DATA);
}

static EFI_SYSTEM_TABLE  *gST = NULL;
static EFI_BOOT_SERVICES *gBS = NULL;

static void con_puts(const CHAR16 *s) {
    if (gST && gST->ConOut) gST->ConOut->OutputString(gST->ConOut, (CHAR16 *)s);
}

static void con_put_hex(uint64_t val) {
    static const CHAR16 hex[] = u"0123456789ABCDEF";
    CHAR16 buf[19];
    buf[0] = u'0'; buf[1] = u'x';
    for (int i = 0; i < 16; i++) buf[2 + i] = hex[(val >> ((15 - i) * 4)) & 0xFU];
    buf[18] = 0;
    con_puts(buf);
}

static void copy_ascii_name(char *dst, const CHAR16 *src, int maxn) {
    int i = 0;
    while (i < maxn - 1 && src[i]) {
        dst[i] = (src[i] < 128) ? (char)src[i] : '_';
        i++;
    }
    dst[i] = '\0';
}

/* ELF64 structures */
typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} Elf64_Ehdr;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} Elf64_Phdr;

typedef struct {
    uint64_t r_offset;
    uint64_t r_info;
    int64_t  r_addend;
} Elf64_Rela;

typedef struct {
    int64_t  d_tag;
    uint64_t d_val;
} Elf64_Dyn;

#define PT_LOAD    1U
#define PT_DYNAMIC 2U
#define DT_NULL    0
#define DT_RELA    7
#define DT_RELASZ  8
#define R_AARCH64_RELATIVE 1027U

static EFI_STATUS load_file_pages(EFI_FILE_PROTOCOL *root, CHAR16 *path, uint64_t *out_phys, uint64_t *out_sz) {
    EFI_FILE_PROTOCOL *f = NULL;
    EFI_STATUS st = root->Open(root, &f, path, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(st) || !f) return EFI_NOT_FOUND;

    uint8_t info_buf[sizeof(EFI_FILE_INFO) + 64];
    EFI_UINTN isz = sizeof(info_buf);
    EFI_GUID fi_guid = gEfiFileInfoGuid;
    st = f->GetInfo(f, &fi_guid, &isz, info_buf);
    if (EFI_ERROR(st)) { f->Close(f); return st; }
    EFI_FILE_INFO *fi = (EFI_FILE_INFO *)info_buf;
    uint64_t fsz = fi->FileSize;
    if (fsz == 0) { f->Close(f); return EFI_NOT_FOUND; }

    EFI_UINTN pages = (EFI_UINTN)((fsz + 4095ULL) / 4096ULL);
    EFI_PHYSICAL_ADDRESS addr = 0;
    st = gBS->AllocatePages(EFI_ALLOCATE_ANY_PAGES, EfiLoaderData, pages, &addr);
    if (EFI_ERROR(st)) { f->Close(f); return st; }

    EFI_UINTN to_read = (EFI_UINTN)fsz;
    st = f->Read(f, &to_read, (void *)(uintptr_t)addr);
    f->Close(f);
    if (EFI_ERROR(st)) return st;

    *out_phys = (uint64_t)addr;
    *out_sz = fsz;
    return EFI_SUCCESS;
}

static void flush_icache_range(uint64_t start, uint64_t size) {
    uint64_t addr = start & ~63ULL;
    uint64_t end  = start + size;
    while (addr < end) {
        __asm__ volatile("dc cvau, %0" : : "r"(addr) : "memory");
        addr += 64ULL;
    }
    __asm__ volatile("dsb ish" : : : "memory");
    addr = start & ~63ULL;
    while (addr < end) {
        __asm__ volatile("ic ivau, %0" : : "r"(addr) : "memory");
        addr += 64ULL;
    }
    __asm__ volatile("dsb ish\n\tisb" : : : "memory");
}

typedef void (*kernel_entry_t)(BootInfo *bi);

EFI_STATUS EFIAPI efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable) {
    gST = SystemTable;
    gBS = SystemTable->BootServices;

    if (gBS->SetWatchdogTimer) gBS->SetWatchdogTimer(0, 0, 0, NULL);
    con_puts(u"\r\n================================================\r\n");
    con_puts(u"  Ai-XPi (Ai XBench 64 v0.7) AArch64 UEFI Boot\r\n");
    con_puts(u"  Target: Raspberry Pi 5 (BCM2712) & QEMU virt\r\n");
    con_puts(u"================================================\r\n");

    EFI_PHYSICAL_ADDRESS bi_phys = 0;
    EFI_UINTN bi_pages = (sizeof(BootInfo) + 4095ULL) / 4096ULL;
    EFI_STATUS st = gBS->AllocatePages(EFI_ALLOCATE_ANY_PAGES, EfiLoaderData, bi_pages, &bi_phys);
    if (EFI_ERROR(st)) {
        con_puts(u"FATAL: AllocatePages BootInfo failed\r\n");
        for (;;) __asm__ volatile("yield");
    }
    BootInfo *bi = (BootInfo *)(uintptr_t)bi_phys;
    mem_zero(bi, sizeof(BootInfo));
    bi->magic = BOOTINFO_MAGIC;
    bi->version = BOOTINFO_VERSION;
    bi->size = sizeof(BootInfo);

    /* Find DTB (for Apple Silicon m1n1/U-Boot & QEMU virt) in EFI Configuration Tables */
    EFI_GUID dtb_guid = gEfiDtbTableGuid;
    EFI_GUID acpi2_guid = gEfiAcpi20TableGuid;
    for (EFI_UINTN i = 0; i < gST->NumberOfTableEntries; i++) {
        if (guid_eq(&gST->ConfigurationTable[i].VendorGuid, &dtb_guid)) {
            bi->rsdp_phys = (uint64_t)(uintptr_t)gST->ConfigurationTable[i].VendorTable;
            con_puts(u"[EFI] FDT/DTB table: "); con_put_hex(bi->rsdp_phys); con_puts(u"\r\n");
            break;
        }
    }
    if (!bi->rsdp_phys) {
        for (EFI_UINTN i = 0; i < gST->NumberOfTableEntries; i++) {
            if (guid_eq(&gST->ConfigurationTable[i].VendorGuid, &acpi2_guid)) {
                bi->rsdp_phys = (uint64_t)(uintptr_t)gST->ConfigurationTable[i].VendorTable;
                break;
            }
        }
    }

    /* Locate GOP framebuffer (prefer ConsoleOutHandle for Retina/external display on U-Boot/Mac) */
    EFI_GUID gop_guid = gEfiGraphicsOutputProtocolGuid;
    EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
    if (gST->ConsoleOutHandle) {
        st = gBS->HandleProtocol(gST->ConsoleOutHandle, &gop_guid, (void **)&gop);
        if (EFI_ERROR(st)) gop = NULL;
    }
    if (!gop) {
        st = gBS->LocateProtocol(&gop_guid, NULL, (void **)&gop);
        if (EFI_ERROR(st)) gop = NULL;
    }
    if (gop && gop->Mode && gop->Mode->Info) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *mi = gop->Mode->Info;
        bi->fb.fb_phys = (uint64_t)gop->Mode->FrameBufferBase;
        bi->fb.fb_size = (uint64_t)gop->Mode->FrameBufferSize;
        bi->fb.width   = mi->HorizontalResolution;
        bi->fb.height  = mi->VerticalResolution;
        bi->fb.pitch   = mi->PixelsPerScanLine;
        bi->fb.format  = (mi->PixelFormat == PixelRedGreenBlueReserved8BitPerColor)
                         ? BI_FB_FMT_RGBX8888 : BI_FB_FMT_BGRX8888;
        con_puts(u"[EFI] GOP FB: "); con_put_hex(bi->fb.fb_phys); con_puts(u"\r\n");
    }

    /* Open boot filesystem */
    EFI_GUID li_guid = gEfiLoadedImageProtocolGuid;
    EFI_GUID fs_guid = gEfiSimpleFileSystemProtocolGuid;
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfsp = NULL;
    EFI_FILE_PROTOCOL *root = NULL;
    st = gBS->HandleProtocol(ImageHandle, &li_guid, (void **)&li);
    if (!EFI_ERROR(st) && li && li->DeviceHandle) {
        st = gBS->HandleProtocol(li->DeviceHandle, &fs_guid, (void **)&sfsp);
    }
    if (EFI_ERROR(st) || !sfsp) {
        st = gBS->LocateProtocol(&fs_guid, NULL, (void **)&sfsp);
    }
    if (EFI_ERROR(st) || !sfsp || EFI_ERROR(sfsp->OpenVolume(sfsp, &root)) || !root) {
        con_puts(u"FATAL: Cannot open EFI boot volume\r\n");
        for (;;) __asm__ volatile("yield");
    }

    /* Load ukernel_rpi5.elf (PIE ELF64 — runs at ANY RAM address on Raspberry Pi 5 or QEMU virt!) */
    uint64_t elf_phys = 0, elf_sz = 0;
    st = load_file_pages(root, u"\\boot\\ukernel_rpi5.elf", &elf_phys, &elf_sz);
    if (EFI_ERROR(st)) {
        st = load_file_pages(root, u"\\boot\\ukernel_arm64.elf", &elf_phys, &elf_sz);
    }
    if (EFI_ERROR(st)) {
        con_puts(u"FATAL: Missing \\boot\\ukernel_rpi5.elf\r\n");
        for (;;) __asm__ volatile("yield");
    }
    Elf64_Ehdr *eh = (Elf64_Ehdr *)(uintptr_t)elf_phys;
    if (eh->e_ident[0] != 0x7F || eh->e_ident[1] != 'E' || eh->e_ident[2] != 'L' || eh->e_ident[3] != 'F' ||
        eh->e_machine != 183U) { /* EM_AARCH64 = 183 */
        con_puts(u"FATAL: Invalid AArch64 ELF64 kernel\r\n");
        for (;;) __asm__ volatile("yield");
    }

    uint64_t min_va = ~0ULL, max_va = 0;
    Elf64_Phdr *phdrs = (Elf64_Phdr *)(uintptr_t)(elf_phys + eh->e_phoff);
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        if (phdrs[i].p_type != PT_LOAD) continue;
        if (phdrs[i].p_vaddr < min_va) min_va = phdrs[i].p_vaddr;
        if (phdrs[i].p_vaddr + phdrs[i].p_memsz > max_va) max_va = phdrs[i].p_vaddr + phdrs[i].p_memsz;
    }
    uint64_t span = (max_va - min_va + 4095ULL) & ~4095ULL;
    EFI_PHYSICAL_ADDRESS load_base = 0;
    st = gBS->AllocatePages(EFI_ALLOCATE_ANY_PAGES, EfiLoaderData, span / 4096ULL, &load_base);
    if (EFI_ERROR(st)) {
        con_puts(u"FATAL: AllocatePages kernel failed\r\n");
        for (;;) __asm__ volatile("yield");
    }
    mem_zero((void *)(uintptr_t)load_base, span);
    uint64_t bias = (uint64_t)load_base - min_va;
    uint64_t dyn_va = 0, dyn_sz = 0;
    for (uint16_t i = 0; i < eh->e_phnum; i++) {
        if (phdrs[i].p_type == PT_LOAD && phdrs[i].p_filesz > 0) {
            mem_copy((void *)(uintptr_t)(phdrs[i].p_vaddr + bias),
                     (const void *)(uintptr_t)(elf_phys + phdrs[i].p_offset),
                     phdrs[i].p_filesz);
        } else if (phdrs[i].p_type == PT_DYNAMIC) {
            dyn_va = phdrs[i].p_vaddr + bias;
            dyn_sz = phdrs[i].p_memsz;
        }
    }
    /* Apply R_AARCH64_RELATIVE relocations for position-independent execution */
    if (dyn_va && dyn_sz) {
        uint64_t rela_addr = 0, rela_sz = 0;
        Elf64_Dyn *dyn = (Elf64_Dyn *)(uintptr_t)dyn_va;
        for (uint64_t i = 0; i < dyn_sz / sizeof(Elf64_Dyn); i++) {
            if (dyn[i].d_tag == DT_NULL) break;
            if (dyn[i].d_tag == DT_RELA)   rela_addr = dyn[i].d_val + bias;
            if (dyn[i].d_tag == DT_RELASZ) rela_sz   = dyn[i].d_val;
        }
        if (rela_addr && rela_sz) {
            Elf64_Rela *rel = (Elf64_Rela *)(uintptr_t)rela_addr;
            for (uint64_t i = 0; i < rela_sz / sizeof(Elf64_Rela); i++) {
                if ((rel[i].r_info & 0xFFFFFFFFU) == R_AARCH64_RELATIVE) {
                    *(uint64_t *)(uintptr_t)(rel[i].r_offset + bias) = (uint64_t)(bias + rel[i].r_addend);
                }
            }
        }
    }
    bi->kernel_phys_base = (uint64_t)load_base;
    bi->kernel_virt_base = (uint64_t)load_base;
    bi->kernel_size = span;
    con_puts(u"[EFI] Kernel loaded at: "); con_put_hex(load_base); con_puts(u"\r\n");

    /* Load Kickstart ROMs (MC68060 OS image — 100% shared with x86_64 Ai-X!) */
    uint64_t mp = 0, ms = 0;
    if (!EFI_ERROR(load_file_pages(root, u"\\boot\\kickstart31.rom", &mp, &ms))) {
        bi->kickstart_rom.phys_addr = mp; bi->kickstart_rom.size = ms;
        copy_ascii_name(bi->kickstart_rom.name, u"kickstart31.rom", 32);
        con_puts(u"[EFI] Loaded kickstart31.rom\r\n");
    }
    if (!EFI_ERROR(load_file_pages(root, u"\\boot\\kickstart31_ext.rom", &mp, &ms))) {
        bi->kickstart_ext.phys_addr = mp; bi->kickstart_ext.size = ms;
        copy_ascii_name(bi->kickstart_ext.name, u"kickstart31_ext.rom", 32);
        con_puts(u"[EFI] Loaded kickstart31_ext.rom\r\n");
    }
    root->Close(root);

    flush_icache_range((uint64_t)load_base, span);
    con_puts(u"[EFI] ExitBootServices -> entering AArch64 microkernel...\r\n");

    EFI_UINTN mmap_buf_sz = 131072;
    EFI_PHYSICAL_ADDRESS mmap_phys = 0;
    st = gBS->AllocatePages(EFI_ALLOCATE_ANY_PAGES, EfiLoaderData, mmap_buf_sz / 4096ULL, &mmap_phys);
    if (EFI_ERROR(st)) {
        con_puts(u"FATAL: AllocatePages mmap failed\r\n");
        for (;;) __asm__ volatile("yield");
    }

    EFI_UINTN map_key = 0, desc_sz = 0;
    uint32_t desc_ver = 0;
    for (int attempt = 0; attempt < 16; attempt++) {
        EFI_UINTN sz = mmap_buf_sz;
        st = gBS->GetMemoryMap(&sz, (EFI_MEMORY_DESCRIPTOR *)(uintptr_t)mmap_phys, &map_key, &desc_sz, &desc_ver);
        if (EFI_ERROR(st) || desc_sz == 0) continue;
        uint32_t count = (uint32_t)(sz / desc_sz);
        uint32_t out = 0;
        uint64_t usable = 0;
        for (uint32_t i = 0; i < count; i++) {
            EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)(uintptr_t)(mmap_phys + i * desc_sz);
            if (out < BOOTINFO_MAX_MMAP) {
                bi->mmap[out].type       = d->Type;
                bi->mmap[out].pad        = 0;
                bi->mmap[out].phys_start = d->PhysicalStart;
                bi->mmap[out].virt_start = d->VirtualStart;
                bi->mmap[out].num_pages  = d->NumberOfPages;
                bi->mmap[out].attribute  = d->Attribute;
                out++;
            }
            if (is_reclaimable_type(d->Type)) usable += d->NumberOfPages * 4096ULL;
        }
        bi->mmap_count = out;
        bi->total_usable_bytes = usable;
        st = gBS->ExitBootServices(ImageHandle, map_key);
        if (!EFI_ERROR(st)) break;
    }
    if (EFI_ERROR(st)) {
        con_puts(u"FATAL: ExitBootServices failed\r\n");
        for (;;) __asm__ volatile("yield");
    }

    __asm__ volatile("msr daifset, #0xF" : : : "memory");
    kernel_entry_t entry = (kernel_entry_t)(uintptr_t)(eh->e_entry + bias);
    entry(bi);
    for (;;) __asm__ volatile("yield");
    return EFI_SUCCESS;
}
