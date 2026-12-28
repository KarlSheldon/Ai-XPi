#define _GNU_SOURCE
#include "aw_common.h"
#include "aw_url.h"

#include <ctype.h>
#include <errno.h>
#include <malloc.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <amigaos68k/amiga_lvo.h>
#include "aw_fast_ascii.h"

#define AW_HOME_URL "https://www.google.com/"

static uint32_t g_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL);
}

void aw_log_console(aw_app_t *app, char level, const char *msg) {
    if (!msg) return;
    printf("[AW-CON %c] %s\n", level, msg);
    fflush(stdout);
    if (!app) return;
    if (app->console_count >= AW_MAX_CONSOLE) {
        memmove(app->console, app->console + 1, sizeof(aw_console_entry_t) * (AW_MAX_CONSOLE - 1));
        app->console_count = AW_MAX_CONSOLE - 1;
    }
    aw_console_entry_t *e = &app->console[app->console_count++];
    e->level = level;
    snprintf(e->text, sizeof(e->text), "%s", msg);
    app->dirty = true;
}

void aw_log_net(aw_app_t *app, const char *method, const char *url,
                long status, const char *proto, const char *enc, size_t bytes, uint32_t ms) {
    if (!app) return;
    if (app->netlog_count >= AW_MAX_NETLOG) {
        memmove(app->netlog, app->netlog + 1, sizeof(aw_netlog_entry_t) * (AW_MAX_NETLOG - 1));
        app->netlog_count = AW_MAX_NETLOG - 1;
    }
    aw_netlog_entry_t *e = &app->netlog[app->netlog_count++];
    snprintf(e->method, sizeof(e->method), "%s", method ? method : "GET");
    snprintf(e->url, sizeof(e->url), "%s", url ? url : "");
    e->status = status;
    snprintf(e->proto, sizeof(e->proto), "%s", proto ? proto : "");
    snprintf(e->enc, sizeof(e->enc), "%s", enc ? enc : "identity");
    e->bytes = bytes;
    e->ms = ms;
    app->dirty = true;
}

void aw_refresh_downloads_dir(aw_app_t *app) {
    if (!app) return;
    if (amiga_downloads_get_dir(app->downloads_dir_amiga, sizeof(app->downloads_dir_amiga), 0) != 0) {
        strcpy(app->downloads_dir_amiga, "SYS:Downloads");
    }
    if (amiga_downloads_get_dir(app->downloads_dir_posix, sizeof(app->downloads_dir_posix), 1) != 0) {
        strcpy(app->downloads_dir_posix, "/sys/Downloads");
    }
}

void aw_resolve_url(const char *base, const char *rel, char *out, size_t cap) {
    aw_url_resolve(base, rel, out, cap);
}

void aw_collect_mem_stats(aw_app_t *app, aw_mem_stats_t *st) {
    memset(st, 0, sizeof(*st));
    st->app_struct_bytes = sizeof(aw_app_t);
    if (app) {
        for (int i = 0; i < app->tab_count; i++) {
            aw_tab_t *t = &app->tabs[i];
            st->arena_doc_bytes += t->doc_arena.total_bytes;
            st->arena_layout_bytes += t->layout_arena.total_bytes;
            st->array_bytes += (size_t)t->node_cap * sizeof(aw_dom_node_t) +
                               (size_t)t->rule_cap * sizeof(aw_css_rule_t) +
                               (size_t)t->box_cap * sizeof(aw_layout_box_t) +
                               (size_t)t->hist_cap * sizeof(char *);
            if (t->history) {
                for (int h = 0; h < t->hist_len; h++) {
                    if (t->history[h]) st->array_bytes += strlen(t->history[h]) + 1U;
                }
            }
            st->total_nodes += t->node_count;
            st->total_rules += t->rule_count;
            st->total_boxes += t->box_count;
            if (i != app->active_tab && !t->layout_valid) st->inactive_shed++;
        }
        st->img_cache_bytes = app->img_cache_bytes;
        st->img_hits = app->img_cache_hits;
        st->img_evictions = app->img_cache_evictions;
        for (int i = 0; i < AW_IMG_CACHE_SLOTS; i++) {
            if (app->img_cache[i].argb) st->img_slots_used++;
        }
        st->http_cache_bytes = app->http_cache_bytes;
        st->http_hits = app->http_cache_hits;
        st->http_misses = app->http_cache_misses;
        st->http_evictions = app->http_cache_evictions;
        for (int i = 0; i < AW_HTTP_CACHE_SLOTS; i++) {
            if (app->http_cache[i].body) st->http_slots_used++;
        }
        st->last_render_ms = app->last_render_ms;
        st->last_blit_ms = app->last_blit_ms;
        st->exec_free_bytes = app->exec_free_bytes;
        st->hmem_total_mib = app->hmem_total_mib;
        st->hmem_free_mib = app->hmem_free_mib;
        st->rad_count = app->rad_count;
        st->rad_hits = app->rad_cache_hits;
    }
    aw_glyph_cache_stats(&st->glyph_hits, &st->glyph_misses, &st->glyph_cache_bytes);
    struct mallinfo2 mi = mallinfo2();
    st->heap_used = mi.uordblks;
    st->heap_free = mi.fordblks;
    st->mmap_bytes = mi.hblkhd;
}

void aw_trim_memory(aw_app_t *app, bool clear_images) {
    if (!app) return;
    for (int i = 0; i < app->tab_count; i++) {
        if (i != app->active_tab) aw_tab_shed_layout(&app->tabs[i]);
    }
    if (clear_images) {
        aw_img_cache_clear(app);
        aw_http_cache_clear(app);
        aw_glyph_cache_clear();
    }
    malloc_trim(0);
    app->dirty = true;
}

void aw_print_mem_stats(aw_app_t *app) {
    aw_mem_stats_t ms;
    aw_collect_mem_stats(app, &ms);
    printf("[AMIGAWEB-MEM] struct=%lu arena=%lu nodes=%d boxes=%d img_cache=%lu http_cache=%lu glyph_cache=%lu heap_used=%lu mmap=%lu free_pool=%lu\n",
           (unsigned long)ms.app_struct_bytes,
           (unsigned long)(ms.arena_doc_bytes + ms.arena_layout_bytes),
           ms.total_nodes, ms.total_boxes,
           (unsigned long)ms.img_cache_bytes,
           (unsigned long)ms.http_cache_bytes,
           (unsigned long)ms.glyph_cache_bytes,
           (unsigned long)ms.heap_used,
           (unsigned long)ms.mmap_bytes,
           (unsigned long)ms.heap_free);
    fflush(stdout);
}

static void aw_tab_push_hist(aw_tab_t *tab, const char *url) {
    if (!tab || !url || !url[0]) return;
    if (tab->hist_pos < tab->hist_len) {
        for (int i = tab->hist_pos; i < tab->hist_len; i++) {
            free(tab->history[i]);
            tab->history[i] = NULL;
        }
        tab->hist_len = tab->hist_pos;
    }
    if (tab->hist_len >= AW_MAX_HISTORY) {
        free(tab->history[0]);
        memmove(tab->history, tab->history + 1, sizeof(char *) * (AW_MAX_HISTORY - 1));
        tab->hist_len = AW_MAX_HISTORY - 1;
    }
    if (tab->hist_len >= tab->hist_cap) {
        int nc = tab->hist_cap ? tab->hist_cap * 2 : 8;
        if (nc > AW_MAX_HISTORY) nc = AW_MAX_HISTORY;
        char **nh = (char **)realloc(tab->history, (size_t)nc * sizeof(char *));
        if (!nh) return;
        tab->history = nh;
        tab->hist_cap = nc;
    }
    tab->history[tab->hist_len++] = strdup(url);
    tab->hist_pos = tab->hist_len;
}

void aw_tab_switch(aw_app_t *app, int idx) {
    if (!app || idx < 0 || idx >= app->tab_count || idx == app->active_tab) return;
    aw_tab_shed_layout(&app->tabs[app->active_tab]);
    app->active_tab = idx;
    aw_tab_t *t = &app->tabs[idx];
    if (!t->layout_valid && t->node_count > 0) aw_layout_tab(app, t, app->win_w);
    malloc_trim(0);
    if (app->wb_win >= 0) {
        char wt[160];
        snprintf(wt, sizeof(wt), "AmigaWeb - %.140s", t->title[0] ? t->title : t->url);
        amiga_wb_win_set_title(app->wb_win, wt);
    }
    app->dirty = true;
}

int aw_tab_new(aw_app_t *app, const char *url) {
    if (app->tab_count >= AW_MAX_TABS) return app->active_tab;
    if (app->tab_count > 0) aw_tab_shed_layout(&app->tabs[app->active_tab]);
    int idx = app->tab_count++;
    aw_tab_t *t = &app->tabs[idx];
    memset(t, 0, sizeof(*t));
    t->used = true;
    strcpy(t->title, "New Tab");
    app->active_tab = idx;
    if (url && url[0]) aw_navigate(app, t, url, true);
    app->dirty = true;
    return idx;
}

void aw_tab_close(aw_app_t *app, int idx) {
    if (app->tab_count <= 1 || idx < 0 || idx >= app->tab_count) return;
    aw_tab_free_all(&app->tabs[idx]);
    for (int i = idx; i < app->tab_count - 1; i++) app->tabs[i] = app->tabs[i + 1];
    memset(&app->tabs[app->tab_count - 1], 0, sizeof(aw_tab_t));
    app->tab_count--;
    if (app->active_tab >= app->tab_count) app->active_tab = app->tab_count - 1;
    aw_tab_t *cur = &app->tabs[app->active_tab];
    if (!cur->layout_valid && cur->node_count > 0) aw_layout_tab(app, cur, app->win_w);
    malloc_trim(0);
    app->dirty = true;
}

static void aw_spawn_helper(const char *bin, const char *arg) {
    pid_t pid = fork();
    if (pid == 0) {
        if (arg && arg[0]) execl(bin, bin, arg, (char *)NULL);
        else execl(bin, bin, (char *)NULL);
        _exit(127);
    }
}

static bool aw_ext_is(const char *url, const char *ext) {
    size_t ul = strlen(url), el = strlen(ext);
    return ul >= el && strcasecmp(url + ul - el, ext) == 0;
}

static int aw_navigate_ex(aw_app_t *app, aw_tab_t *tab, const char *url, bool push_hist,
                          const char *method, const char *post_body, size_t post_len) {
    if (!tab || !url || !url[0]) return -1;
    bool is_post = (method && strcasecmp(method, "POST") == 0);
    char norm_url[AW_MAX_URL];
    if (!strstr(url, "://") &&
        strncasecmp(url, "SYS:", 4) != 0 &&
        strncasecmp(url, "RAM:", 4) != 0 &&
        strncasecmp(url, "RAD:", 4) != 0 &&
        strncasecmp(url, "RAD0:", 5) != 0 &&
        strncasecmp(url, "RAD1:", 5) != 0 &&
        strncasecmp(url, "RAD2:", 5) != 0 &&
        strncasecmp(url, "RAD3:", 5) != 0 &&
        strncasecmp(url, "GDRIVE:", 7) != 0 &&
        strncasecmp(url, "DH0:", 4) != 0 &&
        strncasecmp(url, "about:", 6) != 0 &&
        url[0] != '/') {
        snprintf(norm_url, sizeof(norm_url), "https://%s", url);
        url = norm_url;
    }
    snprintf(tab->url, sizeof(tab->url), "%s", url);
    if (push_hist && !is_post) aw_tab_push_hist(tab, url);

    /* Internal about: pages */
    if (strncasecmp(url, "about:", 6) == 0) {
        char *html = aw_about_page_html(app, url + 6);
        tab->is_tls = false;
        tab->last_status = 200;
        strcpy(tab->http_ver, "LOCAL");
        if (html) {
            aw_dom_parse_html(app, tab, html, strlen(html));
            free(html);
        }
        aw_layout_tab(app, tab, app->win_w);
        app->dirty = true;
        return 0;
    }

    /* Protocol handoff: irc://, ircs://, telnet:// */
    if (strncasecmp(url, "irc://", 6) == 0 || strncasecmp(url, "ircs://", 7) == 0) {
        aw_url_t u;
        aw_url_parse(url, &u);
        char html[1024];
        snprintf(html, sizeof(html),
                 "<html><head><title>IRC Handoff</title></head>"
                 "<body style=\"background:#101c2e;color:#e8eef6\">"
                 "<h1>AmigaWebIRC</h1><div class=\"card\">"
                 "<p>Server: %s:%u (%s)</p><p>Channel: %s</p>"
                 "<p>Launched /usr/bin/amigawebirc for live IRC session.</p></div></body></html>",
                 u.host[0] ? u.host : "irc.libera.chat", (unsigned)u.port,
                 u.is_tls ? "TLS" : "plain TCP", u.fragment[0] ? u.fragment : "#amiga");
        tab->is_tls = u.is_tls;
        tab->last_status = 200;
        strcpy(tab->http_ver, "IRC");
        aw_dom_parse_html(app, tab, html, strlen(html));
        aw_layout_tab(app, tab, app->win_w);
        if (!app->no_spawn && app->wb_win >= 0) aw_spawn_helper("/usr/bin/amigawebirc", url);
        app->dirty = true;
        return 0;
    }
    if (strncasecmp(url, "telnet://", 9) == 0) {
        aw_url_t u;
        aw_url_parse(url, &u);
        char html[1024];
        snprintf(html, sizeof(html),
                 "<html><head><title>Telnet Handoff</title></head>"
                 "<body style=\"background:#101c2e;color:#e8eef6\">"
                 "<h1>AmiTelnet</h1><div class=\"card\">"
                 "<p>Target: %s:%u</p>"
                 "<p>Run in Shell: AmiTelnet -p %u %s</p></div></body></html>",
                 u.host, (unsigned)u.port, (unsigned)u.port, u.host);
        tab->is_tls = false;
        tab->last_status = 200;
        strcpy(tab->http_ver, "TELNET");
        aw_dom_parse_html(app, tab, html, strlen(html));
        aw_layout_tab(app, tab, app->win_w);
        if (!app->no_spawn && app->wb_win >= 0) aw_spawn_helper("/usr/bin/amitelnet", url);
        app->dirty = true;
        return 0;
    }

    /* github://OWNER/REPO shortcut (validated via AmiWork github rules) */
    char api_url[AW_MAX_URL];
    if (strncasecmp(url, "github://", 9) == 0) {
        char clean[256];
        if (!aw_url_is_safe_github_repo(url + 9, clean, sizeof(clean))) {
            const char *eh = "<html><head><title>Invalid Repo</title></head><body><h1>Invalid github:// URL</h1><p>Use github://owner/repo</p></body></html>";
            aw_dom_parse_html(app, tab, eh, strlen(eh));
            aw_layout_tab(app, tab, app->win_w);
            app->dirty = true;
            return -1;
        }
        snprintf(api_url, sizeof(api_url), "https://api.github.com/repos/%s", clean);
        url = api_url;
    }

    uint32_t t_p0 = g_monotonic_ms();
    aw_net_resp_t resp;
    int rc = aw_net_fetch(app, url, is_post ? "POST" : "GET", post_body, post_len, &resp);
    uint32_t t_p1 = g_monotonic_ms();
    if (app->perf_stats) {
        fprintf(stderr, "[AMIGAWEB-PHASE] net_ms=%u status=%ld bytes=%lu url=%s\n",
                (unsigned)(t_p1 - t_p0), resp.status, (unsigned long)resp.body_len, url);
        fflush(stderr);
    }
    tab->last_status = resp.status;
    if (rc != 0 || !resp.body || (strcasestr(url, "aminet.com") != NULL && resp.status == 403)) {
        fprintf(stderr, "[AMIGAWEB-ERR] fetch '%s' failed: status=%ld err='%s'\n",
                url, resp.status, resp.err);
        fflush(stderr);
        char err_html[1400];
        if (strcasestr(url, "aminet.com") != NULL) {
            snprintf(err_html, sizeof(err_html),
                     "<html><head><title>Aminet Notice</title></head>"
                     "<body style=\"background:#101c2e;color:#e8eef6\">"
                     "<h1>Aminet Official Site</h1>"
                     "<p>www.aminet.com returned HTTP %ld (not the official Aminet server).</p>"
                     "<p>The official Amiga software archive is at:</p>"
                     "<p><a href=\"https://aminet.net/\">https://aminet.net/</a></p>"
                     "</body></html>", resp.status);
        } else {
            snprintf(err_html, sizeof(err_html),
                     "<html><head><title>Load Error</title></head>"
                     "<body style=\"background:#1c1215;color:#fed7d7\">"
                     "<h1>Cannot Load Page</h1><p>%.256s</p><p>%.200s</p></body></html>",
                     url, resp.err[0] ? resp.err : "Network error");
        }
        aw_dom_parse_html(app, tab, err_html, strlen(err_html));
        aw_layout_tab(app, tab, app->win_w);
        aw_net_resp_free(&resp);
        app->dirty = true;
        return -1;
    }
    snprintf(tab->url, sizeof(tab->url), "%s", resp.final_url[0] ? resp.final_url : url);
    tab->is_tls = resp.is_tls;
    tab->last_status = resp.status;
    snprintf(tab->http_ver, sizeof(tab->http_ver), "%s", resp.http_ver);

    if (strstr(resp.content_type, "ftp-listing")) {
        char *html = aw_ftp_listing_to_html(tab->url, (const char *)resp.body, resp.body_len);
        if (html) { aw_dom_parse_html(app, tab, html, strlen(html)); free(html); }
    } else if (strstr(resp.content_type, "markdown") || aw_ext_is(tab->url, ".md") || aw_ext_is(tab->url, ".markdown")) {
        char *html = aw_markdown_to_html((const char *)resp.body, resp.body_len, tab->url);
        if (html) { aw_dom_parse_html(app, tab, html, strlen(html)); free(html); }
    } else if (strstr(resp.content_type, "json") || aw_ext_is(tab->url, ".json")) {
        char *html = aw_json_to_html((const char *)resp.body, resp.body_len, tab->url);
        if (html) { aw_dom_parse_html(app, tab, html, strlen(html)); free(html); }
    } else if (strstr(resp.content_type, "pdf") || aw_ext_is(tab->url, ".pdf") ||
               (resp.body_len >= 5 && memcmp(resp.body, "%PDF-", 5) == 0)) {
        char *html = aw_pdf_to_html(app, resp.body, resp.body_len, tab->url);
        if (html) { aw_dom_parse_html(app, tab, html, strlen(html)); free(html); }
    } else if (strstr(resp.content_type, "csv") || aw_ext_is(tab->url, ".csv")) {
        char *html = aw_csv_to_html((const char *)resp.body, resp.body_len, ',', tab->url);
        if (html) { aw_dom_parse_html(app, tab, html, strlen(html)); free(html); }
    } else if (strstr(resp.content_type, "tab-separated") || aw_ext_is(tab->url, ".tsv")) {
        char *html = aw_csv_to_html((const char *)resp.body, resp.body_len, '\t', tab->url);
        if (html) { aw_dom_parse_html(app, tab, html, strlen(html)); free(html); }
    } else if (aw_ext_is(tab->url, ".docx") || aw_ext_is(tab->url, ".xlsx") ||
               aw_ext_is(tab->url, ".pptx") || aw_ext_is(tab->url, ".rtf") ||
               aw_ext_is(tab->url, ".sqlite") || aw_ext_is(tab->url, ".sqlite3") ||
               aw_ext_is(tab->url, ".db") || aw_ext_is(tab->url, ".yaml") ||
               aw_ext_is(tab->url, ".yml") || aw_ext_is(tab->url, ".toml") ||
               aw_ext_is(tab->url, ".woff") || aw_ext_is(tab->url, ".woff2") ||
               aw_ext_is(tab->url, ".mht") || aw_ext_is(tab->url, ".mhtml") ||
               aw_ext_is(tab->url, ".zip") || aw_ext_is(tab->url, ".lha") ||
               aw_ext_is(tab->url, ".7z") || aw_ext_is(tab->url, ".tar") ||
               aw_ext_is(tab->url, ".gz") || aw_ext_is(tab->url, ".bz2") ||
               aw_ext_is(tab->url, ".xz") || aw_ext_is(tab->url, ".rar")) {
        char lp[AW_MAX_URL];
        bool is_local = (strcmp(resp.http_ver, "LOCAL") == 0);
        if (is_local) {
            aw_map_local_path(tab->url, lp, sizeof(lp));
        } else {
            snprintf(lp, sizeof(lp), "/ram/.aw_dt_tmp");
            FILE *fp = fopen(lp, "wb");
            if (fp) { (void)fwrite(resp.body, 1, resp.body_len, fp); fclose(fp); }
        }
        amiga_dt_info_t dti;
        memset(&dti, 0, sizeof(dti));
        char *dt_txt = (char *)malloc(65536U);
        char *html = NULL;
        if (dt_txt && amiga_dt_decode_text(lp, &dti, dt_txt, 65536U) >= 0 && dti.base_name[0]) {
            html = aw_dt_to_html(tab->url, dti.base_name, dt_txt);
        }
        free(dt_txt);
        if (!is_local) remove(lp);
        if (html) { aw_dom_parse_html(app, tab, html, strlen(html)); free(html); }
        else { aw_dom_parse_html_cs(app, tab, (const char *)resp.body, resp.body_len, resp.content_type); }
    } else if (strstr(resp.content_type, "svg")) {
        size_t wcap = resp.body_len + 256U;
        char *wrap = (char *)malloc(wcap);
        if (wrap) {
            snprintf(wrap, wcap, "<html><head><title>SVG Viewer</title></head><body>%s</body></html>",
                     (const char *)resp.body);
            aw_dom_parse_html(app, tab, wrap, strlen(wrap));
            free(wrap);
        }
    } else if (strncasecmp(resp.content_type, "image/", 6) == 0) {
        char wrap[1024];
        snprintf(wrap, sizeof(wrap),
                 "<html><head><title>Image Viewer</title></head><body><img src=\"%.500s\"></body></html>",
                 tab->url);
        aw_dom_parse_html(app, tab, wrap, strlen(wrap));
    } else if (strstr(resp.content_type, "html") ||
               strcasestr((const char *)resp.body, "<html") ||
               strcasestr((const char *)resp.body, "<!doctype")) {
        uint32_t t_pa0 = g_monotonic_ms();
        aw_dom_parse_html_cs(app, tab, (const char *)resp.body, resp.body_len, resp.content_type);
        uint32_t t_pa1 = g_monotonic_ms();
        if (app->perf_stats) {
            fprintf(stderr, "[AMIGAWEB-PHASE] parse_ms=%u nodes=%d rules=%d\n",
                    (unsigned)(t_pa1 - t_pa0), tab->node_count, tab->rule_count);
            fflush(stderr);
        }
        aw_run_page_scripts(app, tab);
        uint32_t t_js1 = g_monotonic_ms();
        if (app->perf_stats) {
            fprintf(stderr, "[AMIGAWEB-PHASE] js_ms=%u\n", (unsigned)(t_js1 - t_pa1));
            fflush(stderr);
        }
    } else {
        size_t wcap = resp.body_len + 256U;
        char *wrap = (char *)malloc(wcap);
        if (wrap) {
            snprintf(wrap, wcap,
                     "<html><head><title>%s</title></head><body><pre>%s</pre></body></html>",
                     url, (const char *)resp.body);
            aw_dom_parse_html(app, tab, wrap, strlen(wrap));
            free(wrap);
        }
    }
    aw_net_resp_free(&resp);
    uint32_t t_lo0 = g_monotonic_ms();
    aw_layout_tab(app, tab, app->win_w);
    uint32_t t_lo1 = g_monotonic_ms();
    if (app->perf_stats) {
        fprintf(stderr, "[AMIGAWEB-PHASE] layout_ms=%u boxes=%d\n",
                (unsigned)(t_lo1 - t_lo0), tab->box_count);
        fflush(stderr);
    }
    malloc_trim(0);
    if (app->wb_win >= 0) {
        char wt[160];
        snprintf(wt, sizeof(wt), "AmigaWeb - %.140s", tab->title[0] ? tab->title : tab->url);
        amiga_wb_win_set_title(app->wb_win, wt);
    }
    app->dirty = true;
    return 0;
}

static void aw_url_encode(const char *src, char *out, size_t cap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && o + 4 < cap; p++) {
        unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') {
            out[o++] = (char)c;
        } else if (c == ' ') {
            out[o++] = '+';
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 15];
        }
    }
    out[o] = 0;
}

int aw_navigate(aw_app_t *app, aw_tab_t *tab, const char *url, bool push_hist) {
    return aw_navigate_ex(app, tab, url, push_hist, "GET", NULL, 0);
}

static void aw_submit_form(aw_app_t *app, aw_tab_t *tab, int field_idx) {
    if (!tab || !tab->forms || field_idx < 0 || field_idx >= tab->form_count) return;
    int form_node = tab->forms[field_idx].form_node;
    bool is_post = (strcasecmp(tab->forms[field_idx].method, "POST") == 0);
    char base_action[AW_MAX_URL];
    aw_resolve_url(tab->url, tab->forms[field_idx].action[0] ? tab->forms[field_idx].action : "", base_action, sizeof(base_action));
    char query[AW_MAX_URL];
    query[0] = 0;
    bool first = true;
    for (int i = 0; i < tab->form_count; i++) {
        aw_form_field_t *ff = &tab->forms[i];
        if (ff->form_node != form_node || !ff->name[0]) continue;
        if (ff->is_submit && i != field_idx) continue;
        char ev[256];
        aw_url_encode(ff->value, ev, sizeof(ev));
        size_t ql = strlen(query);
        snprintf(query + ql, sizeof(query) - ql, "%s%s=%s", first ? "" : "&", ff->name, ev);
        first = false;
    }
    tab->focused_field = -1;
    if (is_post) {
        fprintf(stderr, "[AMIGAWEB-POST] url='%s' bytes=%lu\n", base_action, (unsigned long)strlen(query));
        fflush(stderr);
        aw_navigate_ex(app, tab, base_action, true, "POST", query, strlen(query));
        return;
    }
    char target[AW_MAX_URL];
    snprintf(target, sizeof(target), "%.250s%s%.250s", base_action,
             strchr(base_action, '?') ? "&" : "?", query);
    aw_navigate(app, tab, target, true);
}

static void aw_apply_mem_profile(aw_app_t *app, bool low, bool high) {
    app->low_mem = low;
    app->high_mem = high && !low;
    if (low) {
        app->max_nodes = AW_MAX_NODES_LOW;
        app->max_boxes = AW_MAX_BOXES_LOW;
        app->max_rules = AW_MAX_RULES_LOW;
        app->max_page_imgs = 12;
        app->img_cache_budget = AW_IMG_CACHE_LOW;
        app->http_cache_budget = AW_HTTP_CACHE_LOW;
        app->http_item_cap = AW_HTTP_CACHE_ITEM_LOW;
        app->js_mem_limit = 4U * 1024U * 1024U;
    } else if (high) {
        app->max_nodes = AW_MAX_NODES_HIGH;
        app->max_boxes = AW_MAX_BOXES_HIGH;
        app->max_rules = AW_MAX_RULES_HIGH;
        app->max_page_imgs = 40;
        app->img_cache_budget = AW_IMG_CACHE_HIGH;
        app->http_cache_budget = AW_HTTP_CACHE_HIGH;
        app->http_item_cap = AW_HTTP_CACHE_MAX_ITEM;
        app->js_mem_limit = 32U * 1024U * 1024U;
    } else {
        app->max_nodes = AW_MAX_NODES_DEF;
        app->max_boxes = AW_MAX_BOXES_DEF;
        app->max_rules = AW_MAX_RULES_DEF;
        app->max_page_imgs = 24;
        app->img_cache_budget = AW_IMG_CACHE_DEF;
        app->http_cache_budget = AW_HTTP_CACHE_DEF;
        app->http_item_cap = AW_HTTP_CACHE_ITEM_DEF;
        app->js_mem_limit = 16U * 1024U * 1024U;
    }
}

static void aw_set_toast(aw_app_t *app, const char *msg, uint32_t ms) {
    if (!app || !msg) return;
    snprintf(app->toast_msg, sizeof(app->toast_msg), "%s", msg);
    app->toast_until_ms = g_monotonic_ms() + (ms ? ms : 3500U);
    app->dirty = true;
}

static void aw_mkdir_p(const char *path) {
    if (!path || !path[0]) return;
    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/') tmp[--len] = 0;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) { /* ignore intermediate errors */ }
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) { /* ignore */ }
}

#define AW_PREFS_DIR  "/sys/Prefs/Env-Archive/AmigaWeb"
#define AW_PREFS_FILE AW_PREFS_DIR "/prefs.ini"
#define AW_FAVS_FILE  AW_PREFS_DIR "/favourites.txt"

typedef struct aw_search_eng {
    const char *name;
    const char *tag;
    const char *url_prefix;
    const char *alias;
} aw_search_eng_t;

static const aw_search_eng_t g_search_engines[AW_SEARCH_COUNT] = {
    { "Google",     "G",   "https://www.google.com/search?q=",             "g" },
    { "DuckDuckGo", "DDG", "https://html.duckduckgo.com/html/?q=",         "ddg" },
    { "Aminet",     "AMN", "https://aminet.net/search?query=",             "aminet" },
    { "Wikipedia",  "W",   "https://en.wikipedia.org/w/index.php?search=", "wiki" },
};

const char *aw_search_engine_name(int idx) {
    if (idx < 0 || idx >= AW_SEARCH_COUNT) idx = 0;
    return g_search_engines[idx].name;
}

const char *aw_search_engine_tag(int idx) {
    if (idx < 0 || idx >= AW_SEARCH_COUNT) idx = 0;
    return g_search_engines[idx].tag;
}

static int aw_search_engine_from_name(const char *name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < AW_SEARCH_COUNT; i++) {
        if (strcasecmp(name, g_search_engines[i].name) == 0 ||
            strcasecmp(name, g_search_engines[i].tag) == 0 ||
            strcasecmp(name, g_search_engines[i].alias) == 0) {
            return i;
        }
    }
    return -1;
}

static void aw_prefs_save(const aw_app_t *app) {
    if (!app) return;
    aw_mkdir_p(AW_PREFS_DIR);
    FILE *fp = fopen(AW_PREFS_FILE, "wb");
    if (!fp) return;
    fprintf(fp, "SEARCH_ENGINE=%s\nZOOM=%d\n",
            aw_search_engine_name(app->search_engine),
            app->zoom_pct ? app->zoom_pct : 100);
    fclose(fp);
}

static void aw_prefs_load(aw_app_t *app) {
    if (!app) return;
    FILE *fp = fopen(AW_PREFS_FILE, "rb");
    if (!fp) return;
    char line[160];
    while (fgets(line, sizeof(line), fp)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\r' || line[l - 1] == '\n' || line[l - 1] == ' ')) line[--l] = 0;
        if (strncasecmp(line, "SEARCH_ENGINE=", 14) == 0) {
            int idx = aw_search_engine_from_name(line + 14);
            if (idx >= 0) app->search_engine = idx;
        } else if (strncasecmp(line, "ZOOM=", 5) == 0) {
            int z = atoi(line + 5);
            if (z >= 80 && z <= 150) app->zoom_pct = z;
        }
    }
    fclose(fp);
}

static bool aw_is_search_input(const char *s, int default_eng, int *out_eng, const char **out_query) {
    if (!s || !s[0]) return false;
    *out_eng = (default_eng >= 0 && default_eng < AW_SEARCH_COUNT) ? default_eng : 0;
    *out_query = s;

    /* Explicit '?' prefix forces search */
    if (s[0] == '?') {
        const char *q = s + 1;
        while (*q == ' ' || *q == '\t') q++;
        if (!*q) return false;
        *out_query = q;
        return true;
    }

    /* Keyword prefixes: g, ddg, aminet, wiki */
    for (int i = 0; i < AW_SEARCH_COUNT; i++) {
        size_t al = strlen(g_search_engines[i].alias);
        if (strncasecmp(s, g_search_engines[i].alias, al) == 0 && s[al] == ' ') {
            const char *q = s + al + 1;
            while (*q == ' ' || *q == '\t') q++;
            if (*q) {
                *out_eng = i;
                *out_query = q;
                return true;
            }
        }
    }

    /* Explicit URL / AmigaDOS / internal scheme -> NOT a search */
    if (s[0] == '/' || strstr(s, "://") != NULL ||
        strncasecmp(s, "SYS:", 4) == 0 ||
        strncasecmp(s, "RAM:", 4) == 0 ||
        strncasecmp(s, "RAD:", 4) == 0 ||
        strncasecmp(s, "RAD0:", 5) == 0 ||
        strncasecmp(s, "RAD1:", 5) == 0 ||
        strncasecmp(s, "RAD2:", 5) == 0 ||
        strncasecmp(s, "RAD3:", 5) == 0 ||
        strncasecmp(s, "GDRIVE:", 7) == 0 ||
        strncasecmp(s, "DH0:", 4) == 0 ||
        strncasecmp(s, "about:", 6) == 0) {
        return false;
    }

    /* Contains whitespace -> search query */
    for (const char *p = s; *p; p++) {
        if (*p == ' ' || *p == '\t') return true;
    }

    /* localhost(:port|/...) -> URL */
    if (strncasecmp(s, "localhost", 9) == 0 &&
        (s[9] == 0 || s[9] == ':' || s[9] == '/')) {
        return false;
    }

    /* Contains dot (domain / filename) -> URL */
    if (strchr(s, '.') != NULL) return false;

    /* Bare dot-less word -> search query */
    return true;
}

static int aw_navigate_omnibox(aw_app_t *app, aw_tab_t *tab, const char *raw) {
    if (!app || !tab || !raw) return -1;
    char trimmed[AW_MAX_URL];
    while (*raw == ' ' || *raw == '\t') raw++;
    snprintf(trimmed, sizeof(trimmed), "%s", raw);
    size_t tl = strlen(trimmed);
    while (tl > 0 && (trimmed[tl - 1] == ' ' || trimmed[tl - 1] == '\t' || trimmed[tl - 1] == '\r' || trimmed[tl - 1] == '\n'))
        trimmed[--tl] = 0;
    if (!trimmed[0]) return -1;

    int eng = app->search_engine;
    const char *q = NULL;
    if (aw_is_search_input(trimmed, app->search_engine, &eng, &q)) {
        char enc[320];
        aw_url_encode(q, enc, sizeof(enc));
        char target[AW_MAX_URL];
        snprintf(target, sizeof(target), "%s%s", g_search_engines[eng].url_prefix, enc);
        printf("[AMIGAWEB-SEARCH] engine=%s query='%s' url='%s'\n",
               aw_search_engine_name(eng), q, target);
        fflush(stdout);
        char msg[128];
        snprintf(msg, sizeof(msg), "Searching %s for '%.80s'...", aw_search_engine_name(eng), q);
        aw_set_toast(app, msg, 3500U);
        return aw_navigate(app, tab, target, true);
    }
    return aw_navigate(app, tab, trimmed, true);
}

bool aw_is_favourite(const aw_app_t *app, const char *url) {
    if (!app || !url || !url[0]) return false;
    for (int i = 0; i < app->bookmark_count; i++) {
        if (strcasecmp(app->bookmarks[i][1], url) == 0) return true;
    }
    return false;
}

static void aw_favourites_save(const aw_app_t *app) {
    if (!app) return;
    aw_mkdir_p(AW_PREFS_DIR);
    FILE *fp = fopen(AW_FAVS_FILE, "wb");
    if (!fp) return;
    for (int i = 0; i < app->bookmark_count; i++) {
        fprintf(fp, "%s\t%s\n", app->bookmarks[i][0], app->bookmarks[i][1]);
    }
    fclose(fp);
}

static void aw_favourites_load(aw_app_t *app) {
    static const char *const def_bm[][2] = {
        { "Google",     "https://www.google.com/" },
        { "Welcome",    "SYS:Samples/welcome_web.html" },
        { "Aminet",     "https://aminet.net/" },
        { "DuckDuckGo", "https://html.duckduckgo.com/html/" },
        { "SVG Demo",   "SYS:Samples/Web/sample.svg" },
        { "Markdown",   "SYS:Samples/Web/sample.md" },
        { "SQLite",     "SYS:Samples/Web/sample.sqlite" },
        { "GDRIVE:",    "GDRIVE:" },
        { "Plugins",    "about:plugins" },
        { "Apps",       "about:apps" },
        { "Memory",     "about:memory" },
    };
    app->bookmark_count = 0;
    FILE *fp = fopen(AW_FAVS_FILE, "rb");
    if (fp) {
        char line[384];
        while (fgets(line, sizeof(line), fp) && app->bookmark_count < AW_MAX_BOOKMARKS) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\r' || line[l - 1] == '\n')) line[--l] = 0;
            if (!line[0]) continue;
            char *sep = strchr(line, '\t');
            if (!sep) continue;
            *sep = 0;
            const char *t = line;
            const char *u = sep + 1;
            if (!u[0]) continue;
            snprintf(app->bookmarks[app->bookmark_count][0], sizeof(app->bookmarks[0][0]), "%s", t[0] ? t : u);
            snprintf(app->bookmarks[app->bookmark_count][1], sizeof(app->bookmarks[0][1]), "%s", u);
            app->bookmark_count++;
        }
        fclose(fp);
    }
    if (app->bookmark_count == 0) {
        for (size_t i = 0; i < sizeof(def_bm) / sizeof(def_bm[0]) && i < AW_MAX_BOOKMARKS; i++) {
            snprintf(app->bookmarks[i][0], sizeof(app->bookmarks[i][0]), "%s", def_bm[i][0]);
            snprintf(app->bookmarks[i][1], sizeof(app->bookmarks[i][1]), "%s", def_bm[i][1]);
            app->bookmark_count++;
        }
    }
}

static int aw_favourite_add(aw_app_t *app, const char *title, const char *url) {
    if (!app || !url || !url[0]) return -1;
    if (aw_is_favourite(app, url)) {
        aw_set_toast(app, "Already in Favourites", 2500U);
        return 0;
    }
    if (app->bookmark_count >= AW_MAX_BOOKMARKS) {
        aw_set_toast(app, "Favourites list full (max 16)", 3000U);
        return -1;
    }
    char clean_t[160];
    snprintf(clean_t, sizeof(clean_t), "%s", (title && title[0]) ? title : url);
    for (char *p = clean_t; *p; p++) {
        if (*p == '\t' || *p == '\r' || *p == '\n') *p = ' ';
    }
    int idx = app->bookmark_count++;
    snprintf(app->bookmarks[idx][0], sizeof(app->bookmarks[idx][0]), "%s", clean_t);
    snprintf(app->bookmarks[idx][1], sizeof(app->bookmarks[idx][1]), "%s", url);
    aw_favourites_save(app);
    printf("[AMIGAWEB-FAV] action=add title='%s' url='%s'\n", clean_t, url);
    fflush(stdout);
    char msg[128];
    snprintf(msg, sizeof(msg), "Added favourite: %.90s", clean_t);
    aw_set_toast(app, msg, 3000U);
    return 0;
}

static void aw_favourite_remove(aw_app_t *app, int idx) {
    if (!app || idx < 0 || idx >= app->bookmark_count) return;
    char old_t[160], old_u[160];
    snprintf(old_t, sizeof(old_t), "%s", app->bookmarks[idx][0]);
    snprintf(old_u, sizeof(old_u), "%s", app->bookmarks[idx][1]);
    for (int i = idx; i < app->bookmark_count - 1; i++) {
        memcpy(app->bookmarks[i][0], app->bookmarks[i + 1][0], sizeof(app->bookmarks[0][0]));
        memcpy(app->bookmarks[i][1], app->bookmarks[i + 1][1], sizeof(app->bookmarks[0][1]));
    }
    app->bookmark_count--;
    aw_favourites_save(app);
    printf("[AMIGAWEB-FAV] action=remove title='%s' url='%s'\n", old_t, old_u);
    fflush(stdout);
    char msg[128];
    snprintf(msg, sizeof(msg), "Removed favourite: %.90s", old_t);
    aw_set_toast(app, msg, 3000U);
}

static void aw_favourite_toggle(aw_app_t *app, const char *title, const char *url) {
    if (!app || !url || !url[0]) return;
    for (int i = 0; i < app->bookmark_count; i++) {
        if (strcasecmp(app->bookmarks[i][1], url) == 0) {
            aw_favourite_remove(app, i);
            return;
        }
    }
    aw_favourite_add(app, title, url);
}

static void aw_html_escape_write(FILE *fp, const char *s) {
    if (!s) return;
    for (const char *p = s; *p; p++) {
        if (*p == '&') fputs("&amp;", fp);
        else if (*p == '<') fputs("&lt;", fp);
        else if (*p == '>') fputs("&gt;", fp);
        else if (*p == '"') fputs("&quot;", fp);
        else fputc(*p, fp);
    }
}

static void aw_serialize_dom_node(FILE *fp, const aw_tab_t *tab, int idx, int depth) {
    if (!tab || idx < 0 || idx >= tab->node_count || depth > 48) return;
    const aw_dom_node_t *n = &tab->nodes[idx];
    if (n->is_text) {
        if (n->text && n->text[0]) aw_html_escape_write(fp, n->text);
        return;
    }
    const char *tag = (n->tag && n->tag[0]) ? n->tag : "div";
    if (strcasecmp(tag, "script") == 0) return;
    fprintf(fp, "<%s", tag);
    if (n->href && n->href[0]) { fputs(" href=\"", fp); aw_html_escape_write(fp, n->href); fputc('"', fp); }
    if (n->src && n->src[0]) { fputs(" src=\"", fp); aw_html_escape_write(fp, n->src); fputc('"', fp); }
    if (n->id_attr && n->id_attr[0]) { fputs(" id=\"", fp); aw_html_escape_write(fp, n->id_attr); fputc('"', fp); }
    if (n->class_attr && n->class_attr[0]) { fputs(" class=\"", fp); aw_html_escape_write(fp, n->class_attr); fputc('"', fp); }
    fputc('>', fp);
    bool is_void = (strcasecmp(tag, "br") == 0 || strcasecmp(tag, "hr") == 0 ||
                    strcasecmp(tag, "img") == 0 || strcasecmp(tag, "meta") == 0 ||
                    strcasecmp(tag, "input") == 0 || strcasecmp(tag, "link") == 0);
    if (!is_void) {
        for (int c = n->first_child; c >= 0 && c < tab->node_count; c = tab->nodes[c].next_sibling) {
            aw_serialize_dom_node(fp, tab, c, depth + 1);
        }
        fprintf(fp, "</%s>", tag);
    }
}

static void aw_make_safe_filename(const char *title, char *out, size_t cap) {
    if (!out || cap < 8) return;
    const char *src = (title && title[0]) ? title : "saved_page";
    size_t o = 0;
    bool prev_us = false;
    for (const unsigned char *p = (const unsigned char *)src; *p && o < 48 && o + 6 < cap; p++) {
        if (isalnum(*p) || *p == '-') {
            out[o++] = (char)*p;
            prev_us = false;
        } else if (!prev_us && o > 0) {
            out[o++] = '_';
            prev_us = true;
        }
    }
    while (o > 0 && out[o - 1] == '_') o--;
    if (o == 0) { strcpy(out, "saved_page"); o = strlen(out); }
    snprintf(out + o, cap - o, ".html");
}

static void aw_record_download(aw_app_t *app, const char *fname, const char *full_path,
                               size_t bytes, bool ok, const char *status) {
    if (!app) return;
    if (app->download_count >= AW_MAX_DOWNLOADS) {
        memmove(app->downloads, app->downloads + 1,
                sizeof(aw_download_entry_t) * (AW_MAX_DOWNLOADS - 1));
        app->download_count = AW_MAX_DOWNLOADS - 1;
    }
    aw_download_entry_t *de = &app->downloads[app->download_count++];
    snprintf(de->filename, sizeof(de->filename), "%s", fname ? fname : "file.html");
    snprintf(de->full_path, sizeof(de->full_path), "%.*s", (int)(sizeof(de->full_path) - 1), full_path ? full_path : "");
    de->bytes = bytes;
    de->ok = ok;
    snprintf(de->status, sizeof(de->status), "%s", status ? status : (ok ? "Saved" : "Failed"));
    app->dirty = true;
}

int aw_save_current_page(aw_app_t *app, char *out_path, size_t cap, size_t *out_bytes) {
    if (out_bytes) *out_bytes = 0;
    if (!app || app->tab_count <= 0) return -1;
    aw_tab_t *tab = &app->tabs[app->active_tab];
    aw_refresh_downloads_dir(app);
    aw_mkdir_p(app->downloads_dir_posix);

    char fname[96];
    aw_make_safe_filename(tab->title, fname, sizeof(fname));
    char dest[320];
    snprintf(dest, sizeof(dest), "%s/%s", app->downloads_dir_posix, fname);

    FILE *fp = fopen(dest, "wb");
    if (!fp) {
        aw_set_toast(app, "Save failed: cannot open Downloads file", 3500U);
        return -1;
    }

    const char *src_kind = "dom";
    bool wrote = false;
    /* 1. Exact bytes from bounded HTTP cache (zero extra RAM) */
    for (int i = 0; i < AW_HTTP_CACHE_SLOTS; i++) {
        aw_http_cache_entry_t *he = &app->http_cache[i];
        if (he->body && he->body_len > 0 && he->url && strcmp(he->url, tab->url) == 0) {
            if (fwrite(he->body, 1, he->body_len, fp) == he->body_len) {
                src_kind = "cache";
                wrote = true;
            }
            break;
        }
    }
    /* 2. Local file copy if tab URL maps to a readable file */
    if (!wrote && tab->url[0]) {
        char lp[AW_MAX_URL];
        aw_map_local_path(tab->url, lp, sizeof(lp));
        struct stat st;
        if (lp[0] && stat(lp, &st) == 0 && S_ISREG(st.st_mode)) {
            FILE *in = fopen(lp, "rb");
            if (in) {
                char buf[4096];
                size_t n;
                while ((n = fread(buf, 1, sizeof(buf), in)) > 0) (void)fwrite(buf, 1, n, fp);
                fclose(in);
                src_kind = "local";
                wrote = true;
            }
        }
    }
    /* 3. Serialize live DOM as standalone UTF-8 HTML5 */
    if (!wrote) {
        fprintf(fp, "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\"><title>");
        aw_html_escape_write(fp, tab->title[0] ? tab->title : "AmigaWeb Page");
        fprintf(fp, "</title></head><body>\n");
        if (tab->node_count > 0) aw_serialize_dom_node(fp, tab, 0, 0);
        fprintf(fp, "\n</body></html>\n");
        src_kind = "dom";
        wrote = true;
    }

    long sz = ftell(fp);
    fclose(fp);
    if (sz < 0) sz = 0;

    if (out_path && cap) snprintf(out_path, cap, "%s", dest);
    if (out_bytes) *out_bytes = (size_t)sz;
    aw_record_download(app, fname, dest, (size_t)sz, true, "Saved");
    printf("[AMIGAWEB-SAVE] file='%s' bytes=%ld src=%s\n", dest, sz, src_kind);
    fflush(stdout);
    char msg[128];
    snprintf(msg, sizeof(msg), "Saved %.60s (%ld B) -> Downloads", fname, sz);
    aw_set_toast(app, msg, 4000U);
    aw_log_console(app, 'I', msg);
    return 0;
}

int aw_print_current_page(aw_app_t *app) {
    if (!app || app->tab_count <= 0) return -1;
    aw_tab_t *tab = &app->tabs[app->active_tab];
    /* Close transient overlays so print captures a clean page frame */
    app->open_menu = -1;
    app->show_bookmarks = false;
    app->show_downloads = false;
    app->show_about = false;
    app->url_focused = false;
    if (app->fb && app->wb_win >= 0) {
        aw_render_frame(app);
        amiga_wb_win_blit(app->wb_win, app->fb, (unsigned long)app->win_w, (unsigned long)app->win_h);
    }
    int dt_h = app->show_devtools ? AW_DEVTOOLS_H : 0;
    int sh_h = (app->download_count > 0) ? AW_SHELF_H : 0;
    int vh = app->win_h - AW_CHROME_TOP - AW_STATUS_H - dt_h - sh_h;
    if (vh < 1) vh = app->win_h;
    const char *title = tab->title[0] ? tab->title : "AmigaWeb Page";
    int rc = -1;
#ifdef __AMIGAOS68K_POSIX__
    if (app->wb_win >= 0) {
        rc = amiga_wb_print_window(app->wb_win, title, (unsigned long)AW_CHROME_TOP, (unsigned long)vh);
    }
#else
    (void)vh;
    rc = 0;
#endif
    printf("[AMIGAWEB-PRINT] title='%s' y_off=%d crop_h=%d rc=%d\n", title, AW_CHROME_TOP, vh, rc);
    fflush(stdout);
    aw_set_toast(app, rc == 0 ? "Print Preview & Output requester opened" : "Print request unavailable", 3500U);
    return rc;
}

int aw_menu_item_count(const aw_app_t *app, int m) {
    switch (m) {
        case 0: return 9; /* File */
        case 1: return 4; /* Edit */
        case 2: return 8; /* View */
        case 3: return 3 + (app ? app->bookmark_count : 0); /* Favourites */
        case 4: return 11; /* Tools */
        case 5: return 4; /* Help */
        default: return 0;
    }
}

const char *aw_menu_item_label(const aw_app_t *app, int m, int item, char *buf, size_t cap) {
    if (!buf || cap == 0) return "";
    buf[0] = 0;
    switch (m) {
        case 0: {
            static const char *const f[] = {
                "New Tab (Ctrl+T)",
                "Close Tab (Ctrl+W)",
                "-",
                "Save Page As... (Ctrl+S)",
                "Print Page... (Ctrl+P)",
                "Open Downloads Folder",
                "Downloads List (Ctrl+J)",
                "-",
                "Quit (Ctrl+Q)"
            };
            if (item >= 0 && item < 9) snprintf(buf, cap, "%s", f[item]);
            break;
        }
        case 1:
            if (item == 0) snprintf(buf, cap, "Focus Address Bar (Ctrl+L)");
            else if (item == 1) snprintf(buf, cap, "Search with %s", aw_search_engine_name(app ? app->search_engine : 0));
            else if (item == 2) snprintf(buf, cap, "-");
            else if (item == 3) snprintf(buf, cap, "Clear HTTP & Image Cache");
            break;
        case 2:
            if (item == 0) snprintf(buf, cap, "Reload (Ctrl+R)");
            else if (item == 1) snprintf(buf, cap, "-");
            else if (item == 2) snprintf(buf, cap, "Zoom In (+)");
            else if (item == 3) snprintf(buf, cap, "Zoom Out (-)");
            else if (item == 4) snprintf(buf, cap, "Actual Size 100%% (0)");
            else if (item == 5) snprintf(buf, cap, "-");
            else if (item == 6) snprintf(buf, cap, (app && app->show_devtools) ? "Hide DevTools Drawer" : "Show DevTools Drawer");
            else if (item == 7) snprintf(buf, cap, "Memory Profiler");
            break;
        case 3:
            if (item == 0) snprintf(buf, cap, "Add Current Page (Ctrl+D)");
            else if (item == 1) snprintf(buf, cap, "Manage Favourites...");
            else if (item == 2) snprintf(buf, cap, "-");
            else if (app && item >= 3 && item - 3 < app->bookmark_count) {
                snprintf(buf, cap, "%s", app->bookmarks[item - 3][0]);
            }
            break;
        case 4:
            if (item >= 0 && item < AW_SEARCH_COUNT) {
                bool sel = (app && app->search_engine == item);
                snprintf(buf, cap, "%sSearch: %s", sel ? "* " : "  ", aw_search_engine_name(item));
            } else if (item == 4) snprintf(buf, cap, "-");
            else if (item == 5) snprintf(buf, cap, "About Plugins");
            else if (item == 6) snprintf(buf, cap, "About Apps");
            else if (item == 7) snprintf(buf, cap, "About Memory");
            else if (item == 8) snprintf(buf, cap, "-");
            else if (item == 9) snprintf(buf, cap, "Launch AmiTelnet");
            else if (item == 10) snprintf(buf, cap, "Launch AmigaFTP60");
            break;
        case 5: {
            static const char *const h[] = {
                "Welcome Page",
                "Google Drive (GDRIVE:)",
                "-",
                "About AmigaWeb 2.0"
            };
            if (item >= 0 && item < 4) snprintf(buf, cap, "%s", h[item]);
            break;
        }
        default: break;
    }
    return buf;
}

static void aw_set_zoom(aw_app_t *app, int new_zoom) {
    if (!app) return;
    if (new_zoom < 80) new_zoom = 80;
    if (new_zoom > 150) new_zoom = 150;
    app->zoom_pct = new_zoom;
    aw_tab_t *tab = &app->tabs[app->active_tab];
    aw_layout_tab(app, tab, app->win_w);
    aw_prefs_save(app);
    char msg[64];
    snprintf(msg, sizeof(msg), "Zoom: %d%%", app->zoom_pct);
    aw_set_toast(app, msg, 2000U);
}

static void aw_exec_menu_cmd(aw_app_t *app, int m, int item) {
    aw_tab_t *tab = &app->tabs[app->active_tab];
    app->open_menu = -1;
    app->dirty = true;
    switch (m) {
        case 0: /* File */
            if (item == 0) aw_tab_new(app, AW_HOME_URL);
            else if (item == 1) aw_tab_close(app, app->active_tab);
            else if (item == 3) aw_save_current_page(app, NULL, 0, NULL);
            else if (item == 4) aw_print_current_page(app);
            else if (item == 5) {
                aw_refresh_downloads_dir(app);
                amiga_wb_open_drawer(app->downloads_dir_amiga);
            } else if (item == 6) {
                app->show_bookmarks = false;
                app->show_downloads = !app->show_downloads;
            } else if (item == 8) app->running = false;
            break;
        case 1: /* Edit */
            if (item == 0) {
                app->url_focused = true;
                snprintf(app->url_edit, sizeof(app->url_edit), "%s", tab->url);
            } else if (item == 1) {
                app->url_focused = true;
                app->url_edit[0] = 0;
            } else if (item == 3) {
                aw_trim_memory(app, true);
                aw_set_toast(app, "HTTP & Image cache cleared", 2500U);
            }
            break;
        case 2: /* View */
            if (item == 0) aw_navigate(app, tab, tab->url, false);
            else if (item == 2) aw_set_zoom(app, (app->zoom_pct ? app->zoom_pct : 100) + 10);
            else if (item == 3) aw_set_zoom(app, (app->zoom_pct ? app->zoom_pct : 100) - 10);
            else if (item == 4) aw_set_zoom(app, 100);
            else if (item == 6) app->show_devtools = !app->show_devtools;
            else if (item == 7) { app->show_devtools = true; app->devtools_tab = 2; }
            break;
        case 3: /* Favourites */
            if (item == 0) aw_favourite_add(app, tab->title, tab->url);
            else if (item == 1) {
                app->show_downloads = false;
                app->show_bookmarks = true;
            } else if (item >= 3 && item - 3 < app->bookmark_count) {
                aw_navigate(app, tab, app->bookmarks[item - 3][1], true);
            }
            break;
        case 4: /* Tools */
            if (item >= 0 && item < AW_SEARCH_COUNT) {
                app->search_engine = item;
                aw_prefs_save(app);
                char msg[64];
                snprintf(msg, sizeof(msg), "Default search: %s", aw_search_engine_name(item));
                aw_set_toast(app, msg, 2500U);
            } else if (item == 5) aw_navigate(app, tab, "about:plugins", true);
            else if (item == 6) aw_navigate(app, tab, "about:apps", true);
            else if (item == 7) aw_navigate(app, tab, "about:memory", true);
            else if (item == 9 && !app->no_spawn) aw_spawn_helper("/usr/bin/amitelnet", NULL);
            else if (item == 10 && !app->no_spawn) aw_spawn_helper("/usr/bin/amigaftp60", NULL);
            break;
        case 5: /* Help */
            if (item == 0) aw_navigate(app, tab, AW_HOME_URL, true);
            else if (item == 1) aw_navigate(app, tab, "GDRIVE:", true);
            else if (item == 3) app->show_about = true;
            break;
        default: break;
    }
}

static void aw_handle_click(aw_app_t *app, int x, int y) {
    int W = app->win_w, H = app->win_h;
    aw_tab_t *tab = &app->tabs[app->active_tab];
    int dt_h = app->show_devtools ? AW_DEVTOOLS_H : 0;
    int sh_h = (app->download_count > 0) ? AW_SHELF_H : 0;
    int vy1 = H - dt_h - sh_h - AW_STATUS_H;

    /* 1. About modal (topmost) */
    if (app->show_about) {
        app->show_about = false;
        app->dirty = true;
        return;
    }

    /* 2. Open top dropdown menu */
    if (app->open_menu >= 0 && app->open_menu < AW_MENU_COUNT) {
        int m = app->open_menu;
        int cnt = aw_menu_item_count(app, m);
        int mx = AW_MENU_X[m], my = AW_MENUBAR_H;
        if (mx + AW_MENU_W_DROP > W - 4) mx = W - AW_MENU_W_DROP - 4;
        int mh = cnt * AW_MENU_ROW_H + 8;
        if (x >= mx && x < mx + AW_MENU_W_DROP && y >= my && y < my + mh) {
            int item = (y - my - 4) / AW_MENU_ROW_H;
            if (item >= 0 && item < cnt) {
                char lbuf[96];
                if (strcmp(aw_menu_item_label(app, m, item, lbuf, sizeof(lbuf)), "-") != 0) {
                    aw_exec_menu_cmd(app, m, item);
                } else {
                    app->open_menu = -1;
                    app->dirty = true;
                }
            }
            return;
        }
        app->open_menu = -1;
        app->dirty = true;
        if (y >= AW_MENUBAR_H) return;
    }

    /* 3. Floating Favourites List Panel */
    if (app->show_bookmarks) {
        int px = W - AW_FAV_PANEL_W - 10, py = AW_CHROME_TOP + 4;
        int ph = 36 + (app->bookmark_count > 0 ? app->bookmark_count : 1) * AW_FAV_ROW_H + 8;
        if (ph > AW_FAV_PANEL_MAX_H) ph = AW_FAV_PANEL_MAX_H;
        if (x >= px && x < px + AW_FAV_PANEL_W && y >= py && y < py + ph) {
            if (y < py + 31) {
                if (x >= px + AW_FAV_PANEL_W - 88 && x < px + AW_FAV_PANEL_W - 34) {
                    aw_favourite_add(app, tab->title, tab->url);
                } else if (x >= px + AW_FAV_PANEL_W - 28) {
                    app->show_bookmarks = false;
                    app->dirty = true;
                }
                return;
            }
            int row = (y - (py + 35)) / AW_FAV_ROW_H;
            if (row >= 0 && row < app->bookmark_count) {
                if (x >= px + AW_FAV_PANEL_W - 28) {
                    aw_favourite_remove(app, row);
                } else {
                    char target[160];
                    snprintf(target, sizeof(target), "%s", app->bookmarks[row][1]);
                    app->show_bookmarks = false;
                    aw_navigate(app, tab, target, true);
                }
            }
            return;
        }
        app->show_bookmarks = false;
        app->dirty = true;
        return;
    }

    /* 4. Floating Downloads List Panel */
    if (app->show_downloads) {
        int px = W - AW_DL_PANEL_W - 10, py = AW_CHROME_TOP + 4;
        int rows = app->download_count > 0 ? app->download_count : 1;
        int ph = 36 + rows * AW_DL_ROW_H + 8;
        if (ph > AW_DL_PANEL_MAX_H) ph = AW_DL_PANEL_MAX_H;
        if (x >= px && x < px + AW_DL_PANEL_W && y >= py && y < py + ph) {
            if (y < py + 31) {
                if (x >= px + AW_DL_PANEL_W - 140 && x < px + AW_DL_PANEL_W - 86) {
                    aw_refresh_downloads_dir(app);
                    amiga_wb_open_drawer(app->downloads_dir_amiga);
                } else if (x >= px + AW_DL_PANEL_W - 82 && x < px + AW_DL_PANEL_W - 34) {
                    app->download_count = 0;
                    aw_set_toast(app, "Downloads list cleared", 2000U);
                } else if (x >= px + AW_DL_PANEL_W - 28) {
                    app->show_downloads = false;
                    app->dirty = true;
                }
                return;
            }
            int row = (y - (py + 35)) / AW_DL_ROW_H;
            int idx = app->download_count - 1 - row;
            if (row >= 0 && idx >= 0 && idx < app->download_count) {
                aw_download_entry_t *dl = &app->downloads[idx];
                if (dl->full_path[0]) amiga_wb_open_file(dl->full_path);
            }
            return;
        }
        app->show_downloads = false;
        app->dirty = true;
        return;
    }

    /* 5. Top Menu Bar */
    if (y < AW_MENUBAR_H) {
        for (int m = 0; m < AW_MENU_COUNT; m++) {
            if (x >= AW_MENU_X[m] && x < AW_MENU_X[m] + AW_MENU_W[m]) {
                app->open_menu = (app->open_menu == m) ? -1 : m;
                app->dirty = true;
                return;
            }
        }
        return;
    }

    /* 6. Tab Strip */
    if (y < AW_MENUBAR_H + AW_TABBAR_H) {
        int tw = 156, tx = 6;
        for (int i = 0; i < app->tab_count; i++) {
            if (x >= tx && x < tx + tw - 4) {
                if (x >= tx + tw - 24 && app->tab_count > 1) aw_tab_close(app, i);
                else aw_tab_switch(app, i);
                return;
            }
            tx += tw;
        }
        if (x >= tx && x < tx + 28) aw_tab_new(app, AW_HOME_URL);
        return;
    }

    /* 7. Modern Icon Toolbar */
    if (y < AW_CHROME_TOP) {
        app->url_focused = false;
        tab->focused_field = -1;
        /* Left 4 nav icons: Back, Forward, Reload, Home */
        for (int i = 0; i < 4; i++) {
            int bx = AW_NAV_BTN_X(i);
            if (x >= bx && x < bx + AW_TB_BTN_S && y >= AW_TB_BTN_Y && y < AW_TB_BTN_Y + AW_TB_BTN_S) {
                if (i == 0 && tab->hist_pos > 1) {
                    tab->hist_pos--;
                    aw_navigate(app, tab, tab->history[tab->hist_pos - 1], false);
                } else if (i == 1 && tab->hist_pos < tab->hist_len) {
                    aw_navigate(app, tab, tab->history[tab->hist_pos++], false);
                } else if (i == 2) {
                    aw_navigate(app, tab, tab->url, false);
                } else if (i == 3) {
                    aw_navigate(app, tab, AW_HOME_URL, true);
                }
                return;
            }
        }
        /* Center Omnibox */
        int ux = AW_OMNI_X, uw = AW_OMNI_W(W);
        if (x >= ux && x < ux + uw && y >= AW_TB_BTN_Y && y < AW_TB_BTN_Y + AW_TB_BTN_S) {
            if (x < ux + 4 + AW_OMNI_PROTO_W) {
                char msg[96];
                snprintf(msg, sizeof(msg), "%s  (%s)",
                         tab->is_tls ? "Secure HTTPS/TLS connection" : "Standard / Local connection",
                         tab->http_ver[0] ? tab->http_ver : "LOCAL");
                aw_set_toast(app, msg, 3000U);
            } else if (x >= ux + AW_OMNI_ENG_OFF && x < ux + AW_OMNI_ENG_OFF + AW_OMNI_ENG_W) {
                app->search_engine = (app->search_engine + 1) % AW_SEARCH_COUNT;
                aw_prefs_save(app);
                char msg[64];
                snprintf(msg, sizeof(msg), "Default search: %s", aw_search_engine_name(app->search_engine));
                aw_set_toast(app, msg, 2500U);
            } else if (x >= ux + uw - AW_OMNI_STAR_W) {
                aw_favourite_toggle(app, tab->title, tab->url);
            } else {
                app->url_focused = true;
                snprintf(app->url_edit, sizeof(app->url_edit), "%s", tab->url);
                app->dirty = true;
            }
            return;
        }
        /* Right 5 action icons: Favourites, Save, Print, Downloads, DevTools */
        for (int i = 0; i < 5; i++) {
            int bx = AW_ACT_BTN_X(W, i);
            if (x >= bx && x < bx + AW_TB_BTN_S && y >= AW_TB_BTN_Y && y < AW_TB_BTN_Y + AW_TB_BTN_S) {
                if (i == 0) {
                    app->show_downloads = false;
                    app->show_bookmarks = !app->show_bookmarks;
                    app->dirty = true;
                } else if (i == 1) {
                    aw_save_current_page(app, NULL, 0, NULL);
                } else if (i == 2) {
                    aw_print_current_page(app);
                } else if (i == 3) {
                    app->show_bookmarks = false;
                    app->show_downloads = !app->show_downloads;
                    app->dirty = true;
                } else {
                    app->show_devtools = !app->show_devtools;
                    app->dirty = true;
                }
                return;
            }
        }
        return;
    }

    /* 8. Bottom Status Bar */
    if (y >= vy1 && y < vy1 + AW_STATUS_H) {
        return;
    }

    /* 9. Downloads Shelf */
    if (sh_h > 0 && y >= vy1 + AW_STATUS_H && y < vy1 + AW_STATUS_H + sh_h) {
        aw_download_entry_t *dl = &app->downloads[app->download_count - 1];
        if (x >= W - 160 && x < W - 92) amiga_wb_open_file(dl->full_path);
        else if (x >= W - 82) {
            app->show_bookmarks = false;
            app->show_downloads = !app->show_downloads;
            app->dirty = true;
        }
        return;
    }

    /* 10. DevTools Drawer */
    if (dt_h > 0 && y >= H - dt_h && y < H - dt_h + 24) {
        if (x >= 6 && x < 80) { app->devtools_tab = 0; app->dirty = true; }
        else if (x >= 84 && x < 158) { app->devtools_tab = 1; app->dirty = true; }
        else if (x >= 162 && x < 236) { app->devtools_tab = 2; app->dirty = true; }
        else if (x >= W - 70 && x < W - 8) {
            aw_trim_memory(app, true);
            aw_log_console(app, 'I', "Memory trimmed (cache cleared + inactive layouts shed + malloc_trim)");
        }
        return;
    }

    /* 11. Page Viewport */
    int bi = aw_hit_test_box(tab, x, y - AW_CHROME_TOP);
    if (bi >= 0) {
        aw_layout_box_t *b = &tab->boxes[bi];
        if (b->flags & AW_BOX_IS_INPUT) {
            app->url_focused = false;
            tab->focused_field = b->img_idx;
            app->dirty = true;
            return;
        } else if (b->flags & AW_BOX_IS_BUTTON) {
            app->url_focused = false;
            aw_submit_form(app, tab, b->img_idx);
            return;
        } else if ((b->flags & AW_BOX_IS_LINK) && b->href) {
            char full[AW_MAX_URL];
            aw_resolve_url(tab->url, b->href, full, sizeof(full));
            aw_navigate(app, tab, full, true);
            return;
        }
    }
    tab->focused_field = -1;
    app->url_focused = false;
    app->dirty = true;
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    const char *url = AW_HOME_URL;
    const char *dl_url = NULL;
    const char *cli_search_query = NULL;
    int cli_search_eng = -1;
    int cli_open_menu = -1;
    bool cli_open_favs = false;
    bool cli_open_dls = false;
    bool cli_save_page = false;
    bool cli_print_page = false;
    bool dump_dom = false;

    aw_app_t *app = (aw_app_t *)calloc(1, sizeof(aw_app_t));
    if (!app) return 1;
    app->win_w = AW_DEFAULT_W;
    app->win_h = AW_DEFAULT_H;
    app->wb_win = -1;
    app->open_menu = -1;
    app->zoom_pct = 100;
    app->running = true;
    app->dirty = true;
    app->use_http2 = false;
    app->js_engine = AW_JS_ENGINE_QJS;
    aw_apply_mem_profile(app, false, false);

#ifdef __AMIGAOS68K_POSIX__
    {
        amiga_mem_info_t mi;
        memset(&mi, 0, sizeof(mi));
        if (amiga_mem_query(&mi) == 0) {
            app->exec_free_bytes = mi.exec_free_bytes;
            app->hmem_total_mib  = mi.hmem_total_mib;
            app->hmem_free_mib   = mi.hmem_free_mib;
            app->rad_count       = mi.rad_count;
            if (mi.rad_count > 0 && mi.rad_path[0]) {
                snprintf(app->rad_cache_dir, sizeof(app->rad_cache_dir), "%s/.aw_cache", mi.rad_path);
            }
            if (mi.exec_free_bytes > 0 && mi.exec_free_bytes < (4U * 1024U * 1024U)) {
                aw_apply_mem_profile(app, true, false);
            } else if (mi.hmem_total_mib >= 1024U) {
                aw_apply_mem_profile(app, false, true);
            }
        }
    }
#endif

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--url") == 0 && i + 1 < argc) url = argv[++i];
        else if (strcmp(argv[i], "--download") == 0 && i + 1 < argc) dl_url = argv[++i];
        else if (strcmp(argv[i], "--search-engine") == 0 && i + 1 < argc) {
            int se = aw_search_engine_from_name(argv[++i]);
            if (se >= 0) cli_search_eng = se;
        }
        else if (strcmp(argv[i], "--search") == 0 && i + 1 < argc) cli_search_query = argv[++i];
        else if (strcmp(argv[i], "--open-menu") == 0 && i + 1 < argc) {
            int m = atoi(argv[++i]);
            if (m >= 0 && m < AW_MENU_COUNT) cli_open_menu = m;
        }
        else if (strcmp(argv[i], "--open-favourites") == 0 || strcmp(argv[i], "--open-favorites") == 0) cli_open_favs = true;
        else if (strcmp(argv[i], "--open-downloads") == 0) cli_open_dls = true;
        else if (strcmp(argv[i], "--save-page") == 0) cli_save_page = true;
        else if (strcmp(argv[i], "--print-page") == 0) cli_print_page = true;
        else if (strcmp(argv[i], "--insecure") == 0) app->insecure_tls = true;
        else if (strcmp(argv[i], "--low-mem") == 0) aw_apply_mem_profile(app, true, false);
        else if (strcmp(argv[i], "--high-mem") == 0) aw_apply_mem_profile(app, false, true);
        else if (strcmp(argv[i], "--no-cache") == 0) app->no_cache = true;
        else if (strcmp(argv[i], "--full-ca") == 0) app->use_full_ca = true;
        else if (strcmp(argv[i], "--http2") == 0) app->use_http2 = true;
        else if (strcmp(argv[i], "--http1") == 0) app->use_http2 = false;
        else if (strcmp(argv[i], "--js-engine") == 0 && i + 1 < argc) {
            const char *je = argv[++i];
            if (strcasecmp(je, "mujs") == 0) app->js_engine = AW_JS_ENGINE_MUJS;
            else if (strcasecmp(je, "off") == 0 || strcasecmp(je, "none") == 0) app->js_engine = AW_JS_ENGINE_OFF;
            else app->js_engine = AW_JS_ENGINE_QJS;
        }
        else if (strcmp(argv[i], "--mem-stats") == 0) app->mem_stats = true;
        else if (strcmp(argv[i], "--perf-stats") == 0) app->perf_stats = true;
        else if (strcmp(argv[i], "--no-spawn") == 0) app->no_spawn = true;
        else if (strcmp(argv[i], "--open-devtools") == 0) app->show_devtools = true;
        else if (strcmp(argv[i], "--devtools-network") == 0) { app->show_devtools = true; app->devtools_tab = 1; }
        else if (strcmp(argv[i], "--devtools-memory") == 0) { app->show_devtools = true; app->devtools_tab = 2; }
        else if (strcmp(argv[i], "--dump-dom") == 0) dump_dom = true;
        else if (strcmp(argv[i], "--ready-marker") == 0 && i + 1 < argc)
            snprintf(app->ready_marker, sizeof(app->ready_marker), "%s", argv[++i]);
        else if (strcmp(argv[i], "--hold-ms") == 0 && i + 1 < argc) app->hold_ms = atoi(argv[++i]);
        else if (strcmp(argv[i], "--version") == 0) {
            printf("AmigaWeb 2.0 (MC68060, app_struct=%lu B, tab_struct=%lu B)\n",
                   (unsigned long)sizeof(aw_app_t), (unsigned long)sizeof(aw_tab_t));
            free(app);
            return 0;
        }
        else if (argv[i][0] != '-') url = argv[i];
    }

    aw_net_init();
    aw_refresh_downloads_dir(app);
    aw_prefs_load(app);
    if (cli_search_eng >= 0) app->search_engine = cli_search_eng;
    aw_favourites_load(app);

    if (dl_url) {
        char saved[256] = "";
        size_t bytes = 0;
        int rc = aw_net_download(app, dl_url, saved, sizeof(saved), &bytes);
        printf("[AW-DL] rc=%d saved='%s' bytes=%lu\n", rc, saved, (unsigned long)bytes);
        fflush(stdout);
        if (dump_dom || app->hold_ms <= 0) {
            if (app->mem_stats) aw_print_mem_stats(app);
            aw_http_cache_clear(app);
            aw_img_cache_clear(app);
            aw_net_shutdown();
            free(app);
            return (rc == 0) ? 0 : 1;
        }
    }

    app->wb_win = amiga_wb_win_open("AmigaWeb 2.0 (MC68060)", (unsigned long)app->win_w, (unsigned long)app->win_h, 0);
    if (app->wb_win < 0) {
        fprintf(stderr, "[AMIGAWEB-ERR] amiga_wb_win_open failed (%d)\n", app->wb_win);
        fflush(stderr);
        aw_http_cache_clear(app);
        aw_img_cache_clear(app);
        aw_render_shutdown();
        aw_net_shutdown();
        free(app);
        return 1;
    }

    app->fb = (uint32_t *)calloc((size_t)(app->win_w * app->win_h), sizeof(uint32_t));
    if (!app->fb) {
        fprintf(stderr, "[AMIGAWEB-ERR] fb alloc failed\n");
        fflush(stderr);
        amiga_wb_win_close(app->wb_win);
        free(app);
        return 1;
    }
    /* Paint initial dark loading screen right away so window never looks blank/white */
    for (int i = 0; i < app->win_w * app->win_h; i++) app->fb[i] = 0xFF162032U;
    amiga_wb_win_blit(app->wb_win, app->fb, (unsigned long)app->win_w, (unsigned long)app->win_h);
    {
        amiga_wb_event_t ev_boot;
        (void)amiga_wb_win_poll_event(app->wb_win, &ev_boot, 0);
    }

    uint32_t t_init0 = g_monotonic_ms();
    aw_render_init();
    if (app->perf_stats) {
        fprintf(stderr, "[AMIGAWEB-PHASE] init_ms=%u\n", (unsigned)(g_monotonic_ms() - t_init0));
        fflush(stderr);
    }
    if (cli_search_query && cli_search_query[0]) {
        aw_tab_new(app, NULL);
        char forced_q[AW_MAX_URL];
        snprintf(forced_q, sizeof(forced_q), "?%s", cli_search_query);
        aw_navigate_omnibox(app, &app->tabs[app->active_tab], forced_q);
    } else {
        aw_tab_new(app, url);
    }
    if (cli_save_page) aw_save_current_page(app, NULL, 0, NULL);
    if (cli_open_favs) app->show_bookmarks = true;
    if (cli_open_dls) app->show_downloads = true;
    if (cli_open_menu >= 0) app->open_menu = cli_open_menu;
    if (dump_dom) aw_dom_dump(&app->tabs[app->active_tab]);
    if (app->mem_stats) aw_print_mem_stats(app);
    if (app->ready_marker[0]) {
        printf("%s\n", app->ready_marker);
        fflush(stdout);
    }

    char rx_port_name[32];
    rx_port_name[0] = '\0';
    int rx_port = amiga_rexx_port_open("AMIGAWEB", rx_port_name, sizeof(rx_port_name));
    if (rx_port >= 0) {
        printf("[AMIGAWEB-AREXX] port='%s'\n", rx_port_name);
        fflush(stdout);
    }

    uint32_t t_start = g_monotonic_ms();
    bool printed_ready = false;

    while (app->running && app->fb) {
        if (rx_port >= 0) {
            char rx_cmd[256];
            int mid = amiga_rexx_port_poll(rx_port, rx_cmd, sizeof(rx_cmd));
            if (mid > 0) {
                char verb[32]; size_t vi = 0; const char *rp = rx_cmd;
                while (*rp == ' ' || *rp == '\t') rp++;
                while (*rp && *rp != ' ' && *rp != '\t' && vi + 1 < sizeof(verb)) verb[vi++] = *rp++;
                verb[vi] = '\0';
                while (*rp == ' ' || *rp == '\t') rp++;
                aw_tab_t *rt = &app->tabs[app->active_tab];
                char rres[256]; rres[0] = '\0';
                int rrc = 0;
                if (strcasecmp(verb, "OPENURL") == 0 && rp[0]) {
                    aw_navigate_omnibox(app, rt, rp);
                    snprintf(rres, sizeof(rres), "OK %s", rt->url);
                } else if (strcasecmp(verb, "GETURL") == 0) {
                    snprintf(rres, sizeof(rres), "%s", rt->url);
                } else if (strcasecmp(verb, "GETTITLE") == 0) {
                    snprintf(rres, sizeof(rres), "%s", rt->title);
                } else if (strcasecmp(verb, "BACK") == 0) {
                    if (rt->hist_pos > 1) { rt->hist_pos--; aw_navigate(app, rt, rt->history[rt->hist_pos - 1], false); }
                    snprintf(rres, sizeof(rres), "OK");
                } else if (strcasecmp(verb, "FORWARD") == 0) {
                    if (rt->hist_pos < rt->hist_len) { aw_navigate(app, rt, rt->history[rt->hist_pos], false); rt->hist_pos++; }
                    snprintf(rres, sizeof(rres), "OK");
                } else if (strcasecmp(verb, "RELOAD") == 0) {
                    aw_navigate(app, rt, rt->url, false);
                    snprintf(rres, sizeof(rres), "OK");
                } else if (strcasecmp(verb, "NEWTAB") == 0) {
                    aw_tab_new(app, rp[0] ? rp : AW_HOME_URL);
                    snprintf(rres, sizeof(rres), "OK %d", app->tab_count);
                } else if (strcasecmp(verb, "CLOSETAB") == 0) {
                    aw_tab_close(app, app->active_tab);
                    snprintf(rres, sizeof(rres), "OK %d", app->tab_count);
                } else if (strcasecmp(verb, "PRINT") == 0) {
                    aw_print_current_page(app);
                    snprintf(rres, sizeof(rres), "OK");
                } else if (strcasecmp(verb, "SAVE") == 0) {
                    char sp[160]; sp[0] = '\0';
                    int src = aw_save_current_page(app, sp, sizeof(sp), NULL);
                    snprintf(rres, sizeof(rres), "%s", src == 0 ? sp : "ERR");
                    if (src != 0) rrc = 10;
                } else if (strcasecmp(verb, "MEMORY") == 0) {
                    aw_mem_stats_t ms; aw_collect_mem_stats(app, &ms);
                    snprintf(rres, sizeof(rres), "HEAP=%lu IMG=%lu HTTP=%lu",
                             (unsigned long)ms.heap_used, (unsigned long)ms.img_cache_bytes,
                             (unsigned long)ms.http_cache_bytes);
                } else if (strcasecmp(verb, "VERSION") == 0) {
                    snprintf(rres, sizeof(rres), "AmigaWeb 2.0 (MC68060)");
                } else if (strcasecmp(verb, "QUIT") == 0) {
                    app->running = false;
                    snprintf(rres, sizeof(rres), "OK");
                } else if (strcasecmp(verb, "HELP") == 0) {
                    snprintf(rres, sizeof(rres), "OPENURL GETURL GETTITLE BACK FORWARD RELOAD NEWTAB CLOSETAB PRINT SAVE MEMORY VERSION QUIT HELP");
                } else {
                    snprintf(rres, sizeof(rres), "ERR unknown command: %s", verb);
                    rrc = 10;
                }
                amiga_rexx_port_reply(rx_port, mid, rrc, rres);
                app->dirty = true;
            }
        }
        if (app->toast_msg[0] && g_monotonic_ms() >= app->toast_until_ms) {
            app->toast_msg[0] = 0;
            app->dirty = true;
        }
        if (app->dirty) {
            uint32_t t_r0 = g_monotonic_ms();
            aw_render_frame(app);
            uint32_t t_r1 = g_monotonic_ms();
            app->last_render_ms = t_r1 - t_r0;
            amiga_wb_win_blit(app->wb_win, app->fb, (unsigned long)app->win_w, (unsigned long)app->win_h);
            app->last_blit_ms = g_monotonic_ms() - t_r1;
            app->dirty = false;
            if (!printed_ready) {
                printed_ready = true;
                aw_tab_t *at = &app->tabs[app->active_tab];
                if (app->mem_stats || app->perf_stats) {
                    uint32_t gh = 0, gm = 0; size_t gb = 0;
                    aw_glyph_cache_stats(&gh, &gm, &gb);
                    printf("[AMIGAWEB-PERF] render_ms=%u blit_ms=%u glyph_hits=%u glyph_misses=%u glyph_bytes=%lu http_hits=%u http_misses=%u rad_hits=%u hmem_free=%u rad=%u ca=%s profile=%s\n",
                           (unsigned)app->last_render_ms, (unsigned)app->last_blit_ms,
                           (unsigned)gh, (unsigned)gm, (unsigned long)gb,
                           (unsigned)app->http_cache_hits, (unsigned)app->http_cache_misses,
                           (unsigned)app->rad_cache_hits,
                           (unsigned)app->hmem_free_mib, (unsigned)app->rad_count,
                           app->use_full_ca ? "full" : "fast",
                           app->low_mem ? "low" : (app->high_mem ? "high" : "std"));
                    fflush(stdout);
                }
                printf("[AMIGAWEB-READY] tab='%s' url='%s' status=%ld http=%s tls=%d\n",
                       at->title, at->url, at->last_status,
                       at->http_ver[0] ? at->http_ver : "NONE",
                       at->is_tls ? 1 : 0);
                fflush(stdout);
                if (cli_print_page) {
                    cli_print_page = false;
                    aw_print_current_page(app);
                }
                t_start = g_monotonic_ms();
            }
        }
        amiga_wb_event_t ev;
        if (amiga_wb_win_poll_event(app->wb_win, &ev, 50) > 0) {
            if (ev.type == AMIGA_WB_EV_CLOSE) {
                app->running = false;
            } else if (ev.type == AMIGA_WB_EV_MOUSE_DOWN) {
                aw_handle_click(app, ev.x, ev.y);
            } else if (ev.type == AMIGA_WB_EV_KEY && app->url_focused) {
                size_t ul = strlen(app->url_edit);
                if (ev.code == 27) {
                    app->url_focused = false;
                    app->dirty = true;
                } else if (ev.code == '\r' || ev.code == '\n') {
                    app->url_focused = false;
                    aw_navigate_omnibox(app, &app->tabs[app->active_tab], app->url_edit);
                } else if (ev.code == 8 || ev.code == 127) {
                    if (ul > 0) app->url_edit[ul - 1] = 0;
                    app->dirty = true;
                } else if (ev.code >= 32 && ev.code < 127 && ul + 1 < sizeof(app->url_edit)) {
                    app->url_edit[ul] = (char)ev.code;
                    app->url_edit[ul + 1] = 0;
                    app->dirty = true;
                }
            } else if (ev.type == AMIGA_WB_EV_KEY && !app->url_focused) {
                aw_tab_t *at = &app->tabs[app->active_tab];
                bool ctrl = (ev.qual & 0x08U) != 0;
                int vh = app->win_h - AW_CHROME_TOP - AW_STATUS_H
                         - (app->show_devtools ? AW_DEVTOOLS_H : 0)
                         - ((app->download_count > 0) ? AW_SHELF_H : 0);
                int max_s = (at->content_h > vh) ? (at->content_h - vh) : 0;

                if (ctrl && (ev.code == 0x14 || ev.code == 't' || ev.code == 'T')) {
                    aw_tab_new(app, AW_HOME_URL);
                } else if (ctrl && (ev.code == 0x17 || ev.code == 'w' || ev.code == 'W')) {
                    aw_tab_close(app, app->active_tab);
                } else if (ctrl && (ev.code == 0x13 || ev.code == 's' || ev.code == 'S')) {
                    aw_save_current_page(app, NULL, 0, NULL);
                } else if (ctrl && (ev.code == 0x10 || ev.code == 'p' || ev.code == 'P')) {
                    aw_print_current_page(app);
                } else if (ctrl && (ev.code == 0x04 || ev.code == 'd' || ev.code == 'D')) {
                    aw_favourite_toggle(app, at->title, at->url);
                } else if (ctrl && (ev.code == 0x0A || ev.code == 'j' || ev.code == 'J')) {
                    app->show_bookmarks = false;
                    app->show_downloads = !app->show_downloads;
                    app->dirty = true;
                } else if (ctrl && (ev.code == 0x0C || ev.code == 'l' || ev.code == 'L')) {
                    app->url_focused = true;
                    snprintf(app->url_edit, sizeof(app->url_edit), "%s", at->url);
                    app->dirty = true;
                } else if (ctrl && (ev.code == 0x12 || ev.code == 'r' || ev.code == 'R')) {
                    aw_navigate(app, at, at->url, false);
                } else if (ctrl && (ev.code == 0x11 || ev.code == 'q' || ev.code == 'Q')) {
                    app->running = false;
                } else if (ev.code == 27) {
                    app->show_about = false;
                    app->open_menu = -1;
                    app->show_bookmarks = false;
                    app->show_downloads = false;
                    at->focused_field = -1;
                    app->dirty = true;
                } else if (ev.code == '\t' && at->forms && at->form_count > 0) {
                    int start = (at->focused_field >= 0 && at->focused_field < at->form_count) ? at->focused_field : -1;
                    for (int step = 1; step <= at->form_count; step++) {
                        int cand = (start + step) % at->form_count;
                        if (!at->forms[cand].is_submit && strcasecmp(at->forms[cand].input_type, "hidden") != 0) {
                            at->focused_field = cand;
                            app->dirty = true;
                            break;
                        }
                    }
                } else if (at->forms && at->focused_field >= 0 && at->focused_field < at->form_count) {
                    aw_form_field_t *ff = &at->forms[at->focused_field];
                    size_t vl = strlen(ff->value);
                    if (ev.code == '\r' || ev.code == '\n') {
                        aw_submit_form(app, at, at->focused_field);
                    } else if (ev.code == 8 || ev.code == 127) {
                        if (vl > 0) ff->value[vl - 1] = 0;
                        app->dirty = true;
                    } else if (ev.code >= 32 && ev.code < 127 && vl + 1 < sizeof(ff->value)) {
                        ff->value[vl] = (char)ev.code;
                        ff->value[vl + 1] = 0;
                        app->dirty = true;
                    }
                } else if (ev.code == '+' || ev.code == '=') {
                    aw_set_zoom(app, (app->zoom_pct ? app->zoom_pct : 100) + 10);
                } else if (ev.code == '-') {
                    aw_set_zoom(app, (app->zoom_pct ? app->zoom_pct : 100) - 10);
                } else if (ev.code == '0') {
                    aw_set_zoom(app, 100);
                } else if (ev.code == 'j' || ev.code == 'J') {
                    if (at->scroll_y < max_s) { at->scroll_y += 60; if (at->scroll_y > max_s) at->scroll_y = max_s; app->dirty = true; }
                } else if (ev.code == 'k' || ev.code == 'K') {
                    at->scroll_y = at->scroll_y > 60 ? at->scroll_y - 60 : 0; app->dirty = true;
                } else if (ev.code == ' ') {
                    if (at->scroll_y < max_s) { at->scroll_y += 240; if (at->scroll_y > max_s) at->scroll_y = max_s; app->dirty = true; }
                } else if (ev.code == 'g') {
                    if (at->scroll_y != 0) { at->scroll_y = 0; app->dirty = true; }
                } else if (ev.code == 'G') {
                    if (at->scroll_y != max_s) { at->scroll_y = max_s; app->dirty = true; }
                } else if (ev.code == '/') {
                    app->url_focused = true;
                    snprintf(app->url_edit, sizeof(app->url_edit), "%s", at->url);
                    app->dirty = true;
                } else if (ev.code == 'b' || ev.code == 'B') {
                    if (at->hist_pos > 1) { at->hist_pos--; aw_navigate(app, at, at->history[at->hist_pos - 1], false); }
                } else if (ev.code == 'r' || ev.code == 'R') {
                    aw_navigate(app, at, at->url, false);
                }
            } else if (ev.type == AMIGA_WB_EV_RAWKEY && !app->url_focused) {
                aw_tab_t *at = &app->tabs[app->active_tab];
                if (at->focused_field < 0) {
                    int vh = app->win_h - AW_CHROME_TOP - AW_STATUS_H
                             - (app->show_devtools ? AW_DEVTOOLS_H : 0)
                             - ((app->download_count > 0) ? AW_SHELF_H : 0);
                    int max_s = (at->content_h > vh) ? (at->content_h - vh) : 0;
                    if (ev.code == 0x4C) { at->scroll_y = at->scroll_y > 60 ? at->scroll_y - 60 : 0; app->dirty = true; }
                    else if (ev.code == 0x4D) { if (at->scroll_y < max_s) { at->scroll_y += 60; if (at->scroll_y > max_s) at->scroll_y = max_s; app->dirty = true; } }
                    else if (ev.code == 0x48) { at->scroll_y = at->scroll_y > 240 ? at->scroll_y - 240 : 0; app->dirty = true; }
                    else if (ev.code == 0x49) { if (at->scroll_y < max_s) { at->scroll_y += 240; if (at->scroll_y > max_s) at->scroll_y = max_s; app->dirty = true; } }
                    else if (ev.code == 0x70) { if (at->scroll_y != 0) { at->scroll_y = 0; app->dirty = true; } }
                    else if (ev.code == 0x71) { if (at->scroll_y != max_s) { at->scroll_y = max_s; app->dirty = true; } }
                }
            }
        }
        if (app->hold_ms > 0 && (int)(g_monotonic_ms() - t_start) >= app->hold_ms) {
            app->running = false;
        }
    }

    if (rx_port >= 0) amiga_rexx_port_close(rx_port);
    amiga_wb_win_close(app->wb_win);
    free(app->fb);
    for (int i = 0; i < app->tab_count; i++) aw_tab_free_all(&app->tabs[i]);
    aw_http_cache_clear(app);
    aw_img_cache_clear(app);
    aw_render_shutdown();
    aw_net_shutdown();
    free(app);
    return 0;
}
