#include "ukernel.h"

/* Ai-XPi AArch64 Platform HAL (Raspberry Pi 5 BCM2712 & QEMU virt Cortex-A76):
 *  - Clean-room Flattened Device Tree (FDT 0xD00DFEED) parser
 *  - Stage-1 Identity MMU + Normal WB-RA-WA / Normal-NC (FB) / Device-nGnRnE tables
 *  - BCM2712 VideoCore VII Property Mailbox (0x107C013880) framebuffer setup
 *  - ARM PL011 UART (RPi5 Debug UART 0x107D001000 / QEMU virt 0x09000000)
 *  - ARM Generic Timer (CNTFRQ_EL0 / CNTVCT_EL0)
 *  - PSCI poweroff / reboot (SMC #0 on RPi5 TF-A, HVC #0 on QEMU virt)
 */

#define FDT_MAGIC       0xD00DFEEDU
#define FDT_BEGIN_NODE  1U
#define FDT_END_NODE    2U
#define FDT_PROP        3U
#define FDT_NOP         4U
#define FDT_END         9U

#define RPI5_UART_BASE  0x107D001000ULL
#define QEMU_UART_BASE  0x09000000ULL

#define RPI5_MBOX_BASE  0x107C013880ULL
#define MBOX0_READ      (RPI5_MBOX_BASE + 0x00ULL)
#define MBOX0_STATUS    (RPI5_MBOX_BASE + 0x18ULL)
#define MBOX1_WRITE     (RPI5_MBOX_BASE + 0x20ULL)
#define MBOX1_STATUS    (RPI5_MBOX_BASE + 0x38ULL)
#define MBOX_FULL       0x80000000U
#define MBOX_EMPTY      0x40000000U
#define MBOX_RESP_OK    0x80000000U
#define MBOX_CH_PROP    8U

static bool     g_is_rpi5 = false;
static bool     g_fdt_probed = false;
static volatile uint8_t *g_uart_base = (volatile uint8_t *)(uintptr_t)QEMU_UART_BASE;
static char     g_soc_name[64] = "AArch64 Generic / QEMU virt (Cortex-A76)";
static uint64_t g_fdt_ram_base = 0;
static uint64_t g_fdt_ram_size = 0;
static uint64_t g_fdt_fb_phys = 0;
static uint32_t g_fdt_fb_w = 0, g_fdt_fb_h = 0, g_fdt_fb_stride = 0;
static uint64_t g_cntfrq = 62500000ULL;
static uint64_t g_boot_cnt = 0;
static uint32_t g_timer_hz = 100U;

uk_acpi_info_t g_acpi;

#ifdef RPI5_BAREMETAL_IMG
static uint64_t g_l1_table[512] __attribute__((aligned(4096)));
static uint64_t g_l2_fb_table[512] __attribute__((aligned(4096)));
static volatile uint32_t g_mbox_buf[40] __attribute__((aligned(16)));
static BootInfo g_rpi5_bi __attribute__((aligned(64)));

extern const uint8_t g_emb_ks_rom_start[];
extern const uint8_t g_emb_ks_rom_end[];
extern const uint8_t g_emb_ks_ext_start[];
extern const uint8_t g_emb_ks_ext_end[];
#endif

static uint32_t fdt_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static uint64_t fdt_be64(const uint8_t *p) {
    return ((uint64_t)fdt_be32(p) << 32) | (uint64_t)fdt_be32(p + 4);
}

static uint64_t fdt_read_cells(const uint8_t *p, uint32_t cells) {
    if (cells == 2U) return fdt_be64(p);
    if (cells == 1U) return (uint64_t)fdt_be32(p);
    return 0ULL;
}

static bool str_has_sub(const char *s, const char *sub) {
    if (!s || !sub) return false;
    for (size_t i = 0; s[i]; i++) {
        size_t k = 0;
        while (sub[k] && s[i + k] && s[i + k] == sub[k]) k++;
        if (!sub[k]) return true;
    }
    return false;
}

static bool str_starts(const char *s, const char *pre) {
    if (!s || !pre) return false;
    while (*pre) {
        if (*s++ != *pre++) return false;
    }
    return true;
}

static void fdt_probe(uint64_t dtb_pa) {
    if (!dtb_pa || g_fdt_probed) return;
    g_fdt_probed = true;
    const uint8_t *fdt = (const uint8_t *)(uintptr_t)dtb_pa;
    if (fdt_be32(fdt) != FDT_MAGIC) return;

    uint32_t totalsize   = fdt_be32(fdt + 4);
    uint32_t off_struct  = fdt_be32(fdt + 8);
    uint32_t off_strings = fdt_be32(fdt + 12);
    uint32_t size_struct = fdt_be32(fdt + 36);
    if (totalsize < 40U || off_struct >= totalsize || off_strings >= totalsize) return;

    const uint8_t *p   = fdt + off_struct;
    const uint8_t *end = p + size_struct;
    if (end > fdt + totalsize) end = fdt + totalsize;
    const char *strs   = (const char *)(fdt + off_strings);

    int depth = 0;
    uint32_t root_ac = 2U, root_sc = 2U;
    bool in_memory = false;
    bool in_simplefb = false;
    int mem_depth = -1;
    int fb_depth = -1;

    while (p + 4 <= end) {
        uint32_t tok = fdt_be32(p); p += 4;
        if (tok == FDT_BEGIN_NODE) {
            depth++;
            const char *name = (const char *)p;
            while (p < end && *p) p++;
            p++;
            p = (const uint8_t *)(((uintptr_t)p + 3ULL) & ~3ULL);
            if (depth == 2 && (kstrcmp(name, "memory") == 0 || str_starts(name, "memory@"))) {
                in_memory = true;
                mem_depth = depth;
            }
            if (depth == 3 && str_starts(name, "framebuffer")) {
                in_simplefb = true;
                fb_depth = depth;
            }
        } else if (tok == FDT_END_NODE) {
            if (depth == mem_depth) { in_memory = false; mem_depth = -1; }
            if (depth == fb_depth)  { in_simplefb = false; fb_depth = -1; }
            if (depth > 0) depth--;
            if (depth == 0) break;
        } else if (tok == FDT_PROP) {
            if (p + 8 > end) break;
            uint32_t len = fdt_be32(p);
            uint32_t nameoff = fdt_be32(p + 4);
            p += 8;
            if (p + len > end) break;
            const char *pname = strs + nameoff;
            const char *pval  = (const char *)p;

            if (depth == 1) {
                if (kstrcmp(pname, "#address-cells") == 0 && len == 4U) {
                    root_ac = fdt_be32(p);
                } else if (kstrcmp(pname, "#size-cells") == 0 && len == 4U) {
                    root_sc = fdt_be32(p);
                } else if (kstrcmp(pname, "compatible") == 0 && len > 0) {
                    for (uint32_t i = 0; i < len; ) {
                        const char *c = pval + i;
                        if (str_has_sub(c, "raspberrypi,5") || str_has_sub(c, "brcm,bcm2712")) {
                            g_is_rpi5 = true;
                            g_uart_base = (volatile uint8_t *)(uintptr_t)RPI5_UART_BASE;
                            ksnprintf(g_soc_name, sizeof(g_soc_name), "Raspberry Pi 5 (BCM2712 Cortex-A76)");
                        }
                        uint32_t sl = (uint32_t)kstrlen(c);
                        i += sl + 1U;
                    }
                } else if (kstrcmp(pname, "model") == 0 && len > 0 && !g_is_rpi5) {
                    ksnprintf(g_soc_name, sizeof(g_soc_name), "%s", pval);
                }
            } else if (in_memory && kstrcmp(pname, "reg") == 0) {
                uint32_t ent_bytes = (root_ac + root_sc) * 4U;
                if (ent_bytes >= 8U && len >= ent_bytes) {
                    uint64_t best_b = 0, best_s = 0;
                    for (uint32_t off = 0; off + ent_bytes <= len; off += ent_bytes) {
                        uint64_t b = fdt_read_cells(p + off, root_ac);
                        uint64_t s = fdt_read_cells(p + off + root_ac * 4U, root_sc);
                        if (s > best_s) { best_b = b; best_s = s; }
                    }
                    if (best_s > g_fdt_ram_size) {
                        g_fdt_ram_base = best_b;
                        g_fdt_ram_size = best_s;
                    }
                }
            } else if (in_simplefb) {
                if (kstrcmp(pname, "reg") == 0 && len >= (root_ac + root_sc) * 4U) {
                    g_fdt_fb_phys = fdt_read_cells(p, root_ac);
                } else if (kstrcmp(pname, "width") == 0 && len == 4U) {
                    g_fdt_fb_w = fdt_be32(p);
                } else if (kstrcmp(pname, "height") == 0 && len == 4U) {
                    g_fdt_fb_h = fdt_be32(p);
                } else if (kstrcmp(pname, "stride") == 0 && len == 4U) {
                    g_fdt_fb_stride = fdt_be32(p);
                }
            }
            p += (len + 3U) & ~3U;
        } else if (tok == FDT_NOP) {
            continue;
        } else {
            break;
        }
    }
}

bool arch_is_rpi5(void) { return g_is_rpi5; }
const char *arch_soc_name(void) { return g_soc_name; }

void arch_idle_pause(void) {
    __asm__ volatile("wfi");
}

void aarch64_exc_handler(uint64_t vec_num, uint64_t elr) {
    uint64_t esr = 0, far = 0;
    __asm__ volatile("mrs %0, esr_el1" : "=r"(esr));
    __asm__ volatile("mrs %0, far_el1" : "=r"(far));
    kprintf("\n[EXC] AArch64 vec=%lu ELR=0x%lx ESR=0x%lx FAR=0x%lx\n",
            (unsigned long)vec_num, (unsigned long)elr,
            (unsigned long)esr, (unsigned long)far);
    for (;;) arch_idle_pause();
}

#ifdef RPI5_BAREMETAL_IMG
/* ==================== BCM2712 VideoCore VII Property Mailbox ==================== */
static inline uint32_t mmio_r32(uint64_t addr) {
    uint32_t v = *(volatile uint32_t *)(uintptr_t)addr;
    __asm__ volatile("dmb sy" : : : "memory");
    return v;
}

static inline void mmio_w32(uint64_t addr, uint32_t val) {
    __asm__ volatile("dmb sy" : : : "memory");
    *(volatile uint32_t *)(uintptr_t)addr = val;
}

static bool rpi5_mbox_call(uint8_t ch) {
    uint64_t buf_pa = (uint64_t)(uintptr_t)g_mbox_buf;
    if (buf_pa > 0xFFFFFFFFULL) return false;
    uint32_t msg = ((uint32_t)buf_pa & ~0xFU) | ((uint32_t)ch & 0xFU);

    __asm__ volatile("dsb sy" : : : "memory");
    for (int t = 0; t < 2000000; t++) {
        if ((mmio_r32(MBOX1_STATUS) & MBOX_FULL) == 0U) break;
        cpu_pause();
    }
    if ((mmio_r32(MBOX1_STATUS) & MBOX_FULL) != 0U) return false;

    mmio_w32(MBOX1_WRITE, msg);

    for (int tries = 0; tries < 2000000; tries++) {
        if ((mmio_r32(MBOX0_STATUS) & MBOX_EMPTY) == 0U) {
            uint32_t resp = mmio_r32(MBOX0_READ);
            if ((resp & 0xFU) == (uint32_t)(ch & 0xFU) && (resp & ~0xFU) == (msg & ~0xFU)) {
                __asm__ volatile("dsb sy" : : : "memory");
                return (g_mbox_buf[1] == MBOX_RESP_OK);
            }
        }
        cpu_pause();
    }
    return false;
}

static bool rpi5_init_mailbox_fb(BootFramebuffer *out_fb, uint64_t *out_arm_mem_bytes) {
    if (!g_is_rpi5) return false;

    /* Query VideoCore ARM memory size if available */
    if (out_arm_mem_bytes) {
        g_mbox_buf[0] = 8U * 4U;
        g_mbox_buf[1] = 0U;
        g_mbox_buf[2] = 0x00010005U; /* GET_ARM_MEMORY */
        g_mbox_buf[3] = 8U;
        g_mbox_buf[4] = 0U;
        g_mbox_buf[5] = 0U;
        g_mbox_buf[6] = 0U;
        g_mbox_buf[7] = 0U;
        if (rpi5_mbox_call(MBOX_CH_PROP) && g_mbox_buf[6] != 0U) {
            *out_arm_mem_bytes = (uint64_t)g_mbox_buf[6];
        }
    }

    /* Request 1024x768 32-bpp linear framebuffer via VideoCore VII mailbox */
    uint32_t i = 0;
    g_mbox_buf[i++] = 0U;           /* total size patched below */
    g_mbox_buf[i++] = 0U;           /* request */
    g_mbox_buf[i++] = 0x00048003U;  /* SET_PHY_WH */
    g_mbox_buf[i++] = 8U; g_mbox_buf[i++] = 8U;
    g_mbox_buf[i++] = 1024U; g_mbox_buf[i++] = 768U;
    g_mbox_buf[i++] = 0x00048004U;  /* SET_VIRT_WH */
    g_mbox_buf[i++] = 8U; g_mbox_buf[i++] = 8U;
    g_mbox_buf[i++] = 1024U; g_mbox_buf[i++] = 768U;
    g_mbox_buf[i++] = 0x00048009U;  /* SET_VIRT_OFFSET */
    g_mbox_buf[i++] = 8U; g_mbox_buf[i++] = 8U;
    g_mbox_buf[i++] = 0U; g_mbox_buf[i++] = 0U;
    g_mbox_buf[i++] = 0x00048005U;  /* SET_DEPTH */
    g_mbox_buf[i++] = 4U; g_mbox_buf[i++] = 4U;
    g_mbox_buf[i++] = 32U;
    g_mbox_buf[i++] = 0x00048006U;  /* SET_PIXEL_ORDER (1 = RGB) */
    g_mbox_buf[i++] = 4U; g_mbox_buf[i++] = 4U;
    g_mbox_buf[i++] = 0U;           /* BGR (XRGB8888 matches BI_FB_FMT_BGRX8888) */
    uint32_t fb_tag_idx = i;
    g_mbox_buf[i++] = 0x00040001U;  /* ALLOCATE_BUFFER */
    g_mbox_buf[i++] = 8U; g_mbox_buf[i++] = 4U;
    g_mbox_buf[i++] = 4096U; g_mbox_buf[i++] = 0U;
    uint32_t pitch_tag_idx = i;
    g_mbox_buf[i++] = 0x00040008U;  /* GET_PITCH */
    g_mbox_buf[i++] = 4U; g_mbox_buf[i++] = 0U;
    g_mbox_buf[i++] = 0U;
    g_mbox_buf[i++] = 0U;           /* end tag */
    g_mbox_buf[0] = i * 4U;

    if (!rpi5_mbox_call(MBOX_CH_PROP)) return false;

    uint32_t fb_bus = g_mbox_buf[fb_tag_idx + 3U];
    uint32_t fb_sz  = g_mbox_buf[fb_tag_idx + 4U];
    uint32_t pitch_bytes = g_mbox_buf[pitch_tag_idx + 3U];
    if (fb_bus == 0U || fb_sz == 0U) return false;

    uint64_t fb_pa = (uint64_t)(fb_bus & 0x3FFFFFFFU);
    if (out_fb) {
        out_fb->fb_phys = fb_pa;
        out_fb->fb_size = (uint64_t)fb_sz;
        out_fb->width   = g_mbox_buf[5] ? g_mbox_buf[5] : 1024U;
        out_fb->height  = g_mbox_buf[6] ? g_mbox_buf[6] : 768U;
        out_fb->pitch   = pitch_bytes ? (pitch_bytes / 4U) : out_fb->width;
        out_fb->format  = BI_FB_FMT_BGRX8888;
    }
    return true;
}

/* ==================== Stage-1 Identity MMU Setup ==================== */
static void rpi5_enable_mmu_if_off(uint64_t kernel_start_pa, uint64_t fb_phys, uint64_t fb_size) {
    uint64_t sctlr = 0;
    __asm__ volatile("mrs %0, sctlr_el1" : "=r"(sctlr));
    if (sctlr & 1ULL) return; /* Already enabled (e.g. UEFI AAVMF) */

    kmemset(g_l1_table, 0, sizeof(g_l1_table));
    kmemset(g_l2_fb_table, 0, sizeof(g_l2_fb_table));

    /* Attribute 0: Normal WB-RA-WA (0xFF), Attribute 1: Device-nGnRnE (0x00), Attribute 2: Normal NC (0x44) */
    const uint64_t ATTR_NORMAL = (0ULL << 2) | (3ULL << 8) | (1ULL << 10) | 1ULL;
    const uint64_t ATTR_DEVICE = (1ULL << 2) | (2ULL << 8) | (1ULL << 10) | 1ULL;
    const uint64_t ATTR_NC     = (2ULL << 2) | (2ULL << 8) | (1ULL << 10) | 1ULL;

    if (kernel_start_pa >= 0x40000000ULL) {
        /* QEMU virt: 0..1 GiB MMIO (PL011, GIC, VirtIO-MMIO), 1..16 GiB RAM */
        g_l1_table[0] = 0x00000000ULL | ATTR_DEVICE;
        for (uint64_t i = 1; i < 16; i++) {
            g_l1_table[i] = (i << 30) | ATTR_NORMAL;
        }
    } else {
        /* Real Raspberry Pi 5 (BCM2712): 0..16 GiB DRAM, 0x10_00000000..0x10_FFFFFFFF SoC, 0x1F_00000000.. RP1 */
        uint64_t fb_l1_idx = (fb_phys && fb_size) ? (fb_phys >> 30) : 999ULL;
        for (uint64_t i = 0; i < 16; i++) {
            if (i == fb_l1_idx) {
                uint64_t base = i << 30;
                uint64_t fb_end = fb_phys + fb_size;
                for (uint64_t j = 0; j < 512; j++) {
                    uint64_t blk = base + (j << 21);
                    uint64_t blk_end = blk + (2ULL << 20);
                    bool is_fb = (blk < fb_end && blk_end > fb_phys);
                    g_l2_fb_table[j] = blk | (is_fb ? ATTR_NC : ATTR_NORMAL);
                }
                g_l1_table[i] = ((uint64_t)(uintptr_t)g_l2_fb_table & ~0xFFFULL) | 3ULL;
            } else {
                g_l1_table[i] = (i << 30) | ATTR_NORMAL;
            }
        }
        for (uint64_t i = 64; i < 68; i++) {
            g_l1_table[i] = (i << 30) | ATTR_DEVICE;
        }
        for (uint64_t i = 124; i < 128; i++) {
            g_l1_table[i] = (i << 30) | ATTR_DEVICE;
        }
    }

    uint64_t mmfr0 = 0;
    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    uint64_t ips = mmfr0 & 0xFULL;
    if (ips > 5ULL) ips = 5ULL;

    /* T0SZ=25 (39-bit VA = 512 GiB -> L1 1 GiB blocks), 4 KiB granule, WB-RA-WA inner-shareable */
    uint64_t tcr = 25ULL | (1ULL << 8) | (1ULL << 10) | (3ULL << 12) |
                   (0ULL << 14) | (1ULL << 23) /* EPD1 */ | (ips << 32);
    uint64_t mair = 0x00000000004400FFULL;

    __asm__ volatile("dsb sy" : : : "memory");
    __asm__ volatile("msr mair_el1, %0" : : "r"(mair));
    __asm__ volatile("msr tcr_el1, %0" : : "r"(tcr));
    __asm__ volatile("msr ttbr0_el1, %0" : : "r"((uint64_t)(uintptr_t)g_l1_table));
    __asm__ volatile("isb");
    __asm__ volatile("tlbi vmalle1; ic iallu; dsb sy; isb" : : : "memory");

    /* Enable MMU (M=0), Data Cache (C=2), Instruction Cache (I=12); keep A=1 cleared (unaligned OK) */
    sctlr &= ~(1ULL << 1);
    sctlr |= (1ULL << 0) | (1ULL << 2) | (1ULL << 12);
    __asm__ volatile("msr sctlr_el1, %0; isb" : : "r"(sctlr) : "memory");
}

/* ==================== Bare-Metal kernel_2712.img Entry ==================== */
extern void ukernel_main(BootInfo *bi);
void rpi5_baremetal_entry(uint64_t dtb_phys, uint64_t kernel_start_pa, uint64_t kernel_end_pa) {
    serial_init();
    fdt_probe(dtb_phys);

    kmemset(&g_rpi5_bi, 0, sizeof(g_rpi5_bi));
    g_rpi5_bi.magic   = BOOTINFO_MAGIC;
    g_rpi5_bi.version = BOOTINFO_VERSION;
    g_rpi5_bi.size    = sizeof(BootInfo);
    g_rpi5_bi.rsdp_phys = dtb_phys;
    g_rpi5_bi.kernel_phys_base = kernel_start_pa;
    g_rpi5_bi.kernel_virt_base = kernel_start_pa;
    g_rpi5_bi.kernel_size = (kernel_end_pa > kernel_start_pa) ? (kernel_end_pa - kernel_start_pa) : 0;

    uint64_t mbox_arm_mem = 0;
    if (g_is_rpi5) {
        if (!rpi5_init_mailbox_fb(&g_rpi5_bi.fb, &mbox_arm_mem) && g_fdt_fb_phys && g_fdt_fb_w && g_fdt_fb_h) {
            g_rpi5_bi.fb.fb_phys = g_fdt_fb_phys;
            g_rpi5_bi.fb.width   = g_fdt_fb_w;
            g_rpi5_bi.fb.height  = g_fdt_fb_h;
            g_rpi5_bi.fb.pitch   = g_fdt_fb_stride ? (g_fdt_fb_stride / 4U) : g_fdt_fb_w;
            g_rpi5_bi.fb.fb_size = (uint64_t)g_rpi5_bi.fb.pitch * (uint64_t)g_fdt_fb_h * 4ULL;
            g_rpi5_bi.fb.format  = BI_FB_FMT_BGRX8888;
        }
    } else if (g_fdt_fb_phys && g_fdt_fb_w && g_fdt_fb_h) {
        g_rpi5_bi.fb.fb_phys = g_fdt_fb_phys;
        g_rpi5_bi.fb.width   = g_fdt_fb_w;
        g_rpi5_bi.fb.height  = g_fdt_fb_h;
        g_rpi5_bi.fb.pitch   = g_fdt_fb_stride ? (g_fdt_fb_stride / 4U) : g_fdt_fb_w;
        g_rpi5_bi.fb.fb_size = (uint64_t)g_rpi5_bi.fb.pitch * (uint64_t)g_fdt_fb_h * 4ULL;
        g_rpi5_bi.fb.format  = BI_FB_FMT_BGRX8888;
    }

    /* Enable Stage-1 identity MMU + caches BEFORE allocating/running Kickstart & MC68060! */
    rpi5_enable_mmu_if_off(kernel_start_pa, g_rpi5_bi.fb.fb_phys, g_rpi5_bi.fb.fb_size);

    /* Wire embedded Kickstart 3.1 ROM + Extended ROM */
    uint64_t ks_sz  = (uint64_t)(g_emb_ks_rom_end - g_emb_ks_rom_start);
    uint64_t ext_sz = (uint64_t)(g_emb_ks_ext_end - g_emb_ks_ext_start);
    g_rpi5_bi.kickstart_rom.phys_addr = (uint64_t)(uintptr_t)g_emb_ks_rom_start;
    g_rpi5_bi.kickstart_rom.size = ks_sz;
    kstrncpy(g_rpi5_bi.kickstart_rom.name, "kickstart31.rom", 31);
    g_rpi5_bi.kickstart_ext.phys_addr = (uint64_t)(uintptr_t)g_emb_ks_ext_start;
    g_rpi5_bi.kickstart_ext.size = ext_sz;
    kstrncpy(g_rpi5_bi.kickstart_ext.name, "kickstart31_ext.rom", 31);

    /* Build safe conventional memory map strictly above kernel/ROMs/firmware */
    uint64_t ram_base = g_fdt_ram_size ? g_fdt_ram_base : (g_is_rpi5 ? 0ULL : 0x40000000ULL);
    uint64_t ram_size = g_fdt_ram_size ? g_fdt_ram_size : (g_is_rpi5 ? (4096ULL << 20) : (2048ULL << 20));
    if (g_is_rpi5 && mbox_arm_mem > (256ULL << 20) && mbox_arm_mem < ram_size) {
        ram_size = mbox_arm_mem;
    }
    /* Clamp low-32-bit identity window cleanly to 3.75 GiB on initial bring-up so DMA32 stays trivial */
    uint64_t ram_end = ram_base + ram_size;
    if (g_is_rpi5 && ram_end > 0xF0000000ULL) ram_end = 0xF0000000ULL;

    uint64_t k_end_aligned = (kernel_end_pa + 0x1FFFFFULL) & ~0x1FFFFFULL;
    uint64_t safe_start = k_end_aligned;
    if (g_is_rpi5 && safe_start < 0x04000000ULL) safe_start = 0x04000000ULL;

    /* Exclude FB and DTB ranges from conventional mmap */
    uint64_t excl_s = safe_start, excl_e = safe_start;
    if (g_rpi5_bi.fb.fb_phys >= safe_start && g_rpi5_bi.fb.fb_phys < ram_end && g_rpi5_bi.fb.fb_size > 0) {
        excl_s = g_rpi5_bi.fb.fb_phys & ~0xFFFULL;
        excl_e = (g_rpi5_bi.fb.fb_phys + g_rpi5_bi.fb.fb_size + 0xFFFULL) & ~0xFFFULL;
        if (excl_e > ram_end) excl_e = ram_end;
    }
    if (dtb_phys >= safe_start && dtb_phys < ram_end) {
        uint64_t dtb_end = (dtb_phys + 0x200000ULL) & ~0xFFFULL;
        if (dtb_end <= ram_end && dtb_end > excl_e && excl_s == excl_e) {
            excl_s = dtb_phys & ~0xFFFULL;
            excl_e = dtb_end;
        }
    }

    uint32_t mc = 0;
    uint64_t usable = 0;
    if (excl_s > safe_start && excl_e > excl_s) {
        uint64_t len1 = excl_s - safe_start;
        g_rpi5_bi.mmap[mc].type = BI_MEM_CONVENTIONAL;
        g_rpi5_bi.mmap[mc].phys_start = safe_start;
        g_rpi5_bi.mmap[mc].virt_start = safe_start;
        g_rpi5_bi.mmap[mc].num_pages = len1 / 4096ULL;
        mc++; usable += len1;
        if (ram_end > excl_e) {
            uint64_t len2 = ram_end - excl_e;
            g_rpi5_bi.mmap[mc].type = BI_MEM_CONVENTIONAL;
            g_rpi5_bi.mmap[mc].phys_start = excl_e;
            g_rpi5_bi.mmap[mc].virt_start = excl_e;
            g_rpi5_bi.mmap[mc].num_pages = len2 / 4096ULL;
            mc++; usable += len2;
        }
    } else if (ram_end > safe_start) {
        uint64_t len = ram_end - safe_start;
        g_rpi5_bi.mmap[mc].type = BI_MEM_CONVENTIONAL;
        g_rpi5_bi.mmap[mc].phys_start = safe_start;
        g_rpi5_bi.mmap[mc].virt_start = safe_start;
        g_rpi5_bi.mmap[mc].num_pages = len / 4096ULL;
        mc++; usable += len;
    }
    g_rpi5_bi.mmap_count = mc;
    g_rpi5_bi.total_usable_bytes = usable;

    ukernel_main(&g_rpi5_bi);
    for (;;) arch_idle_pause();
}
#endif

/* ==================== PL011 UART ==================== */
void serial_init(void) {
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(g_cntfrq));
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(g_boot_cnt));
    if (g_cntfrq == 0) g_cntfrq = 54000000ULL;
}

void serial_putc(char c) {
    volatile uint32_t *fr = (volatile uint32_t *)(g_uart_base + 0x18U);
    volatile uint32_t *dr = (volatile uint32_t *)(g_uart_base + 0x00U);
    for (int t = 0; t < 200000; t++) {
        if ((*fr & (1U << 5)) == 0U) break;
        cpu_pause();
    }
    *dr = (uint32_t)(uint8_t)c;
}

void serial_puts(const char *s) {
    if (!s) return;
    while (*s) {
        if (*s == '\n') serial_putc('\r');
        serial_putc(*s++);
    }
}

int serial_try_getc(void) {
    volatile uint32_t *fr = (volatile uint32_t *)(g_uart_base + 0x18U);
    volatile uint32_t *dr = (volatile uint32_t *)(g_uart_base + 0x00U);
    if ((*fr & (1U << 4)) != 0U) return -1;
    return (int)(*dr & 0xFFU);
}

/* ==================== Platform / Timer / PSCI ==================== */
void gdt_init(void) {}
void idt_init(void) {}
void idt_register_irq(uint8_t vector, irq_handler_t fn) { (void)vector; (void)fn; }

void acpi_init(uint64_t fdt_phys) {
    fdt_probe(fdt_phys);
    kmemset(&g_acpi, 0, sizeof(g_acpi));
    g_acpi.cpu_count = g_is_rpi5 ? 4U : 1U;
    kprintf("[ARCH] AArch64 SoC: %s | RPi5=%d | UART=0x%lx | CNTFRQ=%lu Hz\n",
            g_soc_name, g_is_rpi5 ? 1 : 0, (unsigned long)(uintptr_t)g_uart_base,
            (unsigned long)g_cntfrq);
}

void apic_init(void) {}
void apic_eoi(void) {}
void apic_route_irq(uint8_t gsi, uint8_t vector, uint8_t dest) { (void)gsi; (void)vector; (void)dest; }

void timer_init(uint32_t hz) {
    g_timer_hz = hz ? hz : 100U;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(g_cntfrq));
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(g_boot_cnt));
    if (g_cntfrq == 0) g_cntfrq = 54000000ULL;
}

uint64_t timer_ms(void) {
    uint64_t now;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(now));
    uint64_t delta = (now >= g_boot_cnt) ? (now - g_boot_cnt) : 0ULL;
    return (delta * 1000ULL) / (g_cntfrq ? g_cntfrq : 54000000ULL);
}

uint64_t timer_ticks(void) {
    return (timer_ms() * (uint64_t)(g_timer_hz ? g_timer_hz : 100U)) / 1000ULL;
}

void timer_sleep_ms(uint64_t ms) {
    uint64_t end = timer_ms() + ms;
    while (timer_ms() < end) cpu_pause();
}

void smp_init(void) {
    kprintf("[SMP] AArch64 core 0 active (Cortex-A76 secondary cores parked via MPIDR).\n");
}

void acpi_poweroff(void) {
    register uint64_t x0 __asm__("x0") = 0x84000008ULL; /* PSCI SYSTEM_OFF */
    if (g_is_rpi5) __asm__ volatile("smc #0" : "+r"(x0) : : "memory");
    else           __asm__ volatile("hvc #0" : "+r"(x0) : : "memory");
    for (;;) arch_idle_pause();
}

void acpi_reboot(void) {
    register uint64_t x0 __asm__("x0") = 0x84000009ULL; /* PSCI SYSTEM_RESET */
    if (g_is_rpi5) __asm__ volatile("smc #0" : "+r"(x0) : : "memory");
    else           __asm__ volatile("hvc #0" : "+r"(x0) : : "memory");
    for (;;) arch_idle_pause();
}

void rtc_read_time(uk_rtc_time_t *out) {
    if (!out) return;
    out->year = 2026; out->month = 12; out->day = 27;
    out->hour = 16; out->minute = 45; out->second = 0;
}

uint64_t rtc_to_unix_epoch(const uk_rtc_time_t *t) {
    (void)t;
    return 1798389900ULL;
}
