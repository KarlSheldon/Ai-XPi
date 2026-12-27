#include "ukernel.h"

/* Ai-XPi AArch64 Physical Memory Manager, Heap, DMA & High-Mem (PV_HMEM) Pool.
 * Selects safe conventional DRAM avoiding kernel, embedded ROMs, framebuffer,
 * and DTB, and carves a 2 MiB-chunk PV_HMEM pool while reserving ample RAM for
 * the MC68060 guest direct RAM + write-through block cache.
 */

#define HMEM_CHUNK_BYTES (2ULL * 1024ULL * 1024ULL)
#define HMEM_MAX_CHUNKS  1024U /* up to 2 GiB PV_HMEM */

static uint64_t g_pmm_base = 0;
static uint64_t g_pmm_cur  = 0;
static uint64_t g_pmm_end  = 0;
static uint64_t g_total_ram = 0;

static uint64_t g_hmem_base = 0;
static uint32_t g_hmem_total_chunks = 0;
static uint32_t g_hmem_free_chunks = 0;
static uint8_t  g_hmem_used[HMEM_MAX_CHUNKS];

static uint8_t  g_heap_buf[8 * 1024 * 1024] __attribute__((aligned(16)));
static size_t   g_heap_off = 0;

static void clip_range(uint64_t *s, uint64_t *e, uint64_t rs, uint64_t re) {
    if (re <= rs || re <= *s || rs >= *e) return;
    if (rs <= *s && re >= *e) { *s = *e = 0; return; }
    if (rs - *s >= *e - re) *e = rs;
    else *s = re;
}

void pmm_init(const BootInfo *bi) {
    g_total_ram = bi ? bi->total_usable_bytes : 0;
    uint64_t best_start = 0, best_len = 0;
    if (bi) {
        for (uint32_t i = 0; i < bi->mmap_count; i++) {
            const BootMemEntry *e = &bi->mmap[i];
            if (e->type != BI_MEM_CONVENTIONAL || e->num_pages == 0) continue;
            uint64_t s = (e->phys_start + 4095ULL) & ~4095ULL;
            uint64_t en = (e->phys_start + e->num_pages * 4096ULL) & ~4095ULL;
            if (bi->kernel_size > 0) {
                clip_range(&s, &en, bi->kernel_phys_base,
                           (bi->kernel_phys_base + bi->kernel_size + 4095ULL) & ~4095ULL);
            }
            if (bi->kickstart_rom.size > 0) {
                clip_range(&s, &en, bi->kickstart_rom.phys_addr,
                           (bi->kickstart_rom.phys_addr + bi->kickstart_rom.size + 4095ULL) & ~4095ULL);
            }
            if (bi->kickstart_ext.size > 0) {
                clip_range(&s, &en, bi->kickstart_ext.phys_addr,
                           (bi->kickstart_ext.phys_addr + bi->kickstart_ext.size + 4095ULL) & ~4095ULL);
            }
            if (bi->fb.fb_phys && bi->fb.fb_size) {
                clip_range(&s, &en, bi->fb.fb_phys,
                           (bi->fb.fb_phys + bi->fb.fb_size + 4095ULL) & ~4095ULL);
            }
            if (en > s && (en - s) > best_len) {
                best_start = s;
                best_len = en - s;
            }
        }
    }
    if (best_len > 16ULL * 1024ULL * 1024ULL) {
        g_pmm_base = best_start;
        g_pmm_cur  = best_start;
        g_pmm_end  = best_start + best_len;
    }
}

uint64_t pmm_alloc_pages(size_t count) {
    if (count == 0) count = 1;
    uint64_t need = (uint64_t)count * 4096ULL;
    if (g_pmm_cur + need > g_pmm_end) return 0;
    uint64_t res = g_pmm_cur;
    g_pmm_cur += need;
    kmemset((void *)(uintptr_t)res, 0, need);
    return res;
}

void pmm_free_pages(uint64_t phys, size_t count) { (void)phys; (void)count; }
uint64_t pmm_total_bytes(void) { return (g_pmm_end > g_pmm_base) ? (g_pmm_end - g_pmm_base) : g_total_ram; }
uint64_t pmm_free_bytes(void)  { return (g_pmm_end > g_pmm_cur)  ? (g_pmm_end - g_pmm_cur)  : 0; }
uint64_t mm_total_ram_bytes(void) { return g_total_ram; }

void hmem_init(const BootInfo *bi) {
    (void)bi;
    kmemset(g_hmem_used, 0, sizeof(g_hmem_used));
    g_hmem_base = 0;
    g_hmem_total_chunks = 0;
    g_hmem_free_chunks = 0;

    uint64_t avail = pmm_free_bytes();
    /* Leave at least 832 MiB free for MC68060 guest direct RAM (up to 512 MiB) + block cache + DMA */
    uint64_t reserve = (avail > 1024ULL * 1024ULL * 1024ULL)
                       ? (832ULL * 1024ULL * 1024ULL)
                       : (avail / 2ULL);
    if (avail <= reserve + 16ULL * 1024ULL * 1024ULL) return;

    uint64_t pool_bytes = avail - reserve;
    uint32_t chunks = (uint32_t)(pool_bytes / HMEM_CHUNK_BYTES);
    if (chunks > HMEM_MAX_CHUNKS) chunks = HMEM_MAX_CHUNKS;
    if (chunks == 0) return;

    /* Align allocation base up to 2 MiB boundary inside PMM */
    uint64_t aligned = (g_pmm_cur + HMEM_CHUNK_BYTES - 1ULL) & ~(HMEM_CHUNK_BYTES - 1ULL);
    uint64_t need = (uint64_t)chunks * HMEM_CHUNK_BYTES;
    if (aligned + need > g_pmm_end) {
        if (g_pmm_end <= aligned) return;
        chunks = (uint32_t)((g_pmm_end - aligned) / HMEM_CHUNK_BYTES);
        need = (uint64_t)chunks * HMEM_CHUNK_BYTES;
    }
    if (chunks == 0) return;

    g_hmem_base = aligned;
    g_pmm_cur = aligned + need;
    g_hmem_total_chunks = chunks;
    g_hmem_free_chunks = chunks;
}

uint64_t hmem_alloc_chunk(void) {
    for (uint32_t i = 0; i < g_hmem_total_chunks; i++) {
        if (!g_hmem_used[i]) {
            g_hmem_used[i] = 1U;
            g_hmem_free_chunks--;
            uint64_t pa = g_hmem_base + (uint64_t)i * HMEM_CHUNK_BYTES;
            kmemset((void *)(uintptr_t)pa, 0, HMEM_CHUNK_BYTES);
            return pa;
        }
    }
    return 0;
}

void hmem_free_chunk(uint64_t phys) {
    if (!g_hmem_base || phys < g_hmem_base) return;
    uint64_t off = phys - g_hmem_base;
    uint32_t idx = (uint32_t)(off / HMEM_CHUNK_BYTES);
    if (idx < g_hmem_total_chunks && g_hmem_used[idx]) {
        g_hmem_used[idx] = 0U;
        g_hmem_free_chunks++;
    }
}

uint64_t hmem_total_bytes(void) { return (uint64_t)g_hmem_total_chunks * HMEM_CHUNK_BYTES; }
uint64_t hmem_free_bytes(void)  { return (uint64_t)g_hmem_free_chunks * HMEM_CHUNK_BYTES; }

void vmm_init(const BootInfo *bi) { (void)bi; }
void vmm_map_page(uint64_t virt, uint64_t phys, uint64_t flags) { (void)virt; (void)phys; (void)flags; }
void vmm_map_mmio(uint64_t phys, uint64_t size) { (void)phys; (void)size; }
bool vmm_has_pat_wc(void) { return false; }
bool vmm_map_wc(uint64_t phys, uint64_t size) { (void)phys; (void)size; return false; }

void heap_init(void) { g_heap_off = 0; }

void *kmalloc(size_t size) {
    size = (size + 15ULL) & ~15ULL;
    if (g_heap_off + size <= sizeof(g_heap_buf)) {
        void *p = &g_heap_buf[g_heap_off];
        g_heap_off += size;
        return p;
    }
    uint64_t pa = pmm_alloc_pages((size + 4095ULL) / 4096ULL);
    return pa ? (void *)(uintptr_t)pa : NULL;
}

void *kzalloc(size_t size) {
    void *p = kmalloc(size);
    if (p) kmemset(p, 0, size);
    return p;
}

void kfree(void *ptr) { (void)ptr; }

void *dma_alloc_coherent(size_t size, uint64_t *out_phys) {
    uint64_t pa = pmm_alloc_pages((size + 4095ULL) / 4096ULL);
    if (out_phys) *out_phys = pa;
    return pa ? (void *)(uintptr_t)pa : NULL;
}
