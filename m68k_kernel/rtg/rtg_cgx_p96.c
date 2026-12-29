#include "wb_port.h"
#include "rtg/rtg_api.h"
#include "graphics/gfx.h"
#include "graphics/rastport.h"
#include "graphics/displayinfo.h"
#include "utility/tagitem.h"
#include "utility/hooks.h"
#ifdef PFS3_FREESTANDING
#include "intuition/intuition.h"
#include "workbench_apps.h"
extern void intuition_redraw_window(struct Window *win);
extern void intuition_redraw_all(void);
#endif
extern BOOL Layer_PointVisible(const struct Layer *layer, LONG x, LONG y);

/* Clean-room Amiga RTG stack (.text):
 *   - cybergraphics.library v41.20 (all 22 LVOs)
 *   - Picasso96API.library v2.40 (all 28 LVOs)
 *   - rtg.library v40.3994 / PicassoIV Zorro III driver compatibility
 *   - Zero <math.h>, zero VLAs, zero GNU attributes, zero static large .bss arrays. */

#define RTG_MAX_BITMAPS  128
#define RTG_MAX_SCREENS   16
#define RTG_MAX_PIPS      16

typedef struct rtg_bm_meta {
    struct BitMap *bm;
    UBYTE          rgb_fmt;
    UBYTE          bpp;
    UBYTE          is_p96;
    UBYTE          is_onboard;
    ULONG          bytes_per_row;
    UBYTE         *native_buf;
    LONG           lock_cnt;
    void          *pip_rec;
} rtg_bm_meta_t;

typedef struct rtg_lock_handle {
    struct BitMap *bm;
    rtg_bm_meta_t *meta;
    UBYTE         *base_addr;
    ULONG          bytes_per_row;
    ULONG          rgb_fmt;
    BOOL           active;
} rtg_lock_handle_t;

typedef struct p96_screen_rec {
    UBYTE          ndk_raw[360]; /* Matches NDK 3.2 struct Screen offsets */
    struct BitMap *bm;
    ULONG          mode_id;
    ULONG          rgb_fmt;
    ULONG          dpms_level;
    BOOL           active;
} p96_screen_rec_t;

typedef struct p96_pip_rec {
    UBYTE          ndk_raw[160]; /* Matches NDK 3.2 struct Window offsets */
    struct BitMap *src_bm;
    struct RastPort src_rp;      /* NDK-compatible RastPort at internal offset 4 = BitMap */
    ULONG          src_fmt;
    ULONG          src_w, src_h;
    ULONG          pip_type;
    LONG           brightness;
    LONG           left, top, width, height;
    ULONG          relativity;
    LONG           clip_l, clip_t, clip_w, clip_h;
    ULONG          clut[256];
#ifdef PFS3_FREESTANDING
    struct Window *wb_win;
#endif
    BOOL           active;
} p96_pip_rec_t;

static rtg_bm_meta_t    *g_rtg_bms = NULL;
static p96_screen_rec_t *g_p96_scrs = NULL;
static p96_pip_rec_t    *g_p96_pips = NULL;
static rtg_lock_handle_t g_rtg_locks[16];
static BOOL              g_picasso_seeded = FALSE;
static ULONG             g_rtg_vram_used = 0;

static void rtg_ensure_tables(void) {
    if (!g_rtg_bms)  g_rtg_bms  = (rtg_bm_meta_t *)wb_zalloc(sizeof(rtg_bm_meta_t) * RTG_MAX_BITMAPS);
    if (!g_p96_scrs) g_p96_scrs = (p96_screen_rec_t *)wb_zalloc(sizeof(p96_screen_rec_t) * RTG_MAX_SCREENS);
    if (!g_p96_pips) g_p96_pips = (p96_pip_rec_t *)wb_zalloc(sizeof(p96_pip_rec_t) * RTG_MAX_PIPS);
}

/* ==================== Big-Endian NDK Field Access Helpers ==================== */
#ifdef __m68k__
static inline void rtg_wr_u16_nat(UBYTE *p, UWORD v) {
    p[0] = (UBYTE)(v >> 8);
    p[1] = (UBYTE)(v & 0xFFU);
}
static inline void rtg_wr_u32_nat(UBYTE *p, ULONG v) {
    p[0] = (UBYTE)(v >> 24);
    p[1] = (UBYTE)((v >> 16) & 0xFFU);
    p[2] = (UBYTE)((v >> 8) & 0xFFU);
    p[3] = (UBYTE)(v & 0xFFU);
}
#else
static inline void rtg_wr_u16_nat(UBYTE *p, UWORD v) { wb_memcpy(p, &v, 2); }
static inline void rtg_wr_u32_nat(UBYTE *p, ULONG v) { wb_memcpy(p, &v, 4); }
#endif

/* ==================== Format Mapping Helpers ==================== */
ULONG rtg_pixfmt_to_rgbfb(ULONG pixfmt) {
    switch (pixfmt) {
        case PIXFMT_LUT8:    return RGBFB_CLUT;
        case PIXFMT_RGB15:   return RGBFB_R5G5B5;
        case PIXFMT_BGR15:   return RGBFB_R5G5B5;
        case PIXFMT_RGB15PC: return RGBFB_R5G5B5PC;
        case PIXFMT_BGR15PC: return RGBFB_B5G5R5PC;
        case PIXFMT_RGB16:   return RGBFB_R5G6B5;
        case PIXFMT_BGR16:   return RGBFB_R5G6B5;
        case PIXFMT_RGB16PC: return RGBFB_R5G6B5PC;
        case PIXFMT_BGR16PC: return RGBFB_B5G6R5PC;
        case PIXFMT_RGB24:   return RGBFB_R8G8B8;
        case PIXFMT_BGR24:   return RGBFB_B8G8R8;
        case PIXFMT_ARGB32:  return RGBFB_A8R8G8B8;
        case PIXFMT_BGRA32:  return RGBFB_B8G8R8A8;
        case PIXFMT_RGBA32:  return RGBFB_R8G8B8A8;
        default:             return RGBFB_A8R8G8B8;
    }
}

ULONG rtg_rgbfb_to_pixfmt(RGBFTYPE fmt) {
    switch (fmt) {
        case RGBFB_CLUT:     return PIXFMT_LUT8;
        case RGBFB_R5G5B5:   return PIXFMT_RGB15;
        case RGBFB_R5G5B5PC: return PIXFMT_RGB15PC;
        case RGBFB_B5G5R5PC: return PIXFMT_BGR15PC;
        case RGBFB_R5G6B5:   return PIXFMT_RGB16;
        case RGBFB_R5G6B5PC: return PIXFMT_RGB16PC;
        case RGBFB_B5G6R5PC: return PIXFMT_BGR16PC;
        case RGBFB_R8G8B8:   return PIXFMT_RGB24;
        case RGBFB_B8G8R8:   return PIXFMT_BGR24;
        case RGBFB_A8R8G8B8: return PIXFMT_ARGB32;
        case RGBFB_A8B8G8R8: return PIXFMT_ARGB32;
        case RGBFB_R8G8B8A8: return PIXFMT_RGBA32;
        case RGBFB_B8G8R8A8: return PIXFMT_BGRA32;
        default:             return PIXFMT_ARGB32;
    }
}

UBYTE rtg_rgbfb_bpp(RGBFTYPE fmt) {
    switch (fmt) {
        case RGBFB_NONE:
        case RGBFB_CLUT:
        case RGBFB_YUV411:
        case RGBFB_YUV411PC:
            return 1;
        case RGBFB_R5G6B5PC:
        case RGBFB_R5G5B5PC:
        case RGBFB_R5G6B5:
        case RGBFB_R5G5B5:
        case RGBFB_B5G6R5PC:
        case RGBFB_B5G5R5PC:
        case RGBFB_YUV422CGX:
        case RGBFB_YUV422:
        case RGBFB_YUV422PC:
        case RGBFB_YUV422PA:
        case RGBFB_YUV422PAPC:
            return 2;
        case RGBFB_R8G8B8:
        case RGBFB_B8G8R8:
            return 3;
        default:
            return 4;
    }
}

static UBYTE rtg_rgbfb_bits(RGBFTYPE fmt) {
    switch (fmt) {
        case RGBFB_CLUT:     return 8;
        case RGBFB_R5G5B5:
        case RGBFB_R5G5B5PC:
        case RGBFB_B5G5R5PC: return 15;
        case RGBFB_R5G6B5:
        case RGBFB_R5G6B5PC:
        case RGBFB_B5G6R5PC:
        case RGBFB_YUV422CGX:
        case RGBFB_YUV422:
        case RGBFB_YUV422PC: return 16;
        case RGBFB_R8G8B8:
        case RGBFB_B8G8R8:   return 24;
        default:             return 32;
    }
}

const char *rtg_rgbformat_name(RGBFTYPE fmt) {
    switch (fmt) {
        case RGBFB_NONE:     return "PLANAR";
        case RGBFB_CLUT:     return "CLUT8";
        case RGBFB_R8G8B8:   return "R8G8B8";
        case RGBFB_B8G8R8:   return "B8G8R8";
        case RGBFB_R5G6B5PC: return "R5G6B5PC";
        case RGBFB_R5G5B5PC: return "R5G5B5PC";
        case RGBFB_A8R8G8B8: return "A8R8G8B8";
        case RGBFB_A8B8G8R8: return "A8B8G8R8";
        case RGBFB_R8G8B8A8: return "R8G8B8A8";
        case RGBFB_B8G8R8A8: return "B8G8R8A8";
        case RGBFB_R5G6B5:   return "R5G6B5";
        case RGBFB_R5G5B5:   return "R5G5B5";
        case RGBFB_B5G6R5PC: return "B5G6R5PC";
        case RGBFB_B5G5R5PC: return "B5G5R5PC";
        case RGBFB_YUV422CGX:return "YUV422CGX";
        case RGBFB_YUV422:   return "YUV422";
        case RGBFB_YUV422PC: return "YUV422PC";
        default:             return "ARGB32";
    }
}

/* ==================== PicassoIV Default Mode Seeding ==================== */
void rtg_seed_picasso_modes(void) {
    if (g_picasso_seeded) return;
    g_picasso_seeded = TRUE;
    static const struct { ULONG id; const char *name; UWORD w, h; UBYTE d, pf; ULONG f; } pm[] = {
        { 0x50021000UL, "PicassoIV:320x240 8bit",     320,  240,  8, RGBFB_CLUT,     0x00 },
        { 0x50021001UL, "PicassoIV:320x240 16bit",    320,  240, 16, RGBFB_R5G6B5PC, 0x00 },
        { 0x50021002UL, "PicassoIV:320x240 32bit",    320,  240, 32, RGBFB_A8R8G8B8, 0x00 },
        { 0x50021100UL, "PicassoIV:640x480 8bit",     640,  480,  8, RGBFB_CLUT,     0x40 },
        { 0x50021101UL, "PicassoIV:640x480 16bit",    640,  480, 16, RGBFB_R5G6B5PC, 0x40 },
        { 0x50021102UL, "PicassoIV:640x480 24bit",    640,  480, 24, RGBFB_R8G8B8,   0x40 },
        { 0x50021103UL, "PicassoIV:640x480 32bit",    640,  480, 32, RGBFB_A8R8G8B8, 0x40 },
        { 0x50021200UL, "PicassoIV:800x600 8bit",     800,  600,  8, RGBFB_CLUT,     0x40 },
        { 0x50021201UL, "PicassoIV:800x600 16bit",    800,  600, 16, RGBFB_R5G6B5PC, 0x40 },
        { 0x50021202UL, "PicassoIV:800x600 24bit",    800,  600, 24, RGBFB_R8G8B8,   0x40 },
        { 0x50021203UL, "PicassoIV:800x600 32bit",    800,  600, 32, RGBFB_A8R8G8B8, 0x40 },
        { 0x50021300UL, "PicassoIV:1024x768 8bit",   1024,  768,  8, RGBFB_CLUT,     0x40 },
        { 0x50021301UL, "PicassoIV:1024x768 16bit",  1024,  768, 16, RGBFB_R5G6B5PC, 0x40 },
        { 0x50021302UL, "PicassoIV:1024x768 24bit",  1024,  768, 24, RGBFB_R8G8B8,   0x40 },
        { 0x50021303UL, "PicassoIV:1024x768 32bit",  1024,  768, 32, RGBFB_A8R8G8B8, 0x40 },
        { 0x50021400UL, "PicassoIV:1280x720 16bit",  1280,  720, 16, RGBFB_R5G6B5PC, 0x40 },
        { 0x50021401UL, "PicassoIV:1280x720 32bit",  1280,  720, 32, RGBFB_A8R8G8B8, 0x40 },
        { 0x50021402UL, "PicassoIV:1280x1024 32bit", 1280, 1024, 32, RGBFB_A8R8G8B8, 0x40 },
        { 0x50021500UL, "PicassoIV:1600x1200 32bit", 1600, 1200, 32, RGBFB_A8R8G8B8, 0x40 },
        { 0x50021501UL, "PicassoIV:1920x1080 32bit", 1920, 1080, 32, RGBFB_A8R8G8B8, 0x40 },
    };
    for (int i = 0; i < (int)(sizeof(pm) / sizeof(pm[0])); i++) {
        gfx_register_rtg_mode(pm[i].id, pm[i].name, pm[i].w, pm[i].h,
                              pm[i].d, pm[i].pf, pm[i].f, "PicassoIV", PICASSOIV_MONITOR_ID);
    }
}

/* ==================== BitMap Metadata Registry ==================== */
static rtg_bm_meta_t *rtg_find_meta(const struct BitMap *bm) {
    if (!bm) return NULL;
    rtg_ensure_tables();
    if (!g_rtg_bms) return NULL;
    for (int i = 0; i < RTG_MAX_BITMAPS; i++) {
        if (g_rtg_bms[i].bm == bm) return &g_rtg_bms[i];
    }
    return NULL;
}

static rtg_bm_meta_t *rtg_register_meta(struct BitMap *bm, RGBFTYPE fmt, BOOL is_p96, BOOL alloc_native) {
    if (!bm) return NULL;
    rtg_ensure_tables();
    if (!g_rtg_bms) return NULL;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    if (!m) {
        for (int i = 0; i < RTG_MAX_BITMAPS; i++) {
            if (!g_rtg_bms[i].bm) { m = &g_rtg_bms[i]; break; }
        }
    }
    if (!m) return NULL;
    UBYTE bpp = rtg_rgbfb_bpp(fmt);
    ULONG w = bm->bm_Width ? bm->bm_Width : (ULONG)bm->BytesPerRow / (bpp ? bpp : 1);
    ULONG h = bm->bm_Height ? bm->bm_Height : (ULONG)bm->Rows;
    m->bm = bm;
    m->rgb_fmt = (UBYTE)fmt;
    m->bpp = bpp;
    m->is_p96 = is_p96 ? 1 : 0;
    m->is_onboard = 1;
    m->bytes_per_row = w * (ULONG)bpp;
    m->lock_cnt = 0;
    if (alloc_native && fmt != RGBFB_A8R8G8B8 && w > 0 && h > 0) {
        ULONG sz = m->bytes_per_row * h;
        m->native_buf = (UBYTE *)wb_zalloc(sz);
        if (m->native_buf) g_rtg_vram_used += sz;
    } else if (fmt == RGBFB_A8R8G8B8) {
        m->native_buf = (UBYTE *)bm->bm_ARGB;
        m->bytes_per_row = bm->bm_Stride * 4U;
    }
    return m;
}

static void rtg_unregister_meta(struct BitMap *bm) {
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    if (!m) return;
    if (m->native_buf && m->native_buf != (UBYTE *)bm->bm_ARGB) {
        ULONG h = bm->bm_Height ? bm->bm_Height : (ULONG)bm->Rows;
        ULONG sz = m->bytes_per_row * h;
        if (g_rtg_vram_used >= sz) g_rtg_vram_used -= sz;
        else g_rtg_vram_used = 0;
        wb_free(m->native_buf);
    }
    wb_memset(m, 0, sizeof(*m));
}

void rtg_attach_bitmap_from_alloc(struct BitMap *bm, ULONG flags, struct BitMap *friend_bm) {
    if (!bm) return;
    RGBFTYPE fmt = RGBFB_A8R8G8B8;
    if (flags & BMF_SPECIALFMT) {
        fmt = (RGBFTYPE)rtg_pixfmt_to_rgbfb((flags >> 24) & 0xFFU);
    } else if (friend_bm) {
        rtg_bm_meta_t *fm = rtg_find_meta(friend_bm);
        if (fm) fmt = (RGBFTYPE)fm->rgb_fmt;
    } else if (bm->Depth <= 8) {
        fmt = RGBFB_CLUT;
    } else if (bm->Depth == 15) {
        fmt = RGBFB_R5G5B5PC;
    } else if (bm->Depth == 16) {
        fmt = RGBFB_R5G6B5PC;
    } else if (bm->Depth == 24) {
        fmt = RGBFB_R8G8B8;
    }
    rtg_register_meta(bm, fmt, FALSE, (fmt != RGBFB_A8R8G8B8));
}

/* ==================== Pixel Encoding / Decoding ==================== */
static ULONG rtg_clut_pen_to_argb(UBYTE pen, const ULONG *custom_clut) {
    if (custom_clut) return custom_clut[pen] | 0xFF000000U;
    struct ColorMap *cm = gfx_get_global_colormap();
    if (cm && pen < cm->Count) return cm->ColorTable[pen];
    ULONG v = (ULONG)pen;
    return 0xFF000000U | (v << 16) | (v << 8) | v;
}

static UBYTE rtg_argb_to_clut(ULONG argb, const ULONG *custom_clut) {
    struct ColorMap *cm = gfx_get_global_colormap();
    int r = (int)((argb >> 16) & 0xFFU), g = (int)((argb >> 8) & 0xFFU), b = (int)(argb & 0xFFU);
    int best = 0, best_d = 0x7FFFFFFF;
    for (int i = 0; i < 256; i++) {
        ULONG c = custom_clut ? custom_clut[i] : ((cm && i < cm->Count) ? cm->ColorTable[i] : (0xFF000000U | ((ULONG)i << 16) | ((ULONG)i << 8) | (ULONG)i));
        int dr = r - (int)((c >> 16) & 0xFFU), dg = g - (int)((c >> 8) & 0xFFU), db = b - (int)(c & 0xFFU);
        int d = dr * dr + dg * dg + db * db;
        if (d < best_d) { best_d = d; best = i; if (d == 0) break; }
    }
    return (UBYTE)best;
}

static inline int rtg_clamp8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

static ULONG rtg_yuv_to_argb(int y, int u, int v) {
    int c = y - 16, d = u - 128, e = v - 128;
    int r = rtg_clamp8((298 * c + 409 * e + 128) >> 8);
    int g = rtg_clamp8((298 * c - 100 * d - 208 * e + 128) >> 8);
    int b = rtg_clamp8((298 * c + 516 * d + 128) >> 8);
    return 0xFF000000U | ((ULONG)r << 16) | ((ULONG)g << 8) | (ULONG)b;
}

static ULONG rtg_decode_px(const UBYTE *p, RGBFTYPE fmt, const ULONG *clut) {
    ULONG r, g, b, a = 0xFFU;
    UWORD v16;
    switch (fmt) {
        case RGBFB_CLUT:     return rtg_clut_pen_to_argb(p[0], clut);
        case RGBFB_R8G8B8:   return 0xFF000000U | ((ULONG)p[0] << 16) | ((ULONG)p[1] << 8) | p[2];
        case RGBFB_B8G8R8:   return 0xFF000000U | ((ULONG)p[2] << 16) | ((ULONG)p[1] << 8) | p[0];
        case RGBFB_A8R8G8B8: return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3];
        case RGBFB_A8B8G8R8: return ((ULONG)p[0] << 24) | ((ULONG)p[3] << 16) | ((ULONG)p[2] << 8) | p[1];
        case RGBFB_R8G8B8A8: return ((ULONG)p[3] << 24) | ((ULONG)p[0] << 16) | ((ULONG)p[1] << 8) | p[2];
        case RGBFB_B8G8R8A8: return ((ULONG)p[3] << 24) | ((ULONG)p[2] << 16) | ((ULONG)p[1] << 8) | p[0];
        case RGBFB_R5G6B5:
            v16 = (UWORD)(((UWORD)p[0] << 8) | p[1]);
            r = ((v16 >> 11) & 31U) * 255U / 31U; g = ((v16 >> 5) & 63U) * 255U / 63U; b = (v16 & 31U) * 255U / 31U;
            return (a << 24) | (r << 16) | (g << 8) | b;
        case RGBFB_R5G6B5PC:
            v16 = (UWORD)(((UWORD)p[1] << 8) | p[0]);
            r = ((v16 >> 11) & 31U) * 255U / 31U; g = ((v16 >> 5) & 63U) * 255U / 63U; b = (v16 & 31U) * 255U / 31U;
            return (a << 24) | (r << 16) | (g << 8) | b;
        case RGBFB_B5G6R5PC:
            v16 = (UWORD)(((UWORD)p[1] << 8) | p[0]);
            b = ((v16 >> 11) & 31U) * 255U / 31U; g = ((v16 >> 5) & 63U) * 255U / 63U; r = (v16 & 31U) * 255U / 31U;
            return (a << 24) | (r << 16) | (g << 8) | b;
        case RGBFB_R5G5B5:
            v16 = (UWORD)(((UWORD)p[0] << 8) | p[1]);
            r = ((v16 >> 10) & 31U) * 255U / 31U; g = ((v16 >> 5) & 31U) * 255U / 31U; b = (v16 & 31U) * 255U / 31U;
            return (a << 24) | (r << 16) | (g << 8) | b;
        case RGBFB_R5G5B5PC:
            v16 = (UWORD)(((UWORD)p[1] << 8) | p[0]);
            r = ((v16 >> 10) & 31U) * 255U / 31U; g = ((v16 >> 5) & 31U) * 255U / 31U; b = (v16 & 31U) * 255U / 31U;
            return (a << 24) | (r << 16) | (g << 8) | b;
        case RGBFB_B5G5R5PC:
            v16 = (UWORD)(((UWORD)p[1] << 8) | p[0]);
            b = ((v16 >> 10) & 31U) * 255U / 31U; g = ((v16 >> 5) & 31U) * 255U / 31U; r = (v16 & 31U) * 255U / 31U;
            return (a << 24) | (r << 16) | (g << 8) | b;
        default:
            return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3];
    }
}

static void rtg_encode_px(UBYTE *p, RGBFTYPE fmt, ULONG argb, const ULONG *clut) {
    ULONG a = (argb >> 24) & 0xFFU, r = (argb >> 16) & 0xFFU, g = (argb >> 8) & 0xFFU, b = argb & 0xFFU;
    UWORD v16;
    switch (fmt) {
        case RGBFB_CLUT:     p[0] = rtg_argb_to_clut(argb, clut); break;
        case RGBFB_R8G8B8:   p[0] = (UBYTE)r; p[1] = (UBYTE)g; p[2] = (UBYTE)b; break;
        case RGBFB_B8G8R8:   p[0] = (UBYTE)b; p[1] = (UBYTE)g; p[2] = (UBYTE)r; break;
        case RGBFB_A8R8G8B8: p[0] = (UBYTE)a; p[1] = (UBYTE)r; p[2] = (UBYTE)g; p[3] = (UBYTE)b; break;
        case RGBFB_A8B8G8R8: p[0] = (UBYTE)a; p[1] = (UBYTE)b; p[2] = (UBYTE)g; p[3] = (UBYTE)r; break;
        case RGBFB_R8G8B8A8: p[0] = (UBYTE)r; p[1] = (UBYTE)g; p[2] = (UBYTE)b; p[3] = (UBYTE)a; break;
        case RGBFB_B8G8R8A8: p[0] = (UBYTE)b; p[1] = (UBYTE)g; p[2] = (UBYTE)r; p[3] = (UBYTE)a; break;
        case RGBFB_R5G6B5:
            v16 = (UWORD)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            p[0] = (UBYTE)(v16 >> 8); p[1] = (UBYTE)(v16 & 0xFFU); break;
        case RGBFB_R5G6B5PC:
            v16 = (UWORD)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
            p[0] = (UBYTE)(v16 & 0xFFU); p[1] = (UBYTE)(v16 >> 8); break;
        case RGBFB_B5G6R5PC:
            v16 = (UWORD)(((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3));
            p[0] = (UBYTE)(v16 & 0xFFU); p[1] = (UBYTE)(v16 >> 8); break;
        case RGBFB_R5G5B5:
            v16 = (UWORD)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
            p[0] = (UBYTE)(v16 >> 8); p[1] = (UBYTE)(v16 & 0xFFU); break;
        case RGBFB_R5G5B5PC:
            v16 = (UWORD)(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
            p[0] = (UBYTE)(v16 & 0xFFU); p[1] = (UBYTE)(v16 >> 8); break;
        case RGBFB_B5G5R5PC:
            v16 = (UWORD)(((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3));
            p[0] = (UBYTE)(v16 & 0xFFU); p[1] = (UBYTE)(v16 >> 8); break;
        default:
            p[0] = (UBYTE)a; p[1] = (UBYTE)r; p[2] = (UBYTE)g; p[3] = (UBYTE)b; break;
    }
}

ULONG P96_EncodeColor(RGBFTYPE fmt, ULONG color) {
    ULONG argb = (color & 0x00FFFFFFU) | 0xFF000000U;
    ULONG r = (argb >> 16) & 0xFFU, g = (argb >> 8) & 0xFFU, b = argb & 0xFFU;
    switch (fmt) {
        case RGBFB_CLUT:     return (ULONG)rtg_argb_to_clut(argb, NULL);
        case RGBFB_R8G8B8:   return (r << 16) | (g << 8) | b;
        case RGBFB_B8G8R8:   return (b << 16) | (g << 8) | r;
        case RGBFB_A8R8G8B8: return color & 0x00FFFFFFU;
        case RGBFB_A8B8G8R8: return (b << 16) | (g << 8) | r;
        case RGBFB_R8G8B8A8: return (r << 24) | (g << 16) | (b << 8);
        case RGBFB_B8G8R8A8: return (b << 24) | (g << 16) | (r << 8);
        case RGBFB_R5G6B5:   return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
        case RGBFB_R5G6B5PC: {
            ULONG v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
            return ((v & 0xFFU) << 8) | ((v >> 8) & 0xFFU);
        }
        case RGBFB_B5G6R5PC: {
            ULONG v = ((b >> 3) << 11) | ((g >> 2) << 5) | (r >> 3);
            return ((v & 0xFFU) << 8) | ((v >> 8) & 0xFFU);
        }
        case RGBFB_R5G5B5:   return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
        case RGBFB_R5G5B5PC: {
            ULONG v = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
            return ((v & 0xFFU) << 8) | ((v >> 8) & 0xFFU);
        }
        case RGBFB_B5G5R5PC: {
            ULONG v = ((b >> 3) << 10) | ((g >> 3) << 5) | (r >> 3);
            return ((v & 0xFFU) << 8) | ((v >> 8) & 0xFFU);
        }
        default: return color;
    }
}

static void rtg_sync_native_to_argb(rtg_bm_meta_t *m) {
    if (!m || !m->bm || !m->bm->bm_ARGB || !m->native_buf || m->rgb_fmt == RGBFB_A8R8G8B8) return;
    ULONG w = m->bm->bm_Width, h = m->bm->bm_Height;
    const ULONG *clut = m->pip_rec ? ((p96_pip_rec_t *)m->pip_rec)->clut : NULL;
    if (m->rgb_fmt == RGBFB_YUV422CGX || m->rgb_fmt == RGBFB_YUV422 || m->rgb_fmt == RGBFB_YUV422PC) {
        for (ULONG y = 0; y < h; y++) {
            const UBYTE *sr = m->native_buf + y * m->bytes_per_row;
            ULONG *dr = m->bm->bm_ARGB + y * m->bm->bm_Stride;
            for (ULONG x = 0; x + 1 < w; x += 2) {
                const UBYTE *sp = sr + x * 2;
                int y0, y1, u, v;
                if (m->rgb_fmt == RGBFB_YUV422CGX) { y0 = sp[0]; v = sp[1]; y1 = sp[2]; u = sp[3]; }
                else if (m->rgb_fmt == RGBFB_YUV422) { y1 = sp[0]; u = sp[1]; y0 = sp[2]; v = sp[3]; }
                else { v = sp[0]; y0 = sp[1]; u = sp[2]; y1 = sp[3]; }
                dr[x] = rtg_yuv_to_argb(y0, u, v);
                dr[x + 1] = rtg_yuv_to_argb(y1, u, v);
            }
        }
        return;
    }
    for (ULONG y = 0; y < h; y++) {
        const UBYTE *sr = m->native_buf + y * m->bytes_per_row;
        ULONG *dr = m->bm->bm_ARGB + y * m->bm->bm_Stride;
        for (ULONG x = 0; x < w; x++) {
            dr[x] = rtg_decode_px(sr + x * m->bpp, (RGBFTYPE)m->rgb_fmt, clut);
        }
    }
}

static void rtg_sync_argb_to_native(rtg_bm_meta_t *m) {
    if (!m || !m->bm || !m->bm->bm_ARGB || !m->native_buf || m->rgb_fmt == RGBFB_A8R8G8B8) return;
    if (m->rgb_fmt == RGBFB_YUV422CGX || m->rgb_fmt == RGBFB_YUV422 || m->rgb_fmt == RGBFB_YUV422PC) return;
    ULONG w = m->bm->bm_Width, h = m->bm->bm_Height;
    const ULONG *clut = m->pip_rec ? ((p96_pip_rec_t *)m->pip_rec)->clut : NULL;
    for (ULONG y = 0; y < h; y++) {
        const ULONG *sr = m->bm->bm_ARGB + y * m->bm->bm_Stride;
        UBYTE *dr = m->native_buf + y * m->bytes_per_row;
        for (ULONG x = 0; x < w; x++) {
            rtg_encode_px(dr + x * m->bpp, (RGBFTYPE)m->rgb_fmt, sr[x], clut);
        }
    }
}

/* ==================== NDK-Safe RastPort Resolution ==================== */
static struct BitMap *rtg_resolve_rp(struct RastPort *rp, LONG *ox, LONG *oy, struct Layer **out_layer, BOOL *is_scr) {
    if (ox) *ox = 0;
    if (oy) *oy = 0;
    if (out_layer) *out_layer = NULL;
    if (is_scr) *is_scr = FALSE;
    if (!rp) return NULL;
    struct BitMap *bm = rp->BitMap;
    if (!bm) return NULL;
#ifdef PFS3_FREESTANDING
    if (intuition_is_internal_rp(rp)) {
        if (ox) *ox = rp->OriginX;
        if (oy) *oy = rp->OriginY;
        if (out_layer) *out_layer = rp->Layer;
    }
#endif
    if (is_scr && bm == gfx_get_screen_bm()) *is_scr = TRUE;
    return bm;
}

static void rtg_notify_bm_dirty(struct BitMap *bm, LONG x, LONG y, LONG w, LONG h) {
    if (!bm) return;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    if (m && m->rgb_fmt != RGBFB_A8R8G8B8 && m->native_buf) {
        rtg_sync_argb_to_native(m);
    }
    if (bm == gfx_get_screen_bm()) {
        gfx_invalidate_rect(x, y, w, h);
        gfx_present();
    }
#ifdef PFS3_FREESTANDING
    if (m && m->pip_rec) {
        p96_pip_rec_t *pip = (p96_pip_rec_t *)m->pip_rec;
        if (pip->active && pip->wb_win) {
            intuition_redraw_window(pip->wb_win);
            gfx_present();
        }
    }
#endif
}

static void rtg_put_px(struct BitMap *bm, struct Layer *layer, LONG x, LONG y, ULONG argb) {
    if (!bm || !bm->bm_ARGB) return;
    if (x < 0 || y < 0 || x >= (LONG)bm->bm_Width || y >= (LONG)bm->bm_Height) return;
    if (layer && !Layer_PointVisible(layer, x, y)) return;
    bm->bm_ARGB[(ULONG)y * bm->bm_Stride + (ULONG)x] = argb | 0xFF000000U;
}

static ULONG rtg_get_px(const struct BitMap *bm, LONG x, LONG y) {
    if (!bm) return 0;
    if (!bm->bm_ARGB) {
        if (!bm->Planes[0] || x < 0 || y < 0 || x >= (LONG)(bm->BytesPerRow * 8U) || y >= (LONG)bm->Rows) return 0;
        ULONG bo = (ULONG)y * bm->BytesPerRow + ((ULONG)x >> 3);
        UBYTE mk = (UBYTE)(0x80U >> (x & 7));
        ULONG pen = 0U;
        for (UBYTE p = 0; p < bm->Depth && p < 8; p++) {
            if (bm->Planes[p] && (bm->Planes[p][bo] & mk)) pen |= (1UL << p);
        }
        return rtg_clut_pen_to_argb((UBYTE)pen, NULL);
    }
    if (x < 0 || y < 0 || x >= (LONG)bm->bm_Width || y >= (LONG)bm->bm_Height) return 0;
    return bm->bm_ARGB[(ULONG)y * bm->bm_Stride + (ULONG)x];
}

/* ==================== CyberGraphX v41.20 (22 Functions) ==================== */
BOOL CGX_IsCyberModeID(ULONG displayID) {
    rtg_seed_picasso_modes();
    ULONG pf = 0;
    UBYTE depth = 0;
    if (!gfx_mode_get_by_id(displayID, NULL, NULL, NULL, &depth, NULL, &pf, NULL, NULL))
        return FALSE;
    return ((pf & DIPF_IS_FOREIGN) != 0 || (displayID & 0xF0000000U) == 0x50000000U);
}

ULONG CGX_GetCyberIDAttr(ULONG attr, ULONG displayID) {
    rtg_seed_picasso_modes();
    UWORD w = 0, h = 0;
    UBYTE d = 0, pf = 0;
    if (!gfx_mode_get_by_id(displayID, NULL, &w, &h, &d, &pf, NULL, NULL, NULL))
        return 0;
    RGBFTYPE rfmt = (RGBFTYPE)(pf ? pf : RGBFB_A8R8G8B8);
    switch (attr) {
        case CYBRIDATTR_PIXFMT: return rtg_rgbfb_to_pixfmt(rfmt);
        case CYBRIDATTR_WIDTH:  return (ULONG)w;
        case CYBRIDATTR_HEIGHT: return (ULONG)h;
        case CYBRIDATTR_DEPTH:  return (ULONG)d;
        case CYBRIDATTR_BPPIX:  return (ULONG)rtg_rgbfb_bpp(rfmt);
        default: return 0;
    }
}

ULONG CGX_GetCyberMapAttr(struct BitMap *bm, ULONG attr) {
    if (!bm) return 0;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    RGBFTYPE fmt = m ? (RGBFTYPE)m->rgb_fmt : RGBFB_A8R8G8B8;
    UBYTE bpp = m ? m->bpp : 4;
    ULONG bpr = m ? m->bytes_per_row : (bm->bm_Stride * 4U);
    ULONG w = bm->bm_Width ? bm->bm_Width : (ULONG)(bm->BytesPerRow / (bpp ? bpp : 1));
    ULONG h = bm->bm_Height ? bm->bm_Height : (ULONG)bm->Rows;
    switch (attr) {
        case CYBRMATTR_XMOD:        return bpr;
        case CYBRMATTR_BPPIX:       return (ULONG)bpp;
        case CYBRMATTR_DISPADR:     return (ULONG)(uintptr_t)(m && m->native_buf ? (APTR)m->native_buf : (APTR)bm->bm_ARGB);
        case CYBRMATTR_PIXFMT:      return rtg_rgbfb_to_pixfmt(fmt);
        case CYBRMATTR_WIDTH:       return w;
        case CYBRMATTR_HEIGHT:      return h;
        case CYBRMATTR_DEPTH:       return (ULONG)rtg_rgbfb_bits(fmt);
        case CYBRMATTR_ISCYBERGFX:  return (bm->bm_ARGB || m) ? 1UL : 0UL;
        case CYBRMATTR_ISLINEARMEM: return (bm->bm_ARGB || m) ? 1UL : 0UL;
        default: return 0;
    }
}

ULONG CGX_BestCModeIDTagList(const struct TagItem *tags) {
    rtg_seed_picasso_modes();
    ULONG want_w = 1024, want_h = 768, want_d = 32, mon_id = 0;
    const char *board = NULL;
    if (tags) {
        struct TagItem *p = (struct TagItem *)tags, *ti;
        while ((ti = NextTagItem(&p)) != NULL) {
            switch (ti->ti_Tag) {
                case CYBRBIDTG_NominalWidth:  want_w = (ULONG)ti->ti_Data; break;
                case CYBRBIDTG_NominalHeight: want_h = (ULONG)ti->ti_Data; break;
                case CYBRBIDTG_Depth:         want_d = (ULONG)ti->ti_Data; break;
                case CYBRBIDTG_MonitorID:     mon_id = (ULONG)ti->ti_Data; break;
                case CYBRBIDTG_BoardName:     board = (const char *)(uintptr_t)ti->ti_Data; break;
                default: break;
            }
        }
    }
    ULONG best_id = INVALID_ID, best_score = 0xFFFFFFFFUL;
    int cnt = gfx_mode_count();
    for (int i = 0; i < cnt; i++) {
        ULONG id = 0, pf = 0;
        UWORD w = 0, h = 0;
        UBYTE d = 0;
        char mn[32];
        if (!gfx_mode_get_by_index(i, &id, NULL, &w, &h, &d, NULL, &pf, NULL, mn)) continue;
        if (!((pf & DIPF_IS_FOREIGN) || (id & 0xF0000000U) == 0x50000000U)) continue;
        if (board && board[0] && wb_stricmp(mn, board) != 0) continue;
        if (mon_id && (id & 0xFFFFF000U) != (mon_id & 0xFFFFF000U)) continue;
        ULONG dw = (w > want_w) ? (w - want_w) : (want_w - w);
        ULONG dh = (h > want_h) ? (h - want_h) : (want_h - h);
        ULONG dd = (d > want_d) ? (d - want_d) : (want_d - d);
        ULONG score = (dw + dh) * 4U + dd * 16U;
        if (score < best_score) { best_score = score; best_id = id; }
    }
    return (best_id != INVALID_ID) ? best_id : RTG_DEFAULT_MODE_ID;
}

ULONG CGX_CModeRequestTagList(APTR requester, const struct TagItem *tags) {
    (void)requester;
    return CGX_BestCModeIDTagList(tags);
}

struct List *CGX_AllocCModeListTagList(const struct TagItem *tags) {
    rtg_seed_picasso_modes();
    (void)tags;
    struct List *lst = (struct List *)wb_zalloc(sizeof(struct List));
    if (!lst) return NULL;
    lst->lh_Head = (struct Node *)&lst->lh_Tail;
    lst->lh_Tail = NULL;
    lst->lh_TailPred = (struct Node *)&lst->lh_Head;
    lst->lh_Type = 0;
    int cnt = gfx_mode_count();
    for (int i = 0; i < cnt; i++) {
        ULONG id = 0, pf = 0;
        UWORD w = 0, h = 0;
        UBYTE d = 0;
        char name[DISPLAYNAMELEN];
        if (!gfx_mode_get_by_index(i, &id, name, &w, &h, &d, NULL, &pf, NULL, NULL)) continue;
        if (!((pf & DIPF_IS_FOREIGN) || (id & 0xF0000000U) == 0x50000000U)) continue;
        struct CyberModeNode *mn = (struct CyberModeNode *)wb_zalloc(sizeof(struct CyberModeNode));
        if (!mn) break;
        wb_strncpy(mn->ModeText, name, DISPLAYNAMELEN - 1);
        mn->Node.ln_Name = mn->ModeText;
        mn->DisplayID = id;
        mn->Width = w;
        mn->Height = h;
        mn->Depth = d;
        /* Append tail */
        struct Node *pred = lst->lh_TailPred;
        mn->Node.ln_Succ = (struct Node *)&lst->lh_Tail;
        mn->Node.ln_Pred = pred;
        pred->ln_Succ = &mn->Node;
        lst->lh_TailPred = &mn->Node;
    }
    return lst;
}

void CGX_FreeCModeList(struct List *list) {
    if (!list) return;
    struct Node *n = list->lh_Head;
    while (n && n->ln_Succ) {
        struct Node *nx = n->ln_Succ;
        wb_free(n);
        n = nx;
    }
    wb_free(list);
}

ULONG CGX_ReadRGBPixel(struct RastPort *rp, UWORD x, UWORD y) {
    LONG ox = 0, oy = 0;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, NULL, NULL);
    if (!bm) return 0;
    return rtg_get_px(bm, ox + (LONG)x, oy + (LONG)y) & 0x00FFFFFFU;
}

LONG CGX_WriteRGBPixel(struct RastPort *rp, UWORD x, UWORD y, ULONG argb) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!bm) return -1;
    rtg_put_px(bm, layer, ox + (LONG)x, oy + (LONG)y, argb);
    rtg_notify_bm_dirty(bm, ox + (LONG)x, oy + (LONG)y, 1, 1);
    return 0;
}

static ULONG rtg_decode_rectfmt(const UBYTE *p, UBYTE fmt) {
    switch (fmt) {
        case RECTFMT_RGB:   return 0xFF000000U | ((ULONG)p[0] << 16) | ((ULONG)p[1] << 8) | p[2];
        case RECTFMT_RGBA:  return 0xFF000000U | ((ULONG)p[0] << 16) | ((ULONG)p[1] << 8) | p[2];
        case RECTFMT_ARGB:  return ((ULONG)p[0] << 24) | ((ULONG)p[1] << 16) | ((ULONG)p[2] << 8) | p[3];
        case RECTFMT_LUT8:  return rtg_clut_pen_to_argb(p[0], NULL);
        case RECTFMT_GREY8: return 0xFF000000U | ((ULONG)p[0] << 16) | ((ULONG)p[0] << 8) | p[0];
        default:            return 0xFF000000U | ((ULONG)p[0] << 16) | ((ULONG)p[1] << 8) | p[2];
    }
}

static void rtg_encode_rectfmt(UBYTE *p, UBYTE fmt, ULONG argb) {
    UBYTE r = (UBYTE)((argb >> 16) & 0xFFU), g = (UBYTE)((argb >> 8) & 0xFFU), b = (UBYTE)(argb & 0xFFU);
    switch (fmt) {
        case RECTFMT_RGB:   p[0] = r; p[1] = g; p[2] = b; break;
        case RECTFMT_RGBA:  p[0] = r; p[1] = g; p[2] = b; p[3] = 0xFF; break;
        case RECTFMT_ARGB:  p[0] = 0xFF; p[1] = r; p[2] = g; p[3] = b; break;
        case RECTFMT_LUT8:  p[0] = rtg_argb_to_clut(argb, NULL); break;
        case RECTFMT_GREY8: p[0] = (UBYTE)((r * 77U + g * 150U + b * 29U) >> 8); break;
        default:            p[0] = 0xFF; p[1] = r; p[2] = g; p[3] = b; break;
    }
}

static UBYTE rtg_rectfmt_bpp(UBYTE fmt) {
    if (fmt == RECTFMT_RGB) return 3;
    if (fmt == RECTFMT_LUT8 || fmt == RECTFMT_GREY8) return 1;
    return 4;
}

ULONG CGX_WritePixelArray(APTR srcRect, UWORD srcX, UWORD srcY, UWORD srcMod,
                          struct RastPort *rp, UWORD destX, UWORD destY,
                          UWORD sizeX, UWORD sizeY, UBYTE srcFormat) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!srcRect || !bm || !bm->bm_ARGB || sizeX == 0 || sizeY == 0) return 0;
    UBYTE bpp = rtg_rectfmt_bpp(srcFormat);
    const UBYTE *base = (const UBYTE *)srcRect;
    for (UWORD y = 0; y < sizeY; y++) {
        const UBYTE *sr = base + (ULONG)(srcY + y) * srcMod + (ULONG)srcX * bpp;
        for (UWORD x = 0; x < sizeX; x++) {
            ULONG argb = rtg_decode_rectfmt(sr + (ULONG)x * bpp, srcFormat);
            rtg_put_px(bm, layer, ox + (LONG)(destX + x), oy + (LONG)(destY + y), argb);
        }
    }
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, sizeX, sizeY);
    return (ULONG)sizeX * (ULONG)sizeY;
}

ULONG CGX_ReadPixelArray(APTR destRect, UWORD destX, UWORD destY, UWORD destMod,
                         struct RastPort *rp, UWORD srcX, UWORD srcY,
                         UWORD sizeX, UWORD sizeY, UBYTE destFormat) {
    LONG ox = 0, oy = 0;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, NULL, NULL);
    if (!destRect || !bm || (!bm->bm_ARGB && !bm->Planes[0]) || sizeX == 0 || sizeY == 0) return 0;
    UBYTE bpp = rtg_rectfmt_bpp(destFormat);
    UBYTE *base = (UBYTE *)destRect;
    for (UWORD y = 0; y < sizeY; y++) {
        UBYTE *dr = base + (ULONG)(destY + y) * destMod + (ULONG)destX * bpp;
        for (UWORD x = 0; x < sizeX; x++) {
            ULONG argb = rtg_get_px(bm, ox + (LONG)(srcX + x), oy + (LONG)(srcY + y));
            rtg_encode_rectfmt(dr + (ULONG)x * bpp, destFormat, argb);
        }
    }
    return (ULONG)sizeX * (ULONG)sizeY;
}

LONG CGX_ScalePixelArray(APTR srcRect, UWORD srcW, UWORD srcH, UWORD srcMod,
                         struct RastPort *rp, UWORD destX, UWORD destY,
                         UWORD destW, UWORD destH, UBYTE srcFormat) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!srcRect || !bm || !bm->bm_ARGB || !srcW || !srcH || !destW || !destH) return -1;
    UBYTE bpp = rtg_rectfmt_bpp(srcFormat);
    const UBYTE *base = (const UBYTE *)srcRect;
    for (UWORD dy = 0; dy < destH; dy++) {
        ULONG sy = ((ULONG)dy * (ULONG)srcH) / (ULONG)destH;
        if (sy >= srcH) sy = srcH - 1;
        const UBYTE *sr = base + sy * srcMod;
        for (UWORD dx = 0; dx < destW; dx++) {
            ULONG sx = ((ULONG)dx * (ULONG)srcW) / (ULONG)destW;
            if (sx >= srcW) sx = srcW - 1;
            ULONG argb = rtg_decode_rectfmt(sr + sx * bpp, srcFormat);
            rtg_put_px(bm, layer, ox + (LONG)(destX + dx), oy + (LONG)(destY + dy), argb);
        }
    }
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, destW, destH);
    return 0;
}

ULONG CGX_MovePixelArray(UWORD srcX, UWORD srcY, struct RastPort *rp,
                         UWORD destX, UWORD destY, UWORD sizeX, UWORD sizeY) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!bm || !bm->bm_ARGB || !sizeX || !sizeY) return 0;
    ULONG *tmp = (ULONG *)wb_malloc((size_t)sizeX * (size_t)sizeY * 4U);
    if (!tmp) return 0;
    for (UWORD y = 0; y < sizeY; y++) {
        for (UWORD x = 0; x < sizeX; x++) {
            tmp[(ULONG)y * sizeX + x] = rtg_get_px(bm, ox + (LONG)(srcX + x), oy + (LONG)(srcY + y));
        }
    }
    for (UWORD y = 0; y < sizeY; y++) {
        for (UWORD x = 0; x < sizeX; x++) {
            rtg_put_px(bm, layer, ox + (LONG)(destX + x), oy + (LONG)(destY + y), tmp[(ULONG)y * sizeX + x]);
        }
    }
    wb_free(tmp);
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, sizeX, sizeY);
    return (ULONG)sizeX * (ULONG)sizeY;
}

ULONG CGX_InvertPixelArray(struct RastPort *rp, UWORD destX, UWORD destY,
                           UWORD sizeX, UWORD sizeY) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!bm || !bm->bm_ARGB || !sizeX || !sizeY) return 0;
    for (UWORD y = 0; y < sizeY; y++) {
        for (UWORD x = 0; x < sizeX; x++) {
            LONG px = ox + (LONG)(destX + x), py = oy + (LONG)(destY + y);
            ULONG c = rtg_get_px(bm, px, py);
            rtg_put_px(bm, layer, px, py, 0xFF000000U | ((~c) & 0x00FFFFFFU));
        }
    }
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, sizeX, sizeY);
    return (ULONG)sizeX * (ULONG)sizeY;
}

ULONG CGX_FillPixelArray(struct RastPort *rp, UWORD destX, UWORD destY,
                         UWORD sizeX, UWORD sizeY, ULONG argb) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!bm || !bm->bm_ARGB || !sizeX || !sizeY) return 0;
    ULONG col = argb | 0xFF000000U;
    if (rp && rp->BitMap == bm && bm->bm_ARGB) {
        gfx_fill_rect_argb(rp, (LONG)destX, (LONG)destY, (LONG)sizeX, (LONG)sizeY, col);
        return (ULONG)sizeX * (ULONG)sizeY;
    }
    for (UWORD y = 0; y < sizeY; y++) {
        for (UWORD x = 0; x < sizeX; x++) {
            rtg_put_px(bm, layer, ox + (LONG)(destX + x), oy + (LONG)(destY + y), col);
        }
    }
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, sizeX, sizeY);
    return (ULONG)sizeX * (ULONG)sizeY;
}

void CGX_DoCDrawMethodTagList(struct Hook *hook, struct RastPort *rp, const struct TagItem *tags) {
    (void)tags;
    if (!hook || !rp) return;
    LONG ox = 0, oy = 0;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, NULL, NULL);
    if (!bm || !bm->bm_ARGB) return;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    struct CDrawMsg cdm;
    wb_memset(&cdm, 0, sizeof(cdm));
    cdm.cdm_MemPtr = (m && m->native_buf) ? (APTR)m->native_buf : (APTR)bm->bm_ARGB;
    cdm.cdm_offx = (ULONG)ox;
    cdm.cdm_offy = (ULONG)oy;
    cdm.cdm_xsize = bm->bm_Width;
    cdm.cdm_ysize = bm->bm_Height;
    cdm.cdm_BytesPerRow = (UWORD)(m ? m->bytes_per_row : bm->bm_Stride * 4U);
    cdm.cdm_BytesPerPix = (UWORD)(m ? m->bpp : 4);
    cdm.cdm_ColorModel = (UWORD)rtg_rgbfb_to_pixfmt(m ? (RGBFTYPE)m->rgb_fmt : RGBFB_A8R8G8B8);
    (void)CallHookPkt(hook, (APTR)rp, (APTR)&cdm);
    if (m && m->rgb_fmt != RGBFB_A8R8G8B8) rtg_sync_native_to_argb(m);
    rtg_notify_bm_dirty(bm, 0, 0, (LONG)bm->bm_Width, (LONG)bm->bm_Height);
}

void CGX_CVideoCtrlTagList(struct ViewPort *vp, const struct TagItem *tags) {
    rtg_ensure_tables();
    ULONG dpms = DPMS_ON;
    if (tags) {
        struct TagItem *p = (struct TagItem *)tags, *ti;
        while ((ti = NextTagItem(&p)) != NULL) {
            if (ti->ti_Tag == SETVC_DPMSLevel) dpms = (ULONG)ti->ti_Data;
        }
    }
    if (vp && g_p96_scrs) {
        for (int i = 0; i < RTG_MAX_SCREENS; i++) {
            if (g_p96_scrs[i].active && (struct ViewPort *)(g_p96_scrs[i].ndk_raw + 44) == vp) {
                g_p96_scrs[i].dpms_level = dpms;
            }
        }
    }
}

APTR CGX_LockBitMapTagList(APTR bm_ptr, const struct TagItem *tags) {
    struct BitMap *bm = (struct BitMap *)bm_ptr;
    if (!bm || !bm->bm_ARGB) return NULL;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    if (!m) m = rtg_register_meta(bm, RGBFB_A8R8G8B8, FALSE, FALSE);
    int slot = -1;
    for (int i = 0; i < 16; i++) {
        if (!g_rtg_locks[i].active) { slot = i; break; }
    }
    if (slot < 0) return NULL;
    RGBFTYPE fmt = m ? (RGBFTYPE)m->rgb_fmt : RGBFB_A8R8G8B8;
    UBYTE bpp = m ? m->bpp : 4;
    ULONG bpr = (m && m->native_buf) ? m->bytes_per_row : (bm->bm_Stride * 4U);
    UBYTE *base = (m && m->native_buf) ? m->native_buf : (UBYTE *)bm->bm_ARGB;
    if (m && m->rgb_fmt != RGBFB_A8R8G8B8 && m->native_buf) rtg_sync_argb_to_native(m);
    if (m) m->lock_cnt++;
    g_rtg_locks[slot].bm = bm;
    g_rtg_locks[slot].meta = m;
    g_rtg_locks[slot].base_addr = base;
    g_rtg_locks[slot].bytes_per_row = bpr;
    g_rtg_locks[slot].rgb_fmt = (ULONG)fmt;
    g_rtg_locks[slot].active = TRUE;

    if (tags) {
        struct TagItem *p = (struct TagItem *)tags, *ti;
        while ((ti = NextTagItem(&p)) != NULL) {
            ULONG *dst = (ULONG *)(uintptr_t)ti->ti_Data;
            if (!dst) continue;
            switch (ti->ti_Tag) {
                case LBMI_WIDTH:       *dst = bm->bm_Width; break;
                case LBMI_HEIGHT:      *dst = bm->bm_Height; break;
                case LBMI_DEPTH:       *dst = (ULONG)rtg_rgbfb_bits(fmt); break;
                case LBMI_PIXFMT:      *dst = rtg_rgbfb_to_pixfmt(fmt); break;
                case LBMI_BYTESPERPIX: *dst = (ULONG)bpp; break;
                case LBMI_BYTESPERROW: *dst = bpr; break;
                case LBMI_BASEADDRESS: *dst = (ULONG)(uintptr_t)base; break;
                default: break;
            }
        }
    }
    return &g_rtg_locks[slot];
}

void CGX_UnLockBitMap(APTR handle) {
    CGX_UnLockBitMapTagList(handle, NULL);
}

void CGX_UnLockBitMapTagList(APTR handle, const struct TagItem *tags) {
    (void)tags;
    rtg_lock_handle_t *lh = (rtg_lock_handle_t *)handle;
    if (!lh || !lh->active) return;
    struct BitMap *bm = lh->bm;
    rtg_bm_meta_t *m = lh->meta;
    if (m && m->lock_cnt > 0) m->lock_cnt--;
    if (m && m->rgb_fmt != RGBFB_A8R8G8B8 && m->native_buf) rtg_sync_native_to_argb(m);
    lh->active = FALSE;
    rtg_notify_bm_dirty(bm, 0, 0, (LONG)bm->bm_Width, (LONG)bm->bm_Height);
}

ULONG CGX_ExtractColor(struct RastPort *rp, struct BitMap *bm, ULONG color,
                       ULONG srcX, ULONG srcY, ULONG width, ULONG height) {
    (void)rp;
    if (!bm || !bm->bm_ARGB) return 0;
    ULONG target = color & 0x00FFFFFFU;
    ULONG hits = 0;
    for (ULONG y = 0; y < height && srcY + y < bm->bm_Height; y++) {
        for (ULONG x = 0; x < width && srcX + x < bm->bm_Width; x++) {
            if ((bm->bm_ARGB[(srcY + y) * bm->bm_Stride + (srcX + x)] & 0x00FFFFFFU) == target) hits++;
        }
    }
    return hits;
}

ULONG CGX_WriteLUTPixelArray(APTR srcRect, UWORD srcX, UWORD srcY, UWORD srcMod,
                             struct RastPort *rp, APTR colorTab,
                             UWORD destX, UWORD destY, UWORD sizeX, UWORD sizeY,
                             UBYTE ctFormat) {
    (void)ctFormat;
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!srcRect || !colorTab || !bm || !bm->bm_ARGB || !sizeX || !sizeY) return 0;
    const UBYTE *src = (const UBYTE *)srcRect;
    const ULONG *tab = (const ULONG *)colorTab;
    for (UWORD y = 0; y < sizeY; y++) {
        const UBYTE *sr = src + (ULONG)(srcY + y) * srcMod + srcX;
        for (UWORD x = 0; x < sizeX; x++) {
            ULONG argb = tab[sr[x]] | 0xFF000000U;
            rtg_put_px(bm, layer, ox + (LONG)(destX + x), oy + (LONG)(destY + y), argb);
        }
    }
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, sizeX, sizeY);
    return (ULONG)sizeX * (ULONG)sizeY;
}

/* ==================== Picasso96API v2.40 (28 Functions) ==================== */
struct BitMap *P96_AllocBitMap(ULONG sizeX, ULONG sizeY, ULONG depth, ULONG flags,
                               struct BitMap *friend_bm, RGBFTYPE rgbFormat) {
    (void)friend_bm;
    if (sizeX == 0 || sizeY == 0 || sizeX > 4096 || sizeY > 4096) return NULL;
    RGBFTYPE fmt = (rgbFormat > RGBFB_NONE && rgbFormat < RGBFB_MaxFormats) ? rgbFormat : RGBFB_A8R8G8B8;
    struct BitMap *bm = (struct BitMap *)wb_zalloc(sizeof(struct BitMap));
    if (!bm) return NULL;
    UBYTE bpp = rtg_rgbfb_bpp(fmt);
    bm->bm_Width = sizeX;
    bm->bm_Height = sizeY;
    bm->bm_Stride = sizeX;
    bm->Rows = (UWORD)sizeY;
    bm->BytesPerRow = (UWORD)(sizeX * (ULONG)bpp);
    bm->Depth = (UBYTE)(depth ? depth : rtg_rgbfb_bits(fmt));
    bm->Flags = (UBYTE)((flags & 0xFFU) | BMF_RTG_ARGB32);
    bm->bm_ARGB = (ULONG *)wb_zalloc((size_t)sizeX * (size_t)sizeY * 4U);
    if (!bm->bm_ARGB) { wb_free(bm); return NULL; }
    bm->bm_OwnsARGB = TRUE;
    rtg_bm_meta_t *m = rtg_register_meta(bm, fmt, TRUE, (fmt != RGBFB_A8R8G8B8));
    if (m && m->native_buf) bm->Planes[0] = m->native_buf;
    else bm->Planes[0] = (UBYTE *)bm->bm_ARGB;
    return bm;
}

void P96_FreeBitMap(struct BitMap *bm) {
    if (!bm) return;
    rtg_unregister_meta(bm);
    FreeBitMap(bm);
}

ULONG P96_GetBitMapAttr(struct BitMap *bm, ULONG attr) {
    if (!bm) return 0;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    RGBFTYPE fmt = m ? (RGBFTYPE)m->rgb_fmt : RGBFB_A8R8G8B8;
    UBYTE bpp = m ? m->bpp : 4;
    ULONG bpr = m ? m->bytes_per_row : (bm->bm_Stride * 4U);
    UBYTE *mem = (m && m->native_buf) ? m->native_buf : (UBYTE *)bm->bm_ARGB;
    switch (attr) {
        case P96BMA_WIDTH:           return bm->bm_Width;
        case P96BMA_HEIGHT:          return bm->bm_Height;
        case P96BMA_DEPTH:           return (ULONG)rtg_rgbfb_bits(fmt);
        case P96BMA_MEMORY:          return (ULONG)(uintptr_t)mem;
        case P96BMA_BYTESPERROW:     return bpr;
        case P96BMA_BYTESPERPIXEL:   return (ULONG)bpp;
        case P96BMA_BITSPERPIXEL:    return (ULONG)(bpp * 8U);
        case P96BMA_RGBFORMAT:       return (ULONG)fmt;
        case P96BMA_ISP96:           return m ? 1UL : (bm->bm_ARGB ? 1UL : 0UL);
        case P96BMA_ISONBOARD:       return 1UL;
        case P96BMA_BOARDMEMBASE:    return PICASSOIV_VRAM_BASE;
        case P96BMA_BOARDIOBASE:     return PICASSOIV_VRAM_BASE + 0x00E00000UL;
        case P96BMA_BOARDMEMIOBASE:  return PICASSOIV_VRAM_BASE + 0x00E00000UL;
        default: return 0;
    }
}

LONG P96_LockBitMap(struct BitMap *bm, UBYTE *buf, ULONG size) {
    if (!bm || !bm->bm_ARGB) return 0;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    if (!m) m = rtg_register_meta(bm, RGBFB_A8R8G8B8, TRUE, FALSE);
    if (m && m->rgb_fmt != RGBFB_A8R8G8B8 && m->native_buf) rtg_sync_argb_to_native(m);
    if (m) m->lock_cnt++;
    if (buf && size >= 8) {
        struct RenderInfo ri;
        wb_memset(&ri, 0, sizeof(ri));
        ri.Memory = (m && m->native_buf) ? (APTR)m->native_buf : (APTR)bm->bm_ARGB;
        ri.BytesPerRow = (WORD)(m ? m->bytes_per_row : bm->bm_Stride * 4U);
        ri.RGBFormat = m ? (RGBFTYPE)m->rgb_fmt : RGBFB_A8R8G8B8;
        ULONG cp = size < (ULONG)sizeof(ri) ? size : (ULONG)sizeof(ri);
        wb_memcpy(buf, &ri, cp);
    }
    return 1;
}

void P96_UnlockBitMap(struct BitMap *bm, LONG lock) {
    (void)lock;
    if (!bm) return;
    rtg_bm_meta_t *m = rtg_find_meta(bm);
    if (m && m->lock_cnt > 0) m->lock_cnt--;
    if (m && m->rgb_fmt != RGBFB_A8R8G8B8 && m->native_buf) rtg_sync_native_to_argb(m);
    rtg_notify_bm_dirty(bm, 0, 0, (LONG)bm->bm_Width, (LONG)bm->bm_Height);
}

ULONG P96_BestModeIDTagList(const struct TagItem *tags) {
    rtg_seed_picasso_modes();
    ULONG want_w = 1024, want_h = 768, want_d = 32;
    ULONG allowed = 0xFFFFFFFFUL, forbidden = 0;
    if (tags) {
        struct TagItem *p = (struct TagItem *)tags, *ti;
        while ((ti = NextTagItem(&p)) != NULL) {
            switch (ti->ti_Tag) {
                case P96BIDTAG_NominalWidth:     want_w = (ULONG)ti->ti_Data; break;
                case P96BIDTAG_NominalHeight:    want_h = (ULONG)ti->ti_Data; break;
                case P96BIDTAG_Depth:            want_d = (ULONG)ti->ti_Data; break;
                case P96BIDTAG_FormatsAllowed:   allowed = (ULONG)ti->ti_Data; break;
                case P96BIDTAG_FormatsForbidden: forbidden = (ULONG)ti->ti_Data; break;
                default: break;
            }
        }
    }
    ULONG best_id = INVALID_ID, best_score = 0xFFFFFFFFUL;
    int cnt = gfx_mode_count();
    for (int i = 0; i < cnt; i++) {
        ULONG id = 0, pf = 0;
        UWORD w = 0, h = 0;
        UBYTE d = 0, fmt = 0;
        if (!gfx_mode_get_by_index(i, &id, NULL, &w, &h, &d, &fmt, &pf, NULL, NULL)) continue;
        if (!((pf & DIPF_IS_FOREIGN) || (id & 0xF0000000U) == 0x50000000U)) continue;
        ULONG fbit = (1UL << (fmt ? fmt : RGBFB_A8R8G8B8));
        if (!(allowed & fbit) || (forbidden & fbit)) continue;
        ULONG dw = (w > want_w) ? (w - want_w) : (want_w - w);
        ULONG dh = (h > want_h) ? (h - want_h) : (want_h - h);
        ULONG dd = (d > want_d) ? (d - want_d) : (want_d - d);
        ULONG score = (dw + dh) * 4U + dd * 16U;
        if (score < best_score) { best_score = score; best_id = id; }
    }
    return (best_id != INVALID_ID) ? best_id : 0x50021303UL;
}

ULONG P96_RequestModeIDTagList(const struct TagItem *tags) {
    return P96_BestModeIDTagList(tags);
}

struct List *P96_AllocModeListTagList(const struct TagItem *tags) {
    rtg_seed_picasso_modes();
    (void)tags;
    struct List *lst = (struct List *)wb_zalloc(sizeof(struct List));
    if (!lst) return NULL;
    lst->lh_Head = (struct Node *)&lst->lh_Tail;
    lst->lh_Tail = NULL;
    lst->lh_TailPred = (struct Node *)&lst->lh_Head;
    int cnt = gfx_mode_count();
    for (int i = 0; i < cnt; i++) {
        ULONG id = 0, pf = 0;
        UWORD w = 0, h = 0;
        UBYTE d = 0;
        char name[DISPLAYNAMELEN];
        if (!gfx_mode_get_by_index(i, &id, name, &w, &h, &d, NULL, &pf, NULL, NULL)) continue;
        if (!((pf & DIPF_IS_FOREIGN) || (id & 0xF0000000U) == 0x50000000U)) continue;
        struct P96Mode *pm = (struct P96Mode *)wb_zalloc(sizeof(struct P96Mode));
        if (!pm) break;
        wb_strncpy(pm->Description, name, MODENAMELENGTH - 1);
        pm->Node.ln_Name = pm->Description;
        pm->Width = w;
        pm->Height = h;
        pm->Depth = d;
        pm->DisplayID = id;
        struct Node *pred = lst->lh_TailPred;
        pm->Node.ln_Succ = (struct Node *)&lst->lh_Tail;
        pm->Node.ln_Pred = pred;
        pred->ln_Succ = &pm->Node;
        lst->lh_TailPred = &pm->Node;
    }
    return lst;
}

void P96_FreeModeList(struct List *list) {
    CGX_FreeCModeList(list);
}

ULONG P96_GetModeIDAttr(ULONG displayID, ULONG attr) {
    rtg_seed_picasso_modes();
    UWORD w = 0, h = 0;
    UBYTE d = 0, fmt_b = 0;
    ULONG pf = 0;
    char mn[32];
    if (!gfx_mode_get_by_id(displayID, NULL, &w, &h, &d, &fmt_b, &pf, NULL, mn)) return 0;
    RGBFTYPE fmt = (RGBFTYPE)(fmt_b ? fmt_b : RGBFB_A8R8G8B8);
    UBYTE bpp = rtg_rgbfb_bpp(fmt);
    switch (attr) {
        case P96IDA_WIDTH:              return (ULONG)w;
        case P96IDA_HEIGHT:             return (ULONG)h;
        case P96IDA_DEPTH:              return (ULONG)d;
        case P96IDA_BYTESPERPIXEL:      return (ULONG)bpp;
        case P96IDA_BITSPERPIXEL:       return (ULONG)(bpp * 8U);
        case P96IDA_RGBFORMAT:          return (ULONG)fmt;
        case P96IDA_ISP96:              return ((pf & DIPF_IS_FOREIGN) || (displayID & 0xF0000000U) == 0x50000000U) ? 1UL : 0UL;
        case P96IDA_BOARDNUMBER:        return 0UL;
        case P96IDA_STDBYTESPERROW:     return (ULONG)w * (ULONG)bpp;
        case P96IDA_BOARDNAME:          return (ULONG)(uintptr_t)"PicassoIV";
        case P96IDA_COMPATIBLEFORMATS:  return (RGBFF_CLUT | RGBFF_HICOLOR | RGBFF_TRUECOLOR | RGBFF_TRUEALPHA | RGBFF_YUV422CGX);
        case P96IDA_VIDEOCOMPATIBLE:    return 1UL;
        case P96IDA_PABLOIVCOMPATIBLE:  return 1UL;
        case P96IDA_PALOMAIVCOMPATIBLE: return 1UL;
        default: return 0;
    }
}

APTR P96_OpenScreenTagList(const struct TagItem *tags) {
    rtg_ensure_tables();
    rtg_seed_picasso_modes();
#ifdef PFS3_FREESTANDING
    pv_w32(KPV_CHIPSET_BASE + KPV_CS_CTL, pv_r32(KPV_CHIPSET_BASE + KPV_CS_CTL) & ~1U);
#endif
    if (!g_p96_scrs) return NULL;
    int slot = -1;
    for (int i = 0; i < RTG_MAX_SCREENS; i++) {
        if (!g_p96_scrs[i].active) { slot = i; break; }
    }
    if (slot < 0) return NULL;
    ULONG mode_id = 0x50021303UL, w = 0, h = 0, d = 0, fmt = 0;
    const char *title = "Picasso96 Screen";
    if (tags) {
        struct TagItem *p = (struct TagItem *)tags, *ti;
        while ((ti = NextTagItem(&p)) != NULL) {
            switch (ti->ti_Tag) {
                case P96SA_DisplayID: mode_id = (ULONG)ti->ti_Data; break;
                case P96SA_Width:     w = (ULONG)ti->ti_Data; break;
                case P96SA_Height:    h = (ULONG)ti->ti_Data; break;
                case P96SA_Depth:     d = (ULONG)ti->ti_Data; break;
                case P96SA_RGBFormat: fmt = (ULONG)ti->ti_Data; break;
                case P96SA_Title:     if (ti->ti_Data) title = (const char *)(uintptr_t)ti->ti_Data; break;
                default: break;
            }
        }
    }
    UWORD mw = 640, mh = 480;
    UBYTE md = 32, mf = RGBFB_A8R8G8B8;
    gfx_mode_get_by_id(mode_id, NULL, &mw, &mh, &md, &mf, NULL, NULL, NULL);
    if (!w) w = mw;
    if (!h) h = mh;
    if (!d) d = md;
    if (!fmt) fmt = mf;
    struct BitMap *bm = P96_AllocBitMap(w, h, d, BMF_CLEAR | BMF_DISPLAYABLE, NULL, (RGBFTYPE)fmt);
    if (!bm) return NULL;

    p96_screen_rec_t *sr = &g_p96_scrs[slot];
    wb_memset(sr, 0, sizeof(*sr));
    sr->bm = bm;
    sr->mode_id = mode_id;
    sr->rgb_fmt = fmt;
    sr->dpms_level = DPMS_ON;
    sr->active = TRUE;

    /* Populate NDK 3.2 struct Screen byte offsets */
    rtg_wr_u16_nat(sr->ndk_raw + 12, (UWORD)w);
    rtg_wr_u16_nat(sr->ndk_raw + 14, (UWORD)h);
    rtg_wr_u32_nat(sr->ndk_raw + 22, (ULONG)(uintptr_t)title);
    rtg_wr_u32_nat(sr->ndk_raw + 26, (ULONG)(uintptr_t)title);
    sr->ndk_raw[30] = 20;
    rtg_wr_u32_nat(sr->ndk_raw + 44 + 4, (ULONG)(uintptr_t)gfx_get_global_colormap());
    rtg_wr_u16_nat(sr->ndk_raw + 44 + 24, (UWORD)w);
    rtg_wr_u16_nat(sr->ndk_raw + 44 + 26, (UWORD)h);
    /* RastPort at offset 84; RastPort.BitMap at offset 88 */
    rtg_wr_u32_nat(sr->ndk_raw + 88, (ULONG)(uintptr_t)bm);
    sr->ndk_raw[84 + 24] = 0xFF;
    sr->ndk_raw[84 + 25] = 1;
    sr->ndk_raw[84 + 28] = JAM1;
    /* BitMap header at offset 184 (40 bytes) */
    rtg_wr_u16_nat(sr->ndk_raw + 184, bm->BytesPerRow);
    rtg_wr_u16_nat(sr->ndk_raw + 186, bm->Rows);
    sr->ndk_raw[188] = bm->Flags;
    sr->ndk_raw[189] = bm->Depth;
    rtg_wr_u32_nat(sr->ndk_raw + 192, (ULONG)(uintptr_t)bm->Planes[0]);
    return sr->ndk_raw;
}

BOOL P96_CloseScreen(APTR scr) {
    if (!scr || !g_p96_scrs) return FALSE;
    for (int i = 0; i < RTG_MAX_SCREENS; i++) {
        if (g_p96_scrs[i].active && g_p96_scrs[i].ndk_raw == (UBYTE *)scr) {
            P96_FreeBitMap(g_p96_scrs[i].bm);
            g_p96_scrs[i].active = FALSE;
            g_p96_scrs[i].bm = NULL;
            return TRUE;
        }
    }
    return FALSE;
}

void P96_WritePixelArray(struct RenderInfo *ri, UWORD srcX, UWORD srcY,
                         struct RastPort *rp, UWORD destX, UWORD destY,
                         UWORD sizeX, UWORD sizeY) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!ri || !ri->Memory || !bm || !bm->bm_ARGB || !sizeX || !sizeY) return;
    UBYTE bpp = rtg_rgbfb_bpp(ri->RGBFormat);
    const UBYTE *base = (const UBYTE *)ri->Memory;
    ULONG bpr = (ULONG)(ri->BytesPerRow > 0 ? ri->BytesPerRow : (WORD)(sizeX * bpp));
    for (UWORD y = 0; y < sizeY; y++) {
        const UBYTE *sr = base + (ULONG)(srcY + y) * bpr;
        if (ri->RGBFormat == RGBFB_YUV422CGX || ri->RGBFormat == RGBFB_YUV422 || ri->RGBFormat == RGBFB_YUV422PC) {
            for (UWORD x = 0; x + 1 < sizeX; x += 2) {
                const UBYTE *sp = sr + (ULONG)(srcX + x) * 2U;
                int y0, y1, u, v;
                if (ri->RGBFormat == RGBFB_YUV422CGX) { y0 = sp[0]; v = sp[1]; y1 = sp[2]; u = sp[3]; }
                else if (ri->RGBFormat == RGBFB_YUV422) { y1 = sp[0]; u = sp[1]; y0 = sp[2]; v = sp[3]; }
                else { v = sp[0]; y0 = sp[1]; u = sp[2]; y1 = sp[3]; }
                rtg_put_px(bm, layer, ox + (LONG)(destX + x), oy + (LONG)(destY + y), rtg_yuv_to_argb(y0, u, v));
                rtg_put_px(bm, layer, ox + (LONG)(destX + x + 1), oy + (LONG)(destY + y), rtg_yuv_to_argb(y1, u, v));
            }
        } else {
            for (UWORD x = 0; x < sizeX; x++) {
                ULONG argb = rtg_decode_px(sr + (ULONG)(srcX + x) * bpp, ri->RGBFormat, NULL);
                rtg_put_px(bm, layer, ox + (LONG)(destX + x), oy + (LONG)(destY + y), argb);
            }
        }
    }
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, sizeX, sizeY);
}

void P96_ReadPixelArray(struct RenderInfo *ri, UWORD destX, UWORD destY,
                        struct RastPort *rp, UWORD srcX, UWORD srcY,
                        UWORD sizeX, UWORD sizeY) {
    LONG ox = 0, oy = 0;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, NULL, NULL);
    if (!ri || !ri->Memory || !bm || (!bm->bm_ARGB && !bm->Planes[0]) || !sizeX || !sizeY) return;
    UBYTE bpp = rtg_rgbfb_bpp(ri->RGBFormat);
    UBYTE *base = (UBYTE *)ri->Memory;
    ULONG bpr = (ULONG)(ri->BytesPerRow > 0 ? ri->BytesPerRow : (WORD)(sizeX * bpp));
    for (UWORD y = 0; y < sizeY; y++) {
        UBYTE *dr = base + (ULONG)(destY + y) * bpr;
        for (UWORD x = 0; x < sizeX; x++) {
            ULONG argb = rtg_get_px(bm, ox + (LONG)(srcX + x), oy + (LONG)(srcY + y));
            rtg_encode_px(dr + (ULONG)(destX + x) * bpp, ri->RGBFormat, argb, NULL);
        }
    }
}

ULONG P96_WritePixel(struct RastPort *rp, UWORD x, UWORD y, ULONG color) {
    return (ULONG)CGX_WriteRGBPixel(rp, x, y, color);
}

ULONG P96_ReadPixel(struct RastPort *rp, UWORD x, UWORD y) {
    return CGX_ReadRGBPixel(rp, x, y);
}

void P96_RectFill(struct RastPort *rp, UWORD minX, UWORD minY, UWORD maxX, UWORD maxY, ULONG argb) {
    if (maxX < minX || maxY < minY) return;
    (void)CGX_FillPixelArray(rp, minX, minY, (UWORD)(maxX - minX + 1), (UWORD)(maxY - minY + 1), argb);
}

void P96_WriteTrueColorData(struct TrueColorInfo *tci, UWORD srcX, UWORD srcY,
                            struct RastPort *rp, UWORD destX, UWORD destY,
                            UWORD sizeX, UWORD sizeY) {
    LONG ox = 0, oy = 0;
    struct Layer *layer = NULL;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, &layer, NULL);
    if (!tci || !tci->RedData || !tci->GreenData || !tci->BlueData || !bm || !bm->bm_ARGB) return;
    ULONG dist = tci->PixelDistance ? tci->PixelDistance : 1U;
    for (UWORD y = 0; y < sizeY; y++) {
        ULONG roff = (ULONG)(srcY + y) * tci->BytesPerRow + (ULONG)srcX * dist;
        for (UWORD x = 0; x < sizeX; x++) {
            ULONG off = roff + (ULONG)x * dist;
            ULONG argb = 0xFF000000U | ((ULONG)tci->RedData[off] << 16) |
                         ((ULONG)tci->GreenData[off] << 8) | (ULONG)tci->BlueData[off];
            rtg_put_px(bm, layer, ox + (LONG)(destX + x), oy + (LONG)(destY + y), argb);
        }
    }
    rtg_notify_bm_dirty(bm, ox + (LONG)destX, oy + (LONG)destY, sizeX, sizeY);
}

void P96_ReadTrueColorData(struct TrueColorInfo *tci, UWORD destX, UWORD destY,
                           struct RastPort *rp, UWORD srcX, UWORD srcY,
                           UWORD sizeX, UWORD sizeY) {
    LONG ox = 0, oy = 0;
    struct BitMap *bm = rtg_resolve_rp(rp, &ox, &oy, NULL, NULL);
    if (!tci || !tci->RedData || !tci->GreenData || !tci->BlueData || !bm || !bm->bm_ARGB) return;
    ULONG dist = tci->PixelDistance ? tci->PixelDistance : 1U;
    for (UWORD y = 0; y < sizeY; y++) {
        ULONG roff = (ULONG)(destY + y) * tci->BytesPerRow + (ULONG)destX * dist;
        for (UWORD x = 0; x < sizeX; x++) {
            ULONG argb = rtg_get_px(bm, ox + (LONG)(srcX + x), oy + (LONG)(srcY + y));
            ULONG off = roff + (ULONG)x * dist;
            tci->RedData[off]   = (UBYTE)((argb >> 16) & 0xFFU);
            tci->GreenData[off] = (UBYTE)((argb >> 8) & 0xFFU);
            tci->BlueData[off]  = (UBYTE)(argb & 0xFFU);
        }
    }
}

#ifdef PFS3_FREESTANDING
static void p96_pip_win_redraw(struct Window *w, struct RastPort *rp) {
    p96_pip_rec_t *pip = (p96_pip_rec_t *)w->UserData;
    if (!pip || !pip->src_bm || !pip->src_bm->bm_ARGB) return;
    LONG iw = w->Width - w->BorderLeft - w->BorderRight;
    LONG ih = w->Height - w->BorderTop - w->BorderBottom;
    if (iw <= 0 || ih <= 0) return;
    gfx_fill_rect_argb(rp, 0, 0, iw, ih, 0xFF101824U);
    if (pip->brightness == 0) {
        gfx_blit_argb_scaled(rp, 0, 0, iw, ih, pip->src_bm->bm_ARGB, (LONG)pip->src_w, (LONG)pip->src_h);
    } else {
        ULONG *tmp = (ULONG *)wb_malloc((size_t)pip->src_w * (size_t)pip->src_h * 4U);
        if (!tmp) return;
        for (ULONG i = 0; i < pip->src_w * pip->src_h; i++) {
            ULONG c = pip->src_bm->bm_ARGB[i];
            int r = rtg_clamp8((int)((c >> 16) & 0xFFU) + (int)(pip->brightness >> 1));
            int g = rtg_clamp8((int)((c >> 8) & 0xFFU) + (int)(pip->brightness >> 1));
            int b = rtg_clamp8((int)(c & 0xFFU) + (int)(pip->brightness >> 1));
            tmp[i] = 0xFF000000U | ((ULONG)r << 16) | ((ULONG)g << 8) | (ULONG)b;
        }
        gfx_blit_argb_scaled(rp, 0, 0, iw, ih, tmp, (LONG)pip->src_w, (LONG)pip->src_h);
        wb_free(tmp);
    }
}

static void p96_pip_win_close(struct Window *w) {
    p96_pip_rec_t *pip = (p96_pip_rec_t *)w->UserData;
    w->UserData = NULL;
    CloseWindow(w);
    if (pip) {
        pip->wb_win = NULL;
        (void)P96_PIP_Close(pip->ndk_raw);
    }
}
#endif

APTR P96_PIP_OpenTagList(const struct TagItem *tags) {
    rtg_ensure_tables();
    if (!g_p96_pips) return NULL;
    int slot = -1;
    for (int i = 0; i < RTG_MAX_PIPS; i++) {
        if (!g_p96_pips[i].active) { slot = i; break; }
    }
    if (slot < 0) return NULL;
    p96_pip_rec_t *pip = &g_p96_pips[slot];
    wb_memset(pip, 0, sizeof(*pip));
    pip->src_fmt = RGBFB_A8R8G8B8;
    pip->src_w = 160;
    pip->src_h = 120;
    pip->left = 72;
    pip->top = 420;
    pip->width = 240;
    pip->height = 170;
    pip->pip_type = PIPT_MemoryWindow;
    LONG *err_ptr = NULL;
    const char *title = "Picasso96 PIP Overlay";
    if (tags) {
        struct TagItem *p = (struct TagItem *)tags, *ti;
        while ((ti = NextTagItem(&p)) != NULL) {
            switch (ti->ti_Tag) {
                case P96PIP_SourceFormat: pip->src_fmt = (ULONG)ti->ti_Data; break;
                case P96PIP_SourceWidth:  pip->src_w = (ULONG)ti->ti_Data; break;
                case P96PIP_SourceHeight: pip->src_h = (ULONG)ti->ti_Data; break;
                case P96PIP_Type:         pip->pip_type = (ULONG)ti->ti_Data; break;
                case P96PIP_Brightness:   pip->brightness = (LONG)ti->ti_Data; break;
                case P96PIP_Left:         pip->left = (LONG)ti->ti_Data; break;
                case P96PIP_Top:          pip->top = (LONG)ti->ti_Data; break;
                case P96PIP_Width:        pip->width = (LONG)ti->ti_Data; break;
                case P96PIP_Height:       pip->height = (LONG)ti->ti_Data; break;
                case P96PIP_Relativity:   pip->relativity = (ULONG)ti->ti_Data; break;
                case P96PIP_ErrorCode:    err_ptr = (LONG *)(uintptr_t)ti->ti_Data; break;
                case 0x8006300BULL: /* WA_Title */
                    if (ti->ti_Data) title = (const char *)(uintptr_t)ti->ti_Data;
                    break;
                default: break;
            }
        }
    }
    if (pip->src_w == 0 || pip->src_h == 0 || pip->src_w > 1920 || pip->src_h > 1080) {
        if (err_ptr) *err_ptr = PIPERR_BADDIMENSIONS;
        return NULL;
    }
    pip->src_bm = P96_AllocBitMap(pip->src_w, pip->src_h, rtg_rgbfb_bits((RGBFTYPE)pip->src_fmt),
                                  BMF_CLEAR, NULL, (RGBFTYPE)pip->src_fmt);
    if (!pip->src_bm) {
        if (err_ptr) *err_ptr = PIPERR_NOMEMORY;
        return NULL;
    }
    rtg_bm_meta_t *m = rtg_find_meta(pip->src_bm);
    if (m) m->pip_rec = pip;
    for (int i = 0; i < 256; i++) pip->clut[i] = 0xFF000000U | ((ULONG)i << 16) | ((ULONG)i << 8) | (ULONG)i;
    wb_memset(&pip->src_rp, 0, sizeof(pip->src_rp));
    pip->src_rp.BitMap = pip->src_bm;
    pip->src_rp.ColorMap = gfx_get_global_colormap();
    pip->src_rp.FgPen = 1;
    pip->src_rp.DrawMode = JAM1;
    pip->active = TRUE;

#ifdef PFS3_FREESTANDING
    struct TagItem wt[] = {
        { WA_Left, (IPTR)pip->left }, { WA_Top, (IPTR)pip->top },
        { WA_Width, (IPTR)(pip->width + 10) }, { WA_Height, (IPTR)(pip->height + 26) },
        { WA_Title, (IPTR)title },
        { WA_Flags, WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_ACTIVATE },
        { WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW },
        { WA_UserData, (IPTR)pip }, { TAG_DONE, 0 }
    };
    pip->wb_win = OpenWindowTagList(NULL, wt);
    if (pip->wb_win) {
        pip->wb_win->OnRedraw = p96_pip_win_redraw;
        pip->wb_win->OnClose = p96_pip_win_close;
        rtg_wr_u32_nat(pip->ndk_raw + 46, (ULONG)(uintptr_t)pip->wb_win->WScreen);
        rtg_wr_u32_nat(pip->ndk_raw + 86, (ULONG)(uintptr_t)pip->wb_win->UserPort);
        intuition_redraw_all();
    }
#else
    (void)title;
#endif
    /* NDK struct Window offsets: Left/Top/W/H @4..11, RPort @50 */
    rtg_wr_u16_nat(pip->ndk_raw + 4, (UWORD)pip->left);
    rtg_wr_u16_nat(pip->ndk_raw + 6, (UWORD)pip->top);
    rtg_wr_u16_nat(pip->ndk_raw + 8, (UWORD)pip->width);
    rtg_wr_u16_nat(pip->ndk_raw + 10, (UWORD)pip->height);
    rtg_wr_u32_nat(pip->ndk_raw + 50, (ULONG)(uintptr_t)&pip->src_rp);
    if (err_ptr) *err_ptr = 0;
    return pip->ndk_raw;
}

static p96_pip_rec_t *p96_find_pip(APTR win) {
    if (!win || !g_p96_pips) return NULL;
    for (int i = 0; i < RTG_MAX_PIPS; i++) {
        if (g_p96_pips[i].active && g_p96_pips[i].ndk_raw == (UBYTE *)win) return &g_p96_pips[i];
    }
    return NULL;
}

BOOL P96_PIP_Close(APTR win) {
    p96_pip_rec_t *pip = p96_find_pip(win);
    if (!pip) return FALSE;
    pip->active = FALSE;
#ifdef PFS3_FREESTANDING
    if (pip->wb_win) {
        struct Window *w = pip->wb_win;
        pip->wb_win = NULL;
        w->UserData = NULL;
        w->OnClose = NULL;
        CloseWindow(w);
        intuition_redraw_all();
    }
#endif
    if (pip->src_bm) {
        P96_FreeBitMap(pip->src_bm);
        pip->src_bm = NULL;
    }
    return TRUE;
}

LONG P96_PIP_SetTagList(APTR win, const struct TagItem *tags) {
    p96_pip_rec_t *pip = p96_find_pip(win);
    if (!pip || !tags) return 0;
    LONG changed = 0;
    struct TagItem *p = (struct TagItem *)tags, *ti;
    while ((ti = NextTagItem(&p)) != NULL) {
        switch (ti->ti_Tag) {
            case P96PIP_Brightness: pip->brightness = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_Left:       pip->left = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_Top:        pip->top = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_Width:      pip->width = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_Height:     pip->height = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_ClipLeft:   pip->clip_l = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_ClipTop:    pip->clip_t = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_ClipWidth:  pip->clip_w = (LONG)ti->ti_Data; changed++; break;
            case P96PIP_ClipHeight: pip->clip_h = (LONG)ti->ti_Data; changed++; break;
            default: break;
        }
    }
#ifdef PFS3_FREESTANDING
    if (changed && pip->wb_win) { intuition_redraw_window(pip->wb_win); gfx_present(); }
#endif
    return changed;
}

LONG P96_PIP_GetTagList(APTR win, const struct TagItem *tags) {
    p96_pip_rec_t *pip = p96_find_pip(win);
    if (!pip || !tags) return 0;
    LONG count = 0;
    struct TagItem *p = (struct TagItem *)tags, *ti;
    while ((ti = NextTagItem(&p)) != NULL) {
        ULONG *dst = (ULONG *)(uintptr_t)ti->ti_Data;
        if (!dst) continue;
        switch (ti->ti_Tag) {
            case P96PIP_SourceFormat: *dst = pip->src_fmt; count++; break;
            case P96PIP_SourceBitMap: *(IPTR *)(uintptr_t)ti->ti_Data = (IPTR)pip->src_bm; count++; break;
            case P96PIP_SourceRPort:  *(IPTR *)(uintptr_t)ti->ti_Data = (IPTR)&pip->src_rp; count++; break;
            case P96PIP_SourceWidth:  *dst = pip->src_w; count++; break;
            case P96PIP_SourceHeight: *dst = pip->src_h; count++; break;
            case P96PIP_Type:         *dst = pip->pip_type; count++; break;
            case P96PIP_Brightness:   *dst = (ULONG)pip->brightness; count++; break;
            case P96PIP_Left:         *dst = (ULONG)pip->left; count++; break;
            case P96PIP_Top:          *dst = (ULONG)pip->top; count++; break;
            case P96PIP_Width:        *dst = (ULONG)pip->width; count++; break;
            case P96PIP_Height:       *dst = (ULONG)pip->height; count++; break;
            default: break;
        }
    }
    return count;
}

APTR P96_PIP_GetIMsg(APTR port) {
#ifdef PFS3_FREESTANDING
    return (APTR)exec_get_msg((struct MsgPort *)port);
#else
    (void)port;
    return NULL;
#endif
}

void P96_PIP_ReplyIMsg(APTR imsg) {
#ifdef PFS3_FREESTANDING
    exec_reply_msg((struct Message *)imsg);
#else
    (void)imsg;
#endif
}

LONG P96_GetRTGDataTagList(const struct TagItem *tags) {
    rtg_seed_picasso_modes();
    if (!tags) return 0;
    LONG n = 0;
    struct TagItem *p = (struct TagItem *)tags, *ti;
    while ((ti = NextTagItem(&p)) != NULL) {
        ULONG *dst = (ULONG *)(uintptr_t)ti->ti_Data;
        if (!dst) continue;
        if (ti->ti_Tag == P96RD_NumberOfBoards) { *dst = 1UL; n++; }
    }
    return n;
}

LONG P96_GetBoardDataTagList(ULONG boardNum, const struct TagItem *tags) {
    rtg_seed_picasso_modes();
    if (boardNum != 0 || !tags) return 0;
    static struct GfxGPUInfo s_gpu_info;
    static BOOL s_gpu_init = FALSE;
    if (!s_gpu_init) {
        (void)gfx_query_gpu_info(&s_gpu_info);
        s_gpu_init = TRUE;
    }
    const char *chip = s_gpu_info.name[0] ? s_gpu_info.name : "GD5446/RTG-GOP";
    ULONG total_vram = (s_gpu_info.vram_mb > 0U) ? (s_gpu_info.vram_mb * 1024UL * 1024UL) : PICASSOIV_VRAM_SIZE;
    if (total_vram < PICASSOIV_VRAM_SIZE) total_vram = PICASSOIV_VRAM_SIZE;
    LONG n = 0;
    ULONG free_vram = (total_vram > g_rtg_vram_used) ? (total_vram - g_rtg_vram_used) : 0;
    struct TagItem *p = (struct TagItem *)tags, *ti;
    while ((ti = NextTagItem(&p)) != NULL) {
        ULONG *dst = (ULONG *)(uintptr_t)ti->ti_Data;
        if (!dst) continue;
        switch (ti->ti_Tag) {
            case P96BD_BoardName:         *(IPTR *)(uintptr_t)ti->ti_Data = (IPTR)"PicassoIV"; n++; break;
            case P96BD_ChipName:          *(IPTR *)(uintptr_t)ti->ti_Data = (IPTR)chip; n++; break;
            case P96BD_TotalMemory:       *dst = total_vram; n++; break;
            case P96BD_FreeMemory:        *dst = free_vram; n++; break;
            case P96BD_LargestFreeMemory: *dst = free_vram; n++; break;
            case P96BD_MonitorSwitch:     *dst = 1UL; n++; break;
            case P96BD_RGBFormats:        *dst = (RGBFF_CLUT | RGBFF_HICOLOR | RGBFF_TRUECOLOR | RGBFF_TRUEALPHA | RGBFF_YUV422CGX); n++; break;
            case P96BD_MemoryClock:       *dst = 85000000UL; n++; break;
            default: break;
        }
    }
    return n;
}
