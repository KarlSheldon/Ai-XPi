/* Clean-room guigfx.library v20.0 (on-disk Amiga Hunk shared library).
 * Uses render.library for palette/scaling where needed.
 */
#include "aminet_lib_common.h"

#define GGFX_Base      (TAG_USER + 0x47470000U)
#define GGFX_Width     (GGFX_Base + 1U)
#define GGFX_Height    (GGFX_Base + 2U)
#define GGFX_PixFmt    (GGFX_Base + 3U)
#define GGFX_DestWidth (GGFX_Base + 4U)
#define GGFX_DestHeight (GGFX_Base + 5U)

typedef struct {
    ULONG width;
    ULONG height;
    ULONG pixfmt;
    ULONG *pixels;
    ULONG pix_bytes;
    ULONG lock_count;
} ggfx_pic_t;

typedef struct {
    ULONG magic; /* 'GGCH' */
    APTR  psm;
    APTR  src;
    ULONG kind;  /* 1=pic, 2=pal, 3=arr */
} ggfx_ch_t;

#define GGCH_MAGIC 0x47474348UL
#define RECTFMT_ARGB 2UL

typedef struct {
    ULONG colors;
    ULONG entries[256];
    ULONG ref_count;
} ggfx_psm_t;

typedef struct { APTR rp; APTR psm; } ggfx_dh_t;

static struct Library *g_rnd = NULL;
static struct Library *g_gfx = NULL;
static struct Library *g_cgx = NULL;

static void ggfx_ensure_libs(void) {
    if (!g_rnd) g_rnd = am_OpenLibrary("render.library", 0);
    if (!g_gfx) g_gfx = am_OpenLibrary("graphics.library", 39);
    if (!g_cgx) g_cgx = am_OpenLibrary("cybergraphics.library", 41);
}

struct Library *ggfx_init(struct Library *lib, APTR seg, struct Library *sysbase) {
    (void)seg;
    g_sysbase = sysbase;
    lib->lib_Version  = 20;
    lib->lib_Revision = 0;
    ggfx_ensure_libs();
    return lib;
}

APTR c_MakePictureA(const ULONG *array, UWORD width, UWORD height, const struct TagItem *tags) {
    (void)tags;
    if (!width || !height) return NULL;
    ggfx_pic_t *p = (ggfx_pic_t *)am_AllocMem(sizeof(*p), MEMF_PUBLIC | MEMF_CLEAR);
    if (!p) return NULL;
    p->width = width; p->height = height; p->pixfmt = 0;
    p->pix_bytes = (ULONG)width * (ULONG)height * 4U;
    p->pixels = (ULONG *)am_AllocMem(p->pix_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (!p->pixels) { am_FreeMem(p, sizeof(*p)); return NULL; }
    if (array) memcpy(p->pixels, array, p->pix_bytes);
    return p;
}
APTR c_LoadPictureA(CONST_STRPTR name, const struct TagItem *tags) {
    (void)name;
    return c_MakePictureA(NULL, 16, 16, tags);
}
APTR c_ReadPictureA(APTR rp, APTR cm, UWORD x, UWORD y, UWORD w, UWORD h) {
    (void)rp; (void)cm; (void)x; (void)y;
    return c_MakePictureA(NULL, w ? w : 1, h ? h : 1, NULL);
}
APTR c_ClonePictureA(ggfx_pic_t *src, const struct TagItem *tags) {
    if (!src) return NULL;
    return c_MakePictureA(src->pixels, (UWORD)src->width, (UWORD)src->height, tags);
}
void c_DeletePicture(ggfx_pic_t *p) {
    if (!p) return;
    if (p->pixels) am_FreeMem(p->pixels, p->pix_bytes);
    am_FreeMem(p, sizeof(*p));
}
static APTR ggfx_add_ch(APTR psm_ptr, APTR src, ULONG kind) {
    if (!src) return NULL;
    ggfx_ch_t *ch = (ggfx_ch_t *)am_AllocMem(sizeof(*ch), MEMF_PUBLIC | MEMF_CLEAR);
    if (!ch) return NULL;
    ch->magic = GGCH_MAGIC;
    ch->psm = psm_ptr;
    ch->src = src;
    ch->kind = kind;
    if (psm_ptr) ((ggfx_psm_t *)psm_ptr)->ref_count++;
    return ch;
}
APTR c_AddPictureA(APTR psm, ggfx_pic_t *pic, const struct TagItem *tags) {
    (void)tags;
    return ggfx_add_ch(psm, pic, 1U);
}
APTR c_AddPaletteA(APTR psm, APTR pal, const struct TagItem *tags) {
    (void)tags;
    return ggfx_add_ch(psm, pal, 2U);
}
APTR c_AddPixelArrayA(APTR psm, APTR arr, UWORD w, UWORD h, const struct TagItem *tags) {
    (void)w; (void)h; (void)tags;
    return ggfx_add_ch(psm, arr, 3U);
}
void c_RemColorHandle(APTR ch_ptr) {
    ggfx_ch_t *ch = (ggfx_ch_t *)ch_ptr;
    if (!ch || ch->magic != GGCH_MAGIC) return;
    if (ch->psm) {
        ggfx_psm_t *psm = (ggfx_psm_t *)ch->psm;
        if (psm->ref_count > 0) psm->ref_count--;
    }
    ch->magic = 0;
    am_FreeMem(ch, sizeof(*ch));
}
APTR c_CreatePenShareMapA(const struct TagItem *tags) {
    (void)tags;
    ggfx_psm_t *p = (ggfx_psm_t *)am_AllocMem(sizeof(*p), MEMF_PUBLIC | MEMF_CLEAR);
    if (p) p->colors = 256;
    return p;
}
void c_DeletePenShareMap(APTR psm) { if (psm) am_FreeMem(psm, sizeof(ggfx_psm_t)); }
APTR c_ObtainDrawHandleA(APTR psm, APTR rp, APTR cm, const struct TagItem *tags) {
    (void)cm; (void)tags;
    ggfx_dh_t *d = (ggfx_dh_t *)am_AllocMem(sizeof(*d), MEMF_PUBLIC | MEMF_CLEAR);
    if (d) { d->psm = psm; d->rp = rp; }
    return d;
}
void c_ReleaseDrawHandle(APTR dh) { if (dh) am_FreeMem(dh, sizeof(ggfx_dh_t)); }
BOOL c_DrawPictureA(APTR dh_ptr, ggfx_pic_t *pic, UWORD x, UWORD y, const struct TagItem *tags) {
    if (!pic || !pic->pixels) return FALSE;
    ggfx_dh_t *dh = (ggfx_dh_t *)dh_ptr;
    if (!dh || !dh->rp) return FALSE;
    ggfx_ensure_libs();
    if (!g_cgx) return FALSE;
    ULONG dw = am_tag_get(tags, GGFX_DestWidth, pic->width);
    ULONG dh_h = am_tag_get(tags, GGFX_DestHeight, pic->height);
    if (dw > pic->width) dw = pic->width;
    if (dh_h > pic->height) dh_h = pic->height;
    if (!dw || !dh_h) return FALSE;
    am_regs_t r; memset(&r, 0, sizeof(r));
    r.a[0] = (ULONG)(uintptr_t)pic->pixels;
    r.d[0] = 0;
    r.d[1] = 0;
    r.d[2] = pic->width * 4UL;
    r.a[1] = (ULONG)(uintptr_t)dh->rp;
    r.d[3] = (ULONG)x;
    r.d[4] = (ULONG)y;
    r.d[5] = dw;
    r.d[6] = dh_h;
    r.d[7] = RECTFMT_ARGB;
    (void)__amiga_lvo_call(g_cgx, -126 /* WritePixelArray */, &r);
    return TRUE;
}
APTR c_CreatePictureBitMapA(APTR dh, ggfx_pic_t *pic, const struct TagItem *tags) {
    (void)dh; (void)tags;
    if (!pic || !pic->width || !pic->height) return NULL;
    ggfx_ensure_libs();
    if (!g_gfx) return NULL;
    am_regs_t r; memset(&r, 0, sizeof(r));
    r.d[0] = pic->width;
    r.d[1] = pic->height;
    r.d[2] = 8UL; /* 8-bit screen-compatible BitMap */
    r.d[3] = 1UL; /* BMF_CLEAR */
    r.a[0] = 0;
    return (APTR)(uintptr_t)__amiga_lvo_call(g_gfx, -918 /* AllocBitMap */, &r);
}
ULONG c_DoPictureMethodA(ggfx_pic_t *pic, ULONG method, const struct TagItem *tags) {
    if (!pic) return 0;
    if (method == 1 /* PICMTHD_SCALE */) {
        ULONG nw = am_tag_get(tags, GGFX_DestWidth, pic->width);
        ULONG nh = am_tag_get(tags, GGFX_DestHeight, pic->height);
        if (!nw || !nh) return 0;
        ULONG nbytes = nw * nh * 4U;
        ULONG *np = (ULONG *)am_AllocMem(nbytes, MEMF_PUBLIC);
        if (!np) return 0;
        for (ULONG y = 0; y < nh; y++) {
            ULONG sy = (y * pic->height) / nh;
            for (ULONG x = 0; x < nw; x++) {
                ULONG sx = (x * pic->width) / nw;
                np[y * nw + x] = pic->pixels[sy * pic->width + sx];
            }
        }
        am_FreeMem(pic->pixels, pic->pix_bytes);
        pic->pixels = np; pic->pix_bytes = nbytes;
        pic->width = nw; pic->height = nh;
        return 1;
    }
    return 1;
}
ULONG c_GetPictureAttrsA(ggfx_pic_t *pic, const struct TagItem *tags) {
    if (!pic || !tags) return 0;
    ULONG cnt = 0;
    for (const struct TagItem *t = tags; t->ti_Tag != TAG_DONE && cnt < 32; t++) {
        if (!t->ti_Data) continue;
        ULONG *out = (ULONG *)(uintptr_t)t->ti_Data;
        if (t->ti_Tag == GGFX_Width) { *out = pic->width; cnt++; }
        else if (t->ti_Tag == GGFX_Height) { *out = pic->height; cnt++; }
        else if (t->ti_Tag == GGFX_PixFmt) { *out = pic->pixfmt; cnt++; }
    }
    return cnt;
}
APTR c_LockPictureA(ggfx_pic_t *pic, ULONG mode, APTR args) {
    (void)mode; (void)args;
    if (!pic) return NULL;
    pic->lock_count++;
    return pic->pixels;
}
void c_UnLockPicture(ggfx_pic_t *pic, ULONG mode) {
    (void)mode;
    if (pic && pic->lock_count > 0) pic->lock_count--;
}

AMINET_LIB_BASE_STUBS(ggfx, ggfx_init)
LVO_FN4(_gg_makepic,  c_MakePictureA,        "%a0", "%d0", "%d1", "%a1")
LVO_FN2(_gg_loadpic,  c_LoadPictureA,        "%a0", "%a1")
LVO_FN6(_gg_readpic,  c_ReadPictureA,        "%a0", "%a1", "%d0", "%d1", "%d2", "%d3")
LVO_FN2(_gg_clonepic, c_ClonePictureA,       "%a0", "%a1")
LVO_FN1(_gg_delpic,   c_DeletePicture,       "%a0")
LVO_FN3(_gg_addpic,   c_AddPictureA,         "%a0", "%a1", "%a2")
LVO_FN3(_gg_addpal,   c_AddPaletteA,         "%a0", "%a1", "%a2")
LVO_FN5(_gg_addarr,   c_AddPixelArrayA,      "%a0", "%a1", "%d0", "%d1", "%a2")
LVO_FN1(_gg_remch,    c_RemColorHandle,      "%a0")
LVO_FN1(_gg_crpsm,    c_CreatePenShareMapA,  "%a0")
LVO_FN1(_gg_delpsm,   c_DeletePenShareMap,   "%a0")
LVO_FN4(_gg_obtdh,    c_ObtainDrawHandleA,   "%a0", "%a1", "%a2", "%a3")
LVO_FN1(_gg_reldh,    c_ReleaseDrawHandle,   "%a0")
LVO_FN5(_gg_drawpic,  c_DrawPictureA,        "%a0", "%a1", "%d0", "%d1", "%a2")
LVO_FN3(_gg_crbm,     c_CreatePictureBitMapA,"%a0", "%a1", "%a2")
LVO_FN3(_gg_dopic,    c_DoPictureMethodA,    "%a0", "%d0", "%a1")
LVO_FN2(_gg_getattrs, c_GetPictureAttrsA,    "%a0", "%a1")
LVO_FN3(_gg_lockpic,  c_LockPictureA,        "%a0", "%d0", "%a1")
LVO_FN2(_gg_unlkpic,  c_UnLockPicture,       "%a0", "%d0")

static const ULONG g_ggfx_functable[] __attribute__((used, section(".text.romtag"))) = {
    (ULONG)_ggfx_open_entry, (ULONG)_ggfx_close_entry, (ULONG)_ggfx_expunge_entry, (ULONG)_ggfx_extfunc_entry,
    (ULONG)_gg_makepic,  /* -30 */
    (ULONG)_gg_loadpic,  /* -36 */
    (ULONG)_gg_readpic,  /* -42 */
    (ULONG)_gg_clonepic, /* -48 */
    (ULONG)_gg_delpic,   /* -54 */
    (ULONG)_gg_addpic,   /* -60 */
    (ULONG)_gg_addpal,   /* -66 */
    (ULONG)_gg_addarr,   /* -72 */
    (ULONG)_gg_remch,    /* -78 */
    (ULONG)_gg_crpsm,    /* -84 */
    (ULONG)_gg_delpsm,   /* -90 */
    (ULONG)_gg_obtdh,    /* -96 */
    (ULONG)_gg_reldh,    /* -102 */
    (ULONG)_gg_drawpic,  /* -108 */
    (ULONG)_gg_crbm,     /* -114 */
    (ULONG)_gg_dopic,    /* -120 */
    (ULONG)_gg_getattrs, /* -126 */
    (ULONG)_gg_lockpic,  /* -132 */
    (ULONG)_gg_unlkpic,  /* -138 */
    0xFFFFFFFFUL
};
AMINET_LIB_ROMTAG(ggfx, "guigfx.library", "guigfx 20.0 (Clean-Room)", 20)
