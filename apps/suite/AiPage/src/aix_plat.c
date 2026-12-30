/* Native AmI x64 OS (MC68060 POSIX + AmigaOS Bridge) backend for AiPage 2.0
 * Features:
 *   - Direct RTG ARGB32 Workbench window blitting (amiga_wb_win_blit)
 *   - Native window-attached pull-down menus (toolbar.library)
 *   - Enhanced 16-unit system clipboard (amiga_clip_write_ex / read_ex)
 *   - Native 55+ Amiga DataTypes image & text import (amiga_dt_decode_argb / text)
 *   - Live public ARexx port (AIPAGE.1)
 */
#include "ap.h"
#include "amigaos68k/amiga_lvo.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int fw_plat_list_dir(const char *dir, FwDirEntry *entries, int max_entries)
{
    DIR *dp;
    struct dirent *de;
    int cnt = 0;
    if (!dir || !entries || max_entries <= 0) return 0;
    dp = opendir(dir);
    if (!dp) return 0;
    while ((de = readdir(dp)) != NULL && cnt < max_entries) {
        char full[512];
        struct stat st;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        fw_strlcpy(entries[cnt].name, de->d_name, sizeof(entries[cnt].name));
        snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
        if (stat(full, &st) == 0) {
            entries[cnt].is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
            entries[cnt].size   = (long)st.st_size;
        } else {
            entries[cnt].is_dir = 0;
            entries[cnt].size   = 0;
        }
        cnt++;
    }
    closedir(dp);
    return cnt;
}

static int aix_clip_write(int unit, const uint8_t *data, size_t len)
{
    if (!data || len == 0) return 0;
    if (unit < 0 || unit >= AMIGA_CLIP_MAX_UNITS) unit = 0;
    return amiga_clip_write_ex(unit, data, (unsigned long)len, 0UL, "AiPage") >= 0 ? 1 : 0;
}

static int aix_clip_read(int unit, uint8_t **out, size_t *out_len)
{
    amiga_clip_info_t info;
    uint8_t *buf;
    int got;
    if (!out || !out_len) return 0;
    *out = NULL; *out_len = 0;
    if (unit < 0 || unit >= AMIGA_CLIP_MAX_UNITS) unit = 0;
    if (amiga_clip_get_info(unit, &info) != 0 || info.len == 0) return 0;
    buf = (uint8_t *)malloc(info.len);
    if (!buf) return 0;
    got = amiga_clip_read_ex(unit, 0UL, buf, info.len, 0UL, NULL);
    if (got <= 0) { free(buf); return 0; }
    *out = buf;
    *out_len = (size_t)got;
    return 1;
}

static int aix_dt_load_picture(const char *path, uint32_t **out_argb, int *out_w, int *out_h)
{
    amiga_dt_info_t info;
    uint32_t *buf;
    size_t max_px = 1024U * 1024U;
    if (!path || !out_argb || !out_w || !out_h) return 0;
    *out_argb = NULL; *out_w = 0; *out_h = 0;
    buf = (uint32_t *)malloc(max_px * 4U);
    if (!buf) return 0;
    memset(&info, 0, sizeof(info));
    if (amiga_dt_decode_argb(path, &info, buf, (unsigned long)(max_px * 4U)) == 0 &&
        info.w > 0 && info.h > 0) {
        *out_argb = buf;
        *out_w = (int)info.w;
        *out_h = (int)info.h;
        return 1;
    }
    free(buf);
    return 0;
}

static int aix_dt_load_text(const char *path, char **out_text, size_t *out_len)
{
    amiga_dt_info_t info;
    char *buf;
    size_t cap = 65536U;
    if (!path || !out_text || !out_len) return 0;
    *out_text = NULL; *out_len = 0;
    buf = (char *)calloc(1, cap);
    if (!buf) return 0;
    memset(&info, 0, sizeof(info));
    if (amiga_dt_decode_text(path, &info, buf, (unsigned long)(cap - 1U)) == 0 && buf[0]) {
        *out_text = buf;
        *out_len = strlen(buf);
        return 1;
    }
    free(buf);
    return 0;
}

static void aix_get_date_str(char *buf, size_t cap)
{
    time_t now = time(NULL);
    struct tm *tmv = localtime(&now);
    if (tmv) strftime(buf, cap, "%d-%b-%Y", tmv);
    else fw_strlcpy(buf, AP_DATE, cap);
}

static void attach_ap_menus(int wb_win)
{
    amiga_wb_menu_spec_t ms;
    int n = 0;
    memset(&ms, 0, sizeof(ms));
    ms.menu_count = 5;
    strcpy(ms.menu_titles[0], "Project");
    strcpy(ms.menu_titles[1], "Edit");
    strcpy(ms.menu_titles[2], "Layout");
    strcpy(ms.menu_titles[3], "View");
    strcpy(ms.menu_titles[4], "Help");
    #define MI(m, fl, sc, lb) do { \
        ms.items[n].menu_idx = (m); ms.items[n].flags = (fl); \
        ms.items[n].shortcut = (sc); snprintf(ms.items[n].label, 40, "%s", (lb)); n++; \
    } while (0)
    MI(0, 0, 'N', "New");
    MI(0, 0, 'O', "Open...");
    MI(0, 0, 'S', "Save");
    MI(0, 0, 'P', "Export PDF...");
    MI(0, 1, 0,   "");
    MI(0, 0, 'Q', "Quit");
    MI(1, 0, 'Z', "Undo");
    MI(1, 0, 'C', "Copy");
    MI(1, 0, 'V', "Paste");
    MI(1, 0, 'K', "Check Spelling (UK)");
    MI(2, 0, 0,   "Add Page");
    MI(2, 0, 0,   "New Text Box");
    MI(3, 0, '+', "Zoom In");
    MI(3, 0, '-', "Zoom Out");
    MI(3, 0, '0', "Fit Page");
    MI(4, 0, '?', "About AiPage 2.0");
    #undef MI
    ms.item_count = (uint32_t)n;
    (void)amiga_wb_win_chrome(wb_win, 0, &ms, 1);
}

static int menu_to_ap_cmd(uint32_t code)
{
    int m = (int)(code & 0x1FU), it = (int)((code >> 5) & 0x3FU);
    if (m == 0) {
        if (it == 0) return AP_CMD_NEW;
        if (it == 1) return AP_CMD_OPEN;
        if (it == 2) return AP_CMD_SAVE;
        if (it == 3) return AP_CMD_EXPORT_PDF_DOC;
        if (it == 5) return AP_CMD_QUIT;
    } else if (m == 1) {
        if (it == 0) return AP_CMD_UNDO;
        if (it == 1) return AP_CMD_COPY;
        if (it == 2) return AP_CMD_PASTE;
        if (it == 3) return AP_CMD_SPELL_CHECK;
    } else if (m == 2) {
        if (it == 0) return AP_CMD_PAGE_ADD;
        if (it == 1) return AP_CMD_TOOL_TEXT;
    } else if (m == 3) {
        if (it == 0) return AP_CMD_ZOOM_IN;
        if (it == 1) return AP_CMD_ZOOM_OUT;
        if (it == 2) return AP_CMD_VIEW_FIT_PAGE;
    } else if (m == 4) {
        return AP_CMD_ABOUT;
    }
    return 0;
}

int ap_plat_run(ApApp *app)
{
    int wb_win, rexx_h, hold_ms = 0, elapsed = 0;
    const char *henv = getenv("AIX_HOLD_MS");
    if (henv && henv[0]) hold_ms = atoi(henv);

    app->plat_clip_write      = aix_clip_write;
    app->plat_clip_read       = aix_clip_read;
    app->plat_dt_load_picture = aix_dt_load_picture;
    app->plat_dt_load_text    = aix_dt_load_text;
    app->plat_get_date_str    = aix_get_date_str;

    if (access("support", F_OK) != 0 && access("/sys/Apps/AiPage/support", F_OK) == 0) {
        (void)chdir("/sys/Apps/AiPage");
    }

    int w = app->win_w > 0 ? app->win_w : 960;
    int h = app->win_h > 0 ? app->win_h : 640;
    if (w > 980) w = 980;
    if (h > 640) h = 640;
    app->win_w = w; app->win_h = h;

    wb_win = amiga_wb_win_open_at("AiPage 2.0 (AmI x64 OS RTG)", 28, 28,
                                  (unsigned long)w, (unsigned long)h, AMIGA_WB_WIN_MENU);
    if (wb_win < 0) {
        fprintf(stderr, "AiPage: failed to open Workbench window\n");
        return 1;
    }
    attach_ap_menus(wb_win);

    amiga_wb_event_t ev;
    while (amiga_wb_win_poll_event(wb_win, &ev, 0) > 0) {
        if (ev.type == AMIGA_WB_EV_RESIZE && ev.w >= 320 && ev.h >= 200) {
            app->win_w = (int)ev.w;
            app->win_h = (int)ev.h;
        }
    }

    rexx_h = amiga_rexx_port_open("AIPAGE", app->rexx_port_name, sizeof(app->rexx_port_name));
    app->running = 1;
    app->dirty_render = 1;

    ap_render_app(app);
    if (app->fb && app->fb_w > 0 && app->fb_h > 0) {
        (void)amiga_wb_win_blit(wb_win, app->fb, (unsigned long)app->fb_w, (unsigned long)app->fb_h);
    }
    app->dirty_render = 0;

    printf("[AIPAGE-READY] WIN=%dx%d PAGES=%d FONTS=%d PORT=%s\n",
           app->fb_w, app->fb_h, app->doc.page_count, fw_fonts_count(),
           app->rexx_port_name[0] ? app->rexx_port_name : "AIPAGE.1");
    fflush(stdout);

    while (app->running) {
        int got = amiga_wb_win_poll_event(wb_win, &ev, 25);
        if (got > 0) {
            if (ev.type == AMIGA_WB_EV_CLOSE) {
                app->running = 0;
            } else if (ev.type == AMIGA_WB_EV_RESIZE && ev.w >= 320 && ev.h >= 200) {
                app->win_w = (int)ev.w;
                app->win_h = (int)ev.h;
                app->dirty_render = 1;
            } else if (ev.type == AMIGA_WB_EV_MENUPICK) {
                int cmd = menu_to_ap_cmd(ev.code);
                if (cmd) ap_exec_cmd(app, cmd);
            } else if (ev.type == AMIGA_WB_EV_MOUSE_DOWN) {
                ap_handle_mouse_down(app, ev.x, ev.y, 0, 0, 0);
            } else if (ev.type == AMIGA_WB_EV_MOUSE_MOVE) {
                ap_handle_mouse_move(app, ev.x, ev.y, 0);
            } else if (ev.type == AMIGA_WB_EV_MOUSE_UP) {
                ap_handle_mouse_up(app, ev.x, ev.y, 0);
            } else if (ev.type == AMIGA_WB_EV_KEY) {
                ap_handle_key(app, 0, (char)(ev.code & 0xFFU), 0);
            }
        }
        if (rexx_h >= 0) {
            char rcmd[256], rres[256];
            int mid = amiga_rexx_port_poll(rexx_h, rcmd, sizeof(rcmd));
            if (mid > 0) {
                int rc = ap_rexx_dispatch(app, rcmd, rres, sizeof(rres));
                (void)amiga_rexx_port_reply(rexx_h, mid, rc, rres);
                app->dirty_render = 1;
            }
        }
        if (app->dirty_render) {
            ap_render_app(app);
            if (app->fb && app->fb_w > 0 && app->fb_h > 0) {
                (void)amiga_wb_win_blit(wb_win, app->fb, (unsigned long)app->fb_w, (unsigned long)app->fb_h);
            }
            app->dirty_render = 0;
        }
        if (hold_ms > 0) {
            elapsed += 25;
            if (elapsed >= hold_ms) break;
        }
    }

    if (rexx_h >= 0) amiga_rexx_port_close(rexx_h);
    amiga_wb_win_close(wb_win);
    return 0;
}
