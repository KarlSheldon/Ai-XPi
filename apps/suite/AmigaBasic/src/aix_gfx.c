/* Native AmI x64 OS (MC68060 POSIX + AmigaOS Bridge) backend for AmigaBasic
 * Features:
 *   - Unrolled 4-pixel-per-step 8-bit -> ARGB32 LUT blitter to RTG Workbench window
 *   - Native AHI PCM audio (amiga_audio_ctl) for BEEP / SOUND / WAVE
 *   - Native memory query (amiga_mem_query) for FRE()
 *   - Timed run support via AIX_HOLD_MS env var
 */
#include "amigabasic.h"
#include "gfx.h"
#include "amigaos68k/amiga_lvo.h"

#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t ctrl_c_hit = 0;
static int       s_wb_win = -1;
static uint32_t *s_argb = NULL;
static int       s_argb_w = 0, s_argb_h = 0;
static uint32_t  s_lut[256];
static int       s_hold_ms = 0;
static int       s_elapsed = 0;
static int       s_printed_ready = 0;

static void handle_sigint(int sig) { (void)sig; ctrl_c_hit = 1; }

void ab_sys_init(void)
{
    signal(SIGINT, handle_sigint);
    const char *henv = getenv("AIX_HOLD_MS");
    s_hold_ms = (henv && henv[0]) ? atoi(henv) : 0;
    s_elapsed = 0;
    s_printed_ready = 0;
    if (access("examples", F_OK) != 0 && access("/sys/Apps/AmigaBasic/examples", F_OK) == 0) {
        (void)chdir("/sys/Apps/AmigaBasic");
    }
}

void ab_sys_shutdown(void)
{
    free(s_argb); s_argb = NULL;
    s_argb_w = s_argb_h = 0;
}

int ab_sys_check_ctrl_c(void)
{
    if (ctrl_c_hit) { ctrl_c_hit = 0; return 1; }
    return 0;
}

void ab_sys_sleep_ms(uint32_t ms) { usleep(ms * 1000U); }
int  ab_sys_shell(const char *cmd) { return cmd ? system(cmd) : -1; }
int  ab_sys_getcwd(char *buf, size_t cap) { return (buf && cap && getcwd(buf, cap)) ? 0 : -1; }
int  ab_sys_chdir(const char *path) { return (path && *path && chdir(path) == 0) ? 0 : -1; }

int ab_sys_list_dir(const char *path,
                    void (*cb)(void *ctx, const char *name, int is_dir, uint32_t size),
                    void *ctx)
{
    const char *dir = (path && *path) ? path : ".";
    DIR *d = opendir(dir);
    struct dirent *ent;
    if (!d) return -1;
    while ((ent = readdir(d)) != NULL) {
        char full[1024]; struct stat st; int is_dir = 0; uint32_t sz = 0;
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        snprintf(full, sizeof(full), "%s/%s", dir, ent->d_name);
        if (stat(full, &st) == 0) { is_dir = S_ISDIR(st.st_mode) ? 1 : 0; sz = (uint32_t)st.st_size; }
        cb(ctx, ent->d_name, is_dir, sz);
    }
    closedir(d);
    return 0;
}

int ab_sys_file_exists(const char *path)
{
    struct stat st;
    return (path && *path && stat(path, &st) == 0) ? 1 : 0;
}

uint32_t ab_sys_free_mem(void)
{
    amiga_mem_info_t mi;
    if (amiga_mem_query(&mi) == 0 && mi.exec_free_bytes > 0) return mi.exec_free_bytes;
    return 64U * 1024U * 1024U;
}

double ab_sys_timer(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    struct tm *lt = localtime(&tv.tv_sec);
    if (!lt) return (double)(tv.tv_sec % 86400L) + (double)tv.tv_usec * 1e-6;
    return (double)(lt->tm_hour * 3600 + lt->tm_min * 60 + lt->tm_sec) + (double)tv.tv_usec * 1e-6;
}

void ab_sys_date_str(char *buf, size_t cap)
{
    time_t t = time(NULL); struct tm *lt = localtime(&t);
    if (!buf || !cap) return;
    if (lt) snprintf(buf, cap, "%02d-%02d-%04d", lt->tm_mon + 1, lt->tm_mday, lt->tm_year + 1900);
    else snprintf(buf, cap, "01-01-1970");
}

void ab_sys_time_str(char *buf, size_t cap)
{
    time_t t = time(NULL); struct tm *lt = localtime(&t);
    if (!buf || !cap) return;
    if (lt) snprintf(buf, cap, "%02d:%02d:%02d", lt->tm_hour, lt->tm_min, lt->tm_sec);
    else snprintf(buf, cap, "00:00:00");
}

#define AIX_PTR_BASE 0x40000000UL
#define AIX_PTR_STRIDE 64UL
#define AIX_PTR_SLOTS 256
static void *s_ptr_slots[AIX_PTR_SLOTS];
static int   s_ptr_next = 0;

uintptr_t ab_sys_register_ptr(void *p)
{
    if (!p) return 0;
    for (int i = 0; i < s_ptr_next; ++i)
        if (s_ptr_slots[i] == p) return (uintptr_t)(AIX_PTR_BASE + (unsigned long)i * AIX_PTR_STRIDE);
    int i = s_ptr_next % AIX_PTR_SLOTS;
    s_ptr_slots[i] = p;
    if (s_ptr_next < AIX_PTR_SLOTS) s_ptr_next++;
    return (uintptr_t)(AIX_PTR_BASE + (unsigned long)i * AIX_PTR_STRIDE);
}

static void *resolve_addr(uintptr_t addr)
{
    if (addr >= AIX_PTR_BASE && addr < AIX_PTR_BASE + (unsigned long)AIX_PTR_SLOTS * AIX_PTR_STRIDE) {
        unsigned long rel = (unsigned long)(addr - AIX_PTR_BASE);
        void *base = s_ptr_slots[rel / AIX_PTR_STRIDE];
        return base ? ((uint8_t *)base + (rel % AIX_PTR_STRIDE)) : NULL;
    }
    return NULL;
}

uint8_t  ab_sys_peek8(uintptr_t a)  { void *p = resolve_addr(a); return p ? *(volatile uint8_t *)p  : 0; }
uint16_t ab_sys_peek16(uintptr_t a) { void *p = resolve_addr(a); return p ? *(volatile uint16_t *)p : 0; }
uint32_t ab_sys_peek32(uintptr_t a) { void *p = resolve_addr(a); return p ? *(volatile uint32_t *)p : 0; }
void ab_sys_poke8(uintptr_t a, uint8_t v)   { void *p = resolve_addr(a); if (p) *(volatile uint8_t *)p  = v; }
void ab_sys_poke16(uintptr_t a, uint16_t v) { void *p = resolve_addr(a); if (p) *(volatile uint16_t *)p = v; }
void ab_sys_poke32(uintptr_t a, uint32_t v) { void *p = resolve_addr(a); if (p) *(volatile uint32_t *)p = v; }
uintptr_t ab_sys_open_library(const char *name) { return name ? (uintptr_t)amiga_open_library(name, 0UL) : 0; }
void ab_sys_close_library(uintptr_t h) { if (h) amiga_close_library((void *)h); }

void ab_sys_beep(void)
{
    int16_t pcm[2048];
    for (int i = 0; i < 1024; i++) {
        int16_t s = (int16_t)(sin((double)i * 0.25) * 12000.0);
        pcm[i * 2] = s; pcm[i * 2 + 1] = s;
    }
    (void)amiga_audio_ctl(0, pcm, sizeof(pcm), 22050UL);
}

void ab_sys_sound(double freq, double dur_ticks, int vol, int voice,
                  const int16_t *wave, int wave_len)
{
    (void)voice; (void)wave; (void)wave_len;
    if (freq < 40.0 || dur_ticks <= 0.0 || vol <= 0) return;
    int frames = (int)(dur_ticks * 22050.0 / 18.2);
    if (frames > 8192) frames = 8192;
    if (frames < 64) frames = 64;
    int16_t *pcm = (int16_t *)malloc((size_t)frames * 4U);
    if (!pcm) return;
    double step = freq * 6.283185307179586 / 22050.0;
    double amp = (double)(vol > 255 ? 255 : vol) * 96.0;
    for (int i = 0; i < frames; i++) {
        int16_t s = (int16_t)(sin((double)i * step) * amp);
        pcm[i * 2] = s; pcm[i * 2 + 1] = s;
    }
    (void)amiga_audio_ctl(0, pcm, (unsigned long)frames * 4UL, 22050UL);
    free(pcm);
}

void ab_sys_sound_pcm(const int16_t *pcm, size_t n, int vol, int pan)
{
    (void)vol; (void)pan;
    if (pcm && n > 0) (void)amiga_audio_ctl(0, (void *)pcm, (unsigned long)(n * 2U), 22050UL);
}

int ab_sys_translate(const char *e, char *o, size_t c) { (void)e; (void)o; (void)c; return -1; }
int ab_sys_say(const char *ph, const int16_t *m, int ml) { (void)ph; (void)m; (void)ml; return 0; }
int ab_sys_parse_workbench(void *w, AbRunOptions *o) { (void)w; (void)o; return 0; }
void ab_sys_enable_raw_cli(int en) { (void)en; }

static void sync_lut(const GfxContext *g)
{
    for (int i = 0; i < 256; i++) s_lut[i] = g->palette_argb[i] | 0xFF000000U;
}

int gfx_plat_open(GfxContext *g, int display_pref, int width, int height,
                  int depth, int is_ide, const char *title,
                  char *errbuf, size_t errcap)
{
    (void)errbuf; (void)errcap;
    if (width <= 0) width = 640;
    if (height <= 0) height = 400;
    if (depth <= 0) depth = 8;
    if (g->width != width || g->height != height) gfx_resize(g, width, height, depth);
    else g->depth = depth;
    g->backend_active = display_pref;
    g->is_ide = is_ide;
    g->open = 1;
    snprintf(g->mode_desc, sizeof(g->mode_desc), "RTG %dx%dx%d", width, height, depth);
    sync_lut(g);

    if (s_wb_win >= 0) amiga_wb_win_close(s_wb_win);
    s_wb_win = amiga_wb_win_open_at(title ? title : "AmigaBasic (AmI x64 OS RTG)",
                                    32, 28, (unsigned long)width, (unsigned long)height, 0UL);
    if (s_wb_win < 0) return -1;
    if (s_argb_w != width || s_argb_h != height) {
        free(s_argb);
        s_argb = (uint32_t *)malloc((size_t)width * (size_t)height * 4U);
        s_argb_w = width; s_argb_h = height;
    }
    return 0;
}

void gfx_plat_close(GfxContext *g)
{
    if (s_wb_win >= 0) { amiga_wb_win_close(s_wb_win); s_wb_win = -1; }
    if (g) g->open = 0;
}

void gfx_plat_sync_palette(GfxContext *g) { if (g) sync_lut(g); }

/* Unrolled 4-pixel-per-step 8-bit chunky -> ARGB32 LUT converter for MC68060 RTG speed */
void gfx_plat_present(GfxContext *g)
{
    if (s_wb_win < 0 || !g || !g->fb || !s_argb) return;
    int total = g->width * g->height;
    if (total > s_argb_w * s_argb_h) return;
    const uint8_t *src = g->fb;
    uint32_t *dst = s_argb;
    const uint32_t *lut = s_lut;
    int i = 0;
    for (; i + 3 < total; i += 4) {
        dst[i]     = lut[src[i]];
        dst[i + 1] = lut[src[i + 1]];
        dst[i + 2] = lut[src[i + 2]];
        dst[i + 3] = lut[src[i + 3]];
    }
    for (; i < total; i++) dst[i] = lut[src[i]];
    (void)amiga_wb_win_blit(s_wb_win, dst, (unsigned long)g->width, (unsigned long)g->height);
    if (!s_printed_ready) {
        s_printed_ready = 1;
        printf("[AMIGABASIC-READY] WIN=%dx%d IDE=%d\n", g->width, g->height, g->is_ide);
        fflush(stdout);
    }
}

static int poll_one(GfxContext *g, GfxEvent *ev, unsigned long wait_ms)
{
    amiga_wb_event_t wev;
    if (!ev || s_wb_win < 0) return 0;
    memset(ev, 0, sizeof(*ev));
    if (amiga_wb_win_poll_event(s_wb_win, &wev, wait_ms) > 0) {
        if (wev.type == AMIGA_WB_EV_CLOSE) { ev->type = GFX_EVT_CLOSE; return 1; }
        if (wev.type == AMIGA_WB_EV_MOUSE_DOWN) {
            ev->type = GFX_EVT_MOUSE_DOWN; ev->x = wev.x; ev->y = wev.y;
            if (g) { g->mouse_x = wev.x; g->mouse_y = wev.y; g->mouse_btn = 1; }
            return 1;
        }
        if (wev.type == AMIGA_WB_EV_MOUSE_UP) {
            ev->type = GFX_EVT_MOUSE_UP; ev->x = wev.x; ev->y = wev.y;
            if (g) g->mouse_btn = 0;
            return 1;
        }
        if (wev.type == AMIGA_WB_EV_MOUSE_MOVE) {
            ev->type = GFX_EVT_MOUSE_MOVE; ev->x = wev.x; ev->y = wev.y;
            if (g) { g->mouse_x = wev.x; g->mouse_y = wev.y; }
            return 1;
        }
        if (wev.type == AMIGA_WB_EV_KEY) {
            ev->type = GFX_EVT_KEY; ev->key = (int)(wev.code & 0xFFU); return 1;
        }
    }
    if (s_hold_ms > 0) {
        s_elapsed += (int)(wait_ms ? wait_ms : 25);
        if (s_elapsed >= s_hold_ms) { ev->type = GFX_EVT_CLOSE; return 1; }
    }
    return 0;
}

int gfx_plat_poll_event(GfxContext *g, GfxEvent *ev) { return poll_one(g, ev, 0UL); }
int gfx_plat_wait_event(GfxContext *g, GfxEvent *ev, int ms) { return poll_one(g, ev, (unsigned long)(ms > 0 ? ms : 25)); }
