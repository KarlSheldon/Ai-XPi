#include "ukernel.h"

/* Ai-XPi AArch64 Block Storage & Subsystem Registry Glue:
 *  - BCM2712 SDHCI 3.0 PIO SD Card Driver (0x1000FFF000) for real Raspberry Pi 5
 *  - VirtIO-MMIO v1/v2 Block Driver (0x0A000000..0x0A003E00) for QEMU virt
 *  - RP1 Southbridge probe notice (0x1F00000000)
 *  - Clean-room block/HID/audio/printer/midi/scanner/net/x64 registries
 *
 * NOTE: Does NOT stub m68060_boot_and_run() — ukernel_main() invokes the REAL
 * pure-C11 MC68060 CPU/FPU/MMU engine booting Ai X Rom v.07 & Ai XBench 64 v0.7!
 */

/* ==================== Subsystem Registries ==================== */
static uk_blk_dev_t *g_blks[16];
static int g_blk_cnt = 0;
static uint32_t g_blk_gen = 1U;

int uk_blk_register(uk_blk_dev_t *dev) {
    if (!dev || g_blk_cnt >= 16) return -1;
    dev->present = true;
    g_blks[g_blk_cnt++] = dev;
    g_blk_gen++;
    return 0;
}
int uk_blk_count(void) { return g_blk_cnt; }
uint32_t uk_blk_generation(void) { return g_blk_gen; }
void uk_blk_notify_change(void) { g_blk_gen++; }
void xhci_poll_hotplug(void) {}
uk_blk_dev_t *uk_blk_get(int idx) { return (idx >= 0 && idx < g_blk_cnt) ? g_blks[idx] : NULL; }
uk_blk_dev_t *uk_blk_find(const char *name) {
    for (int i = 0; i < g_blk_cnt; i++) if (kstrcmp(g_blks[i]->name, name) == 0) return g_blks[i];
    return NULL;
}

static uk_hid_event_t g_hid_q[128];
static uint32_t g_hid_head = 0, g_hid_tail = 0;
void hid_init(void) { g_hid_head = g_hid_tail = 0; }
void hid_push_event(const uk_hid_event_t *ev) {
    if (!ev) return;
    uint32_t nxt = (g_hid_head + 1U) & 127U;
    if (nxt == g_hid_tail) return;
    g_hid_q[g_hid_head] = *ev;
    g_hid_head = nxt;
}
int hid_pop_event(uk_hid_event_t *out) {
    if (!out || g_hid_head == g_hid_tail) return 0;
    *out = g_hid_q[g_hid_tail];
    g_hid_tail = (g_hid_tail + 1U) & 127U;
    return 1;
}

static const uk_audio_ops_t   *g_aud_ops = NULL;
static const uk_printer_ops_t *g_prn_ops = NULL;
static const uk_midi_ops_t    *g_mid_ops = NULL;
static const uk_scanner_ops_t *g_scn_ops = NULL;
static const uk_net_ops_t     *g_net_ops = NULL;
static const uk_x64_ops_t     *g_x64_ops = NULL;

void uk_audio_register(const uk_audio_ops_t *o)     { g_aud_ops = o; }
const uk_audio_ops_t *uk_audio_get(void)            { return g_aud_ops; }
void uk_audio_poll(void) { if (g_aud_ops && g_aud_ops->poll) g_aud_ops->poll(); }
void uk_printer_register(const uk_printer_ops_t *o) { g_prn_ops = o; }
const uk_printer_ops_t *uk_printer_get(void)        { return g_prn_ops; }
void uk_midi_register(const uk_midi_ops_t *o)       { g_mid_ops = o; }
const uk_midi_ops_t *uk_midi_get(void)              { return g_mid_ops; }
void uk_midi_poll(void) { if (g_mid_ops && g_mid_ops->poll) g_mid_ops->poll(); }
void uk_scanner_register(const uk_scanner_ops_t *o) { g_scn_ops = o; }
const uk_scanner_ops_t *uk_scanner_get(void)        { return g_scn_ops; }
void uk_net_register(const uk_net_ops_t *o)         { g_net_ops = o; }
const uk_net_ops_t *uk_net_get(void)                { return g_net_ops; }
void uk_x64_register(const uk_x64_ops_t *o)         { g_x64_ops = o; }
const uk_x64_ops_t *uk_x64_get(void)                { return g_x64_ops; }
static const uk_usb_serial_ops_t *g_usbser_ops = NULL;
void uk_usb_serial_register(const uk_usb_serial_ops_t *o) { g_usbser_ops = o; }
const uk_usb_serial_ops_t *uk_usb_serial_get(void)        { return g_usbser_ops; }
int usb_serial_driver_init(void)                          { return 0; }

void pci_init(void) {}
int pci_dev_count(void) { return 0; }
const pci_dev_t *pci_get_dev(int idx) { (void)idx; return NULL; }
uint32_t pci_cfg_read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) { (void)b;(void)d;(void)f;(void)o; return 0xFFFFFFFFU; }
void pci_cfg_write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) { (void)b;(void)d;(void)f;(void)o;(void)v; }
void pci_enable_busmaster(const pci_dev_t *d) { (void)d; }

void sched_init(void) {}
void kmod_init_subsystem(void) {}
int kmod_load_memory(const char *n, const void *d, size_t s) { (void)n;(void)d;(void)s; return -1; }
int kmod_unload(const char *n) { (void)n; return -1; }
int kmod_count(void) { return 0; }
const uk_kmod_info_t *kmod_get(int i) { (void)i; return NULL; }

static inline uint32_t m_r32(uint64_t a) {
    uint32_t v = *(volatile uint32_t *)(uintptr_t)a;
    __asm__ volatile("dmb sy" : : : "memory");
    return v;
}
static inline void m_w32(uint64_t a, uint32_t v) {
    __asm__ volatile("dmb sy" : : : "memory");
    *(volatile uint32_t *)(uintptr_t)a = v;
}
static inline uint16_t m_r16(uint64_t a) {
    uint16_t v = *(volatile uint16_t *)(uintptr_t)a;
    __asm__ volatile("dmb sy" : : : "memory");
    return v;
}
static inline void m_w16(uint64_t a, uint16_t v) {
    __asm__ volatile("dmb sy" : : : "memory");
    *(volatile uint16_t *)(uintptr_t)a = v;
}
static inline void m_w8(uint64_t a, uint8_t v) {
    __asm__ volatile("dmb sy" : : : "memory");
    *(volatile uint8_t *)(uintptr_t)a = v;
}

/* ==================== BCM2712 SDHCI 3.0 PIO Driver (Raspberry Pi 5) ==================== */
#define RPi5_SDHCI_BASE  0x1000FFF000ULL
#define SD_BLKSIZE       0x04ULL
#define SD_BLKCNT        0x06ULL
#define SD_ARG           0x08ULL
#define SD_TM            0x0CULL
#define SD_CMD           0x0EULL
#define SD_RESP0         0x10ULL
#define SD_RESP1         0x14ULL
#define SD_RESP2         0x18ULL
#define SD_RESP3         0x1CULL
#define SD_DATA          0x20ULL
#define SD_PRES_STATE    0x24ULL
#define SD_HOST_CTL      0x28ULL
#define SD_PWR_CTL       0x29ULL
#define SD_CLK_CTL       0x2CULL
#define SD_TO_CTL        0x2EULL
#define SD_SW_RST        0x2FULL
#define SD_INT_STAT      0x30ULL
#define SD_INT_EN        0x34ULL
#define SD_ERR_STAT      0x32ULL

typedef struct {
    uint64_t base;
    uint32_t rca;
    bool     sdhc;
    uint64_t sectors;
    uk_blk_dev_t dev;
} sdhci_ctx_t;

static sdhci_ctx_t g_sd;

static bool sdhci_wait_clear(uint64_t b, uint64_t reg, uint32_t mask, int tries) {
    for (int i = 0; i < tries; i++) {
        if ((m_r32(b + reg) & mask) == 0U) return true;
        cpu_pause();
    }
    return false;
}

static bool sdhci_send_cmd(uint64_t b, uint16_t cmd_idx, uint32_t arg,
                           uint16_t flags, uint16_t tm, uint32_t *resp) {
    if (!sdhci_wait_clear(b, SD_PRES_STATE, 0x1U, 200000)) return false;
    if (flags & (1U << 5)) {
        if (!sdhci_wait_clear(b, SD_PRES_STATE, 0x2U, 200000)) return false;
    }
    m_w32(b + SD_INT_STAT, 0xFFFFFFFFU);
    m_w32(b + SD_ARG, arg);
    m_w16(b + SD_TM, tm);
    m_w16(b + SD_CMD, (uint16_t)((cmd_idx << 8) | flags));

    for (int i = 0; i < 1000000; i++) {
        uint32_t st = m_r32(b + SD_INT_STAT);
        if (st & (1U << 15)) { /* Error interrupt */
            m_w32(b + SD_INT_STAT, 0xFFFFFFFFU);
            return false;
        }
        if (st & 0x1U) { /* Command complete */
            m_w32(b + SD_INT_STAT, 0x1U);
            if (resp) {
                resp[0] = m_r32(b + SD_RESP0);
                resp[1] = m_r32(b + SD_RESP1);
                resp[2] = m_r32(b + SD_RESP2);
                resp[3] = m_r32(b + SD_RESP3);
            }
            return true;
        }
        cpu_pause();
    }
    return false;
}

static bool sdhci_wait_irq(uint64_t b, uint32_t bit, int tries) {
    for (int i = 0; i < tries; i++) {
        uint32_t st = m_r32(b + SD_INT_STAT);
        if (st & (1U << 15)) {
            m_w32(b + SD_INT_STAT, 0xFFFFFFFFU);
            return false;
        }
        if (st & bit) {
            m_w32(b + SD_INT_STAT, bit);
            return true;
        }
        cpu_pause();
    }
    return false;
}

static int sdhci_pio_rw(sdhci_ctx_t *ctx, uint64_t lba, uint32_t count, void *buf, bool is_write) {
    if (!ctx || !buf || count == 0) return -1;
    uint8_t *p = (uint8_t *)buf;
    uint64_t b = ctx->base;
    for (uint32_t s = 0; s < count; s++) {
        uint32_t addr = ctx->sdhc ? (uint32_t)(lba + s) : (uint32_t)((lba + s) * 512ULL);
        m_w16(b + SD_BLKSIZE, 512U);
        m_w16(b + SD_BLKCNT, 1U);
        uint16_t tm = is_write ? 0x0000U : 0x0010U; /* dir=read(1<<4) */
        uint16_t cmd = is_write ? 24U : 17U;
        if (!sdhci_send_cmd(b, cmd, addr, 0x3AU, tm, NULL)) return -1;
        uint32_t irqf = is_write ? (1U << 4) : (1U << 5); /* BRR / BWR */
        if (!sdhci_wait_irq(b, irqf, 1000000)) return -1;
        uint32_t *wp = (uint32_t *)(p + s * 512U);
        for (int w = 0; w < 128; w++) {
            if (is_write) m_w32(b + SD_DATA, wp[w]);
            else          wp[w] = m_r32(b + SD_DATA);
        }
        if (!sdhci_wait_irq(b, (1U << 1), 1000000)) return -1; /* Transfer complete */
    }
    return 0;
}

static int sdhci_blk_read(uk_blk_dev_t *d, uint64_t lba, uint32_t count, void *buf) {
    return sdhci_pio_rw((sdhci_ctx_t *)d->priv, lba, count, buf, false);
}
static int sdhci_blk_write(uk_blk_dev_t *d, uint64_t lba, uint32_t count, const void *buf) {
    return sdhci_pio_rw((sdhci_ctx_t *)d->priv, lba, count, (void *)buf, true);
}

static int rpi5_sdhci_init(void) {
    uint64_t b = RPi5_SDHCI_BASE;
    kmemset(&g_sd, 0, sizeof(g_sd));
    g_sd.base = b;

    m_w8(b + SD_SW_RST, 0x01U); /* Reset all */
    for (int i = 0; i < 100000 && (m_r16(b + SD_TO_CTL) & 0x0100U); i++) cpu_pause();
    m_w8(b + SD_PWR_CTL, 0x0FU); /* 3.3V bus power on */
    m_w8(b + SD_TO_CTL, 0x0EU);  /* max data timeout */
    m_w16(b + SD_CLK_CTL, (0x80U << 8) | 0x01U); /* ~400 kHz + internal clk enable */
    for (int i = 0; i < 100000 && !(m_r16(b + SD_CLK_CTL) & 0x02U); i++) cpu_pause();
    m_w16(b + SD_CLK_CTL, (0x80U << 8) | 0x07U); /* SD clock enable */
    m_w32(b + SD_INT_EN, 0x03FF00FFU);
    m_w32(b + SD_INT_STAT, 0xFFFFFFFFU);

    uint32_t resp[4] = {0};
    if (!sdhci_send_cmd(b, 0U, 0U, 0x00U, 0U, NULL)) {
        kprintf("[SDHCI] BCM2712 SDHCI CMD0 failed\n");
        return -1;
    }
    bool v2 = sdhci_send_cmd(b, 8U, 0x000001AAU, 0x1AU, 0U, resp) && ((resp[0] & 0xFFFU) == 0x1AAU);

    bool ready = false;
    for (int tries = 0; tries < 200; tries++) {
        if (!sdhci_send_cmd(b, 55U, 0U, 0x1AU, 0U, resp)) break;
        uint32_t acmd_arg = 0x00FF8000U | (v2 ? 0x40000000U : 0U);
        if (sdhci_send_cmd(b, 41U, acmd_arg, 0x02U, 0U, resp)) {
            if (resp[0] & 0x80000000U) {
                g_sd.sdhc = (resp[0] & 0x40000000U) != 0U;
                ready = true;
                break;
            }
        }
        timer_sleep_ms(5);
    }
    if (!ready) {
        kprintf("[SDHCI] No SD card detected or ACMD41 timeout\n");
        return -1;
    }
    if (!sdhci_send_cmd(b, 2U, 0U, 0x09U, 0U, resp)) return -1;
    if (!sdhci_send_cmd(b, 3U, 0U, 0x1AU, 0U, resp)) return -1;
    g_sd.rca = resp[0] & 0xFFFF0000U;

    uint64_t sectors = 1351680ULL;
    if (sdhci_send_cmd(b, 9U, g_sd.rca, 0x09U, 0U, resp)) {
        uint32_t csd_ver = (resp[3] >> 22) & 0x3U;
        if (csd_ver == 1U) {
            uint64_t c_size = ((uint64_t)(resp[2] & 0x3FU) << 16) | ((uint64_t)resp[1] >> 16);
            sectors = (c_size + 1ULL) * 1024ULL;
        }
    }
    g_sd.sectors = sectors;
    if (!sdhci_send_cmd(b, 7U, g_sd.rca, 0x1BU, 0U, resp)) return -1;
    if (!g_sd.sdhc) (void)sdhci_send_cmd(b, 16U, 512U, 0x1AU, 0U, resp);

    /* Bump clock divider for faster transfer (~25 MHz) */
    m_w16(b + SD_CLK_CTL, (0x04U << 8) | 0x07U);

    kstrncpy(g_sd.dev.name, "sd0", 15);
    kstrncpy(g_sd.dev.model, g_sd.sdhc ? "BCM2712 SDHC/SDXC" : "BCM2712 SDSC", 39);
    g_sd.dev.sector_size = 512U;
    g_sd.dev.total_sectors = g_sd.sectors;
    g_sd.dev.read = sdhci_blk_read;
    g_sd.dev.write = sdhci_blk_write;
    g_sd.dev.priv = &g_sd;
    uk_blk_register(&g_sd.dev);
    kprintf("[SDHCI] Registered sd0 (%s): %lu sectors (%lu MiB)\n",
            g_sd.dev.model, (unsigned long)g_sd.sectors, (unsigned long)(g_sd.sectors >> 11));
    return 0;
}

/* ==================== VirtIO-MMIO v1/v2 Block Driver (QEMU virt) ==================== */
#define VIRTIO_MMIO_BASE   0x0A000000ULL
#define VIRTIO_MMIO_STRIDE 0x200ULL
#define VIRTIO_MAGIC       0x74726976U

#define VIO_MAGIC       0x000ULL
#define VIO_VERSION     0x004ULL
#define VIO_DEVICE_ID   0x008ULL
#define VIO_DEV_FEAT    0x010ULL
#define VIO_DEV_FSEL    0x014ULL
#define VIO_DRV_FEAT    0x020ULL
#define VIO_DRV_FSEL    0x024ULL
#define VIO_GUEST_PGSZ  0x028ULL
#define VIO_Q_SEL       0x030ULL
#define VIO_Q_NUM_MAX   0x034ULL
#define VIO_Q_NUM       0x038ULL
#define VIO_Q_ALIGN     0x03CULL
#define VIO_Q_PFN       0x040ULL
#define VIO_Q_READY     0x044ULL
#define VIO_Q_NOTIFY    0x050ULL
#define VIO_INT_STAT    0x060ULL
#define VIO_INT_ACK     0x064ULL
#define VIO_STATUS      0x070ULL
#define VIO_Q_DESC_LO   0x080ULL
#define VIO_Q_DESC_HI   0x084ULL
#define VIO_Q_AVAIL_LO  0x090ULL
#define VIO_Q_AVAIL_HI  0x094ULL
#define VIO_Q_USED_LO   0x0A0ULL
#define VIO_Q_USED_HI   0x0A4ULL
#define VIO_CONFIG      0x100ULL

#define VQ_SIZE 16U

typedef struct __attribute__((packed)) {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} vq_desc_t;

typedef struct __attribute__((packed)) {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[VQ_SIZE];
    uint16_t used_event;
} vq_avail_t;

typedef struct __attribute__((packed)) {
    uint32_t id;
    uint32_t len;
} vq_used_elem_t;

typedef struct __attribute__((packed)) {
    uint16_t flags;
    uint16_t idx;
    vq_used_elem_t ring[VQ_SIZE];
    uint16_t avail_event;
} vq_used_t;

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} vio_blk_req_t;

typedef struct {
    uint64_t   base;
    uint32_t   version;
    uint64_t   sectors;
    vq_desc_t  *desc;
    vq_avail_t *avail;
    vq_used_t  *used;
    vio_blk_req_t *req;
    uint8_t    *status;
    uint8_t    *bounce;
    uint16_t   last_used;
    uint16_t   avail_idx;
    uk_blk_dev_t dev;
} vio_blk_ctx_t;

static vio_blk_ctx_t g_vio_blk;
static bool g_vio_active = false;

static int vio_blk_rw(vio_blk_ctx_t *v, uint64_t lba, uint32_t count, void *buf, bool is_write) {
    if (!v || !buf || count == 0) return -1;
    uint8_t *p = (uint8_t *)buf;
    uint64_t b = v->base;

    while (count > 0) {
        uint32_t chunk = (count > 8U) ? 8U : count; /* bounce buffer is 4 KiB = 8 sectors */
        uint32_t bytes = chunk * 512U;
        if (is_write) kmemcpy(v->bounce, p, bytes);

        v->req->type = is_write ? 1U : 0U;
        v->req->reserved = 0U;
        v->req->sector = lba;
        *v->status = 0xFFU;

        v->desc[0].addr = (uint64_t)(uintptr_t)v->req;
        v->desc[0].len  = sizeof(vio_blk_req_t);
        v->desc[0].flags = 1U; /* NEXT */
        v->desc[0].next = 1U;

        v->desc[1].addr = (uint64_t)(uintptr_t)v->bounce;
        v->desc[1].len  = bytes;
        v->desc[1].flags = (uint16_t)(1U | (is_write ? 0U : 2U)); /* NEXT | (WRITE if read-from-dev) */
        v->desc[1].next = 2U;

        v->desc[2].addr = (uint64_t)(uintptr_t)v->status;
        v->desc[2].len  = 1U;
        v->desc[2].flags = 2U; /* WRITE */
        v->desc[2].next = 0U;

        v->avail->ring[v->avail_idx % VQ_SIZE] = 0U;
        __asm__ volatile("dsb sy" : : : "memory");
        v->avail_idx++;
        v->avail->idx = v->avail_idx;
        __asm__ volatile("dsb sy" : : : "memory");
        m_w32(b + VIO_Q_NOTIFY, 0U);

        for (int tries = 0; tries < 5000000; tries++) {
            __asm__ volatile("dmb sy" : : : "memory");
            if (v->used->idx != v->last_used) {
                v->last_used = v->used->idx;
                break;
            }
            cpu_pause();
        }
        uint32_t isr = m_r32(b + VIO_INT_STAT);
        if (isr) m_w32(b + VIO_INT_ACK, isr);

        if (*v->status != 0U) return -1;
        if (!is_write) kmemcpy(p, v->bounce, bytes);

        p += bytes;
        lba += chunk;
        count -= chunk;
    }
    return 0;
}

static int vio_read_cb(uk_blk_dev_t *d, uint64_t lba, uint32_t count, void *buf) {
    return vio_blk_rw((vio_blk_ctx_t *)d->priv, lba, count, buf, false);
}
static int vio_write_cb(uk_blk_dev_t *d, uint64_t lba, uint32_t count, const void *buf) {
    return vio_blk_rw((vio_blk_ctx_t *)d->priv, lba, count, (void *)buf, true);
}

static int virtio_mmio_blk_init(void) {
    for (int slot = 0; slot < 32; slot++) {
        uint64_t b = VIRTIO_MMIO_BASE + (uint64_t)slot * VIRTIO_MMIO_STRIDE;
        if (m_r32(b + VIO_MAGIC) != VIRTIO_MAGIC) continue;
        uint32_t ver = m_r32(b + VIO_VERSION);
        uint32_t did = m_r32(b + VIO_DEVICE_ID);
        if (did != 2U || (ver != 1U && ver != 2U)) continue;

        kmemset(&g_vio_blk, 0, sizeof(g_vio_blk));
        g_vio_blk.base = b;
        g_vio_blk.version = ver;

        m_w32(b + VIO_STATUS, 0U); /* Reset */
        m_w32(b + VIO_STATUS, 1U | 2U); /* ACKNOWLEDGE | DRIVER */

        if (ver == 2U) {
            m_w32(b + VIO_DEV_FSEL, 1U);
            uint32_t fhi = m_r32(b + VIO_DEV_FEAT);
            m_w32(b + VIO_DRV_FSEL, 0U);
            m_w32(b + VIO_DRV_FEAT, 0U);
            m_w32(b + VIO_DRV_FSEL, 1U);
            m_w32(b + VIO_DRV_FEAT, fhi & 1U); /* VIRTIO_F_VERSION_1 */
            m_w32(b + VIO_STATUS, 1U | 2U | 8U); /* + FEATURES_OK */
            if (!(m_r32(b + VIO_STATUS) & 8U)) continue;
        } else {
            m_w32(b + VIO_DRV_FEAT, 0U);
            m_w32(b + VIO_GUEST_PGSZ, 4096U);
        }

        uint32_t cap_lo = m_r32(b + VIO_CONFIG + 0U);
        uint32_t cap_hi = m_r32(b + VIO_CONFIG + 4U);
        g_vio_blk.sectors = ((uint64_t)cap_hi << 32) | (uint64_t)cap_lo;

        m_w32(b + VIO_Q_SEL, 0U);
        uint32_t qmax = m_r32(b + VIO_Q_NUM_MAX);
        if (qmax < VQ_SIZE) continue;
        m_w32(b + VIO_Q_NUM, VQ_SIZE);

        uint64_t q_pa = 0, meta_pa = 0, bnc_pa = 0;
        uint8_t *q_mem = (uint8_t *)dma_alloc_coherent(8192U, &q_pa);
        uint8_t *m_mem = (uint8_t *)dma_alloc_coherent(4096U, &meta_pa);
        uint8_t *b_mem = (uint8_t *)dma_alloc_coherent(4096U, &bnc_pa);
        if (!q_mem || !m_mem || !b_mem) return -1;

        g_vio_blk.desc   = (vq_desc_t *)(q_mem + 0U);
        g_vio_blk.avail  = (vq_avail_t *)(q_mem + (VQ_SIZE * sizeof(vq_desc_t)));
        g_vio_blk.used   = (vq_used_t *)(q_mem + 4096U);
        g_vio_blk.req    = (vio_blk_req_t *)m_mem;
        g_vio_blk.status = m_mem + 64U;
        g_vio_blk.bounce = b_mem;

        if (ver == 2U) {
            uint64_t da = (uint64_t)(uintptr_t)g_vio_blk.desc;
            uint64_t aa = (uint64_t)(uintptr_t)g_vio_blk.avail;
            uint64_t ua = (uint64_t)(uintptr_t)g_vio_blk.used;
            m_w32(b + VIO_Q_DESC_LO,  (uint32_t)da);
            m_w32(b + VIO_Q_DESC_HI,  (uint32_t)(da >> 32));
            m_w32(b + VIO_Q_AVAIL_LO, (uint32_t)aa);
            m_w32(b + VIO_Q_AVAIL_HI, (uint32_t)(aa >> 32));
            m_w32(b + VIO_Q_USED_LO,  (uint32_t)ua);
            m_w32(b + VIO_Q_USED_HI,  (uint32_t)(ua >> 32));
            m_w32(b + VIO_Q_READY, 1U);
        } else {
            m_w32(b + VIO_Q_ALIGN, 4096U);
            m_w32(b + VIO_Q_PFN, (uint32_t)(q_pa >> 12));
        }

        m_w32(b + VIO_STATUS, (ver == 2U) ? (1U | 2U | 4U | 8U) : (1U | 2U | 4U)); /* DRIVER_OK */

        kstrncpy(g_vio_blk.dev.name, "vda", 15);
        kstrncpy(g_vio_blk.dev.model, ver == 2U ? "VirtIO-MMIO v2 Block" : "VirtIO-MMIO v1 Block", 39);
        g_vio_blk.dev.sector_size = 512U;
        g_vio_blk.dev.total_sectors = g_vio_blk.sectors;
        g_vio_blk.dev.read = vio_read_cb;
        g_vio_blk.dev.write = vio_write_cb;
        g_vio_blk.dev.priv = &g_vio_blk;
        uk_blk_register(&g_vio_blk.dev);
        g_vio_active = true;
        kprintf("[VIRTIO-BLK] Registered vda (%s @ 0x%lx): %lu sectors (%lu MiB)\n",
                g_vio_blk.dev.model, (unsigned long)b,
                (unsigned long)g_vio_blk.sectors, (unsigned long)(g_vio_blk.sectors >> 11));
        return 0;
    }
    return 0;
}

void hid_poll_drivers(void) {
    /* Future: VirtIO-MMIO input & RP1 USB-HID poller */
}

int nvme_driver_init(void) {
    if (arch_is_rpi5()) {
        kprintf("[RP1] Raspberry Pi 5 southbridge aperture mapped @ 0x1F00000000 (USB/Eth/Audio Phase 2).\n");
        return rpi5_sdhci_init();
    }
    return virtio_mmio_blk_init();
}

int ahci_driver_init(void)    { return 0; }
int xhci_driver_init(void)    { return 0; }
int ps2_hid_init(void)        { return 0; }
int hda_driver_init(void)     { return 0; }
int printer_driver_init(void) { return 0; }
int midi_driver_init(void)    { return 0; }
int scanner_driver_init(void) { return 0; }
int net_driver_init(void)     { return 0; }
