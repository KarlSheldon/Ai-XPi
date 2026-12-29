#include "wb_port.h"
#include "k68_kernel.h"
#include "workbench_apps.h"
#include "libraries/gadtools.h"
#include "intuition/intuition.h"

/* Clean-room Ai XBench 64 Mesa3D / OpenGL / Vulkan / Warp3D Preferences.
 * Persists to ENVARC:Sys/mesa3d.ini and pushes live config to PV_MESA_BASE
 * (0xFF011000). Controls:
 *   - Normal RTG display vs Mesa3D Workbench/Screens vs Selected Apps Only
 *   - Driver backend: Auto / Intel (Iris/ANV) / AMD (RadeonSI/RADV) /
 *     NVIDIA (Nouveau/NVK) / Software (llvmpipe/lavapipe)
 *   - Warp3D v4.3 acceleration toggle + automatic software fallback
 *   - WebGL 1.0/2.0 enable for AmigaWeb
 *   - Selected-apps allowlist + one-click x64 bridge authorization
 *   - Live x64 host triangle throughput benchmark
 */

#define MESA_PREFS_INI      "ENVARC:Sys/mesa3d.ini"
#define MP_PV_MESA_BASE     0xFF011000U
#define MP_PV_X64_BASE      0xFF00E000U
#define MP_MAGIC_VAL        0x4D455341U

#define MP_OFF_MAGIC        0x00U
#define MP_OFF_CAPS         0x08U
#define MP_OFF_VID_PID      0x0CU
#define MP_OFF_ACT_DRV      0x10U
#define MP_OFF_MODE         0x14U
#define MP_OFF_PREF_DRV     0x18U
#define MP_OFF_FLAGS        0x1CU
#define MP_OFF_CMD          0x20U
#define MP_OFF_RES          0x24U
#define MP_OFF_AUTH         0x50U
#define MP_OFF_WB_OPS       0x64U
#define MP_OFF_W3D_OPS      0x68U
#define MP_OFF_VK_OPS       0x6CU
#define MP_OFF_BENCH_US     0x70U
#define MP_OFF_TRIS_S       0x74U

#define MP_FLAG_W3D         (1U << 0)
#define MP_FLAG_SW_FB       (1U << 1)
#define MP_FLAG_WEBGL       (1U << 2)
#define MP_FLAG_SEL_HINT    (1U << 3)
#define MP_FLAG_FORCE_SW    (1U << 4)

static inline uint32_t mp_r32(uint32_t base, uint32_t off) {
    return *(volatile uint32_t *)(base + off);
}
static inline void mp_w32(uint32_t base, uint32_t off, uint32_t val) {
    *(volatile uint32_t *)(base + off) = val;
}

static const char *g_mp_modes[3] = {
    "Normal RTG Display",
    "Mesa3D Workbench & Screens",
    "Mesa3D Selected Apps Only"
};
static const char *g_mp_drvs[5] = {
    "Auto (Detect GPU)",
    "Intel (Iris / ANV)",
    "AMD (RadeonSI / RADV)",
    "NVIDIA (Nouveau / NVK)",
    "Software (llvmpipe / lavapipe)"
};
static const char *g_mp_app_names[6] = {
    "AmigaWeb", "Mesa3DDemo", "BoingBall", "BobsDemo", "Engine3D", "ADoom"
};

typedef struct {
    struct Gadget *glist;
    struct Gadget *g_mode, *g_drv;
    struct Gadget *g_w3d, *g_swfb, *g_webgl, *g_fsw;
    struct Gadget *g_apps[6];
    uint32_t mode;
    uint32_t pref_drv;
    uint32_t flags;
    uint32_t app_mask;
    uint32_t vid_pid;
    uint32_t act_drv;
    uint32_t auth;
    uint32_t bench_us;
    uint32_t bench_tps;
    char status[96];
} mp_st_t;

static void mp_push_live(const mp_st_t *st) {
    if (mp_r32(MP_PV_MESA_BASE, MP_OFF_MAGIC) != MP_MAGIC_VAL) return;
    mp_w32(MP_PV_MESA_BASE, MP_OFF_MODE, st->mode);
    mp_w32(MP_PV_MESA_BASE, MP_OFF_PREF_DRV, st->pref_drv);
    mp_w32(MP_PV_MESA_BASE, MP_OFF_FLAGS, st->flags);
}

static void mp_refresh(mp_st_t *st) {
    if (mp_r32(MP_PV_MESA_BASE, MP_OFF_MAGIC) != MP_MAGIC_VAL) {
        st->auth = 0; st->vid_pid = 0; st->act_drv = 4;
        return;
    }
    st->vid_pid = mp_r32(MP_PV_MESA_BASE, MP_OFF_VID_PID);
    st->act_drv = mp_r32(MP_PV_MESA_BASE, MP_OFF_ACT_DRV);
    st->auth    = mp_r32(MP_PV_MESA_BASE, MP_OFF_AUTH);
    st->mode    = mp_r32(MP_PV_MESA_BASE, MP_OFF_MODE);
    st->pref_drv= mp_r32(MP_PV_MESA_BASE, MP_OFF_PREF_DRV);
    st->flags   = mp_r32(MP_PV_MESA_BASE, MP_OFF_FLAGS);
    st->bench_us  = mp_r32(MP_PV_MESA_BASE, MP_OFF_BENCH_US);
    st->bench_tps = mp_r32(MP_PV_MESA_BASE, MP_OFF_TRIS_S);
}

static void mp_ini_load(mp_st_t *st) {
    st->app_mask = 0x3FU; /* default all listed apps eligible when Selected Mode chosen */
    UBYTE *buf = NULL;
    ULONG len = 0;
    if (wb_file_read_all(MESA_PREFS_INI, &buf, &len) != 0 || !buf) return;
    char *p = (char *)buf;
    while (*p) {
        if (wb_strncmp(p, "mode=", 5) == 0) st->mode = (uint32_t)wb_atoi(p + 5) % 3U;
        else if (wb_strncmp(p, "driver=", 7) == 0) st->pref_drv = (uint32_t)wb_atoi(p + 7) % 5U;
        else if (wb_strncmp(p, "flags=", 6) == 0) st->flags = (uint32_t)wb_atoi(p + 6);
        else if (wb_strncmp(p, "app_mask=", 9) == 0) st->app_mask = (uint32_t)wb_atoi(p + 9);
        while (*p && *p != '\n') p++;
        if (*p == '\n') p++;
    }
    wb_free(buf);
    mp_push_live(st);
}

static void mp_ini_save(const mp_st_t *st) {
    char out[384], apps[128];
    apps[0] = '\0';
    int pos = 0;
    for (int i = 0; i < 6; i++) {
        if (st->app_mask & (1U << i)) {
            if (pos > 0 && pos < 120) apps[pos++] = ',';
            const char *nm = g_mp_app_names[i];
            while (*nm && pos < 126) apps[pos++] = *nm++;
        }
    }
    apps[pos] = '\0';
    int n = wb_snprintf(out, sizeof(out),
                        "[mesa3d]\nmode=%u\ndriver=%u\nflags=%u\napp_mask=%u\nselected_apps=%s\n",
                        st->mode, st->pref_drv, st->flags, st->app_mask, apps);
    if (n > 0) (void)wb_file_write_all(MESA_PREFS_INI, out, (ULONG)n);
    mp_push_live(st);
}

static void mp_draw(struct Window *w, struct RastPort *rp) {
    mp_st_t *st = (mp_st_t *)w->UserData;
    if (!st) return;
    gfx_fill_rect_argb(rp, 0, 0, w->Width, w->Height, 0xFFBBBBBB);

    /* Info header box (rp y=0 is below 20px titlebar) */
    gfx_fill_rect_argb(rp, 12, 6, w->Width - 24, 58, 0xFF161B22);
    gfx_draw_bevel(rp, 12, 6, w->Width - 24, 58, TRUE, 0xFF555555, 0xFF111111);
    char l1[96], l2[96], l3[96];
    const char *dnm = (st->act_drv <= 4U) ? g_mp_drvs[st->act_drv] : "Software";
    wb_snprintf(l1, sizeof(l1), "Mesa 24.3 / OpenGL 3.3 / GLES 3.0 / Vulkan 1.3  GPU %04X:%04X",
                (unsigned)((st->vid_pid >> 16) & 0xFFFFU), (unsigned)(st->vid_pid & 0xFFFFU));
    wb_snprintf(l2, sizeof(l2), "Active Driver: %s  |  mesa3d.x64: %s",
                dnm, st->auth ? "AUTHORIZED" : "UNAUTH (SW fallback)");
    if (st->bench_tps > 0U) {
        wb_snprintf(l3, sizeof(l3), "Last Bench: 256 tris in %u us (%u tris/s)  WB=%u W3D=%u VK=%u",
                    st->bench_us, st->bench_tps,
                    mp_r32(MP_PV_MESA_BASE, MP_OFF_WB_OPS),
                    mp_r32(MP_PV_MESA_BASE, MP_OFF_W3D_OPS),
                    mp_r32(MP_PV_MESA_BASE, MP_OFF_VK_OPS));
    } else {
        wb_snprintf(l3, sizeof(l3), "Last Bench: (click Run 3D Bench)  WB=%u W3D=%u VK=%u",
                    mp_r32(MP_PV_MESA_BASE, MP_OFF_WB_OPS),
                    mp_r32(MP_PV_MESA_BASE, MP_OFF_W3D_OPS),
                    mp_r32(MP_PV_MESA_BASE, MP_OFF_VK_OPS));
    }
    gfx_draw_text_argb(rp, 20, 22, l1, -1, 0xFF58A6FF, 0, FALSE);
    gfx_draw_text_argb(rp, 20, 39, l2, -1, st->auth ? 0xFF3FB950 : 0xFFD29922, 0, FALSE);
    gfx_draw_text_argb(rp, 20, 56, l3, -1, 0xFFC9D1D9, 0, FALSE);

    /* Labels aligned with NewGadget top edges (rp y = screen_y - 20) */
    gfx_draw_text_argb(rp, 16, 87,  "Display Mode:", -1, 0xFF111111, 0, FALSE);
    gfx_draw_text_argb(rp, 16, 115, "Mesa Driver:",  -1, 0xFF111111, 0, FALSE);
    gfx_draw_text_argb(rp, 16, 192, "Selected Apps (when Mode = Selected Apps Only):", -1, 0xFF111111, 0, FALSE);

    /* Status bar */
    gfx_fill_rect_argb(rp, 12, 290, w->Width - 24, 22, 0xFF222222);
    gfx_draw_text_argb(rp, 18, 305, st->status, -1, 0xFFE6EDF3, 0, FALSE);
}

static void mp_close(struct Window *w) {
    mp_st_t *st = (mp_st_t *)w->UserData;
    if (st) { FreeGadgets(st->glist); wb_free(st); w->UserData = NULL; }
    CloseWindow(w);
}

static void mp_ev(struct Window *w, struct IntuiMessage *im) {
    mp_st_t *st = (mp_st_t *)w->UserData;
    if (!st || !im) return;
    if (im->Class == IDCMP_CLOSEWINDOW) { mp_close(w); return; }
    if (im->Class == IDCMP_GADGETUP && im->IAddress) {
        UWORD gid = ((struct Gadget *)im->IAddress)->GadgetID;
        if (gid == 1) {
            st->mode = (st->mode + 1U) % 3U;
            struct TagItem tm[] = { { GTCY_Active, st->mode }, { TAG_DONE, 0 } };
            GT_SetGadgetAttrsA(st->g_mode, w, NULL, tm);
            wb_snprintf(st->status, sizeof(st->status), "Mode -> %s", g_mp_modes[st->mode]);
        } else if (gid == 2) {
            st->pref_drv = (st->pref_drv + 1U) % 5U;
            struct TagItem td[] = { { GTCY_Active, st->pref_drv }, { TAG_DONE, 0 } };
            GT_SetGadgetAttrsA(st->g_drv, w, NULL, td);
            mp_push_live(st);
            mp_refresh(st);
            wb_snprintf(st->status, sizeof(st->status), "Driver -> %s", g_mp_drvs[st->pref_drv]);
        } else if (gid >= 3 && gid <= 6) {
            uint32_t bit = (gid == 3) ? MP_FLAG_W3D : (gid == 4) ? MP_FLAG_SW_FB :
                           (gid == 5) ? MP_FLAG_WEBGL : MP_FLAG_FORCE_SW;
            st->flags ^= bit;
            mp_push_live(st);
            mp_refresh(st);
            wb_snprintf(st->status, sizeof(st->status), "Flags updated (0x%x).", st->flags);
        } else if (gid >= 10 && gid <= 15) {
            st->app_mask ^= (1U << (gid - 10));
            wb_snprintf(st->status, sizeof(st->status), "Selected apps mask = 0x%x", st->app_mask);
        } else if (gid == 20) { /* Authorize / Revoke mesa3d.x64 */
            uint32_t next_auth = st->auth ? 0U : 1U;
            mp_w32(MP_PV_X64_BASE, 0x0CU, 4U);
            mp_w32(MP_PV_X64_BASE, 0x10U, next_auth);
            mp_w32(MP_PV_X64_BASE, 0x08U, 2U); /* AUTH */
            if (next_auth) {
                mp_w32(MP_PV_X64_BASE, 0x0CU, 4U);
                mp_w32(MP_PV_X64_BASE, 0x10U, 0x35U); /* SYS|SCR|IPC|ARX */
                mp_w32(MP_PV_X64_BASE, 0x08U, 3U);
            }
            mp_refresh(st);
            wb_snprintf(st->status, sizeof(st->status), "mesa3d.x64 %s.", st->auth ? "AUTHORIZED" : "REVOKED");
        } else if (gid == 21) { /* Run 3D Bench */
            mp_push_live(st);
            mp_w32(MP_PV_MESA_BASE, MP_OFF_CMD, 8U); /* BENCH */
            int32_t rc = (int32_t)mp_r32(MP_PV_MESA_BASE, MP_OFF_RES);
            mp_refresh(st);
            if (rc == 0) {
                wb_snprintf(st->status, sizeof(st->status),
                            "Bench OK: 256 tris in %u us (%u tris/s).", st->bench_us, st->bench_tps);
            } else {
                wb_snprintf(st->status, sizeof(st->status), "Bench failed (rc=%d).", (int)rc);
            }
        } else if (gid == 30) { mp_ini_save(st); mp_close(w); return; }
        else if (gid == 31)   { mp_push_live(st); mp_close(w); return; }
        else if (gid == 32)   { mp_close(w); return; }
        intuition_redraw_window(w);
    }
}

void wb_app_prefs_mesa3d(void) {
    mp_st_t *st = (mp_st_t *)wb_zalloc(sizeof(mp_st_t));
    if (!st) return;
    mp_refresh(st);
    mp_ini_load(st);
    mp_refresh(st);
    wb_strcpy(st->status, "Configure Mesa 3D, Warp3D accel, or authorize mesa3d.x64 bridge.");

    struct Gadget *glist = NULL, *g = CreateContext(&glist);
    struct NewGadget nmd = { 136, 92, 330, 22, NULL, NULL, 1, 0, NULL, NULL };
    struct TagItem tmd[] = { { GTCY_Labels, (IPTR)g_mp_modes }, { GTCY_Active, st->mode }, { TAG_DONE, 0 } };
    st->g_mode = g = CreateGadgetA(CYCLE_KIND, g, &nmd, tmd);

    struct NewGadget ndr = { 136, 120, 330, 22, NULL, NULL, 2, 0, NULL, NULL };
    struct TagItem tdr[] = { { GTCY_Labels, (IPTR)g_mp_drvs }, { GTCY_Active, st->pref_drv }, { TAG_DONE, 0 } };
    st->g_drv = g = CreateGadgetA(CYCLE_KIND, g, &ndr, tdr);

    struct NewGadget nw = { 16, 154, 18, 16, (STRPTR)"Warp3D Acceleration", NULL, 3, PLACETEXT_RIGHT, NULL, NULL };
    struct TagItem tw[] = { { GTCB_Checked, (st->flags & MP_FLAG_W3D) ? 1U : 0U }, { TAG_DONE, 0 } };
    st->g_w3d = g = CreateGadgetA(CHECKBOX_KIND, g, &nw, tw);

    struct NewGadget nsfb = { 276, 154, 18, 16, (STRPTR)"Auto Software Fallback", NULL, 4, PLACETEXT_RIGHT, NULL, NULL };
    struct TagItem tsfb[] = { { GTCB_Checked, (st->flags & MP_FLAG_SW_FB) ? 1U : 0U }, { TAG_DONE, 0 } };
    st->g_swfb = g = CreateGadgetA(CHECKBOX_KIND, g, &nsfb, tsfb);

    struct NewGadget nwg = { 16, 176, 18, 16, (STRPTR)"WebGL 1.0/2.0 (AmigaWeb)", NULL, 5, PLACETEXT_RIGHT, NULL, NULL };
    struct TagItem twg[] = { { GTCB_Checked, (st->flags & MP_FLAG_WEBGL) ? 1U : 0U }, { TAG_DONE, 0 } };
    st->g_webgl = g = CreateGadgetA(CHECKBOX_KIND, g, &nwg, twg);

    struct NewGadget nfsw = { 276, 176, 18, 16, (STRPTR)"Force Software Raster", NULL, 6, PLACETEXT_RIGHT, NULL, NULL };
    struct TagItem tfsw[] = { { GTCB_Checked, (st->flags & MP_FLAG_FORCE_SW) ? 1U : 0U }, { TAG_DONE, 0 } };
    st->g_fsw = g = CreateGadgetA(CHECKBOX_KIND, g, &nfsw, tfsw);

    for (int i = 0; i < 6; i++) {
        WORD gx = (WORD)(16 + (i % 3) * 172);
        WORD gy = (WORD)(222 + (i / 3) * 22);
        struct NewGadget na = { gx, gy, 18, 16, (STRPTR)g_mp_app_names[i], NULL, (UWORD)(10 + i), PLACETEXT_RIGHT, NULL, NULL };
        struct TagItem ta[] = { { GTCB_Checked, (st->app_mask & (1U << i)) ? 1U : 0U }, { TAG_DONE, 0 } };
        st->g_apps[i] = g = CreateGadgetA(CHECKBOX_KIND, g, &na, ta);
    }

    struct NewGadget nauth = { 16, 274, 176, 24, (STRPTR)"Auth/Revoke mesa3d.x64", NULL, 20, PLACETEXT_IN, NULL, NULL };
    struct NewGadget nbnc  = { 202, 274, 136, 24, (STRPTR)"Run 3D Bench", NULL, 21, PLACETEXT_IN, NULL, NULL };
    struct NewGadget nsave = { 16, 342, 100, 24, (STRPTR)"Save", NULL, 30, PLACETEXT_IN, NULL, NULL };
    struct NewGadget nuse  = { 222, 342, 100, 24, (STRPTR)"Use", NULL, 31, PLACETEXT_IN, NULL, NULL };
    struct NewGadget ncan  = { 428, 342, 100, 24, (STRPTR)"Cancel", NULL, 32, PLACETEXT_IN, NULL, NULL };
    g = CreateGadgetA(BUTTON_KIND, g, &nauth, NULL);
    g = CreateGadgetA(BUTTON_KIND, g, &nbnc, NULL);
    g = CreateGadgetA(BUTTON_KIND, g, &nsave, NULL);
    g = CreateGadgetA(BUTTON_KIND, g, &nuse, NULL);
    g = CreateGadgetA(BUTTON_KIND, g, &ncan, NULL);

    st->glist = glist;
    struct TagItem wt[] = {
        { WA_Left, 200 }, { WA_Top, 105 }, { WA_Width, 544 }, { WA_Height, 382 },
        { WA_Title, (IPTR)"Mesa3D / OpenGL / Vulkan / Warp3D Prefs" },
        { WA_Flags, WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET | WFLG_ACTIVATE },
        { WA_IDCMP, IDCMP_CLOSEWINDOW | IDCMP_GADGETUP | IDCMP_MOUSEBUTTONS },
        { WA_Gadgets, (IPTR)glist }, { WA_UserData, (IPTR)st }, { TAG_DONE, 0 }
    };
    struct Window *w = OpenWindowTagList(NULL, wt);
    if (w) { w->OnRedraw = mp_draw; w->OnEvent = mp_ev; w->OnClose = mp_close; }
    else { FreeGadgets(glist); wb_free(st); }
    intuition_redraw_all();
}
