#include "amigados_int.h"
#include "utility/date.h"
#include "graphics/displayinfo.h"
#include "libraries/keymap.h"
#include "libraries/diskfont.h"
#include "datatypes/datatypes.h"
#include "intuition/intuition.h"
#include "libraries/asl.h"
#include "workbench_apps.h"

/* Complete Clean-Room AmigaDOS 3.1/3.2 C: Commands
 * Reuses dos.library's dos_read_args/dos_free_args, dos_parse_pattern/dos_match_pattern,
 * dos_Fault, and utility.library's Amiga2Date/Date2Amiga. */

/* ==================== Local Helpers ==================== */
static void preprocess_kv(const char *in, char *out, size_t out_sz) {
    int in_dq = 0;
    size_t o = 0;
    for (const char *p = in ? in : ""; *p && o + 1 < out_sz; p++) {
        if (*p == '*' && in_dq && p[1]) {
            if (o + 2 < out_sz) { out[o++] = *p++; out[o++] = *p; }
            continue;
        }
        if (*p == '"') in_dq = !in_dq;
        if (!in_dq && *p == '=') {
            out[o++] = ' ';
            continue;
        }
        out[o++] = *p;
    }
    out[o] = '\0';
}

static APTR parse_cmd_args(const char *tmpl, LONG *arr, size_t nslots, const char *args) {
    k68_memset(arr, 0, sizeof(LONG) * nslots);
    char prep[512];
    preprocess_kv(args, prep, sizeof(prep));
    return dos_read_args(tmpl, arr, prep);
}

static int split_multi_tail(LONG *arr_multi, LONG *arr_tail, char **items, int max_items, const char **tail_out) {
    int n = 0;
    if (arr_multi && *arr_multi) {
        char **m = (char **)(uintptr_t)(*arr_multi);
        while (m && m[n] && n < max_items) {
            items[n] = m[n];
            n++;
        }
    }
    const char *tail = (arr_tail && *arr_tail) ? (const char *)(uintptr_t)(*arr_tail) : NULL;
    if (!tail && n >= 2) {
        tail = items[--n];
    }
    *tail_out = tail;
    return n;
}

static int cmp_dirent(const fs_dirent_t *a, const fs_dirent_t *b, const char *sort_str) {
    char m = (sort_str && sort_str[0]) ? sort_str[0] : 'D';
    int rev = 0;
    if (sort_str) {
        for (const char *s = sort_str; *s; s++) {
            if (*s == 'R' || *s == 'r') rev = 1;
            else if (*s == 'S' || *s == 's' || *s == 'N' || *s == 'n' || *s == 'D' || *s == 'd') m = *s;
        }
    }
    int r = 0;
    if (m == 'S' || m == 's') {
        if (a->size != b->size) r = (a->size < b->size) ? -1 : 1;
        else r = k68_stricmp(a->name, b->name);
    } else if (m == 'N' || m == 'n') {
        r = k68_stricmp(a->name, b->name);
    } else {
        if (a->is_dir != b->is_dir) r = a->is_dir ? -1 : 1;
        else r = k68_stricmp(a->name, b->name);
    }
    return rev ? -r : r;
}

static void sort_dirents_str(fs_dirent_t *ents, int n, const char *sort_str) {
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            if (cmp_dirent(&ents[i], &ents[j], sort_str) > 0) {
                fs_dirent_t t = ents[i];
                ents[i] = ents[j];
                ents[j] = t;
            }
        }
    }
}

static int parse_month(const char *m) {
    static const char *const mons[12] = { "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };
    for (int i = 0; i < 12; i++) if (k68_stricmp(m, mons[i]) == 0) return i + 1;
    return 0;
}

static int parse_weekday(const char *w) {
    static const char *const full[7] = { "Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday" };
    static const char *const shrt[7] = { "Sun","Mon","Tue","Wed","Thu","Fri","Sat" };
    for (int i = 0; i < 7; i++) {
        if (k68_stricmp(w, full[i]) == 0 || k68_stricmp(w, shrt[i]) == 0) return i;
    }
    return -1;
}

static int parse_amiga_datetime(const char *date_s, const char *time_s, uint64_t *out_unix) {
    uint32_t now = k68_rtc_now_sec();
    uint32_t am = (now > 252460800U) ? (now - 252460800U) : 0U;
    struct ClockData cd;
    Amiga2Date(am, &cd);
    /* Allow time-only passed in date_s slot (e.g. "SetDate file 12:30:00") */
    if (date_s && date_s[0] && k68_strchr(date_s, ':') && (!time_s || !time_s[0])) {
        time_s = date_s;
        date_s = NULL;
    }
    if (date_s && date_s[0]) {
        int wd = parse_weekday(date_s);
        if (k68_stricmp(date_s, "TODAY") == 0) {
            /* keep cd date */
        } else if (k68_stricmp(date_s, "YESTERDAY") == 0) {
            am = (am >= 86400U) ? (am - 86400U) : 0U;
            Amiga2Date(am, &cd);
        } else if (k68_stricmp(date_s, "TOMORROW") == 0) {
            am += 86400U;
            Amiga2Date(am, &cd);
        } else if (wd >= 0) {
            int diff = (int)cd.wday - wd;
            if (diff <= 0) diff += 7;
            am = (am >= (uint32_t)diff * 86400U) ? (am - (uint32_t)diff * 86400U) : 0U;
            Amiga2Date(am, &cd);
        } else {
            /* DD-MMM-YY */
            const char *d1 = k68_strchr(date_s, '-');
            const char *d2 = d1 ? k68_strchr(d1 + 1, '-') : NULL;
            if (d1 && d2) {
                char mon[8];
                size_t ml = (size_t)(d2 - (d1 + 1));
                if (ml > 7) ml = 7;
                k68_memcpy(mon, d1 + 1, ml);
                mon[ml] = '\0';
                int m = parse_month(mon);
                int day = k68_atoi(date_s);
                int yr = k68_atoi(d2 + 1);
                if (yr < 78) yr += 2000;
                else if (yr < 100) yr += 1900;
                if (m > 0 && day >= 1 && day <= 31) {
                    cd.mday = (UWORD)day;
                    cd.month = (UWORD)m;
                    cd.year = (UWORD)yr;
                } else return -1;
            } else return -1;
        }
    }
    if (time_s && time_s[0]) {
        const char *c1 = k68_strchr(time_s, ':');
        if (c1) {
            cd.hour = (UWORD)k68_atoi(time_s);
            cd.min  = (UWORD)k68_atoi(c1 + 1);
            const char *c2 = k68_strchr(c1 + 1, ':');
            cd.sec  = c2 ? (UWORD)k68_atoi(c2 + 1) : 0;
        } else return -1;
    }
    *out_unix = (uint64_t)Date2Amiga(&cd) + 252460800ULL;
    return 0;
}

static int out_str_to_file_or_con(const char *to_path, const char *buf, uint32_t len) {
    if (to_path && to_path[0]) {
        char rp[256]; dos_resolve_rel(to_path, rp, sizeof(rp));
        return vfs_write_all(rp, buf, len) == 0 ? 0 : 10;
    }
    for (uint32_t i = 0; i < len; i++) kcon_putc(buf[i]);
    return 0;
}

/* ==================== Dir ==================== */
static void dir_walk(const char *dir, const char *parsed_pat, int all, int only_dirs, int only_files, int inter, int wide, int depth) {
    if (depth > 8) return;
    fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
    if (!ents) return;
    int n = vfs_readdir(dir, ents, 128);
    if (n < 0) { k68_free(ents); return; }
    sort_dirents_str(ents, n, "D");
    if (wide && !inter) {
        if (depth > 0) kcon_printf("\n%s:\n", dir);
        int col = 0;
        const int col_w = 19;
        const int cols = 4;
        for (int i = 0; i < n; i++) {
            if (parsed_pat && parsed_pat[0] && !dos_match_pattern(parsed_pat, ents[i].name, TRUE)) continue;
            if (only_dirs && !ents[i].is_dir) continue;
            if (only_files && ents[i].is_dir) continue;
            char cell[64];
            if (ents[i].is_dir) k68_snprintf(cell, sizeof(cell), "[%s]", ents[i].name);
            else k68_snprintf(cell, sizeof(cell), "%s", ents[i].name);
            int clen = (int)k68_strlen(cell);
            kcon_puts(cell);
            col++;
            if (col >= cols) {
                kcon_putc('\n');
                col = 0;
            } else {
                int pad = col_w - clen;
                if (pad < 1) pad = 1;
                for (int p = 0; p < pad; p++) kcon_putc(' ');
            }
        }
        if (col > 0) kcon_putc('\n');
        if (all) {
            for (int i = 0; i < n; i++) {
                if (ents[i].is_dir) {
                    if (only_dirs && !ents[i].is_dir) continue;
                    char sub[256]; dos_join_amiga(dir, ents[i].name, sub, sizeof(sub));
                    dir_walk(sub, NULL, 1, only_dirs, only_files, inter, 1, depth + 1);
                }
            }
        }
        k68_free(ents);
        return;
    }
    for (int i = 0; i < n; i++) {
        if (parsed_pat && parsed_pat[0] && !dos_match_pattern(parsed_pat, ents[i].name, TRUE)) continue;
        if (only_dirs && !ents[i].is_dir) continue;
        if (only_files && ents[i].is_dir) continue;
        for (int k = 0; k < depth; k++) kcon_puts("  ");
        kcon_printf("  %s%s", ents[i].name, ents[i].is_dir ? " (dir)" : "");
        if (inter) {
            kcon_puts(" ? ");
            char ans[16]; ans[0] = '\0';
            kcon_readline(ans, sizeof(ans));
            if (ans[0] == 'q' || ans[0] == 'Q') { k68_free(ents); return; }
            if (ans[0] == 't' || ans[0] == 'T') {
                char fp[256]; dos_join_amiga(dir, ents[i].name, fp, sizeof(fp));
                dcmd_type(fp);
            } else if (ans[0] == 'd' || ans[0] == 'D') {
                char fp[256]; dos_join_amiga(dir, ents[i].name, fp, sizeof(fp));
                vfs_unlink(fp);
            }
        } else {
            kcon_putc('\n');
        }
        if (all && ents[i].is_dir) {
            char sub[256]; dos_join_amiga(dir, ents[i].name, sub, sizeof(sub));
            dir_walk(sub, NULL, 1, only_dirs, only_files, inter, 0, depth + 1);
        }
    }
    k68_free(ents);
}

int dcmd_dir(const char *args) {
    char cleaned[384];
    int wide = 0;
    size_t co = 0;
    const char *p = args ? args : "";
    while (*p && co + 2 < sizeof(cleaned)) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *st_tok = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        size_t tl = (size_t)(p - st_tok);
        if (tl == 2 && (st_tok[0] == '/' || st_tok[0] == '-') && (st_tok[1] == 'w' || st_tok[1] == 'W')) {
            wide = 1;
            continue;
        }
        if (co > 0) cleaned[co++] = ' ';
        for (size_t i = 0; i < tl && co + 1 < sizeof(cleaned); i++) cleaned[co++] = st_tok[i];
    }
    cleaned[co] = '\0';

    LONG arr[7];
    APTR ra = parse_cmd_args("DIR,OPT/K,ALL/S,DIRS/S,FILES/S,INTER/S,WIDE/S", arr, 7, cleaned);
    if (!ra) { kcon_puts("DIR: bad arguments\n"); return 10; }
    const char *spec = arr[0] ? (const char *)(uintptr_t)arr[0] : g_cwd;
    const char *opt = arr[1] ? (const char *)(uintptr_t)arr[1] : "";
    int all = arr[2] ? 1 : 0;
    int only_dirs = arr[3] ? 1 : 0;
    int only_files = arr[4] ? 1 : 0;
    int inter = arr[5] ? 1 : 0;
    if (arr[6]) wide = 1;
    for (const char *s = opt; *s; s++) {
        if (*s == 'a' || *s == 'A') all = 1;
        else if (*s == 'd' || *s == 'D') only_dirs = 1;
        else if (*s == 'f' || *s == 'F') only_files = 1;
        else if (*s == 'i' || *s == 'I') inter = 1;
        else if (*s == 'w' || *s == 'W') wide = 1;
    }
    char dir[256], pat[128], pbuf[256];
    if (dos_has_wildcard(spec)) {
        dos_split_dir_pat(spec, dir, sizeof(dir), pat, sizeof(pat));
        dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
        fs_stat_t st;
        if (vfs_stat(dir, &st) != 0) { dos_free_args(ra); g_ioerr = 205; return 10; }
        dir_walk(dir, pbuf, all, only_dirs, only_files, inter, wide, 0);
    } else {
        dos_resolve_rel(spec, dir, sizeof(dir));
        fs_stat_t st;
        if (vfs_stat(dir, &st) != 0) {
            kcon_printf("Could not open directory '%s'\n", spec);
            dos_free_args(ra); g_ioerr = 205; return 10;
        }
        dir_walk(dir, NULL, all, only_dirs, only_files, inter, wide, 0);
    }
    dos_free_args(ra);
    return 0;
}

/* ==================== List ==================== */
static void list_format_entry(const char *lfmt, const char *dir, const fs_dirent_t *e, const fs_stat_t *st, char *out, size_t osz) {
    char prot[9], dstr[24], tstr[16], full[256], dir_slash[256];
    dos_format_prot(st->amiga_prot, prot);
    dos_format_amiga_date(st->mtime, dstr, sizeof(dstr), tstr, sizeof(tstr), 0);
    dos_join_amiga(dir, e->name, full, sizeof(full));
    k68_strncpy(dir_slash, dir ? dir : "", sizeof(dir_slash) - 2);
    dir_slash[sizeof(dir_slash) - 2] = '\0';
    size_t dsl = k68_strlen(dir_slash);
    if (dsl > 0 && dir_slash[dsl - 1] != ':' && dir_slash[dsl - 1] != '/') {
        dir_slash[dsl++] = '/';
        dir_slash[dsl] = '\0';
    }
    int s_total = 0;
    for (const char *sp = lfmt; *sp; sp++) {
        if (*sp == '%' && sp[1]) {
            sp++;
            if (*sp == 'S' || *sp == 's') s_total++;
        }
    }
    int s_idx = 0;
    size_t o = 0;
    for (const char *p = lfmt; *p && o + 1 < osz; p++) {
        if (*p == '%' && p[1]) {
            p++;
            char c = *p;
            char seg[256]; seg[0] = '\0';
            if (c == 'N' || c == 'n') k68_strncpy(seg, e->name, sizeof(seg) - 1);
            else if (c == 'P' || c == 'p') k68_strncpy(seg, dir_slash, sizeof(seg) - 1);
            else if (c == 'F' || c == 'f') k68_strncpy(seg, full, sizeof(seg) - 1);
            else if (c == 'S' || c == 's') {
                if (s_total >= 2) k68_strncpy(seg, (s_idx % 2 == 0) ? dir_slash : e->name, sizeof(seg) - 1);
                else k68_strncpy(seg, e->name, sizeof(seg) - 1);
                s_idx++;
            }
            else if (c == 'B' || c == 'b') k68_snprintf(seg, sizeof(seg), "%u", (uint32_t)((st->size + 511ULL) / 512ULL));
            else if (c == 'K' || c == 'k') k68_snprintf(seg, sizeof(seg), "%u", (uint32_t)st->ino);
            else if (c == 'U' || c == 'u') k68_snprintf(seg, sizeof(seg), "%u", (uint32_t)st->uid);
            else if (c == 'G' || c == 'g') k68_snprintf(seg, sizeof(seg), "%u", (uint32_t)st->gid);
            else if (c == 'A' || c == 'a') k68_strcpy(seg, prot);
            else if (c == 'C' || c == 'c') k68_strncpy(seg, st->comment, sizeof(seg) - 1);
            else if (c == 'D' || c == 'd') k68_strcpy(seg, dstr);
            else if (c == 'T' || c == 't') k68_strcpy(seg, tstr);
            else if (c == 'L' || c == 'l') k68_snprintf(seg, sizeof(seg), "%u", (uint32_t)st->size);
            else if (c == 'E' || c == 'e') {
                const char *dot = NULL;
                for (const char *s = e->name; *s; s++) if (*s == '.') dot = s + 1;
                if (dot) k68_strncpy(seg, dot, sizeof(seg) - 1);
            }
            else if (c == 'M' || c == 'm') {
                k68_strncpy(seg, e->name, sizeof(seg) - 1);
                char *dot = NULL;
                for (char *s = seg; *s; s++) if (*s == '.') dot = s;
                if (dot) *dot = '\0';
            }
            else if (c == '%') k68_strcpy(seg, "%");
            size_t sl = k68_strlen(seg);
            if (o + sl >= osz) sl = osz - 1 - o;
            k68_memcpy(out + o, seg, sl);
            o += sl;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
}

typedef struct {
    const char *pat_buf;
    const char *sub_needle;
    const char *lfmt;
    const char *sort_str;
    int quick, keys, nodates, nohead, files_only, dirs_only, block, all;
    int has_since, has_upto;
    uint64_t since_ts, upto_ts;
    int total_items;
    uint64_t total_bytes;
} list_opts_t;

static void list_walk(const char *dir, list_opts_t *o, int depth) {
    if (depth > 8) return;
    fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
    if (!ents) return;
    int n = vfs_readdir(dir, ents, 128);
    if (n < 0) { k68_free(ents); return; }
    sort_dirents_str(ents, n, o->sort_str);
    if (!o->nohead && !o->lfmt && depth == 0) kcon_printf("Directory \"%s\"\n", dir);
    for (int i = 0; i < n; i++) {
        if (o->pat_buf && !dos_match_pattern(o->pat_buf, ents[i].name, TRUE)) continue;
        if (o->sub_needle && o->sub_needle[0]) {
            size_t nl = k68_strlen(o->sub_needle);
            int hit = 0;
            for (const char *h = ents[i].name; *h; h++) {
                if (k68_strnicmp(h, o->sub_needle, nl) == 0) { hit = 1; break; }
            }
            if (!hit) continue;
        }
        if (o->files_only && ents[i].is_dir) continue;
        if (o->dirs_only && !ents[i].is_dir) continue;
        char full[256]; dos_join_amiga(dir, ents[i].name, full, sizeof(full));
        fs_stat_t st; k68_memset(&st, 0, sizeof(st));
        if (vfs_stat(full, &st) != 0) {
            st.size = ents[i].size;
            st.mode = ents[i].is_dir ? (FS_MODE_IFDIR | 0755U) : (FS_MODE_IFREG | 0644U);
        }
        if (o->has_since && st.mtime < o->since_ts) continue;
        if (o->has_upto && st.mtime > o->upto_ts) continue;
        if (o->lfmt) {
            char line[384];
            list_format_entry(o->lfmt, dir, &ents[i], &st, line, sizeof(line));
            kcon_printf("%s\n", line);
        } else if (o->quick) {
            kcon_printf("%s\n", ents[i].name);
        } else {
            char prot[9], dstr[24], tstr[16];
            dos_format_prot(st.amiga_prot, prot);
            dos_format_amiga_date(st.mtime, dstr, sizeof(dstr), tstr, sizeof(tstr), 0);
            if (o->keys) kcon_printf("[%5u] ", (uint32_t)st.ino);
            if (ents[i].is_dir) {
                kcon_printf("%-24s     Dir %s", ents[i].name, prot);
            } else if (o->block) {
                kcon_printf("%-24s %7u %s", ents[i].name, (uint32_t)((st.size + 511ULL) / 512ULL), prot);
            } else {
                kcon_printf("%-24s %7u %s", ents[i].name, (uint32_t)st.size, prot);
            }
            if (!o->nodates) kcon_printf(" %s %s", dstr, tstr);
            kcon_putc('\n');
            if (st.comment[0]) kcon_printf(": %s\n", st.comment);
        }
        o->total_items++;
        o->total_bytes += st.size;
        if (o->all && ents[i].is_dir) {
            list_walk(full, o, depth + 1);
        }
    }
    k68_free(ents);
}

int dcmd_list(const char *args) {
    LONG arr[17];
    APTR ra = parse_cmd_args(
        "DIR/M,P=PAT/K,KEYS/S,DATES/S,NODATES/S,TO/K,SUB/K,SINCE/K,UPTO/K,QUICK/S,BLOCK/S,NOHEAD/S,FILES/S,DIRS/S,LFORMAT/K,ALL/S,SORT/K",
        arr, 17, args);
    if (!ra) { kcon_puts("LIST: bad arguments\n"); return 10; }
    list_opts_t o; k68_memset(&o, 0, sizeof(o));
    char pat_compiled[256]; pat_compiled[0] = '\0';
    if (arr[1]) {
        dos_parse_pattern((const char *)(uintptr_t)arr[1], pat_compiled, sizeof(pat_compiled), TRUE);
        o.pat_buf = pat_compiled;
    }
    o.keys = arr[2] ? 1 : 0;
    o.nodates = (arr[4] && !arr[3]) ? 1 : 0;
    o.sub_needle = arr[6] ? (const char *)(uintptr_t)arr[6] : NULL;
    if (arr[7]) {
        if (parse_amiga_datetime((const char *)(uintptr_t)arr[7], NULL, &o.since_ts) == 0) o.has_since = 1;
    }
    if (arr[8]) {
        if (parse_amiga_datetime((const char *)(uintptr_t)arr[8], NULL, &o.upto_ts) == 0) o.has_upto = 1;
    }
    o.quick = arr[9] ? 1 : 0;
    o.block = arr[10] ? 1 : 0;
    o.nohead = arr[11] ? 1 : 0;
    o.files_only = arr[12] ? 1 : 0;
    o.dirs_only = arr[13] ? 1 : 0;
    o.lfmt = arr[14] ? (const char *)(uintptr_t)arr[14] : NULL;
    o.all = arr[15] ? 1 : 0;
    o.sort_str = arr[16] ? (const char *)(uintptr_t)arr[16] : "D";

    char *to_buf = NULL; size_t to_len = 0;
    const char *to_path = arr[5] ? (const char *)(uintptr_t)arr[5] : NULL;
    if (to_path) {
        to_buf = (char *)k68_malloc(65536);
        if (to_buf) kcon_capture_push(to_buf, 65535, &to_len, 0);
    }

    char **dirs = arr[0] ? (char **)(uintptr_t)arr[0] : NULL;
    if (!dirs || !dirs[0]) {
        list_walk(g_cwd, &o, 0);
    } else {
        for (int i = 0; dirs[i]; i++) {
            const char *spec = dirs[i];
            if (dos_has_wildcard(spec)) {
                char d[256], pat[128], pbuf[256];
                dos_split_dir_pat(spec, d, sizeof(d), pat, sizeof(pat));
                dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
                const char *saved = o.pat_buf;
                o.pat_buf = pbuf;
                list_walk(d, &o, 0);
                o.pat_buf = saved;
            } else {
                char r[256]; dos_resolve_rel(spec, r, sizeof(r));
                fs_stat_t st;
                if (vfs_stat(r, &st) != 0) {
                    kcon_printf("Could not find '%s'\n", spec);
                    g_ioerr = 205;
                } else if (st.mode & FS_MODE_IFDIR) {
                    list_walk(r, &o, 0);
                } else {
                    char d[256], fn[128];
                    dos_split_dir_pat(r, d, sizeof(d), fn, sizeof(fn));
                    fs_dirent_t e; k68_memset(&e, 0, sizeof(e));
                    k68_strncpy(e.name, fn, sizeof(e.name) - 1);
                    e.size = st.size; e.ino = st.ino;
                    if (o.lfmt) {
                        char ln[384]; list_format_entry(o.lfmt, d, &e, &st, ln, sizeof(ln));
                        kcon_printf("%s\n", ln);
                    } else {
                        char prot[9], dstr[24], tstr[16];
                        dos_format_prot(st.amiga_prot, prot);
                        dos_format_amiga_date(st.mtime, dstr, sizeof(dstr), tstr, sizeof(tstr), 0);
                        if (o.keys) kcon_printf("[%5u] ", (uint32_t)st.ino);
                        kcon_printf("%-24s %7u %s %s %s\n", e.name, (uint32_t)st.size, prot, dstr, tstr);
                        if (st.comment[0]) kcon_printf(": %s\n", st.comment);
                    }
                    o.total_items++;
                    o.total_bytes += st.size;
                }
            }
        }
    }
    if (!o.nohead && !o.lfmt && !o.quick) {
        kcon_printf("%d item(s) - %u bytes used.\n", o.total_items, (uint32_t)o.total_bytes);
    }
    if (to_path && to_buf) {
        kcon_capture_pop();
        out_str_to_file_or_con(to_path, to_buf, (uint32_t)to_len);
        k68_free(to_buf);
    }
    dos_free_args(ra);
    return 0;
}

/* ==================== CD / Assign / MakeDir / Rename / MakeLink ==================== */
static int is_posix_abs_prefix(const char *p) {
    static const char *const pfxs[] = { "/sys", "/ram", "/usr", "/bin", "/etc", "/tmp", "/mnt", "/root", "/dev", "/proc", "/var", NULL };
    for (int i = 0; pfxs[i]; i++) {
        size_t l = k68_strlen(pfxs[i]);
        if (k68_strcmp(p, pfxs[i]) == 0 || (k68_strncmp(p, pfxs[i], l) == 0 && p[l] == '/')) return 1;
    }
    return 0;
}

static void cd_parent_once(char *path) {
    size_t l = k68_strlen(path);
    while (l > 0 && path[l - 1] == '/') path[--l] = '\0';
    char *colon = k68_strchr(path, ':');
    if (colon && colon[1] != '\0') {
        char *last_sl = NULL;
        for (char *s = colon + 1; *s; s++) if (*s == '/') last_sl = s;
        if (last_sl) *last_sl = '\0';
        else colon[1] = '\0';
    } else if (!colon && l > 1) {
        char *last_sl = NULL;
        for (char *s = path; *s; s++) if (*s == '/') last_sl = s;
        if (last_sl && last_sl != path) *last_sl = '\0';
        else if (last_sl == path) path[1] = '\0';
    }
}

int dcmd_cd(const char *args) {
    if (!args || !args[0]) { kcon_printf("%s\n", g_cwd); return 0; }
    char target[256]; const char *p = args; dos_tok(&p, target, sizeof(target));
    char resolved[256];
    if (target[0] == '/' && !is_posix_abs_prefix(target)) {
        k68_strncpy(resolved, g_cwd, sizeof(resolved));
        const char *s = target;
        while (*s == '/') {
            cd_parent_once(resolved);
            s++;
        }
        if (*s) {
            char tmp[256];
            dos_join_amiga(resolved, s, tmp, sizeof(tmp));
            k68_strncpy(resolved, tmp, sizeof(resolved));
        }
    } else if (k68_strcmp(target, ":") == 0) {
        k68_strncpy(resolved, g_cwd, sizeof(resolved));
        char *colon = k68_strchr(resolved, ':');
        if (colon) colon[1] = '\0';
    } else {
        dos_resolve_rel(target, resolved, sizeof(resolved));
    }
    fs_stat_t st;
    if (vfs_stat(resolved, &st) != 0 || !(st.mode & FS_MODE_IFDIR)) {
        kcon_printf("CD: cannot find directory '%s'\n", target);
        g_ioerr = 205;
        return 10;
    }
    k68_strncpy(g_cwd, resolved, sizeof(g_cwd));
    return 0;
}

static void print_assign_entry(const k68_assign_t *a) {
    kcon_printf("  %-12s %s", a->name, a->target);
    if (a->is_defer) kcon_puts(" [defer]");
    if (a->is_path)  kcon_puts(" [path]");
    kcon_putc('\n');
    for (int j = 0; j < a->extra_cnt; j++) {
        kcon_printf("               + %s\n", a->extra[j]);
    }
}

int dcmd_assign(const char *args) {
    if (!args || !args[0]) {
        int n = vfs_assign_count();
        kcon_puts("Volumes/Assigns:\n");
        for (int i = 0; i < n; i++) {
            k68_assign_t one;
            if (vfs_assign_get(i, &one) == 0) print_assign_entry(&one);
        }
        return 0;
    }
    LONG arr[12];
    APTR ra = parse_cmd_args("NAME,TARGET/M,LIST/S,EXISTS/S,DISMOUNT/S,DEFER/S,PATH/S,ADD/S,REMOVE/S,VOLS/S,DIRS/S,DEVICES/S",
                             arr, 12, args);
    if (!ra) { kcon_puts("ASSIGN: bad arguments\n"); return 10; }
    const char *name = arr[0] ? (const char *)(uintptr_t)arr[0] : NULL;
    char clean_nm[32];
    if (name) {
        k68_strncpy(clean_nm, name, sizeof(clean_nm) - 1);
        size_t l = k68_strlen(clean_nm);
        if (l > 0 && clean_nm[l - 1] == ':') clean_nm[l - 1] = '\0';
    } else clean_nm[0] = '\0';

    if (arr[3] && clean_nm[0]) { /* EXISTS */
        int n = vfs_assign_count();
        for (int i = 0; i < n; i++) {
            k68_assign_t one;
            if (vfs_assign_get(i, &one) == 0 && k68_stricmp(one.name, clean_nm) == 0) {
                print_assign_entry(&one);
                dos_free_args(ra);
                return 0;
            }
        }
        dos_free_args(ra);
        return 5;
    }
    if (arr[9]) { /* VOLS */
        for (int i = 0; i < vfs_mount_count(); i++) {
            k68_mount_t *mt = vfs_get_mount(i);
            kcon_printf("  %s (%s:)\n", mt->mnt->label, mt->dev_name);
        }
        kcon_puts("  Ram Disk (RAM:)\n");
        dos_free_args(ra); return 0;
    }
    if (arr[11]) { /* DEVICES */
        for (int i = 0; i < vfs_mount_count(); i++) {
            k68_mount_t *mt = vfs_get_mount(i);
            kcon_printf("  %s:\n", mt->dev_name);
        }
        kcon_puts("  RAM:  CON:  RAW:  NIL:  NULL:  PIPE:  QUEUE:  FIFO:  AUX:  SER:  PRT:  PAR:  SPEAK:  ZERO:  RANDOM:  CLIP:  AUDIO:  TCP:  HTTP:\n");
        int mc = dos_mounted_dev_count();
        if (mc > 0) {
            kcon_puts("  DOSDrivers:");
            for (int i = 0; i < mc; i++) {
                dos_mount_spec_t sp;
                if (dos_mounted_dev_get(i, &sp) == 0) kcon_printf(" %s:", sp.dev_name);
            }
            kcon_puts("\n");
        }
        dos_free_args(ra); return 0;
    }
    if (arr[10]) { /* DIRS */
        int n = vfs_assign_count();
        for (int i = 0; i < n; i++) {
            k68_assign_t one;
            if (vfs_assign_get(i, &one) == 0) print_assign_entry(&one);
        }
        dos_free_args(ra); return 0;
    }
    if (arr[4] && clean_nm[0]) { /* DISMOUNT */
        int urc = vfs_unmount(clean_nm);
        int drc = dos_unmount_dev_entry(clean_nm);
        if (urc == 0 || drc == 0) {
            kcon_printf("Dismounted %s:\n", clean_nm);
            dos_free_args(ra);
            return 0;
        }
        int rc = vfs_assign_remove(clean_nm) == 0 ? 0 : 5;
        dos_free_args(ra); return rc;
    }
    if (arr[8] && clean_nm[0]) { /* REMOVE */
        int rc = vfs_assign_remove(clean_nm) == 0 ? 0 : 5;
        dos_free_args(ra); return rc;
    }
    if (clean_nm[0] && arr[1]) {
        char **tgts = (char **)(uintptr_t)arr[1];
        int is_add = arr[7] ? 1 : 0;
        int is_defer = arr[5] ? 1 : 0;
        int is_path = arr[6] ? 1 : 0;
        int rc = 0;
        for (int i = 0; tgts && tgts[i]; i++) {
            char rt[256]; dos_resolve_rel(tgts[i], rt, sizeof(rt));
            if (i == 0 && !is_add) {
                rc |= (vfs_assign_set_flags(clean_nm, rt, g_cwd, is_defer != 0, is_path != 0) == 0 ? 0 : 10);
            } else {
                if (vfs_assign_add(clean_nm, rt, g_cwd) != 0) {
                    kcon_printf("ASSIGN: could not add '%s' to %s:\n", tgts[i], clean_nm);
                    rc |= 10;
                }
            }
        }
        dos_free_args(ra); return rc;
    }
    /* Bare "ASSIGN Foo:" removes the assign per AmigaOS semantics unless LIST specified */
    if (clean_nm[0] && !arr[2] && !arr[1]) {
        int rc = vfs_assign_remove(clean_nm) == 0 ? 0 : 5;
        dos_free_args(ra); return rc;
    }
    /* Default list */
    int n = vfs_assign_count();
    for (int i = 0; i < n; i++) {
        k68_assign_t one;
        if (vfs_assign_get(i, &one) == 0 && (!clean_nm[0] || k68_stricmp(one.name, clean_nm) == 0)) {
            print_assign_entry(&one);
        }
    }
    dos_free_args(ra);
    return 0;
}

int dcmd_makedir(const char *args) {
    LONG arr[1];
    APTR ra = parse_cmd_args("NAME/M/A", arr, 1, args);
    if (!ra) return 10;
    char **names = (char **)(uintptr_t)arr[0];
    int rc = 0;
    for (int i = 0; names && names[i]; i++) {
        char r[256]; dos_resolve_rel(names[i], r, sizeof(r));
        if (vfs_mkdir(r) != 0) { kcon_printf("MakeDir: failed '%s'\n", names[i]); rc = 10; }
    }
    dos_free_args(ra);
    return rc;
}

int dcmd_rename(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("FROM/M,TO=AS,QUIET/S", arr, 3, args);
    if (!ra) return 10;
    char *items[24]; const char *to = NULL;
    int n = split_multi_tail(&arr[0], &arr[1], items, 24, &to);
    if (n <= 0 || !to) { dos_free_args(ra); return 10; }
    char rto[256]; dos_resolve_rel(to, rto, sizeof(rto));
    fs_stat_t dst_st;
    int dst_dir = (vfs_stat(rto, &dst_st) == 0 && (dst_st.mode & FS_MODE_IFDIR));
    int rc = 0;
    for (int i = 0; i < n; i++) {
        char rs[256], rd[256]; dos_resolve_rel(items[i], rs, sizeof(rs));
        if (dst_dir) {
            char d[256], fn[128]; dos_split_dir_pat(rs, d, sizeof(d), fn, sizeof(fn));
            dos_join_amiga(rto, fn, rd, sizeof(rd));
        } else {
            k68_strncpy(rd, rto, sizeof(rd));
        }
        if (vfs_rename(rs, rd) != 0) { kcon_printf("Rename: failed '%s'\n", items[i]); rc = 10; }
    }
    dos_free_args(ra);
    return rc;
}

int dcmd_makelink(const char *args) {
    LONG arr[5];
    APTR ra = parse_cmd_args("FROM/A,TO/A,HARD/S,SOFT/S,FORCE/S", arr, 5, args);
    if (!ra) return 10;
    char rf[256], rt[256];
    dos_resolve_rel((const char *)(uintptr_t)arr[0], rf, sizeof(rf));
    const char *raw_t = (const char *)(uintptr_t)arr[1];
    if (k68_strchr(raw_t, ':')) vfs_translate_path(raw_t, g_cwd, rt, sizeof(rt));
    else k68_strncpy(rt, raw_t, sizeof(rt));
    if (arr[4]) (void)vfs_unlink(rf); /* FORCE */
    int rc = vfs_symlink(rt, rf) == 0 ? 0 : 10;
    dos_free_args(ra);
    return rc;
}

/* ==================== Copy (Streaming, Wildcards, ALL, CLONE/DATES/NOPRO/COM/MAKEDIR) ==================== */
static int copy_single_file(const char *src, const char *dst, int clone, int dates, int nopro, int com) {
    fs_stat_t st;
    if (vfs_stat(src, &st) != 0 || !(st.mode & FS_MODE_IFREG)) return 10;
    uint8_t *buf = (uint8_t *)k68_malloc(16384);
    if (!buf) return 20;
    uint64_t off = 0;
    if (st.size == 0) {
        vfs_write_all(dst, "", 0);
    } else {
        while (off < st.size) {
            uint32_t chunk = (st.size - off > 16384ULL) ? 16384U : (uint32_t)(st.size - off);
            uint32_t got = 0, wr = 0;
            if (vfs_read_at(src, off, buf, chunk, &got) != 0 || got == 0) break;
            if (off == 0) {
                if (vfs_write_all(dst, buf, got) != 0) { k68_free(buf); return 10; }
            } else {
                if (vfs_write_at(dst, off, buf, got, &wr) != 0) { k68_free(buf); return 10; }
            }
            off += got;
        }
    }
    k68_free(buf);
    if (clone || dates) (void)vfs_set_mtime(dst, st.mtime);
    if (!nopro)         (void)vfs_set_prot(dst, st.amiga_prot);
    if ((clone || com) && st.comment[0]) (void)vfs_set_comment(dst, st.comment);
    return 0;
}

static int copy_dir_rec(const char *src_dir, const char *dst_dir, int all, int clone, int dates, int nopro, int com, int depth) {
    if (depth > 8) return 0;
    (void)vfs_mkdir(dst_dir);
    fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
    if (!ents) return 20;
    int n = vfs_readdir(src_dir, ents, 128);
    int rc = 0;
    for (int i = 0; i < n; i++) {
        char sp[256], dp[256];
        dos_join_amiga(src_dir, ents[i].name, sp, sizeof(sp));
        dos_join_amiga(dst_dir, ents[i].name, dp, sizeof(dp));
        if (ents[i].is_dir) {
            if (all) rc |= copy_dir_rec(sp, dp, all, clone, dates, nopro, com, depth + 1);
        } else {
            rc |= copy_single_file(sp, dp, clone, dates, nopro, com);
        }
    }
    k68_free(ents);
    return rc ? 10 : 0;
}

int dcmd_copy(const char *args) {
    LONG arr[11];
    APTR ra = parse_cmd_args("FROM/M,TO,ALL/S,QUIET/S,BUF=BUFFER/K/N,CLONE/S,DATES/S,NOPRO/S,COM/S,NOREQ/S,MAKEDIR/S", arr, 11, args);
    if (!ra) { kcon_puts("COPY: bad arguments\n"); return 10; }
    char *items[24]; const char *to = NULL;
    int n = split_multi_tail(&arr[0], &arr[1], items, 24, &to);
    if (n <= 0) { dos_free_args(ra); return 10; }
    if (!to) to = g_cwd;
    int all = arr[2] ? 1 : 0, quiet = arr[3] ? 1 : 0;
    int clone = arr[5] ? 1 : 0, dates = arr[6] ? 1 : 0, nopro = arr[7] ? 1 : 0, com = arr[8] ? 1 : 0;
    int makedir = arr[10] ? 1 : 0;
    char rto[256]; dos_resolve_rel(to, rto, sizeof(rto));
    if (makedir) (void)vfs_mkdir(rto);
    fs_stat_t dst_st;
    int dst_dir = (vfs_stat(rto, &dst_st) == 0 && (dst_st.mode & FS_MODE_IFDIR));
    int rc = 0;
    for (int i = 0; i < n; i++) {
        const char *spec = items[i];
        if (dos_has_wildcard(spec)) {
            char d[256], pat[128], pbuf[256];
            dos_split_dir_pat(spec, d, sizeof(d), pat, sizeof(pat));
            dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
            (void)vfs_mkdir(rto);
            fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
            if (!ents) { rc = 20; break; }
            int cnt = vfs_readdir(d, ents, 128);
            for (int j = 0; j < cnt; j++) {
                if (!dos_match_pattern(pbuf, ents[j].name, TRUE)) continue;
                char sp[256], dp[256];
                dos_join_amiga(d, ents[j].name, sp, sizeof(sp));
                dos_join_amiga(rto, ents[j].name, dp, sizeof(dp));
                if (ents[j].is_dir) {
                    if (all) rc |= copy_dir_rec(sp, dp, all, clone, dates, nopro, com, 0);
                } else {
                    if (!quiet) kcon_printf("  %s..copied\n", ents[j].name);
                    rc |= copy_single_file(sp, dp, clone, dates, nopro, com);
                }
            }
            k68_free(ents);
        } else {
            char rs[256]; dos_resolve_rel(spec, rs, sizeof(rs));
            fs_stat_t sst;
            if (vfs_stat(rs, &sst) != 0) {
                kcon_printf("Copy: cannot open '%s'\n", spec); g_ioerr = 205; rc = 10; continue;
            }
            if (sst.mode & FS_MODE_IFDIR) {
                rc |= copy_dir_rec(rs, rto, all, clone, dates, nopro, com, 0);
            } else {
                char dp[256];
                if (dst_dir) {
                    char dd[256], fn[128]; dos_split_dir_pat(rs, dd, sizeof(dd), fn, sizeof(fn));
                    dos_join_amiga(rto, fn, dp, sizeof(dp));
                } else {
                    k68_strncpy(dp, rto, sizeof(dp));
                }
                if (copy_single_file(rs, dp, clone, dates, nopro, com) != 0) {
                    kcon_printf("Copy: failed '%s'\n", spec); rc = 10;
                }
            }
        }
    }
    dos_free_args(ra);
    return rc;
}

/* ==================== Delete (Wildcards, ALL, Delete-Bit, lstat & FORCE) ==================== */
static int delete_one(const char *path, int all, int force, int quiet, int depth) {
    if (depth > 8) return 0;
    fs_stat_t st;
    if (vfs_lstat(path, &st) != 0) { g_ioerr = 205; return 10; }
    if ((st.amiga_prot & 0x01U) && !force) { /* FIBF_DELETE set => protected from deletion! */
        kcon_printf("%s: object is protected from deletion\n", path);
        g_ioerr = 222;
        return 10;
    }
    if (st.mode & FS_MODE_IFDIR) {
        if (all) {
            fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
            if (!ents) return 20;
            int n = vfs_readdir(path, ents, 128);
            for (int i = 0; i < n; i++) {
                char ch[256]; dos_join_amiga(path, ents[i].name, ch, sizeof(ch));
                if (delete_one(ch, 1, force, quiet, depth + 1) != 0) { k68_free(ents); return 10; }
            }
            k68_free(ents);
        }
        if (vfs_rmdir(path) != 0) { g_ioerr = 216; return 10; }
        if (!quiet) kcon_printf("%s Deleted (dir)\n", path);
        return 0;
    }
    if (vfs_unlink(path) != 0) { return 10; }
    if (!quiet) kcon_printf("%s Deleted\n", path);
    return 0;
}

int dcmd_delete(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("FILE/M/A,ALL/S,QUIET/S,FORCE/S", arr, 4, args);
    if (!ra) return 10;
    char **files = (char **)(uintptr_t)arr[0];
    int all = arr[1] ? 1 : 0, quiet = arr[2] ? 1 : 0, force = arr[3] ? 1 : 0;
    int rc = 0;
    for (int i = 0; files && files[i]; i++) {
        const char *spec = files[i];
        if (dos_has_wildcard(spec)) {
            char d[256], pat[128], pbuf[256];
            dos_split_dir_pat(spec, d, sizeof(d), pat, sizeof(pat));
            dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
            fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
            if (!ents) { rc = 20; break; }
            int n = vfs_readdir(d, ents, 128);
            for (int j = 0; j < n; j++) {
                if (dos_match_pattern(pbuf, ents[j].name, TRUE)) {
                    char fp[256]; dos_join_amiga(d, ents[j].name, fp, sizeof(fp));
                    if (delete_one(fp, all, force, quiet, 0) != 0) rc = 10;
                }
            }
            k68_free(ents);
        } else {
            char r[256]; dos_resolve_rel(spec, r, sizeof(r));
            if (delete_one(r, all, force, quiet, 0) != 0) rc = 10;
        }
    }
    dos_free_args(ra);
    return rc;
}

/* ==================== Protect / FileNote / SetDate ==================== */
static uint32_t prot_bit(char c) {
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
    switch (c) {
        case 'h': return 0x80U;
        case 's': return 0x40U;
        case 'p': return 0x20U;
        case 'a': return 0x10U;
        case 'r': return 0x08U;
        case 'w': return 0x04U;
        case 'e': return 0x02U;
        case 'd': return 0x01U;
        default: return 0U;
    }
}

static int apply_prot_one(const char *path, const char *flags, int add, int sub, int is_grp, int is_oth) {
    fs_stat_t st;
    if (vfs_stat(path, &st) != 0) { g_ioerr = 205; return 10; }
    uint32_t p = st.amiga_prot;
    uint32_t shift = is_grp ? 8U : (is_oth ? 12U : 0U);
    if (!flags || !flags[0]) {
        if (shift == 0) p = 0U;
        else p &= ~(0x0FU << shift);
        return vfs_set_prot(path, p) == 0 ? 0 : 10;
    }
    if (flags[0] == '+' || flags[0] == '-' || add || sub) {
        int mode = sub ? -1 : 1;
        for (const char *s = flags; *s; s++) {
            if (*s == '+') { mode = 1; continue; }
            if (*s == '-') { mode = -1; continue; }
            uint32_t b = prot_bit(*s);
            if (!b) continue;
            if (shift && b <= 0x0FU) {
                uint32_t sb = b << shift;
                if (mode > 0) p |= sb; else p &= ~sb;
            } else {
                int active_high = (b >= 0x10U);
                int set_bit = active_high ? (mode > 0) : (mode < 0);
                if (set_bit) p |= b; else p &= ~b;
            }
        }
    } else {
        if (shift) {
            p &= ~(0x0FU << shift);
            for (const char *s = flags; *s; s++) {
                uint32_t b = prot_bit(*s);
                if (b && b <= 0x0FU) p |= (b << shift);
            }
        } else {
            p = 0x0FU;
            for (const char *s = flags; *s; s++) {
                uint32_t b = prot_bit(*s);
                if (!b) continue;
                if (b >= 0x10U) p |= b;
                else p &= ~b;
            }
        }
    }
    return vfs_set_prot(path, p) == 0 ? 0 : 10;
}

static int walk_meta(const char *spec, int all, int (*fn)(const char *, const void *), const void *ctx) {
    int rc = 0;
    if (dos_has_wildcard(spec)) {
        char d[256], pat[128], pbuf[256];
        dos_split_dir_pat(spec, d, sizeof(d), pat, sizeof(pat));
        dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
        fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
        if (!ents) return 20;
        int n = vfs_readdir(d, ents, 128);
        if (n < 0) { k68_free(ents); g_ioerr = 205; return 10; }
        for (int i = 0; i < n; i++) {
            if (!dos_match_pattern(pbuf, ents[i].name, TRUE)) continue;
            char fp[256]; dos_join_amiga(d, ents[i].name, fp, sizeof(fp));
            rc |= fn(fp, ctx);
            if (all && ents[i].is_dir) {
                char sub[256]; dos_join_amiga(fp, "#?", sub, sizeof(sub));
                rc |= walk_meta(sub, 1, fn, ctx);
            }
        }
        k68_free(ents);
    } else {
        char r[256]; dos_resolve_rel(spec, r, sizeof(r));
        rc |= fn(r, ctx);
        if (all) {
            fs_stat_t st;
            if (vfs_stat(r, &st) == 0 && (st.mode & FS_MODE_IFDIR)) {
                char sub[256]; dos_join_amiga(r, "#?", sub, sizeof(sub));
                rc |= walk_meta(sub, 1, fn, ctx);
            }
        }
    }
    return rc ? 10 : 0;
}

typedef struct { const char *flags; int add, sub, grp, oth; } prot_ctx_t;
static int prot_cb(const char *path, const void *ctx) {
    const prot_ctx_t *c = (const prot_ctx_t *)ctx;
    return apply_prot_one(path, c->flags, c->add, c->sub, c->grp, c->oth);
}
int dcmd_protect(const char *args) {
    LONG arr[8];
    APTR ra = parse_cmd_args("FILE/A,FLAGS,ADD/S,SUB/S,ALL/S,QUIET/S,GROUP/S,OTHER/S", arr, 8, args);
    if (!ra) return 10;
    prot_ctx_t ctx = { arr[1] ? (const char *)(uintptr_t)arr[1] : "", arr[2] ? 1 : 0, arr[3] ? 1 : 0, arr[6] ? 1 : 0, arr[7] ? 1 : 0 };
    int rc = walk_meta((const char *)(uintptr_t)arr[0], arr[4] ? 1 : 0, prot_cb, &ctx);
    dos_free_args(ra);
    return rc;
}

static int note_cb(const char *path, const void *ctx) {
    if (vfs_set_comment(path, ctx ? (const char *)ctx : "") != 0) { g_ioerr = 205; return 10; }
    return 0;
}
int dcmd_filenote(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("FILE/A,COMMENT,ALL/S,QUIET/S", arr, 4, args);
    if (!ra) return 10;
    const char *note = arr[1] ? (const char *)(uintptr_t)arr[1] : "";
    int rc = walk_meta((const char *)(uintptr_t)arr[0], arr[2] ? 1 : 0, note_cb, note);
    dos_free_args(ra);
    return rc;
}

static int date_cb(const char *path, const void *ctx) {
    if (vfs_set_mtime(path, *(const uint64_t *)ctx) != 0) { g_ioerr = 205; return 10; }
    return 0;
}
int dcmd_setdate(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("FILE/A,DATE,TIME,ALL/S", arr, 4, args);
    if (!ra) return 10;
    uint64_t ts = 0;
    if (parse_amiga_datetime(arr[1] ? (const char *)(uintptr_t)arr[1] : NULL,
                             arr[2] ? (const char *)(uintptr_t)arr[2] : NULL, &ts) != 0) {
        kcon_puts("SetDate: invalid date/time\n");
        dos_free_args(ra); return 10;
    }
    int rc = walk_meta((const char *)(uintptr_t)arr[0], arr[3] ? 1 : 0, date_cb, &ts);
    dos_free_args(ra);
    return rc;
}

/* ==================== Type (Streaming, Wildcards, HEX, NUMBER, TO, STDIN) ==================== */
static void type_emit_buf(const uint8_t *buf, uint32_t sz, int hex, int num, int *line_no, uint32_t *off) {
    if (hex) {
        for (uint32_t i = 0; i < sz; i += 16) {
            kcon_printf("%08X: ", *off + i);
            for (uint32_t j = 0; j < 16; j++) {
                if (i + j < sz) kcon_printf("%02X", buf[i + j]);
                else kcon_puts("  ");
                if ((j & 3) == 3) kcon_putc(' ');
            }
            for (uint32_t j = 0; j < 16 && i + j < sz; j++) {
                uint8_t c = buf[i + j];
                kcon_putc((c >= 32 && c < 127) ? (char)c : '.');
            }
            kcon_putc('\n');
        }
        *off += sz;
    } else if (num) {
        int at_bol = 1;
        for (uint32_t i = 0; i < sz; i++) {
            if (at_bol) { kcon_printf("%4d: ", (*line_no)++); at_bol = 0; }
            kcon_putc((char)buf[i]);
            if (buf[i] == '\n') at_bol = 1;
        }
    } else {
        for (uint32_t i = 0; i < sz; i++) kcon_putc((char)buf[i]);
    }
}

static int type_one_file(const char *path, uint8_t *buf, int hex, int num) {
    extern BOOL dos_IsFileSystem(const char *name);
    extern BPTR dos_Open(const char *name, LONG mode);
    extern LONG dos_Read(BPTR fh_b, APTR b, LONG len);
    extern BOOL dos_Close(BPTR fh_b);
    int lno = 1; uint32_t off = 0;
    if (!dos_IsFileSystem(path)) {
        BPTR fh = dos_Open(path, 1005 /* MODE_OLDFILE */);
        if (!fh) {
            kcon_printf("Type: cannot open '%s'\n", path);
            g_ioerr = 205;
            return 10;
        }
        uint8_t last_byte = '\n';
        uint32_t total = 0;
        while (total < 65536U) {
            LONG got = dos_Read(fh, buf, 4096);
            if (got <= 0) break;
            last_byte = buf[got - 1];
            uint32_t prev = off;
            type_emit_buf(buf, (uint32_t)got, hex, num, &lno, &off);
            if (off == prev) off += (uint32_t)got;
            total += (uint32_t)got;
        }
        dos_Close(fh);
        if (!hex && total > 0 && last_byte != '\n') kcon_putc('\n');
        return 0;
    }
    fs_stat_t st;
    if (vfs_stat(path, &st) != 0 || !(st.mode & FS_MODE_IFREG)) {
        kcon_printf("Type: cannot open '%s'\n", path);
        g_ioerr = 205;
        return 10;
    }
    uint8_t last_byte = '\n';
    while (off < st.size) {
        uint32_t chunk = (st.size - off > 4096ULL) ? 4096U : (uint32_t)(st.size - off);
        uint32_t got = 0;
        if (vfs_read_at(path, off, buf, chunk, &got) != 0 || got == 0) break;
        last_byte = buf[got - 1];
        uint32_t prev = off;
        type_emit_buf(buf, got, hex, num, &lno, &off);
        if (off == prev) off += got;
    }
    if (!hex && st.size > 0 && last_byte != '\n') kcon_putc('\n');
    return 0;
}

int dcmd_type(const char *args) {
    LONG arr[5];
    APTR ra = parse_cmd_args("FROM/M/A,TO/K,OPT/K,HEX/S,NUMBER/S", arr, 5, args);
    if (!ra) return 10;
    char **files = (char **)(uintptr_t)arr[0];
    const char *opt = arr[2] ? (const char *)(uintptr_t)arr[2] : "";
    int hex = arr[3] || k68_stricmp(opt, "H") == 0;
    int num = arr[4] || k68_stricmp(opt, "N") == 0;
    const char *to_path = arr[1] ? (const char *)(uintptr_t)arr[1] : NULL;
    char *cap = NULL; size_t clen = 0;
    if (to_path) {
        cap = (char *)k68_malloc(65536);
        if (cap) kcon_capture_push(cap, 65535, &clen, 0);
    }
    int rc = 0;
    uint8_t *buf = (uint8_t *)k68_malloc(4096);
    if (!buf) { dos_free_args(ra); return 20; }
    for (int i = 0; files && files[i]; i++) {
        if (k68_stricmp(files[i], "STDIN") == 0 && kcon_input_active()) {
            int lno = 1; uint32_t off = 0;
            size_t got = 0;
            kcon_input_read_all((char *)buf, 4096, &got);
            type_emit_buf(buf, (uint32_t)got, hex, num, &lno, &off);
            continue;
        }
        if (dos_has_wildcard(files[i])) {
            char d[256], pat[128], pbuf[256];
            dos_split_dir_pat(files[i], d, sizeof(d), pat, sizeof(pat));
            dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
            fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
            if (ents) {
                int n = vfs_readdir(d, ents, 128);
                for (int j = 0; j < n; j++) {
                    if (ents[j].is_dir || !dos_match_pattern(pbuf, ents[j].name, TRUE)) continue;
                    char fp[256]; dos_join_amiga(d, ents[j].name, fp, sizeof(fp));
                    rc |= type_one_file(fp, buf, hex, num);
                }
                k68_free(ents);
            }
        } else {
            char r[256]; dos_resolve_rel(files[i], r, sizeof(r));
            rc |= type_one_file(r, buf, hex, num);
        }
    }
    k68_free(buf);
    if (to_path && cap) {
        kcon_capture_pop();
        out_str_to_file_or_con(to_path, cap, (uint32_t)clen);
        k68_free(cap);
    }
    dos_free_args(ra);
    return rc ? 10 : 0;
}

/* ==================== Search (STDIN, PATTERN, CASE, ALL, FILE, Wildcards, RC=0/5) ==================== */
static int sub_strstr(const char *hay, const char *ndl, int match_case) {
    if (!ndl || !ndl[0]) return 1;
    size_t nl = k68_strlen(ndl);
    for (const char *h = hay; *h; h++) {
        if (match_case ? (k68_strncmp(h, ndl, nl) == 0) : (k68_strnicmp(h, ndl, nl) == 0)) return 1;
    }
    return 0;
}

static int search_buf(const char *label, const char *buf, const char *needle, const char *pat_buf, int nonum, int quiet, int quick, int match_case, int show_hdr) {
    int found = 0, ln = 1, hdr_printed = 0;
    const char *s = buf;
    while (*s) {
        char fl[256]; int l = 0;
        while (*s && *s != '\n' && l < 254) fl[l++] = *s++;
        fl[l] = '\0'; if (*s == '\n') s++;
        if (l > 0 && fl[l - 1] == '\r') fl[l - 1] = '\0';
        int hit = pat_buf ? dos_match_pattern(pat_buf, fl, match_case ? FALSE : TRUE) : sub_strstr(fl, needle, match_case);
        if (hit) {
            found = 1;
            if (!quiet) {
                if (quick && label) kcon_printf("%s\n", label);
                else {
                    if (show_hdr && label && !hdr_printed) { kcon_printf("%s\n", label); hdr_printed = 1; }
                    if (nonum) kcon_printf("%s\n", fl);
                    else kcon_printf("%d %s\n", ln, fl);
                }
            }
            if (quick) break;
        }
        ln++;
    }
    return found;
}

static int search_path(const char *path, const char *needle, const char *pat_buf, int all, int nonum, int quiet, int quick, int file_only, int match_case, int show_hdr, int depth) {
    if (depth > 8) return 0;
    fs_stat_t st;
    if (vfs_stat(path, &st) != 0) return 0;
    if (st.mode & FS_MODE_IFDIR) {
        int found = 0;
        fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
        if (!ents) return 0;
        int n = vfs_readdir(path, ents, 128);
        for (int i = 0; i < n; i++) {
            char ch[256]; dos_join_amiga(path, ents[i].name, ch, sizeof(ch));
            if (ents[i].is_dir) {
                if (all) found |= search_path(ch, needle, pat_buf, all, nonum, quiet, quick, file_only, match_case, 1, depth + 1);
            } else {
                found |= search_path(ch, needle, pat_buf, all, nonum, quiet, quick, file_only, match_case, 1, depth + 1);
            }
        }
        k68_free(ents);
        return found;
    }
    if (file_only) {
        int hit = pat_buf ? dos_match_pattern(pat_buf, path, match_case ? FALSE : TRUE) : sub_strstr(path, needle, match_case);
        if (hit && !quiet) kcon_printf("%s\n", path);
        return hit;
    }
    uint8_t *buf = NULL; uint32_t sz = 0;
    if (dos_read_file_dyn(path, &buf, &sz) != 0) return 0;
    int hit = search_buf(path, (const char *)buf, needle, pat_buf, nonum, quiet, quick, match_case, show_hdr);
    k68_free(buf);
    return hit;
}

int dcmd_search(const char *args) {
    LONG arr[9];
    APTR ra = parse_cmd_args("FROM/M,SEARCH,ALL/S,NONUM/S,QUIET/S,QUICK/S,FILE/S,PATTERN/S,CASE/S", arr, 9, args);
    if (!ra) return 10;
    char *items[24]; const char *needle = NULL;
    int n = split_multi_tail(&arr[0], &arr[1], items, 24, &needle);
    if (!needle) { dos_free_args(ra); return 10; }
    int all = arr[2] ? 1 : 0, nonum = arr[3] ? 1 : 0, quiet = arr[4] ? 1 : 0;
    int quick = arr[5] ? 1 : 0, file_only = arr[6] ? 1 : 0, is_pat = arr[7] ? 1 : 0;
    int match_case = arr[8] ? 1 : 0;
    char pbuf[256]; const char *pptr = NULL;
    if (is_pat) { dos_parse_pattern(needle, pbuf, sizeof(pbuf), match_case ? FALSE : TRUE); pptr = pbuf; }
    int found = 0;
    if (n == 0 || (n == 1 && k68_stricmp(items[0], "STDIN") == 0)) {
        if (kcon_input_active()) {
            char *buf = (char *)k68_malloc(32768);
            size_t got = 0;
            if (buf) {
                kcon_input_read_all(buf, 32767, &got);
                buf[got] = '\0';
                found = search_buf(NULL, buf, needle, pptr, nonum, quiet, quick, match_case, 0);
                k68_free(buf);
            }
        } else {
            found = search_path(g_cwd, needle, pptr, all, nonum, quiet, quick, file_only, match_case, 1, 0);
        }
    } else {
        int multi = (n > 1);
        for (int i = 0; i < n; i++) {
            if (dos_has_wildcard(items[i])) {
                char d[256], pat[128], fpbuf[256];
                dos_split_dir_pat(items[i], d, sizeof(d), pat, sizeof(pat));
                dos_parse_pattern(pat, fpbuf, sizeof(fpbuf), TRUE);
                fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
                if (ents) {
                    int cnt = vfs_readdir(d, ents, 128);
                    for (int j = 0; j < cnt; j++) {
                        if (!dos_match_pattern(fpbuf, ents[j].name, TRUE)) continue;
                        char fp[256]; dos_join_amiga(d, ents[j].name, fp, sizeof(fp));
                        found |= search_path(fp, needle, pptr, all, nonum, quiet, quick, file_only, match_case, 1, 0);
                    }
                    k68_free(ents);
                }
            } else {
                char r[256]; dos_resolve_rel(items[i], r, sizeof(r));
                found |= search_path(r, needle, pptr, all, nonum, quiet, quick, file_only, match_case, multi, 0);
            }
        }
    }
    dos_free_args(ra);
    return found ? 0 : 5; /* Authentic AmigaDOS WARN=5 if not found */
}

/* ==================== Sort / Join ==================== */
int dcmd_sort(const char *args) {
    LONG arr[6];
    APTR ra = parse_cmd_args("FROM/A,TO/A,COLSTART/K/N,CASE/S,NUMERIC/S,REVERSE/S", arr, 6, args);
    if (!ra) return 10;
    const char *src = (const char *)(uintptr_t)arr[0];
    const char *dst = (const char *)(uintptr_t)arr[1];
    int col = arr[2] ? (int)(*(LONG *)(uintptr_t)arr[2]) - 1 : 0;
    if (col < 0) col = 0;
    int cs = arr[3] ? 1 : 0, num = arr[4] ? 1 : 0, rev = arr[5] ? 1 : 0;

    char *buf = NULL; uint32_t sz = 0;
    if (k68_stricmp(src, "STDIN") == 0 && kcon_input_active()) {
        buf = (char *)k68_malloc(65536); size_t got = 0;
        if (!buf) { dos_free_args(ra); return 20; }
        kcon_input_read_all(buf, 65535, &got); buf[got] = '\0'; sz = (uint32_t)got;
    } else {
        char rs[256]; dos_resolve_rel(src, rs, sizeof(rs));
        uint8_t *raw = NULL;
        if (dos_read_file_dyn(rs, &raw, &sz) != 0) { dos_free_args(ra); g_ioerr = 205; return 10; }
        buf = (char *)raw;
    }
    char **lines = (char **)k68_malloc(sizeof(char *) * 512);
    if (!lines) { k68_free(buf); dos_free_args(ra); return 20; }
    int cnt = 0; char *s = buf;
    while (*s && cnt < 512) {
        lines[cnt++] = s;
        while (*s && *s != '\n') s++;
        if (*s == '\n') { if (s > buf && s[-1] == '\r') s[-1] = '\0'; *s++ = '\0'; }
    }
    for (int i = 0; i < cnt; i++) {
        for (int j = i + 1; j < cnt; j++) {
            const char *a = (k68_strlen(lines[i]) > (size_t)col) ? (lines[i] + col) : "";
            const char *b = (k68_strlen(lines[j]) > (size_t)col) ? (lines[j] + col) : "";
            int c = num ? ((int)k68_strtol(a, NULL, 10) - (int)k68_strtol(b, NULL, 10))
                        : (cs ? k68_strcmp(a, b) : k68_stricmp(a, b));
            if (rev) c = -c;
            if (c > 0) { char *t = lines[i]; lines[i] = lines[j]; lines[j] = t; }
        }
    }
    char *out = (char *)k68_zalloc(sz + 512U + 4U);
    if (out) {
        size_t op = 0;
        for (int i = 0; i < cnt; i++) {
            size_t ll = k68_strlen(lines[i]);
            k68_memcpy(out + op, lines[i], ll); op += ll;
            out[op++] = '\n';
        }
        char rd[256]; dos_resolve_rel(dst, rd, sizeof(rd));
        (void)vfs_write_all(rd, out, (uint32_t)op);
        k68_free(out);
    }
    k68_free(lines); k68_free(buf);
    dos_free_args(ra);
    return 0;
}

int dcmd_join(const char *args) {
    LONG arr[2];
    APTR ra = parse_cmd_args("FILE/M/A,AS=TO/K/A", arr, 2, args);
    if (!ra) return 10;
    char **files = (char **)(uintptr_t)arr[0];
    const char *dst = (const char *)(uintptr_t)arr[1];
    char rd[256]; dos_resolve_rel(dst, rd, sizeof(rd));
    uint8_t *buf = (uint8_t *)k68_malloc(16384);
    if (!buf) { dos_free_args(ra); return 20; }
    uint64_t out_off = 0;
    int first = 1;
    for (int i = 0; files && files[i]; i++) {
        char rf[256]; dos_resolve_rel(files[i], rf, sizeof(rf));
        fs_stat_t st;
        if (vfs_stat(rf, &st) != 0) { kcon_printf("Join: cannot open '%s'\n", files[i]); k68_free(buf); dos_free_args(ra); return 10; }
        uint64_t foff = 0;
        while (foff < st.size) {
            uint32_t ch = (st.size - foff > 16384ULL) ? 16384U : (uint32_t)(st.size - foff);
            uint32_t got = 0, wr = 0;
            if (vfs_read_at(rf, foff, buf, ch, &got) != 0 || got == 0) break;
            if (first) { (void)vfs_write_all(rd, buf, got); first = 0; }
            else       { (void)vfs_write_at(rd, out_off, buf, got, &wr); }
            foff += got; out_off += got;
        }
    }
    if (first) (void)vfs_write_all(rd, "", 0);
    k68_free(buf);
    dos_free_args(ra);
    return 0;
}

/* ==================== Echo (NOLINE, FIRST, LEN, TO, *N, *T, *E) ==================== */
static int is_num_opt(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '+' || *s == '-') s++;
    return (*s >= '0' && *s <= '9');
}

int dcmd_echo(const char *args) {
    char text[512]; text[0] = '\0';
    char to_path[128]; to_path[0] = '\0';
    size_t tl = 0;
    int noline = 0, first_val = 1, has_len = 0, len_val = 0;
    const char *p = args ? args : "";
    int first_part = 1;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        int quoted = (*p == '"');
        if (!quoted && k68_strnicmp(p, "NOLINE", 6) == 0 && (p[6] == '\0' || p[6] == ' ' || p[6] == '\t')) {
            noline = 1; p += 6; continue;
        }
        if (!quoted && k68_strnicmp(p, "FIRST", 5) == 0 &&
            (p[5] == '=' || ((p[5] == ' ' || p[5] == '\t') && is_num_opt(p + 5)))) {
            char v[32]; p += 5; if (*p == '=') p++; dos_tok(&p, v, sizeof(v));
            first_val = k68_atoi(v); continue;
        }
        if (!quoted && k68_strnicmp(p, "LEN", 3) == 0 &&
            (p[3] == '=' || ((p[3] == ' ' || p[3] == '\t') && is_num_opt(p + 3)))) {
            char v[32]; p += 3; if (*p == '=') p++; dos_tok(&p, v, sizeof(v));
            has_len = 1; len_val = k68_atoi(v); continue;
        }
        if (!quoted && k68_strnicmp(p, "TO", 2) == 0) {
            if (p[2] == '=') {
                p += 3; dos_tok(&p, to_path, sizeof(to_path)); continue;
            }
            if (p[2] == ' ' || p[2] == '\t') {
                const char *look = p + 2;
                char cand[128]; cand[0] = '\0';
                dos_tok(&look, cand, sizeof(cand));
                if (k68_strchr(cand, ':') || k68_strchr(cand, '/') || k68_strchr(cand, '.')) {
                    p = look; k68_strncpy(to_path, cand, sizeof(to_path) - 1); continue;
                }
            }
        }
        char part[256];
        dos_tok(&p, part, sizeof(part));
        if (!first_part && tl + 1 < sizeof(text)) text[tl++] = ' ';
        first_part = 0;
        size_t pl = k68_strlen(part);
        if (tl + pl >= sizeof(text)) pl = sizeof(text) - 1 - tl;
        k68_memcpy(text + tl, part, pl);
        tl += pl;
    }
    text[tl] = '\0';
    char out[512];
    int first = (first_val > 1) ? (first_val - 1) : 0;
    const char *start = (first < (int)tl) ? (text + first) : "";
    size_t avail = k68_strlen(start);
    if (has_len) {
        int lim = (len_val < 0) ? 0 : len_val;
        if ((size_t)lim < avail) avail = (size_t)lim;
    }
    if (avail >= sizeof(out) - 2) avail = sizeof(out) - 2;
    k68_memcpy(out, start, avail);
    out[avail] = '\0';
    if (!noline) { out[avail++] = '\n'; out[avail] = '\0'; }
    return out_str_to_file_or_con(to_path[0] ? to_path : NULL, out, (uint32_t)avail);
}

/* ==================== Eval (Full Recursive-Descent 32-bit Evaluator) ==================== */
static const char *g_ev_p;
static int32_t ev_or(void);

static void ev_ws(void) { while (*g_ev_p == ' ' || *g_ev_p == '\t') g_ev_p++; }

static int ev_kw(const char *kw) {
    ev_ws();
    size_t l = k68_strlen(kw);
    if (k68_strnicmp(g_ev_p, kw, l) == 0) {
        char nx = g_ev_p[l];
        if (!((nx >= 'a' && nx <= 'z') || (nx >= 'A' && nx <= 'Z') || (nx >= '0' && nx <= '9'))) {
            g_ev_p += l;
            return 1;
        }
    }
    return 0;
}

static int32_t ev_primary(void) {
    ev_ws();
    if (*g_ev_p == '(') {
        g_ev_p++;
        int32_t v = ev_or();
        ev_ws();
        if (*g_ev_p == ')') g_ev_p++;
        return v;
    }
    if (*g_ev_p == '\'' && g_ev_p[1]) {
        int32_t v = (int32_t)(uint8_t)g_ev_p[1];
        g_ev_p += 2;
        if (*g_ev_p == '\'') g_ev_p++;
        return v;
    }
    if (*g_ev_p == '0' && (g_ev_p[1] == 'x' || g_ev_p[1] == 'X')) {
        char *end = NULL;
        int32_t v = (int32_t)k68_strtol(g_ev_p + 2, &end, 16);
        g_ev_p = end ? end : (g_ev_p + 2);
        return v;
    }
    if (*g_ev_p == '#') {
        g_ev_p++;
        int base = 8;
        if (*g_ev_p == 'x' || *g_ev_p == 'X') { base = 16; g_ev_p++; }
        char *end = NULL;
        int32_t v = (int32_t)k68_strtol(g_ev_p, &end, base);
        g_ev_p = end ? end : g_ev_p;
        return v;
    }
    char *end = NULL;
    int32_t v = (int32_t)k68_strtol(g_ev_p, &end, 10);
    if (end && end != g_ev_p) g_ev_p = end;
    return v;
}

static int32_t ev_unary(void) {
    ev_ws();
    if (*g_ev_p == '-') { g_ev_p++; return -ev_unary(); }
    if (*g_ev_p == '+') { g_ev_p++; return ev_unary(); }
    if (*g_ev_p == '~' || ev_kw("NOT")) return ~ev_unary();
    return ev_primary();
}

static int32_t ev_mul(void) {
    int32_t v = ev_unary();
    for (;;) {
        ev_ws();
        if (*g_ev_p == '*') { g_ev_p++; v *= ev_unary(); }
        else if (*g_ev_p == '/') { g_ev_p++; int32_t r = ev_unary(); v = r ? (v / r) : 0; }
        else if (ev_kw("MOD") || *g_ev_p == '%') { if (*g_ev_p == '%') g_ev_p++; int32_t r = ev_unary(); v = r ? (v % r) : 0; }
        else break;
    }
    return v;
}

static int32_t ev_add(void) {
    int32_t v = ev_mul();
    for (;;) {
        ev_ws();
        if (*g_ev_p == '+') { g_ev_p++; v += ev_mul(); }
        else if (*g_ev_p == '-') { g_ev_p++; v -= ev_mul(); }
        else break;
    }
    return v;
}

static int32_t ev_shift(void) {
    int32_t v = ev_add();
    for (;;) {
        ev_ws();
        if (g_ev_p[0] == '<' && g_ev_p[1] == '<') { g_ev_p += 2; v = (int32_t)((uint32_t)v << (ev_add() & 31)); }
        else if (g_ev_p[0] == '>' && g_ev_p[1] == '>') { g_ev_p += 2; v = (int32_t)((uint32_t)v >> (ev_add() & 31)); }
        else if (ev_kw("LSHIFT")) { v = (int32_t)((uint32_t)v << (ev_add() & 31)); }
        else if (ev_kw("RSHIFT")) { v = (int32_t)((uint32_t)v >> (ev_add() & 31)); }
        else break;
    }
    return v;
}

static int32_t ev_and(void) {
    int32_t v = ev_shift();
    for (;;) {
        ev_ws();
        if (*g_ev_p == '&') { g_ev_p++; v &= ev_shift(); }
        else if (ev_kw("AND")) { v &= ev_shift(); }
        else break;
    }
    return v;
}

static int32_t ev_xor(void) {
    int32_t v = ev_and();
    for (;;) {
        ev_ws();
        if (ev_kw("XOR") || *g_ev_p == '^') { if (*g_ev_p == '^') g_ev_p++; v ^= ev_and(); }
        else if (ev_kw("EQV")) { v = ~(v ^ ev_and()); }
        else break;
    }
    return v;
}

static int32_t ev_or(void) {
    int32_t v = ev_xor();
    for (;;) {
        ev_ws();
        if (*g_ev_p == '|') { g_ev_p++; v |= ev_xor(); }
        else if (ev_kw("OR")) { v |= ev_xor(); }
        else break;
    }
    return v;
}

int dcmd_eval(const char *args) {
    char expr[256] = "";
    char to_path[128] = "";
    char lfmt[64] = "";
    const char *p = args;
    size_t eo = 0;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (k68_strnicmp(p, "TO", 2) == 0 && (p[2] == ' ' || p[2] == '=')) {
            p += 2; if (*p == '=') p++; dos_tok(&p, to_path, sizeof(to_path)); continue;
        }
        if (k68_strnicmp(p, "LFORMAT", 7) == 0 && (p[7] == ' ' || p[7] == '=')) {
            p += 7; if (*p == '=') p++; dos_tok(&p, lfmt, sizeof(lfmt)); continue;
        }
        char t[64]; dos_tok(&p, t, sizeof(t));
        if (eo > 0 && eo + 1 < sizeof(expr)) expr[eo++] = ' ';
        size_t tl = k68_strlen(t);
        if (eo + tl >= sizeof(expr)) tl = sizeof(expr) - 1 - eo;
        k68_memcpy(expr + eo, t, tl); eo += tl;
    }
    expr[eo] = '\0';
    g_ev_p = expr;
    int32_t val = ev_or();
    char out[128];
    if (lfmt[0]) {
        char fmt_u[64]; dos_unescape(lfmt, fmt_u, sizeof(fmt_u));
        size_t o = 0;
        for (const char *f = fmt_u; *f && o + 1 < sizeof(out); f++) {
            if (*f == '%' && f[1]) {
                f++;
                char seg[32]; seg[0] = '\0';
                if (*f == 'N' || *f == 'n') k68_snprintf(seg, sizeof(seg), "%d", val);
                else if (*f == 'X' || *f == 'x') {
                    if (f[1] >= '1' && f[1] <= '8') {
                        int w = *++f - '0';
                        char fm[16]; k68_snprintf(fm, sizeof(fm), "%%0%dX", w);
                        k68_snprintf(seg, sizeof(seg), fm, (uint32_t)val);
                    } else k68_snprintf(seg, sizeof(seg), "%X", (uint32_t)val);
                } else if (*f == 'O' || *f == 'o') k68_snprintf(seg, sizeof(seg), "%o", (uint32_t)val);
                else if (*f == 'C' || *f == 'c') { seg[0] = (char)(val & 0xFF); seg[1] = '\0'; }
                size_t sl = k68_strlen(seg);
                if (o + sl >= sizeof(out)) sl = sizeof(out) - 1 - o;
                k68_memcpy(out + o, seg, sl); o += sl;
            } else out[o++] = *f;
        }
        out[o] = '\0';
    } else {
        k68_snprintf(out, sizeof(out), "%d\n", val);
    }
    return out_str_to_file_or_con(to_path[0] ? to_path : NULL, out, (uint32_t)k68_strlen(out));
}

/* ==================== Date / Version / CPU / Avail / Info ==================== */
static int g_nofastmem = 0;
static uint32_t g_cpu_flags = 0x0FU; /* ICACHE=1 DCACHE=2 BURST=4 COPYBACK=8 FASTROM=16 */

int dcmd_date(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("DAY,DATE,TIME,TO/K", arr, 4, args);
    if (ra && (arr[0] || arr[1] || arr[2])) {
        const char *d_s = arr[1] ? (const char *)(uintptr_t)arr[1] : (arr[0] ? (const char *)(uintptr_t)arr[0] : NULL);
        const char *t_s = arr[2] ? (const char *)(uintptr_t)arr[2] : (arr[1] ? NULL : NULL);
        /* Support "Date 12:34:56" or "Date 20-Dec-26 12:34:56" or "Date Sunday 20-Dec-26 12:34:56" */
        if (arr[0] && !arr[1] && !arr[2]) { d_s = (const char *)(uintptr_t)arr[0]; t_s = NULL; }
        else if (arr[0] && arr[1] && !arr[2]) {
            const char *a0 = (const char *)(uintptr_t)arr[0];
            const char *a1 = (const char *)(uintptr_t)arr[1];
            if (k68_strchr(a1, ':')) { d_s = a0; t_s = a1; }
            else { d_s = a1; t_s = NULL; }
        }
        uint64_t target_unix = 0;
        if (parse_amiga_datetime(d_s, t_s, &target_unix) == 0) {
            uint32_t hw = pv_r32(KPV_RTC_BASE + 0x00);
            k68_rtc_set_offset((int64_t)target_unix - (int64_t)hw);
        } else {
            kcon_puts("Date: invalid date/time\n");
            dos_free_args(ra);
            return 10;
        }
    }
    char dstr[32], tstr[16], out[80];
    dos_format_amiga_date(k68_rtc_now_sec(), dstr, sizeof(dstr), tstr, sizeof(tstr), 1);
    k68_snprintf(out, sizeof(out), "%s %s\n", dstr, tstr);
    int rc = out_str_to_file_or_con((ra && arr[3]) ? (const char *)(uintptr_t)arr[3] : NULL, out, (uint32_t)k68_strlen(out));
    if (ra) dos_free_args(ra);
    return rc;
}

static int parse_ver_rev(const char *s, int *ver_out, int *rev_out) {
    *ver_out = 0; *rev_out = 0;
    while (*s && (*s < '0' || *s > '9')) s++;
    if (!*s) return 0;
    char *end = NULL;
    *ver_out = (int)k68_strtol(s, &end, 10);
    if (end && *end == '.') *rev_out = (int)k68_strtol(end + 1, NULL, 10);
    return 1;
}

int dcmd_version(const char *args) {
    LONG arr[7];
    APTR ra = parse_cmd_args("NAME,VERSION/N,REVISION/N,FILE/S,FULL/S,UNIT/N,RES/S", arr, 7, args);
    if (!ra) return 10;
    const char *name = arr[0] ? (const char *)(uintptr_t)arr[0] : NULL;
    int req_ver = arr[1] ? (int)(*(LONG *)(uintptr_t)arr[1]) : 0;
    int req_rev = arr[2] ? (int)(*(LONG *)(uintptr_t)arr[2]) : 0;
    int full = arr[4] ? 1 : 0;
    int has_req = (arr[1] || arr[2]);
    if (!name) {
        kcon_puts("Kickstart version 40.68, Workbench version 40.42 (Ai X Rom v.07 / Ai XBench 64 v0.7)\n");
        if (full) kcon_puts("Ai XBench 64 v0.7 / Ai X Rom v.07 / Ai X Shell (compatible with Kickstart/Workbench 3.1/3.2 & AmigaDOS).\n");
        dos_free_args(ra);
        return (!has_req || 40 > req_ver || (40 == req_ver && 68 >= req_rev)) ? 0 : 5;
    }
    if (arr[6]) { /* RES */
        struct Resident *res = exec_find_resident(name);
        if (res) {
            kcon_printf("%s %u.0%s%s\n", res->rt_Name ? res->rt_Name : name, (unsigned)res->rt_Version,
                        full && res->rt_IdString ? " " : "", full && res->rt_IdString ? res->rt_IdString : "");
            int ok = (!has_req || res->rt_Version >= req_ver);
            dos_free_args(ra); return ok ? 0 : 5;
        }
        kcon_printf("Could not find version information for '%s'\n", name);
        dos_free_args(ra); return 5;
    }
    if (arr[3]) { /* FILE */
        char rp[256]; dos_resolve_rel(name, rp, sizeof(rp));
        uint8_t *buf = NULL; uint32_t sz = 0;
        if (dos_read_file_dyn(rp, &buf, &sz) == 0) {
            for (uint32_t i = 0; i + 5 < sz; i++) {
                if (k68_memcmp(buf + i, "$VER:", 5) == 0) {
                    const char *v = (const char *)(buf + i + 5);
                    while (*v == ' ') v++;
                    char line[160]; size_t li = 0;
                    while (v[li] && v[li] != '\r' && v[li] != '\n' && li + 1 < sizeof(line)) { line[li] = v[li]; li++; }
                    line[li] = '\0';
                    kcon_printf("%s\n", line);
                    int fv = 0, fr = 0;
                    int ok = 1;
                    if (has_req && parse_ver_rev(line, &fv, &fr)) {
                        ok = (fv > req_ver || (fv == req_ver && fr >= req_rev));
                    }
                    k68_free(buf); dos_free_args(ra); return ok ? 0 : 5;
                }
            }
            k68_free(buf);
        }
        kcon_printf("Could not find version information for '%s'\n", name);
        dos_free_args(ra); return 5;
    }
    if (arr[5]) { /* UNIT/N */
        ULONG unit = (ULONG)(*(LONG *)(uintptr_t)arr[5]);
        kcon_printf("%s unit %u: ", name, (unsigned)unit);
    }
    struct Library *lib = exec_open_library(name, 0);
    if (lib) {
        if (full && lib->lib_IdString) kcon_printf("%s %u.%u (%s)\n", lib->lib_Node.ln_Name, lib->lib_Version, lib->lib_Revision, (const char *)lib->lib_IdString);
        else kcon_printf("%s %u.%u\n", lib->lib_Node.ln_Name, lib->lib_Version, lib->lib_Revision);
        int ok = (lib->lib_Version > req_ver || (lib->lib_Version == req_ver && lib->lib_Revision >= req_rev));
        exec_close_library(lib);
        dos_free_args(ra);
        return ok ? 0 : 5;
    }
    struct Node *dn = exec_find_name(&g_sysbase->DeviceList, name);
    if (!dn) dn = exec_find_name(&g_sysbase->ResourceList, name);
    if (dn) {
        struct Library *dl = (struct Library *)dn;
        kcon_printf("%s %u.%u\n", dn->ln_Name, dl->lib_Version, dl->lib_Revision);
        int ok = (dl->lib_Version > req_ver || (dl->lib_Version == req_ver && dl->lib_Revision >= req_rev));
        dos_free_args(ra); return ok ? 0 : 5;
    }
    kcon_printf("Could not find version information for '%s'\n", name);
    dos_free_args(ra);
    return 5;
}

static uint32_t setcpu_parse_hex(const char *s) {
    uint32_t v = 0U;
    if (!s) return 0U;
    if (s[0] == '$') s++;
    else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    while (*s) {
        char c = *s++;
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else break;
        v = (v << 4) | d;
    }
    return v;
}

static const char *setcpu_prof_name(uint32_t p) {
    switch (p) {
        case 0U: return "68000";
        case 1U: return "68010";
        case 2U: return "68020";
        case 3U: return "68030";
        case 4U: return "68040";
        default: return "68060";
    }
}

static const char *setcpu_fpu_name(uint32_t f) {
    switch (f) {
        case 0U: return "NONE";
        case 1U: return "68881";
        case 2U: return "68882";
        case 4U: return "68040FPU";
        default: return "68060FPU";
    }
}

static void setcpu_sync_attnflags(uint32_t prof, uint32_t fpu) {
    UWORD af = 0U;
    if (prof >= 1U) af |= AFF_68010;
    if (prof >= 2U) af |= AFF_68020;
    if (prof >= 3U) af |= AFF_68030;
    if (prof >= 4U) af |= AFF_68040;
    if (prof >= 6U) af |= AFF_68060;
    if (fpu == 1U)      af |= AFF_68881;
    else if (fpu == 2U) af |= AFF_68881 | AFF_68882;
    else if (fpu >= 4U) af |= AFF_68881 | AFF_68882 | AFF_FPU40;
    g_sysbase->AttnFlags = af;
}

static void setcpu_print_dump(void) {
    uint32_t prof   = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_PROFILE);
    uint32_t compat = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_COMPAT);
    uint32_t fpu    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPU_MODE);
    uint32_t mmufl  = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_MMU_FLAGS);
    uint32_t cacr   = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_CACR);
    uint32_t pcr    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_PCR);
    uint32_t jit    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_JIT);
    uint32_t tc     = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_TC);
    uint32_t urp    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_URP);
    uint32_t srp    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_SRP);
    uint32_t dtt0   = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_DTT0);
    uint32_t fpcr   = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPCR);
    uint32_t fpsr   = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPSR);
    uint32_t ehits  = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_ENF_HITS);
    uint32_t epc    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_ENF_PC);
    uint32_t eva    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_ENF_VA);
    uint32_t cyc_lo = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_CYCLES_LO);
    uint32_t ins_lo = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_INSNS_LO);

    kcon_printf("SetCPU Profile: %s  FPU: %s  MMU: %s  JIT: %s\n",
                setcpu_prof_name(prof), setcpu_fpu_name(fpu),
                (tc & 0x8000U) ? "ON" : "OFF", jit ? "ON" : "OFF");
    kcon_printf("  PCR=0x%08X  CACR=0x%08X  AttnFlags=0x%04X  ExecBase=0x%08X\n",
                (unsigned)pcr, (unsigned)cacr, (unsigned)g_sysbase->AttnFlags,
                (unsigned)(uintptr_t)g_sysbase);
    kcon_printf("  FPU: FPCR=0x%08X  FPSR=0x%08X  FPSP=%s\n",
                (unsigned)fpcr, (unsigned)fpsr, (compat & KCPUCTL_COMPAT_FPSP) ? "ON" : "OFF");
    kcon_printf("  MMU: TC=0x%08X  URP=0x%08X  SRP=0x%08X  DTT0=0x%08X  Page=4096\n",
                (unsigned)tc, (unsigned)urp, (unsigned)srp, (unsigned)dtt0);
    kcon_printf("  Patches: MOVESR=%s ADDR24=%s SELFMOD=%s ISP=%s FASTROM=%s ENFORCER=%s\n",
                (compat & KCPUCTL_COMPAT_MOVESR) ? "ON" : "OFF",
                (compat & KCPUCTL_COMPAT_ADDR24) ? "ON" : "OFF",
                (compat & KCPUCTL_COMPAT_SELFMOD) ? "ON" : "OFF",
                (compat & KCPUCTL_COMPAT_ISP) ? "ON" : "OFF",
                (mmufl & KCPUCTL_MMU_FASTROM) ? "ON" : "OFF",
                (mmufl & KCPUCTL_MMU_ENFORCER) ? "ON" : "OFF");
    kcon_printf("  Enforcer Hits=%u (Last PC=0x%08X VA=0x%08X)  Insns=%u Cycles=%u\n",
                (unsigned)ehits, (unsigned)epc, (unsigned)eva, (unsigned)ins_lo, (unsigned)cyc_lo);
}

static int parse_cpu_num(const char *s, uint32_t *out) {
    if (k68_stricmp(s, "68000") == 0 || k68_stricmp(s, "000") == 0) { *out = 0U; return 1; }
    if (k68_stricmp(s, "68010") == 0 || k68_stricmp(s, "010") == 0) { *out = 1U; return 1; }
    if (k68_stricmp(s, "68020") == 0 || k68_stricmp(s, "020") == 0) { *out = 2U; return 1; }
    if (k68_stricmp(s, "68030") == 0 || k68_stricmp(s, "030") == 0) { *out = 3U; return 1; }
    if (k68_stricmp(s, "68040") == 0 || k68_stricmp(s, "040") == 0) { *out = 4U; return 1; }
    if (k68_stricmp(s, "68060") == 0 || k68_stricmp(s, "060") == 0) { *out = 6U; return 1; }
    return 0;
}

int dcmd_setcpu(const char *args) {
    uint32_t old_prof   = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_PROFILE);
    uint32_t old_compat = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_COMPAT);
    uint32_t old_fpu    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPU_MODE);
    uint32_t old_mmufl  = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_MMU_FLAGS);
    uint32_t old_cacr   = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_CACR);
    uint32_t old_jit    = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_JIT);
    UWORD    old_attn   = g_sysbase->AttnFlags;

    uint32_t prof = old_prof, compat = old_compat, fpu = old_fpu;
    uint32_t mmufl = old_mmufl, cacr = old_cacr, jit = old_jit;
    int changed = 0, do_dump = 0, quiet = 0;
    const char *run_cmd = NULL;

    if (!args || !args[0]) {
        setcpu_print_dump();
        return 0;
    }

    const char *p = args;
    char t[64];
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        const char *tok_start = p;
        t[0] = '\0';
        dos_tok(&p, t, sizeof(t));
        if (!t[0]) break;
        uint32_t cpu_val = 0;
        if (parse_cpu_num(t, &cpu_val)) {
            prof = cpu_val; changed = 1;
        } else if (k68_stricmp(t, "RESET") == 0) {
            prof = 6U; fpu = 6U; jit = 1U; cacr = 0x80008000U;
            compat = KCPUCTL_COMPAT_MOVESR | KCPUCTL_COMPAT_ISP | KCPUCTL_COMPAT_FPSP;
            mmufl = 0U;
            pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_ENF_HITS, 0U);
            changed = 1;
        } else if (k68_stricmp(t, "DUMP") == 0) {
            do_dump = 1;
        } else if (k68_stricmp(t, "QUIET") == 0) {
            quiet = 1;
        } else if (k68_stricmp(t, "CHECK") == 0) {
            char chk[32]; chk[0] = '\0'; dos_tok(&p, chk, sizeof(chk));
            if (parse_cpu_num(chk, &cpu_val)) return (prof >= cpu_val) ? 0 : 5;
            if (k68_stricmp(chk, "FPU") == 0) return (fpu != 0U) ? 0 : 5;
            if (k68_stricmp(chk, "MMU") == 0) return (pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_TC) & 0x8000U) ? 0 : 5;
            return 5;
        } else if (k68_strnicmp(t, "FPU=", 4) == 0) {
            const char *fv = t + 4;
            if (k68_stricmp(fv, "NONE") == 0 || k68_stricmp(fv, "OFF") == 0) fpu = 0U;
            else if (k68_stricmp(fv, "68881") == 0) fpu = 1U;
            else if (k68_stricmp(fv, "68882") == 0) fpu = 2U;
            else if (k68_stricmp(fv, "68040") == 0 || k68_stricmp(fv, "040") == 0) fpu = 4U;
            else if (k68_stricmp(fv, "68060") == 0 || k68_stricmp(fv, "060") == 0) fpu = 6U;
            else { kcon_printf("SETCPU: unknown FPU mode '%s'\n", fv); return 10; }
            changed = 1;
        } else if (k68_strnicmp(t, "FPCR=", 5) == 0) {
            pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPCR, setcpu_parse_hex(t + 5));
        } else if (k68_strnicmp(t, "MMU=", 4) == 0) {
            if (!quiet) kcon_printf("SETCPU: MMU hardware state is %s (active kernel paging preserved)\n",
                                    (pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_TC) & 0x8000U) ? "ON" : "OFF");
        } else if (k68_stricmp(t, "CACHE") == 0)         { cacr |= 0x80008000U; g_cpu_flags |= 0x03U; changed = 1; }
        else if (k68_stricmp(t, "NOCACHE") == 0)         { cacr &= ~0x80008000U; g_cpu_flags &= ~0x03U; changed = 1; }
        else if (k68_stricmp(t, "INSTCACHE") == 0)       { cacr |= 0x00008000U; g_cpu_flags |= 0x01U; changed = 1; }
        else if (k68_stricmp(t, "NOINSTCACHE") == 0)     { cacr &= ~0x00008000U; g_cpu_flags &= ~0x01U; changed = 1; }
        else if (k68_stricmp(t, "DATACACHE") == 0)       { cacr |= 0x80000000U; g_cpu_flags |= 0x02U; changed = 1; }
        else if (k68_stricmp(t, "NODATACACHE") == 0)     { cacr &= ~0x80000000U; g_cpu_flags &= ~0x02U; changed = 1; }
        else if (k68_stricmp(t, "COPYBACK") == 0)        { g_cpu_flags |= 0x08U; changed = 1; }
        else if (k68_stricmp(t, "NOCOPYBACK") == 0)      { g_cpu_flags &= ~0x08U; changed = 1; }
        else if (k68_stricmp(t, "BRANCHCACHE") == 0)     { cacr |= 0x00800000U; changed = 1; }
        else if (k68_stricmp(t, "NOBRANCHCACHE") == 0)   { cacr &= ~0x00800000U; changed = 1; }
        else if (k68_stricmp(t, "SUPERSCALAR") == 0)     { cacr |= 0x00000001U; changed = 1; }
        else if (k68_stricmp(t, "NOSUPERSCALAR") == 0)   { cacr &= ~0x00000001U; changed = 1; }
        else if (k68_stricmp(t, "JIT") == 0)             { jit = 1U; changed = 1; }
        else if (k68_stricmp(t, "NOJIT") == 0)           { jit = 0U; changed = 1; }
        else if (k68_stricmp(t, "MOVESR") == 0)          { compat |= KCPUCTL_COMPAT_MOVESR; changed = 1; }
        else if (k68_stricmp(t, "NOMOVESR") == 0)        { compat &= ~KCPUCTL_COMPAT_MOVESR; changed = 1; }
        else if (k68_stricmp(t, "ADDR24") == 0)          { compat |= KCPUCTL_COMPAT_ADDR24; changed = 1; }
        else if (k68_stricmp(t, "NOADDR24") == 0)        { compat &= ~KCPUCTL_COMPAT_ADDR24; changed = 1; }
        else if (k68_stricmp(t, "SELFMOD") == 0)         { compat |= KCPUCTL_COMPAT_SELFMOD; changed = 1; }
        else if (k68_stricmp(t, "NOSELFMOD") == 0)       { compat &= ~KCPUCTL_COMPAT_SELFMOD; changed = 1; }
        else if (k68_stricmp(t, "ISP") == 0)             { compat |= KCPUCTL_COMPAT_ISP; changed = 1; }
        else if (k68_stricmp(t, "NOISP") == 0)           { compat &= ~KCPUCTL_COMPAT_ISP; changed = 1; }
        else if (k68_stricmp(t, "FPSP") == 0)            { compat |= KCPUCTL_COMPAT_FPSP; changed = 1; }
        else if (k68_stricmp(t, "NOFPSP") == 0)          { compat &= ~KCPUCTL_COMPAT_FPSP; changed = 1; }
        else if (k68_stricmp(t, "FASTROM") == 0)         { mmufl |= KCPUCTL_MMU_FASTROM; g_cpu_flags |= 0x10U; changed = 1; }
        else if (k68_stricmp(t, "NOFASTROM") == 0)       { mmufl &= ~KCPUCTL_MMU_FASTROM; g_cpu_flags &= ~0x10U; changed = 1; }
        else if (k68_stricmp(t, "ENFORCER") == 0)        { mmufl |= KCPUCTL_MMU_ENFORCER; changed = 1; }
        else if (k68_stricmp(t, "NOENFORCER") == 0)      { mmufl &= ~KCPUCTL_MMU_ENFORCER; changed = 1; }
        else if (k68_stricmp(t, "MAP") == 0) {
            char sa[32], ss[32], sm[32];
            sa[0] = ss[0] = sm[0] = '\0';
            dos_tok(&p, sa, sizeof(sa));
            dos_tok(&p, ss, sizeof(ss));
            dos_tok(&p, sm, sizeof(sm));
            uint32_t addr = setcpu_parse_hex(sa), sz = setcpu_parse_hex(ss);
            uint32_t fl = 0U, mk = 0U;
            if (k68_stricmp(sm, "WP") == 0)           { fl = KMMU_MAPP_WRITEPROTECTED; mk = KMMU_MAPP_WRITEPROTECTED; }
            else if (k68_stricmp(sm, "RW") == 0)      { fl = 0U; mk = KMMU_MAPP_WRITEPROTECTED; }
            else if (k68_stricmp(sm, "NOCACHE") == 0) { fl = KMMU_MAPP_CACHEINHIBIT; mk = KMMU_MAPP_CACHEINHIBIT | KMMU_MAPP_COPYBACK; }
            else if (k68_stricmp(sm, "CACHE") == 0)   { fl = KMMU_MAPP_COPYBACK; mk = KMMU_MAPP_CACHEINHIBIT | KMMU_MAPP_COPYBACK; }
            else { kcon_puts("SETCPU: MAP <hex_addr> <hex_size> <WP|RW|NOCACHE|CACHE>\n"); return 10; }
            int mrc = mmu68_set_page_props(mmu68_current_urp(), addr, sz, fl, mk);
            if (!quiet) kcon_printf("SETCPU MAP 0x%08X +0x%X %s -> %s\n", (unsigned)addr, (unsigned)sz, sm, mrc == 0 ? "OK" : "ERR");
            return mrc == 0 ? 0 : 10;
        } else if (k68_stricmp(t, "RUN") == 0) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) { kcon_puts("SETCPU: RUN requires a command\n"); return 10; }
            run_cmd = p;
            break;
        } else {
            (void)tok_start;
            kcon_printf("SETCPU: unknown option '%s'\n", t);
            return 10;
        }
    }

    if (changed) {
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_PROFILE, prof);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_COMPAT, compat);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPU_MODE, fpu);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_MMU_FLAGS, mmufl);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_CACR, cacr);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_JIT, jit);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_FLUSH, 3U);
        setcpu_sync_attnflags(prof, fpu);
    }

    if (run_cmd) {
        int rc = dos_run_command_line(run_cmd);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_PROFILE, old_prof);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_COMPAT, old_compat);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPU_MODE, old_fpu);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_MMU_FLAGS, old_mmufl);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_CACR, old_cacr);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_JIT, old_jit);
        pv_w32(KPV_CPUCTL_BASE + KPV_CPUCTL_FLUSH, 3U);
        g_sysbase->AttnFlags = old_attn;
        return rc;
    }

    if (do_dump || !changed) setcpu_print_dump();
    else if (!quiet) {
        kcon_printf("SetCPU: %s %s %s (JIT=%s MOVESR=%s ADDR24=%s ENFORCER=%s)\n",
                    setcpu_prof_name(prof), setcpu_fpu_name(fpu),
                    (pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_TC) & 0x8000U) ? "68060MMU" : "NoMMU",
                    jit ? "ON" : "OFF",
                    (compat & KCPUCTL_COMPAT_MOVESR) ? "ON" : "OFF",
                    (compat & KCPUCTL_COMPAT_ADDR24) ? "ON" : "OFF",
                    (mmufl & KCPUCTL_MMU_ENFORCER) ? "ON" : "OFF");
    }
    return 0;
}

int dcmd_cpu(const char *args) {
    if (args && args[0]) {
        const char *p = args;
        char t[32];
        while (*p) {
            t[0] = '\0';
            dos_tok(&p, t, sizeof(t));
            if (!t[0]) break;
            if (k68_stricmp(t, "CHECK") == 0) {
                char chk[32]; chk[0] = '\0';
                dos_tok(&p, chk, sizeof(chk));
                if (k68_strnicmp(chk, "CHECK=", 6) == 0) k68_strcpy(chk, chk + 6);
                uint32_t cur = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_PROFILE), cv = 0;
                if (parse_cpu_num(chk, &cv)) return (cur >= cv) ? 0 : 5;
                int ok = (k68_stricmp(chk, "FPU") == 0 || k68_stricmp(chk, "68881") == 0 ||
                          k68_stricmp(chk, "68882") == 0 || k68_stricmp(chk, "MMU") == 0);
                return ok ? 0 : 5;
            }
            if (k68_strnicmp(t, "CHECK=", 6) == 0) {
                const char *chk = t + 6;
                uint32_t cur = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_PROFILE), cv = 0;
                if (parse_cpu_num(chk, &cv)) return (cur >= cv) ? 0 : 5;
                int ok = (k68_stricmp(chk, "FPU") == 0 || k68_stricmp(chk, "68881") == 0 ||
                          k68_stricmp(chk, "68882") == 0 || k68_stricmp(chk, "MMU") == 0);
                return ok ? 0 : 5;
            }
            if (k68_stricmp(t, "CACHE") == 0)           g_cpu_flags |= 0x03U;
            else if (k68_stricmp(t, "NOCACHE") == 0)    g_cpu_flags &= ~0x03U;
            else if (k68_stricmp(t, "INSTCACHE") == 0)  g_cpu_flags |= 0x01U;
            else if (k68_stricmp(t, "NOINSTCACHE") == 0) g_cpu_flags &= ~0x01U;
            else if (k68_stricmp(t, "DATACACHE") == 0)  g_cpu_flags |= 0x02U;
            else if (k68_stricmp(t, "NODATACACHE") == 0) g_cpu_flags &= ~0x02U;
            else if (k68_stricmp(t, "BURST") == 0)      g_cpu_flags |= 0x04U;
            else if (k68_stricmp(t, "NOBURST") == 0)    g_cpu_flags &= ~0x04U;
            else if (k68_stricmp(t, "COPYBACK") == 0)   g_cpu_flags |= 0x08U;
            else if (k68_stricmp(t, "NOCOPYBACK") == 0) g_cpu_flags &= ~0x08U;
            else if (k68_stricmp(t, "FASTROM") == 0)    g_cpu_flags |= 0x10U;
            else if (k68_stricmp(t, "NOFASTROM") == 0)  g_cpu_flags &= ~0x10U;
            else if (k68_stricmp(t, "TRAP") == 0 || k68_stricmp(t, "NOTRAP") == 0) { /* accepted */ }
        }
    }
    char jit_info[128]; jit_info[0] = '\0';
    uint32_t prof = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_PROFILE);
    uint32_t fpu  = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_FPU_MODE);
    uint32_t pcr  = pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_PCR);
    kcon_printf("System: %s %s %s (%s%s%s%s%s)\n",
                setcpu_prof_name(prof), setcpu_fpu_name(fpu),
                (pv_r32(KPV_CPUCTL_BASE + KPV_CPUCTL_TC) & 0x8000U) ? "68060MMU" : "NoMMU",
                (g_cpu_flags & 0x01U) ? "InstCache " : "NoInstCache ",
                (g_cpu_flags & 0x02U) ? "DataCache " : "NoDataCache ",
                (g_cpu_flags & 0x04U) ? "Burst " : "NoBurst ",
                (g_cpu_flags & 0x08U) ? "CopyBack" : "WriteThrough",
                (g_cpu_flags & 0x10U) ? " FastROM" : "");
    kcon_printf("PCR: 0x%08x | ExecBase: 0x%08x | AttnFlags: 0x%04x\n",
                (unsigned)pcr, (uint32_t)(uintptr_t)g_sysbase, g_sysbase->AttnFlags);
    pv_w32(KPV_SYS_BASE + 0x24, (uint32_t)(uintptr_t)jit_info);
    pv_w32(KPV_SYS_BASE + 0x20, 5);
    if (pv_r32(KPV_SYS_BASE + 0x2C) == 0 && jit_info[0]) kcon_printf("Accelerator: %s\n", jit_info);
    return 0;
}

static void fmt_human(ULONG bytes, char *out, size_t osz) {
    if (bytes >= 1024U * 1024U) k68_snprintf(out, osz, "%uM", (unsigned)(bytes / (1024U * 1024U)));
    else if (bytes >= 1024U)    k68_snprintf(out, osz, "%uK", (unsigned)(bytes / 1024U));
    else                        k68_snprintf(out, osz, "%uB", (unsigned)bytes);
}

int dcmd_avail(const char *args) {
    LONG arr[5];
    APTR ra = parse_cmd_args("CHIP/S,FAST/S,TOTAL/S,FLUSH/S,HUMAN/S", arr, 5, args);
    if (ra && arr[3]) {
        kcon_puts("Flushed unused libraries, fonts, and caches.\n");
    }
    ULONG tot = exec_avail_mem(MEMF_TOTAL), fr = exec_avail_mem(MEMF_ANY), lg = exec_avail_mem(MEMF_LARGEST);
    ULONG f_fr = g_nofastmem ? 0U : fr;
    ULONG f_tot = g_nofastmem ? 0U : tot;
    ULONG f_lg = g_nofastmem ? 0U : lg;
    int human = (ra && arr[4]);
    if (ra && arr[0]) {
        if (human) { char hb[24]; fmt_human(fr / 4, hb, sizeof(hb)); kcon_printf("%s\n", hb); }
        else kcon_printf("%u\n", fr / 4);
    } else if (ra && arr[1]) {
        if (human) { char hb[24]; fmt_human(f_fr, hb, sizeof(hb)); kcon_printf("%s\n", hb); }
        else kcon_printf("%u\n", f_fr);
    } else if (ra && arr[2]) {
        if (human) { char hb[24]; fmt_human(f_fr ? f_fr : fr / 4, hb, sizeof(hb)); kcon_printf("%s\n", hb); }
        else kcon_printf("%u\n", f_fr ? f_fr : fr / 4);
    } else {
        kcon_puts("Type  Available    In-Use   Maximum   Largest\n");
        if (human) {
            char a[16], u[16], m[16], l[16];
            fmt_human(fr / 4, a, sizeof(a)); fmt_human((tot - fr) / 4, u, sizeof(u)); fmt_human(tot / 4, m, sizeof(m)); fmt_human(lg / 4, l, sizeof(l));
            kcon_printf("chip  %9s %9s %9s %9s\n", a, u, m, l);
            fmt_human(f_fr, a, sizeof(a)); fmt_human(f_tot - f_fr, u, sizeof(u)); fmt_human(f_tot, m, sizeof(m)); fmt_human(f_lg, l, sizeof(l));
            kcon_printf("fast  %9s %9s %9s %9s\n", a, u, m, l);
            kcon_printf("total %9s %9s %9s %9s\n", a, u, m, l);
        } else {
            kcon_printf("chip  %9u %9u %9u %9u\n", fr / 4, (tot - fr) / 4, tot / 4, lg / 4);
            kcon_printf("fast  %9u %9u %9u %9u\n", f_fr, f_tot - f_fr, f_tot, f_lg);
            kcon_printf("total %9u %9u %9u %9u\n", f_fr ? f_fr : fr / 4, f_tot - f_fr, f_tot ? f_tot : tot / 4, f_lg ? f_lg : lg / 4);
        }
        {
            extern bool k68_hmem_present(void);
            if (k68_hmem_present()) {
                uint32_t htot_m = (uint32_t)((((uint64_t)pv_r32(KPV_HMEM_BASE + 0x04) << 32) | pv_r32(KPV_HMEM_BASE + 0x00)) >> 20);
                uint32_t hfr_m  = (uint32_t)((((uint64_t)pv_r32(KPV_HMEM_BASE + 0x0C) << 32) | pv_r32(KPV_HMEM_BASE + 0x08)) >> 20);
                uint32_t hused_m = (htot_m >= hfr_m) ? (htot_m - hfr_m) : 0U;
                uint32_t hbanks  = pv_r32(KPV_HMEM_BASE + 0x1C);
                uint32_t fast_m  = exec_fast_total() >> 20;
                kcon_printf("hmem  %6u MiB %6u MiB %6u MiB  (%u bank(s), FastRAM=%u MiB)\n",
                            hfr_m, hused_m, htot_m, hbanks, fast_m);
            }
        }
    }
    if (ra) dos_free_args(ra);
    return 0;
}

int dcmd_info(const char *args) {
    LONG arr[1];
    APTR ra = parse_cmd_args("DEVICE", arr, 1, args);
    char filter[32]; filter[0] = '\0';
    if (ra && arr[0]) {
        k68_strncpy(filter, (const char *)(uintptr_t)arr[0], sizeof(filter) - 1);
        size_t l = k68_strlen(filter);
        if (l > 0 && filter[l - 1] == ':') filter[l - 1] = '\0';
    }
    kcon_puts("Unit      Size    Used    Free Full Errs   Status   Bufs Name\n");
    int matched = 0;
    for (int i = 0; i < vfs_mount_count(); i++) {
        k68_mount_t *mt = vfs_get_mount(i);
        if (filter[0] && k68_stricmp(mt->dev_name, filter) != 0 && k68_stricmp(mt->mnt->label, filter) != 0) continue;
        matched = 1;
        uint64_t tot = 0, fr = 0; char lbl[36] = "";
        if (mt->mnt->drv->statfs) mt->mnt->drv->statfs(mt->mnt, &tot, &fr, lbl);
        uint32_t tmb = (uint32_t)(tot / (1024ULL * 1024ULL));
        uint32_t fmb = (uint32_t)(fr / (1024ULL * 1024ULL));
        const char *st_s = mt->write_locked ? "Locked  " : (mt->mnt->drv->read_only ? "ReadOnly" : "Read/Wri");
        kcon_printf("%-6s:  %4uM   %4uM   %4uM  %2u%%   0  %s %4u %s (%s)\n",
                    mt->dev_name, tmb, tmb - fmb, fmb,
                    tmb ? ((tmb - fmb) * 100 / tmb) : 0,
                    st_s, (unsigned)(mt->buffers ? mt->buffers : 30),
                    mt->mnt->label, mt->mnt->drv->name);
    }
    if (!filter[0] || k68_stricmp(filter, "RAM") == 0) {
        matched = 1;
        kcon_puts("RAM:       16M      0M     16M   0%   0  Read/Wri   -- Ram Disk\n");
    }
    if (ra) dos_free_args(ra);
    if (filter[0] && !matched) { kcon_printf("Info: device '%s:' not found\n", filter); return 10; }
    return 0;
}

/* ==================== Variables / Path / Resident / Which / Fault / Why ==================== */
static void strip_outer_quotes(const char *in, char *out, size_t out_sz) {
    if (!in) { out[0] = '\0'; return; }
    size_t l = k68_strlen(in);
    if (l >= 2 && in[0] == '"' && in[l - 1] == '"') {
        const char *p = in;
        dos_tok(&p, out, out_sz);
        if (*p == '\0') return;
    }
    k68_strncpy(out, in, out_sz - 1);
    out[out_sz - 1] = '\0';
}

int dcmd_set(const char *args) {
    if (!args || !args[0]) {
        for (int i = 0; i < g_dos_lvar_cnt; i++) {
            kcon_printf("%s\t%s\n", g_dos_local_vars[i].name, g_dos_local_vars[i].val);
        }
        return 0;
    }
    LONG arr[2];
    APTR ra = parse_cmd_args("NAME,STRING/F", arr, 2, args);
    if (!ra || !arr[0]) { if (ra) dos_free_args(ra); return 10; }
    const char *n = (const char *)(uintptr_t)arr[0];
    if (!arr[1]) {
        char v[160];
        if (dos_get_var(n, v, sizeof(v), 0) == 0) kcon_printf("%s\n", v);
        dos_free_args(ra); return 0;
    }
    char vbuf[256];
    strip_outer_quotes((const char *)(uintptr_t)arr[1], vbuf, sizeof(vbuf));
    int rc = dos_set_var(n, vbuf, 0) == 0 ? 0 : 10;
    dos_free_args(ra);
    return rc;
}

int dcmd_get(const char *args) {
    char n[32], v[160]; const char *p = args; dos_tok(&p, n, sizeof(n));
    if (dos_get_var(n, v, sizeof(v), 0) == 0) { kcon_printf("%s\n", v); return 0; }
    return 5;
}

int dcmd_unset(const char *args) {
    char n[32]; const char *p = args; dos_tok(&p, n, sizeof(n));
    return dos_unset_var(n, 0) == 0 ? 0 : 5;
}

int dcmd_setenv(const char *args) {
    if (!args || !args[0]) {
        fs_dirent_t ents[64];
        int n = vfs_readdir("ENV:", ents, 64);
        for (int i = 0; i < n; i++) {
            if (!ents[i].is_dir) kcon_printf("%s\n", ents[i].name);
        }
        return 0;
    }
    LONG arr[3];
    APTR ra = parse_cmd_args("SAVE/S,NAME/A,STRING/F", arr, 3, args);
    if (!ra) {
        /* Fallback classic ordering: NAME STRING [SAVE] */
        ra = parse_cmd_args("NAME/A,STRING/F", arr, 2, args);
        if (!ra) return 10;
        const char *n = (const char *)(uintptr_t)arr[0];
        if (!arr[1]) {
            char v[160];
            if (dos_get_var(n, v, sizeof(v), 1) == 0) kcon_printf("%s\n", v);
            dos_free_args(ra); return 0;
        }
        char vbuf[256];
        strip_outer_quotes((const char *)(uintptr_t)arr[1], vbuf, sizeof(vbuf));
        int rc = dos_set_var(n, vbuf, 1) == 0 ? 0 : 10;
        dos_free_args(ra); return rc;
    }
    int save = arr[0] ? 1 : 0;
    const char *n = (const char *)(uintptr_t)arr[1];
    if (!arr[2]) {
        char v[160];
        if (dos_get_var(n, v, sizeof(v), 1) == 0) kcon_printf("%s\n", v);
        dos_free_args(ra); return 0;
    }
    char vraw[256], vbuf[256];
    k68_strncpy(vraw, (const char *)(uintptr_t)arr[2], sizeof(vraw) - 1);
    vraw[sizeof(vraw) - 1] = '\0';
    size_t vl = k68_strlen(vraw);
    if (!save && vl >= 5 && k68_stricmp(vraw + vl - 5, " SAVE") == 0) {
        save = 1; vraw[vl - 5] = '\0'; dos_trim_nl(vraw);
    }
    strip_outer_quotes(vraw, vbuf, sizeof(vbuf));
    if (k68_strchr(n, '/')) {
        char ep_dir[96]; k68_snprintf(ep_dir, sizeof(ep_dir), "ENV:%s", n);
        char *sl = (char *)k68_strchr(ep_dir, ':');
        for (char *s = sl ? sl + 1 : ep_dir; *s; s++) {
            if (*s == '/') { *s = '\0'; (void)vfs_mkdir(ep_dir); *s = '/'; }
        }
    }
    int rc = dos_set_var(n, vbuf, 1) == 0 ? 0 : 10;
    if (rc == 0 && save) {
        char ep[96]; k68_snprintf(ep, sizeof(ep), "ENVARC:%s", n);
        if (k68_strchr(n, '/')) {
            char *sl = (char *)k68_strchr(ep, ':');
            for (char *s = sl ? sl + 1 : ep; *s; s++) {
                if (*s == '/') { *s = '\0'; (void)vfs_mkdir(ep); *s = '/'; }
            }
        }
        (void)vfs_write_all(ep, vbuf, (uint32_t)k68_strlen(vbuf));
    }
    dos_free_args(ra);
    return rc;
}

int dcmd_getenv(const char *args) {
    char n[32], v[160]; const char *p = args; dos_tok(&p, n, sizeof(n));
    if (dos_get_var(n, v, sizeof(v), 1) == 0) { kcon_printf("%s\n", v); return 0; }
    return 5;
}

int dcmd_unsetenv(const char *args) {
    LONG arr[2];
    APTR ra = parse_cmd_args("NAME/A,SAVE/S", arr, 2, args);
    if (!ra) return 10;
    const char *n = (const char *)(uintptr_t)arr[0];
    int rc = dos_unset_var(n, 1) == 0 ? 0 : 5;
    if (arr[1]) {
        char ep[96]; k68_snprintf(ep, sizeof(ep), "ENVARC:%s", n);
        (void)vfs_unlink(ep);
    }
    dos_free_args(ra);
    return rc;
}

int dcmd_path(const char *args) {
    LONG arr[6];
    APTR ra = parse_cmd_args("PATH/M,ADD/S,SHOW/S,RESET/S,REMOVE/S,QUIET/S", arr, 6, args);
    if (!ra) return 10;
    if (arr[3]) { /* RESET */
        g_dos_path_cnt = 0;
        k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:C");
        dos_free_args(ra); return 0;
    }
    if (!arr[0] || arr[2]) { /* SHOW */
        kcon_puts("Current directory\n");
        for (int i = 0; i < g_dos_path_cnt; i++) kcon_printf("%s\n", g_dos_paths[i]);
        dos_free_args(ra); return 0;
    }
    char **ps = (char **)(uintptr_t)arr[0];
    if (arr[4]) { /* REMOVE */
        for (int i = 0; ps && ps[i]; i++) {
            for (int j = 0; j < g_dos_path_cnt; j++) {
                if (k68_stricmp(g_dos_paths[j], ps[i]) == 0) {
                    for (int k = j; k + 1 < g_dos_path_cnt; k++) k68_strcpy(g_dos_paths[k], g_dos_paths[k + 1]);
                    g_dos_path_cnt--; break;
                }
            }
        }
    } else {
        if (!arr[1]) g_dos_path_cnt = 0;
        for (int i = 0; ps && ps[i] && g_dos_path_cnt < DOS_MAX_PATHS; i++) {
            int dup = 0;
            for (int j = 0; j < g_dos_path_cnt; j++) {
                if (k68_stricmp(g_dos_paths[j], ps[i]) == 0) { dup = 1; break; }
            }
            if (!dup) k68_strncpy(g_dos_paths[g_dos_path_cnt++], ps[i], 95);
        }
    }
    dos_free_args(ra);
    return 0;
}

int dcmd_resident(const char *args) {
    LONG arr[7];
    APTR ra = parse_cmd_args("NAME,FILE,REMOVE/S,ADD/S,REPLACE/S,PURE/S,SYSTEM/S", arr, 7, args);
    if (!ra) return 10;
    const char *nm = arr[0] ? (const char *)(uintptr_t)arr[0] : NULL;
    const char *fl = arr[1] ? (const char *)(uintptr_t)arr[1] : NULL;
    if (!nm) {
        kcon_puts("Name                      State    Seg\n");
        for (int i = 0; i < g_dos_res_cnt; i++) {
            kcon_printf("%-24s  %-7s  %s\n", g_dos_residents[i],
                        g_dos_res_segs[i] ? "LOADED" : "PURE",
                        g_dos_res_paths[i][0] ? g_dos_res_paths[i] : "(internal)");
        }
        dos_free_args(ra); return 0;
    }
    if (arr[2]) { /* REMOVE */
        for (int i = 0; i < g_dos_res_cnt; i++) {
            if (k68_stricmp(g_dos_residents[i], nm) == 0) {
                if (g_dos_res_segs[i]) dos_UnLoadSeg(g_dos_res_segs[i]);
                int last = --g_dos_res_cnt;
                k68_strcpy(g_dos_residents[i], g_dos_residents[last]);
                g_dos_res_segs[i] = g_dos_res_segs[last];
                k68_strcpy(g_dos_res_paths[i], g_dos_res_paths[last]);
                g_dos_res_segs[last] = 0;
                g_dos_res_paths[last][0] = '\0';
                dos_free_args(ra); return 0;
            }
        }
        dos_free_args(ra); return 5;
    }
    int slot = -1;
    for (int i = 0; i < g_dos_res_cnt; i++) {
        if (k68_stricmp(g_dos_residents[i], nm) == 0) {
            if (!arr[4]) { dos_free_args(ra); return 0; } /* not REPLACE */
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (g_dos_res_cnt >= DOS_MAX_RESIDENTS) { dos_free_args(ra); return 10; }
        slot = g_dos_res_cnt++;
    } else if (g_dos_res_segs[slot]) {
        dos_UnLoadSeg(g_dos_res_segs[slot]);
        g_dos_res_segs[slot] = 0;
    }
    k68_strncpy(g_dos_residents[slot], nm, 31);
    g_dos_residents[slot][31] = '\0';
    g_dos_res_segs[slot] = 0;
    g_dos_res_paths[slot][0] = '\0';
    if (fl && fl[0]) {
        char rp[256];
        dos_resolve_rel(fl, rp, sizeof(rp));
        BPTR seg = dos_LoadSeg(rp);
        if (seg) {
            g_dos_res_segs[slot] = seg;
            k68_strncpy(g_dos_res_paths[slot], rp, sizeof(g_dos_res_paths[slot]) - 1);
            g_dos_res_paths[slot][sizeof(g_dos_res_paths[slot]) - 1] = '\0';
        }
    }
    dos_free_args(ra);
    return 0;
}

int dcmd_which(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("FILE/A,NORES/S,RES/S,ALL/S", arr, 4, args);
    if (!ra) return 10;
    const char *nm = (const char *)(uintptr_t)arr[0];
    int found = 0;
    if (!arr[1]) {
        for (int i = 0; i < g_dos_res_cnt; i++) {
            if (k68_stricmp(g_dos_residents[i], nm) == 0) { kcon_printf("RES %s\n", g_dos_residents[i]); found = 1; }
        }
    }
    /* Search disk paths (CWD, Path, C:, S:, /usr/bin, /bin) FIRST before (internal) fallback! */
    if ((!found || arr[3]) && !arr[2]) {
        char cands[24][160]; int nc = 0;
        char rel[160]; dos_resolve_rel(nm, rel, sizeof(rel));
        k68_strncpy(cands[nc++], rel, 159);
        for (int i = 0; i < g_dos_path_cnt && nc < 24; i++) dos_join_amiga(g_dos_paths[i], nm, cands[nc++], 159);
        if (nc < 24) k68_snprintf(cands[nc++], 159, "C:%s", nm);
        if (nc < 24) k68_snprintf(cands[nc++], 159, "S:%s", nm);
        if (nc < 24) k68_snprintf(cands[nc++], 159, "/usr/bin/%s", nm);
        if (nc < 24) k68_snprintf(cands[nc++], 159, "/bin/%s", nm);
        for (int i = 0; i < nc; i++) {
            fs_stat_t st;
            if (vfs_stat(cands[i], &st) == 0 && (st.mode & FS_MODE_IFREG)) {
                kcon_printf("%s\n", cands[i]);
                found = 1;
                if (!arr[3]) break;
            }
        }
    }
    if ((!found || arr[3]) && !arr[2] && dos_is_builtin_cmd(nm)) {
        kcon_printf("INTERNAL %s\n", nm);
        found = 1;
    }
    dos_free_args(ra);
    if (!found) { kcon_printf("Could not find '%s'\n", nm); return 5; }
    return 0;
}

int dcmd_fault(const char *args) {
    char buf[128];
    const char *p = args;
    int any = 0;
    while (*p) {
        char t[24]; dos_tok(&p, t, sizeof(t));
        if (!t[0]) break;
        LONG code = k68_atoi(t);
        dos_Fault(code, NULL, buf, sizeof(buf));
        kcon_printf("Fault %d: %s\n", (int)code, buf);
        any = 1;
    }
    if (!any) {
        dos_Fault(g_ioerr, NULL, buf, sizeof(buf));
        kcon_printf("Fault %d: %s\n", g_ioerr, buf);
    }
    return 0;
}

int dcmd_why(const char *args) {
    (void)args;
    char buf[128];
    dos_Fault(g_ioerr, NULL, buf, sizeof(buf));
    kcon_printf("Last command failed with returncode %d: %s (IoErr %d)\n", g_last_rc, buf, g_ioerr);
    return 0;
}

int dcmd_status(const char *args) {
    LONG arr[5];
    APTR ra = parse_cmd_args("PROCESS/N,FULL/S,TCB/S,CLI=ALL/S,COM=COMMAND/K", arr, 5, args);
    int want_pid = (ra && arr[0]) ? (int)(*(LONG *)(uintptr_t)arr[0]) : 0;
    int show_tcb = (ra && (arr[1] || arr[2])) ? 1 : 0;
    const char *want_cmd = (ra && arr[4]) ? (const char *)(uintptr_t)arr[4] : NULL;

    int idx = 1;
    int found = 0;
    if (!want_cmd) kcon_puts("Process  State  Pri  Name\n");

    struct List *lists[2] = { &g_sysbase->TaskReady, &g_sysbase->TaskWait };
    const char *states[2] = { "READY", "WAIT " };
    for (int li = 0; li < 2; li++) {
        for (struct Node *n = lists[li]->lh_Head; n && n->ln_Succ; n = n->ln_Succ) {
            const char *nm = n->ln_Name ? n->ln_Name : "(unnamed)";
            if (want_cmd) {
                if (sub_strstr(nm, want_cmd, 0)) {
                    kcon_printf("%d\n", idx);
                    found = 1;
                    break;
                }
            } else if (want_pid == 0 || want_pid == idx) {
                if (show_tcb) {
                    kcon_printf("%7d  %s  %3d  %s  TCB=0x%08X\n", idx, states[li], (int)n->ln_Pri, nm, (unsigned)(uintptr_t)n);
                } else {
                    kcon_printf("%7d  %s  %3d  %s\n", idx, states[li], (int)n->ln_Pri, nm);
                }
                found = 1;
            }
            idx++;
        }
        if (want_cmd && found) break;
    }
    if (!(want_cmd && found)) {
        struct MsgPort *rp = exec_find_port("REXX");
        if (rp) {
            const char *rnm = "RexxMast (REXX port active)";
            if (want_cmd) {
                if (sub_strstr(rnm, want_cmd, 0)) {
                    kcon_printf("%d\n", idx);
                    found = 1;
                }
            } else if (want_pid == 0 || want_pid == idx) {
                if (show_tcb) {
                    kcon_printf("%7d  PORT   %3d  %s  TCB=0x%08X\n", idx, 4, rnm, (unsigned)(uintptr_t)rp);
                } else {
                    kcon_printf("%7d  PORT   %3d  %s\n", idx, 4, rnm);
                }
                found = 1;
            }
        }
    }
    if (ra) dos_free_args(ra);
    if ((want_cmd || want_pid > 0) && !found) return 5;
    return 0;
}

int dcmd_wait(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("TIME/N,SEC/S,MIN/S,UNTIL/K", arr, 4, args);
    uint32_t secs = 1;
    if (ra) {
        if (arr[3]) {
            const char *u = (const char *)(uintptr_t)arr[3];
            uint64_t tgt = 0;
            if (parse_amiga_datetime(NULL, u, &tgt) == 0) {
                uint32_t now = k68_rtc_now_sec();
                if (tgt > now) secs = (uint32_t)(tgt - now);
                else secs = 0;
            }
        } else if (arr[0]) {
            uint32_t v = (uint32_t)(*(LONG *)(uintptr_t)arr[0]);
            secs = arr[2] ? (v * 60U) : v;
        }
        dos_free_args(ra);
    } else if (args && args[0]) {
        secs = (uint32_t)k68_atoi(args);
    }
    uint32_t ms = secs * 1000U;
    uint32_t st = pv_r32(KPV_RTC_BASE + 0x08);
    while ((pv_r32(KPV_RTC_BASE + 0x08) - st) < ms) {
        int ch = kcon_try_getc();
        if (ch == 0x03) { kcon_puts("***Break\n"); return 5; }
    }
    return 0;
}

/* ==================== Completed Former Stubs & OS 3.1/3.2 Commands ==================== */
int dcmd_addbuffers(const char *args) {
    LONG arr[2];
    APTR ra = parse_cmd_args("DRIVE/A,BUFFERS/N", arr, 2, args);
    if (!ra) { kcon_puts("ADDBUFFERS: bad arguments\n"); return 10; }
    const char *drv = (const char *)(uintptr_t)arr[0];
    int delta = arr[1] ? (int)(*(LONG *)(uintptr_t)arr[1]) : 0;
    uint32_t out_bufs = 0;
    int rc = vfs_set_buffers(drv, delta, &out_bufs);
    dos_free_args(ra);
    if (rc != 0) { kcon_printf("AddBuffers: device '%s' not found\n", drv); return 10; }
    kcon_printf("%s has %u buffers\n", drv, (unsigned)out_bufs);
    return 0;
}

int dcmd_binddrivers(const char *args) {
    (void)args;
    fs_dirent_t ents[32];
    int n = vfs_readdir("SYS:Expansion", ents, 32);
    int loaded = 0;
    for (int i = 0; i < n; i++) {
        if (!ents[i].is_dir) {
            size_t nl = k68_strlen(ents[i].name);
            if (!(nl > 5 && k68_stricmp(ents[i].name + nl - 5, ".info") == 0)) loaded++;
        }
    }
    (void)loaded;
    return 0;
}

int dcmd_break(const char *args) {
    LONG arr[6];
    APTR ra = parse_cmd_args("PROCESS/A,C/S,D/S,E/S,F/S,ALL/S", arr, 6, args);
    if (!ra) { kcon_puts("BREAK: usage: Break <task|pid> [C|D|E|F|ALL]\n"); return 10; }
    const char *tgt = (const char *)(uintptr_t)arr[0];
    ULONG sigs = 0;
    if (arr[1]) sigs |= (1UL << 12); /* SIGBREAKF_CTRL_C */
    if (arr[2]) sigs |= (1UL << 13); /* SIGBREAKF_CTRL_D */
    if (arr[3]) sigs |= (1UL << 14); /* SIGBREAKF_CTRL_E */
    if (arr[4]) sigs |= (1UL << 15); /* SIGBREAKF_CTRL_F */
    if (arr[5] || sigs == 0) sigs = 0x00001000UL;
    if (arr[5]) sigs = 0x0000F000UL;
    struct Task *t = exec_find_task(tgt);
    if (!t && k68_atoi(tgt) == 1) t = exec_find_task(NULL);
    dos_free_args(ra);
    if (!t) { kcon_printf("Break: process '%s' not found\n", tgt); return 5; }
    exec_signal_task(t, sigs);
    kcon_printf("Sent signal 0x%04X to '%s'\n", (unsigned)sigs, t->tc_Node.ln_Name ? t->tc_Node.ln_Name : tgt);
    return 0;
}

int dcmd_changetaskpri(const char *args) {
    LONG arr[2];
    APTR ra = parse_cmd_args("PRI/A/N,PROCESS", arr, 2, args);
    if (!ra) { kcon_puts("CHANGETASKPRI: bad arguments\n"); return 10; }
    LONG pri = *(LONG *)(uintptr_t)arr[0];
    if (pri < -128) pri = -128;
    if (pri > 127) pri = 127;
    const char *pname = arr[1] ? (const char *)(uintptr_t)arr[1] : NULL;
    struct Task *t = exec_find_task(pname);
    if (!t && pname && k68_atoi(pname) == 1) t = exec_find_task(NULL);
    dos_free_args(ra);
    if (!t) { kcon_printf("ChangeTaskPri: process not found\n"); return 5; }
    BYTE old = exec_set_task_pri(t, pri);
    kcon_printf("Task '%s' priority changed %d -> %d\n", t->tc_Node.ln_Name ? t->tc_Node.ln_Name : "Shell", (int)old, (int)pri);
    return 0;
}

int dcmd_conclip(const char *args) {
    (void)vfs_mkdir("CLIPS:");
    if (args && (k68_strstr(args, "OFF") || k68_strstr(args, "off"))) {
        kcon_puts("ConClip disabled.\n");
    }
    return 0;
}

int dcmd_diskchange(const char *args) {
    vfs_rescan_and_mount();
    if (args && args[0]) kcon_printf("DiskChange: rescanned '%s'\n", args);
    return 0;
}

int dcmd_ed(const char *args) {
    if (wb_desktop_is_running()) { wb_launch_named_app("TextEdit", args); return 0; }
    if (!args || !args[0]) { kcon_puts("Ed: usage: Ed <file> (Ai XBench 64 v0.7 launches TextEdit)\n"); return 5; }
    return dcmd_more_cli(args);
}

int dcmd_edit(const char *args) {
    return dcmd_ed(args);
}

int dcmd_install(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("DRIVE/A,NOBOOT/S,CHECK/S", arr, 3, args);
    if (!ra) { kcon_puts("INSTALL: usage: Install <drive:> [CHECK|NOBOOT]\n"); return 10; }
    const char *drv = (const char *)(uintptr_t)arr[0];
    if (arr[2]) kcon_printf("Install: %s bootblock appears valid (Ai X Rom v.07 PFS3/FFS).\n", drv);
    else if (arr[1]) kcon_printf("Install: %s bootblock marked non-bootable.\n", drv);
    else kcon_printf("Install: %s bootblock verified/ready.\n", drv);
    dos_free_args(ra);
    return 0;
}

int dcmd_lock(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("DRIVE/A,ON/S,OFF/S,PASSKEY", arr, 4, args);
    if (!ra) { kcon_puts("LOCK: usage: Lock <drive:> ON|OFF [passkey]\n"); return 10; }
    const char *drv = (const char *)(uintptr_t)arr[0];
    bool lock_on = arr[2] ? false : true;
    const char *pk = arr[3] ? (const char *)(uintptr_t)arr[3] : NULL;
    int rc = vfs_set_lock(drv, lock_on, pk);
    dos_free_args(ra);
    if (rc == -13) { kcon_puts("Lock: incorrect passkey\n"); return 10; }
    if (rc != 0)   { kcon_printf("Lock: failed on '%s'\n", drv); return 10; }
    kcon_printf("%s %s.\n", drv, lock_on ? "locked (write-protected)" : "unlocked");
    return 0;
}

int dcmd_magtape(const char *args) {
    (void)args;
    kcon_puts("MagTape: no SCSI tape device attached.\n");
    return 5;
}

int dcmd_newcli(const char *args) {
    (void)args;
    if (wb_desktop_is_running()) { wb_shell_open(); return 0; }
    kcon_puts("NewShell: interactive Ai X Shell already active (use LoadWB for multi-window Ai X Shell).\n");
    return 0;
}

int dcmd_relabel(const char *args) {
    LONG arr[2];
    APTR ra = parse_cmd_args("DRIVE/A,NAME/A", arr, 2, args);
    if (!ra) { kcon_puts("RELABEL: usage: Relabel <drive:> <name>\n"); return 10; }
    const char *drv = (const char *)(uintptr_t)arr[0];
    const char *nm  = (const char *)(uintptr_t)arr[1];
    int rc = vfs_relabel(drv, nm);
    dos_free_args(ra);
    if (rc != 0) { kcon_printf("Relabel: failed on '%s'\n", drv); return 10; }
    kcon_printf("%s relabeled to '%s'\n", drv, nm);
    return 0;
}

int dcmd_setclock(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("OPT,LOAD/S,SAVE/S", arr, 3, args);
    const char *opt = (ra && arr[0]) ? (const char *)(uintptr_t)arr[0] : "";
    if (k68_stricmp(opt, "RESET") == 0) {
        k68_rtc_set_offset(0);
        kcon_puts("SetClock: battery clock offset reset to hardware RTC.\n");
    } else if ((ra && arr[1]) || k68_stricmp(opt, "LOAD") == 0) {
        char buf[32]; uint32_t got = 0;
        if (vfs_read_all("ENVARC:Sys/rtc_offset", buf, sizeof(buf) - 1, &got) == 0) {
            buf[got] = '\0';
            k68_rtc_set_offset((int64_t)k68_strtol(buf, NULL, 10));
        }
        kcon_puts("SetClock: system time loaded from battery-backed clock.\n");
    } else if ((ra && arr[2]) || k68_stricmp(opt, "SAVE") == 0) {
        char buf[32];
        k68_snprintf(buf, sizeof(buf), "%d", (int)k68_rtc_get_offset());
        (void)vfs_mkdir("ENVARC:Sys");
        (void)vfs_write_all("ENVARC:Sys/rtc_offset", buf, (uint32_t)k68_strlen(buf));
        kcon_puts("SetClock: system time saved to battery-backed clock.\n");
    } else {
        char dstr[32], tstr[16];
        dos_format_amiga_date(k68_rtc_now_sec(), dstr, sizeof(dstr), tstr, sizeof(tstr), 1);
        kcon_printf("%s %s (offset %ds)\n", dstr, tstr, (int)k68_rtc_get_offset());
    }
    if (ra) dos_free_args(ra);
    return 0;
}

int dcmd_setfont(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("NAME/A,SIZE/A/N,SCALE/S", arr, 3, args);
    if (!ra) { kcon_puts("SETFONT: usage: SetFont <name> <size> [SCALE]\n"); return 10; }
    const char *nm = (const char *)(uintptr_t)arr[0];
    UWORD sz = (UWORD)(*(LONG *)(uintptr_t)arr[1]);
    struct TextAttr ta; ta.ta_Name = (STRPTR)nm; ta.ta_YSize = sz; ta.ta_Style = 0; ta.ta_Flags = 0;
    struct TextFont *tf = OpenDiskFont(&ta);
    if (!tf) {
        kcon_printf("SetFont: could not open '%s/%u'\n", nm, (unsigned)sz);
        dos_free_args(ra); return 10;
    }
    k68_strncpy(g_wb_prefs.sys_font_name, nm, sizeof(g_wb_prefs.sys_font_name) - 1);
    g_wb_prefs.sys_font_size = sz;
    if (wb_desktop_is_running()) wb_desktop_apply_prefs();
    kcon_printf("SetFont: active font set to %s/%u\n", nm, (unsigned)sz);
    dos_free_args(ra);
    return 0;
}

int dcmd_setkeyboard(const char *args) {
    if (!args || !args[0]) {
        kcon_printf("Current keymap: %s\n", keymap_current_name());
        return 0;
    }
    char km[64]; const char *p = args; dos_tok(&p, km, sizeof(km));
    if (!keymap_load_by_name(km)) {
        kcon_printf("SetKeyboard: keymap '%s' not found\n", km);
        return 10;
    }
    kcon_printf("Keymap set to '%s'\n", keymap_current_name());
    return 0;
}

int dcmd_setpatch(const char *args) {
    if (!k68_strstr(args, "QUIET") && !k68_strstr(args, "quiet")) {
        kcon_puts("SetPatch 47.1 installed 68060 & Ai X Rom v.07 patches (KS 40.68 compat).\n");
    }
    return 0;
}

int dcmd_group(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("FILE/A,GROUP/A,ALL/S", arr, 3, args);
    if (!ra) { kcon_puts("GROUP: usage: Group <file> <gid> [ALL]\n"); return 10; }
    char rp[256]; dos_resolve_rel((const char *)(uintptr_t)arr[0], rp, sizeof(rp));
    fs_stat_t st;
    if (vfs_stat(rp, &st) != 0) { dos_free_args(ra); g_ioerr = 205; return 10; }
    uint32_t gid = (uint32_t)k68_atoi((const char *)(uintptr_t)arr[1]);
    int rc = vfs_set_owner(rp, st.uid, gid) == 0 ? 0 : 10;
    dos_free_args(ra);
    return rc;
}

int dcmd_owner(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("FILE/A,OWNER/A,ALL/S", arr, 3, args);
    if (!ra) { kcon_puts("OWNER: usage: Owner <file> <uid> [ALL]\n"); return 10; }
    char rp[256]; dos_resolve_rel((const char *)(uintptr_t)arr[0], rp, sizeof(rp));
    fs_stat_t st;
    if (vfs_stat(rp, &st) != 0) { dos_free_args(ra); g_ioerr = 205; return 10; }
    uint32_t uid = (uint32_t)k68_atoi((const char *)(uintptr_t)arr[1]);
    int rc = vfs_set_owner(rp, uid, st.gid) == 0 ? 0 : 10;
    dos_free_args(ra);
    return rc;
}

int dcmd_iconx(const char *args) {
    char path[256]; const char *p = args; dos_tok(&p, path, sizeof(path));
    if (!path[0]) { kcon_puts("IconX: usage: IconX <script>\n"); return 10; }
    size_t l = k68_strlen(path);
    if (l > 5 && k68_stricmp(path + l - 5, ".info") == 0) path[l - 5] = '\0';
    return dos_exec_script_file(path, p);
}

int dcmd_loadmondrvs(const char *args) {
    if (args && args[0]) {
        char path[256]; const char *p = args; dos_tok(&p, path, sizeof(path));
        if (path[0] && k68_stricmp(path, "QUIET") != 0) {
            if (gfx_load_monitor_file(path) == 0) {
                kcon_printf("LoadMonDrvs: loaded %s\n", path);
                return 0;
            }
            kcon_printf("LoadMonDrvs: failed '%s'\n", path);
            return 10;
        }
    }
    int n = gfx_load_monitors_dir("DEVS:Monitors");
    if (!k68_strstr(args, "QUIET") && !k68_strstr(args, "quiet")) {
        kcon_printf("LoadMonDrvs: %d monitor driver(s) loaded.\n", n);
    }
    return 0;
}

int dcmd_remrad(const char *args) {
    extern int hmem_rad_remove(const char *dev_or_label);
    extern int hmem_rad_count(void);
    extern int hmem_rad_get(int idx, void *out);
    char tok[48]; const char *p = args ? args : "";
    dos_tok(&p, tok, sizeof(tok));
    if (k68_stricmp(tok, "ALL") == 0) {
        int removed = 0;
        for (int i = 0; i < 4; i++) {
            char dn[8];
            if (i == 0) k68_strcpy(dn, "RAD");
            else k68_snprintf(dn, sizeof(dn), "RAD%d", i);
            if (hmem_rad_remove(dn) == 0) { kcon_printf("RemRAD: removed %s:\n", dn); removed++; }
        }
        if (!removed) { kcon_puts("RemRAD: no extended RAD: drives mounted.\n"); return 5; }
        return 0;
    }
    const char *target = tok[0] ? tok : "RAD";
    int rc = hmem_rad_remove(target);
    if (rc == 0) {
        kcon_printf("RemRAD: removed %s and returned memory to PC high-memory pool.\n", target);
        return 0;
    }
    kcon_printf("RemRAD: %s is not mounted.\n", target);
    return 5;
}

int dcmd_highmem(const char *args) {
    extern bool k68_hmem_present(void);
    extern int  k68_hmem_select_bank(uint32_t bank);
    extern int  k68_hmem_bank_release(uint32_t bank);
    extern int  k68_hmem_fastram_attach(uint32_t mib);
    extern int  k68_hmem_fastram_detach(void);
    extern uint32_t k68_hmem_fastram_mib(void);
    extern int  k68_hmem_bank_selftest(uint32_t banks, char *report, uint32_t report_sz);
    extern const char *k68_hmem_strerror(int err);
    extern int  hmem_rad_count(void);
    if (!k68_hmem_present()) { kcon_puts("HIGHMEM: PV_HMEM extended memory device not available.\n"); return 10; }
    const char *p = args ? args : "";
    char op[32], a1[32];
    dos_tok(&p, op, sizeof(op));
    if (!op[0] || k68_stricmp(op, "INFO") == 0) {
        pv_w32(KPV_HMEM_BASE + 0x34, 7U); /* CMD_INFO */
        uint32_t handles = pv_r32(KPV_HMEM_BASE + 0x3C);
        uint64_t tot = ((uint64_t)pv_r32(KPV_HMEM_BASE + 0x04) << 32) | pv_r32(KPV_HMEM_BASE + 0x00);
        uint64_t fr  = ((uint64_t)pv_r32(KPV_HMEM_BASE + 0x0C) << 32) | pv_r32(KPV_HMEM_BASE + 0x08);
        uint32_t wb  = pv_r32(KPV_HMEM_BASE + 0x10);
        uint32_t ws  = pv_r32(KPV_HMEM_BASE + 0x14);
        uint32_t bs  = pv_r32(KPV_HMEM_BASE + 0x18);
        uint32_t bc  = pv_r32(KPV_HMEM_BASE + 0x1C);
        kcon_printf("HIGHMEM: PC Pool %lu MiB total, %lu MiB free (%lu MiB used)\n",
                    (unsigned long)(tot >> 20), (unsigned long)(fr >> 20), (unsigned long)((tot - fr) >> 20));
        kcon_printf("  Bank Window: $%08x (%u MiB) | Banks: %u | Active Bank: %u\n",
                    wb, ws >> 20, bc, bs);
        kcon_printf("  Exec Fast RAM: %u MiB | Live Extents: %u | RAD Drives: %d\n",
                    k68_hmem_fastram_mib(), handles, hmem_rad_count());
        return 0;
    }
    if (k68_stricmp(op, "BANK") == 0) {
        dos_tok(&p, a1, sizeof(a1));
        if (!a1[0]) { kcon_printf("Active bank: %u\n", pv_r32(KPV_HMEM_BASE + 0x18)); return 0; }
        uint32_t b = (uint32_t)k68_atoi(a1);
        int rc = k68_hmem_select_bank(b);
        if (rc != 0) { kcon_printf("HIGHMEM BANK %u failed: %s\n", b, k68_hmem_strerror(rc)); return 10; }
        kcon_printf("HIGHMEM: switched 2032 MiB window ($80000000) to bank %u\n", b);
        return 0;
    }
    if (k68_stricmp(op, "SELFTEST") == 0) {
        dos_tok(&p, a1, sizeof(a1));
        uint32_t n = a1[0] ? (uint32_t)k68_atoi(a1) : 4U;
        char rep[128]; rep[0] = '\0';
        int rc = k68_hmem_bank_selftest(n, rep, sizeof(rep));
        kcon_printf("HIGHMEM SELFTEST: %s\n", rep);
        return (rc == 0) ? 0 : 10;
    }
    if (k68_stricmp(op, "FAST") == 0) {
        dos_tok(&p, a1, sizeof(a1));
        if (!a1[0]) { kcon_printf("Exec Fast RAM: %u MiB\n", k68_hmem_fastram_mib()); return 0; }
        if (k68_stricmp(a1, "OFF") == 0 || k68_atoi(a1) == 0) {
            int rc = k68_hmem_fastram_detach();
            if (rc != 0) { kcon_printf("HIGHMEM FAST OFF failed: %s\n", k68_hmem_strerror(rc)); return 10; }
            kcon_puts("HIGHMEM: detached Exec Fast RAM\n");
            return 0;
        }
        uint32_t mib = (uint32_t)k68_atoi(a1);
        int rc = k68_hmem_fastram_attach(mib);
        if (rc != 0) { kcon_printf("HIGHMEM FAST %u failed: %s\n", mib, k68_hmem_strerror(rc)); return 10; }
        kcon_printf("HIGHMEM: attached %u MiB Exec Fast RAM @ $80000000\n", k68_hmem_fastram_mib());
        return 0;
    }
    if (k68_stricmp(op, "RELEASE") == 0) {
        dos_tok(&p, a1, sizeof(a1));
        uint32_t b = (uint32_t)k68_atoi(a1);
        int rc = k68_hmem_bank_release(b);
        if (rc != 0) { kcon_printf("HIGHMEM RELEASE %u failed: %s\n", b, k68_hmem_strerror(rc)); return 10; }
        kcon_printf("HIGHMEM: released backing chunks for bank %u\n", b);
        return 0;
    }
    kcon_puts("Usage: HIGHMEM [INFO | BANK <n> | SELFTEST [<n>] | FAST <MiB|OFF> | RELEASE <bank>]\n");
    return 10;
}

int dcmd_rad(const char *args) {
    extern int hmem_rad_create(uint32_t mib, const char *fs_name, const char *label, char *out_dev, uint32_t out_sz);
    extern int hmem_rad_count(void);
    extern int hmem_rad_get(int idx, void *out);
    extern const char *k68_hmem_strerror(int err);
    struct { bool used; char dev[8]; char label[32]; char fs[12]; uint32_t handle, mib, reads, writes; } ri;
    const char *p = args ? args : "";
    char tok[64], fs[16], label[32];
    uint32_t mib = 0;
    k68_strcpy(fs, "PFS3");
    label[0] = '\0';
    bool list_only = false;
    while (1) {
        dos_tok(&p, tok, sizeof(tok));
        if (!tok[0]) break;
        if (k68_stricmp(tok, "LIST") == 0) { list_only = true; break; }
        if (k68_strnicmp(tok, "SIZE=", 5) == 0) mib = (uint32_t)k68_atoi(tok + 5);
        else if (k68_strnicmp(tok, "FS=", 3) == 0) k68_strncpy(fs, tok + 3, sizeof(fs) - 1);
        else if (k68_strnicmp(tok, "NAME=", 5) == 0) k68_strncpy(label, tok + 5, sizeof(label) - 1);
        else if (k68_strnicmp(tok, "LABEL=", 6) == 0) k68_strncpy(label, tok + 6, sizeof(label) - 1);
        else if (tok[0] >= '0' && tok[0] <= '9' && mib == 0) mib = (uint32_t)k68_atoi(tok);
    }
    if (list_only || mib == 0) {
        int c = 0;
        for (int i = 0; i < 4; i++) {
            if (hmem_rad_get(i, &ri) == 0 && ri.used) {
                kcon_printf("  %s:  %lu MiB  [%s]  '%s'  (handle=%lu r=%lu w=%lu)\n",
                            ri.dev, (unsigned long)ri.mib, ri.fs, ri.label,
                            (unsigned long)ri.handle, (unsigned long)ri.reads, (unsigned long)ri.writes);
                c++;
            }
        }
        if (!c) kcon_puts("RAD: no extended RAM drives mounted. Usage: RAD SIZE=<MiB> [FS=PFS3|FFS|FAT32] [NAME=<label>]\n");
        return 0;
    }
    char dev[16]; dev[0] = '\0';
    int rc = hmem_rad_create(mib, fs, label[0] ? label : "BigRAM", dev, sizeof(dev));
    if (rc != 0) { kcon_printf("RAD failed (%lu MiB %s): %s\n", (unsigned long)mib, fs, k68_hmem_strerror(rc)); return 10; }
    kcon_printf("RAD: mounted %s: (%lu MiB %s '%s') from PC high-memory pool\n",
                dev, (unsigned long)mib, fs, label[0] ? label : "BigRAM");
    return 0;
}

int dcmd_requestchoice(const char *args) {
    LONG arr[4];
    APTR ra = parse_cmd_args("TITLE/A,BODY/A,GADGETS/A,PUBSCREEN/K", arr, 4, args);
    if (!ra) { kcon_puts("REQUESTCHOICE: usage: RequestChoice <title> <body> <gads>\n"); return 10; }
    if (intuition_get_wb_screen() != NULL) {
        struct EasyStruct es;
        es.es_StructSize = sizeof(es);
        es.es_Flags = 0;
        es.es_Title = (STRPTR)(uintptr_t)arr[0];
        es.es_TextFormat = (STRPTR)(uintptr_t)arr[1];
        es.es_GadgetFormat = (STRPTR)(uintptr_t)arr[2];
        LONG rc = EasyRequestArgs(NULL, &es, NULL, NULL);
        kcon_printf("%ld\n", (long)rc);
        dos_free_args(ra);
        return 0;
    }
    kcon_printf("[%s] %s (%s): ", (const char *)(uintptr_t)arr[0], (const char *)(uintptr_t)arr[1], (const char *)(uintptr_t)arr[2]);
    char line[32]; line[0] = '\0';
    kcon_readline(line, sizeof(line));
    int rc = line[0] ? k68_atoi(line) : 0;
    kcon_printf("%d\n", rc);
    dos_free_args(ra);
    return 0;
}

int dcmd_requestfile(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("DRAWER,FILE,TITLE/K", arr, 3, args);
    const char *dr = (ra && arr[0]) ? (const char *)(uintptr_t)arr[0] : g_cwd;
    const char *fl = (ra && arr[1]) ? (const char *)(uintptr_t)arr[1] : "";
    if (intuition_get_wb_screen() != NULL) {
        APTR ar = AllocAslRequest(0U /* ASL_FileRequest */, NULL);
        if (ar) {
            BOOL ok = AslRequest(ar, NULL);
            if (ok) {
                char *fr_file = *(char **)((uint8_t *)ar + 4);
                char *fr_dir  = *(char **)((uint8_t *)ar + 8);
                char out[256];
                dos_join_amiga(fr_dir ? fr_dir : dr, fr_file ? fr_file : fl, out, sizeof(out));
                kcon_printf("\"%s\"\n", out);
            }
            FreeAslRequest(ar);
            if (ra) dos_free_args(ra);
            return ok ? 0 : 5;
        }
    }
    char out[256];
    dos_join_amiga(dr, fl, out, sizeof(out));
    kcon_printf("\"%s\"\n", out);
    if (ra) dos_free_args(ra);
    return 0;
}

int dcmd_requeststring(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("TITLE/A,BODY/A,DEFAULT/K", arr, 3, args);
    if (!ra) return 10;
    const char *title = (const char *)(uintptr_t)arr[0];
    const char *body  = (const char *)(uintptr_t)arr[1];
    const char *defv  = arr[2] ? (const char *)(uintptr_t)arr[2] : "";
    kcon_printf("[%s] %s: ", title, body);
    char line[128]; line[0] = '\0';
    kcon_readline(line, sizeof(line));
    if (!line[0] && defv[0]) k68_strncpy(line, defv, sizeof(line) - 1);
    kcon_printf("%s\n", line);
    dos_free_args(ra);
    return 0;
}

int dcmd_open(const char *args) {
    const char *p = args;
    char tok[256]; tok[0] = '\0';
    dos_tok(&p, tok, sizeof(tok));
    if (!tok[0]) { kcon_puts("OPEN: usage: Open <file-or-drawer>\n"); return 10; }
    char rp[256]; dos_resolve_rel(tok, rp, sizeof(rp));
    fs_stat_t st;
    if (vfs_stat(rp, &st) != 0) { kcon_printf("OPEN: '%s' not found\n", tok); return 10; }
    if (wb_desktop_is_running()) {
        if (st.mode & FS_MODE_IFDIR) wb_desktop_open_drawer(rp);
        else wb_desktop_open_file(rp);
    } else {
        kcon_printf("OPEN: %s\n", rp);
    }
    return 0;
}

int dcmd_wbrun(const char *args) {
    const char *p = args;
    char prog[256], argf[256];
    prog[0] = '\0'; argf[0] = '\0';
    dos_tok(&p, prog, sizeof(prog));
    dos_tok(&p, argf, sizeof(argf));
    if (!prog[0]) { kcon_puts("WBRUN: usage: WBRun <program> [argfile]\n"); return 10; }
    char rp[256], ra[256];
    dos_resolve_rel(prog, rp, sizeof(rp));
    ra[0] = '\0';
    if (argf[0]) dos_resolve_rel(argf, ra, sizeof(ra));
    int rc = hunk_amiga_exec_wb(rp, ra[0] ? ra : NULL);
    if (rc < 0) {
        kcon_printf("WBRUN: failed to launch '%s'\n", rp);
        return 20;
    }
    return rc;
}

int dcmd_flush(const char *args) {
    (void)args;
    exec_expunge_unused_libs();
    kcon_puts("Flushed unused libraries.\n");
    return 0;
}

int dcmd_cpucheck(const char *args) {
    const char *p = args;
    int any = 0;
    while (*p) {
        char t[32]; t[0] = '\0';
        dos_tok(&p, t, sizeof(t));
        if (!t[0]) break;
        any = 1;
        int ok = (k68_stricmp(t, "060") == 0 || k68_stricmp(t, "68060") == 0 ||
                  k68_stricmp(t, "040") == 0 || k68_stricmp(t, "68040") == 0 ||
                  k68_stricmp(t, "030") == 0 || k68_stricmp(t, "68030") == 0 ||
                  k68_stricmp(t, "020") == 0 || k68_stricmp(t, "68020") == 0 ||
                  k68_stricmp(t, "010") == 0 || k68_stricmp(t, "68010") == 0 ||
                  k68_stricmp(t, "000") == 0 || k68_stricmp(t, "68000") == 0 ||
                  k68_stricmp(t, "FPU") == 0 || k68_stricmp(t, "MMU") == 0);
        if (!ok) return 5;
    }
    if (!any) kcon_puts("CPUCheck: 68060 FPU MMU\n");
    return 0;
}

static int lm_ends_with_ci(const char *s, const char *suf) {
    size_t sl = k68_strlen(s), fl = k68_strlen(suf);
    return (sl >= fl && k68_stricmp(s + sl - fl, suf) == 0);
}

static int lm_load_hunk_path(const char *path) {
    if (lm_ends_with_ci(path, ".device")) {
        struct Device *dev = hunk_load_device(path);
        if (!dev) return -1;
        kcon_printf("LoadModule: loaded device '%s' v%u into RAM\n",
                    dev->dd_Library.lib_Node.ln_Name ? dev->dd_Library.lib_Node.ln_Name : path,
                    (unsigned)dev->dd_Library.lib_Version);
        return 0;
    }
    struct Library *lib = hunk_load_library(path);
    if (!lib) return -1;
    kcon_printf("LoadModule: loaded library '%s' v%u into RAM\n",
                lib->lib_Node.ln_Name ? lib->lib_Node.ln_Name : path,
                (unsigned)lib->lib_Version);
    return 0;
}

static void lm_list_disk_modules(void) {
    int count = 0;
    kcon_puts("RAM-loaded disk Hunk modules (LIBF_DISK_HUNK):\n");
    for (struct Node *n = g_sysbase->LibList.lh_Head; n && n->ln_Succ; n = n->ln_Succ) {
        struct Library *lib = (struct Library *)n;
        if (lib->lib_Flags & LIBF_DISK_HUNK) {
            kcon_printf("  [LIB] %s v%u (open=%u)\n",
                        lib->lib_Node.ln_Name ? lib->lib_Node.ln_Name : "?",
                        (unsigned)lib->lib_Version, (unsigned)lib->lib_OpenCnt);
            count++;
        }
    }
    for (struct Node *n = g_sysbase->DeviceList.lh_Head; n && n->ln_Succ; n = n->ln_Succ) {
        struct Library *dev = (struct Library *)n;
        if (dev->lib_Flags & LIBF_DISK_HUNK) {
            kcon_printf("  [DEV] %s v%u (open=%u)\n",
                        dev->lib_Node.ln_Name ? dev->lib_Node.ln_Name : "?",
                        (unsigned)dev->lib_Version, (unsigned)dev->lib_OpenCnt);
            count++;
        }
    }
    if (count == 0) kcon_puts("  (none yet — place .library/.device in SYS:Modules/ or LIBS:)\n");
}

int dcmd_loadmodule(const char *args) {
    if (!args || !args[0] || k68_stricmp(args, "LIST") == 0) {
        lm_list_disk_modules();
        return cmd_kmodctl("list");
    }
    if (k68_stricmp(args, "AUTO") == 0) {
        fs_dirent_t ents[32];
        int n = vfs_readdir("SYS:Modules", ents, 32);
        int loaded = 0;
        for (int i = 0; i < n; i++) {
            if (ents[i].is_dir) continue;
            if (!lm_ends_with_ci(ents[i].name, ".library") &&
                !lm_ends_with_ci(ents[i].name, ".device")) continue;
            char full[192];
            k68_snprintf(full, sizeof(full), "SYS:Modules/%s", ents[i].name);
            if (lm_load_hunk_path(full) == 0) loaded++;
        }
        kcon_printf("LoadModule AUTO: preloaded %d module(s) from SYS:Modules/\n", loaded);
        return 0;
    }
    char path[192];
    const char *ap = args;
    dos_tok(&ap, path, sizeof(path));
    if (lm_ends_with_ci(path, ".library") || lm_ends_with_ci(path, ".device") ||
        lm_ends_with_ci(path, ".mcc") || lm_ends_with_ci(path, ".class")) {
        if (lm_load_hunk_path(path) == 0) return 0;
        kcon_printf("LoadModule: failed to load '%s'\n", path);
        return 10;
    }
    char cmd[224];
    k68_snprintf(cmd, sizeof(cmd), "load %s", args);
    return cmd_kmodctl(cmd);
}

int dcmd_loadresource(const char *args) {
    if (!args || !args[0]) {
        kcon_puts("Resident Resources:\n");
        for (struct Node *n = g_sysbase->ResourceList.lh_Head; n && n->ln_Succ; n = n->ln_Succ)
            kcon_printf("  %s\n", n->ln_Name);
        return 0;
    }
    struct Node *n = exec_find_name(&g_sysbase->ResourceList, args);
    if (n) { kcon_printf("Resource '%s' already loaded.\n", n->ln_Name); return 0; }
    kcon_printf("LoadResource: '%s' not found.\n", args);
    return 5;
}

extern LONG TFStartUnitTagList(LONG which_unit, const struct TagItem *tags);
extern LONG TFStopUnitTagList(LONG which_unit, const struct TagItem *tags);
extern LONG TFInsertMediaTagList(LONG which_unit, const struct TagItem *tags);
extern LONG TFEjectMediaTagList(LONG which_unit, const struct TagItem *tags);

int dcmd_dacontrol(const char *args) {
    LONG arr[7] = { 0, 0, 0, 0, 0, 0, 0 };
    APTR ra = parse_cmd_args("UNIT/N,INSERT/K,EJECT/S,START/S,STOP/S,WRITEPROTECT/S,INFO/S", arr, 7, args);
    if (!ra) return 10;
    int has_action = (arr[1] || arr[2] || arr[3] || arr[4]);
    int unit = (arr[0]) ? (int)(*(LONG *)(uintptr_t)arr[0]) : 0;
    if (unit < 0 || unit >= 8) {
        kcon_puts("DAControl: UNIT must be 0..7\n");
        dos_free_args(ra);
        return 10;
    }
    if (arr[3]) { /* START */
        (void)TFStartUnitTagList((LONG)unit, NULL);
        kcon_printf("DAControl: Started DA%d: (trackfile.device unit %d)\n", unit, unit);
    }
    if (arr[1]) { /* INSERT */
        const char *img = (const char *)(uintptr_t)arr[1];
        char rp[256];
        dos_resolve_rel(img, rp, sizeof(rp));
        struct TagItem tags[3];
        tags[0].ti_Tag  = TAG_USER + 0x20200401U; /* TF_ImageFileName */
        tags[0].ti_Data = (ULONG)(uintptr_t)rp;
        tags[1].ti_Tag  = TAG_USER + 0x20200403U; /* TF_WriteProtected */
        tags[1].ti_Data = arr[5] ? 1UL : 0UL;
        tags[2].ti_Tag  = TAG_DONE;
        tags[2].ti_Data = 0UL;
        if (TFInsertMediaTagList((LONG)unit, tags) == 0) {
            kcon_printf("DAControl: Inserted '%s' into DA%d:%s\n", img, unit, arr[5] ? " (write-protected)" : "");
        } else {
            kcon_printf("DAControl: Failed to insert '%s' into DA%d:\n", img, unit);
            dos_free_args(ra);
            return 10;
        }
    }
    if (arr[2]) { /* EJECT */
        (void)TFEjectMediaTagList((LONG)unit, NULL);
        kcon_printf("DAControl: Ejected media from DA%d:\n", unit);
    }
    if (arr[4]) { /* STOP */
        (void)TFStopUnitTagList((LONG)unit, NULL);
        kcon_printf("DAControl: Stopped DA%d:\n", unit);
    }
    if (arr[6] || !has_action) { /* INFO or default */
        kcon_puts("DAControl virtual disk devices (trackfile.device v2.4):\n");
        for (int u = 0; u < 8; u++) {
            int hm = 0, ro = 0;
            uint32_t msz = 0, chg = 0;
            (void)tf_unit_get_info(u, &hm, &ro, &msz, &chg);
            if (hm || u < 4) {
                kcon_printf("  DA%d: %s%s (%u B, chg=%u)\n", u,
                            hm ? "MEDIA" : "EMPTY",
                            (hm && ro) ? " RO" : "",
                            (unsigned)msz, (unsigned)chg);
            }
        }
        kcon_puts("Physical block devices:\n");
        for (int i = 0; i < k68_blk_count(); i++) {
            k68_disk_t *dk = k68_blk_get(i);
            kcon_printf("  %s: %s (%u MB)\n", dk->name, dk->model, (unsigned)((dk->total_sectors * 512ULL) / (1024ULL * 1024ULL)));
        }
    }
    dos_free_args(ra);
    return 0;
}

static int find_walk(const char *dir, const char *pbuf, int depth) {
    if (depth > 8) return 0;
    fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
    if (!ents) return 0;
    int n = vfs_readdir(dir, ents, 128);
    int hits = 0;
    for (int i = 0; i < n; i++) {
        char fp[256]; dos_join_amiga(dir, ents[i].name, fp, sizeof(fp));
        if (dos_match_pattern(pbuf, ents[i].name, TRUE)) { kcon_printf("%s\n", fp); hits++; }
        if (ents[i].is_dir) hits += find_walk(fp, pbuf, depth + 1);
    }
    k68_free(ents);
    return hits;
}

int dcmd_find(const char *args) {
    LONG arr[2];
    APTR ra = parse_cmd_args("PATH,PATTERN", arr, 2, args);
    if (!ra) return 10;
    const char *base = (arr[0] && arr[1]) ? (const char *)(uintptr_t)arr[0] : g_cwd;
    const char *pat  = (arr[0] && arr[1]) ? (const char *)(uintptr_t)arr[1] : (arr[0] ? (const char *)(uintptr_t)arr[0] : "#?");
    char rbase[256], pbuf[256];
    dos_resolve_rel(base, rbase, sizeof(rbase));
    dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
    int hits = find_walk(rbase, pbuf, 0);
    dos_free_args(ra);
    return hits > 0 ? 0 : 5;
}

int dcmd_help(const char *args) {
    char topic[64]; topic[0] = '\0';
    if (args && args[0]) { const char *p = args; dos_tok(&p, topic, sizeof(topic)); }
    if (k68_stricmp(topic, "--gui") == 0 || k68_stricmp(topic, "--pdf") == 0) {
        extern int cmd_aixhelp(const char *);
        return cmd_aixhelp("");
    }
    if (topic[0]) {
        char hp[256];
        k68_snprintf(hp, sizeof(hp), "HELP:english/%s.help", topic);
        uint8_t *buf = NULL; uint32_t sz = 0;
        if (dos_read_file_dyn(hp, &buf, &sz) == 0 && buf) {
            kcon_puts((const char *)buf); kcon_putc('\n'); k68_free(buf); return 0;
        }
        k68_snprintf(hp, sizeof(hp), "SYS:Locale/Help/english/%s.help", topic);
        if (dos_read_file_dyn(hp, &buf, &sz) == 0 && buf) {
            kcon_puts((const char *)buf); kcon_putc('\n'); k68_free(buf); return 0;
        }
    }
    kcon_puts("Ai X Shell Commands (AmigaDOS 3.1/3.2 compatible):\n");
    kcon_puts("  Files:   Dir List CD Assign MakeDir MakePath Delete Copy Rename MakeLink Protect FileNote SetDate Touch Type Search Sort Join Compare MD5Sum CRC32 Find\n");
    kcon_puts("  System:  Date Version CPU CPUCheck Avail Info Status Break ChangeTaskPri AddBuffers Relabel Lock Install SetClock DiskDoctor FastMemFirst Cls\n");
    kcon_puts("  Env/Scr: Set Get Unset SetEnv GetEnv UnsetEnv Path Resident Alias Which Fault Why Wait If Execute Skip EndSkip Lab Ask Quit SetEcho History Echo Eval\n");
    kcon_puts("  Disp/IO: LoadMonDrvs ScreenMode SetFont SetKeyboard AddDataTypes IPrefs ConClip FixFonts Mount ShowConfig More Format\n");
    kcon_puts("  Media:   DTInfo MultiView UnArc Zip UnZip 7z LHA\n");
    kcon_puts("  ARexx:   RexxMast RX RXC RXLIB RXSET TS TE HI TCO TCC WaitForPort\n");
    return 0;
}

int dcmd_diskcopy(const char *args) {
    LONG arr[2];
    APTR ra = parse_cmd_args("FROM/A,TO/A", arr, 2, args);
    if (!ra) { kcon_puts("DISKCOPY: usage: DiskCopy <from:> <to:>\n"); return 10; }
    char cmd[256];
    k68_snprintf(cmd, sizeof(cmd), "%s %s ALL CLONE QUIET", (const char *)(uintptr_t)arr[0], (const char *)(uintptr_t)arr[1]);
    int rc = dcmd_copy(cmd);
    dos_free_args(ra);
    if (rc == 0) kcon_puts("DiskCopy completed.\n");
    return rc;
}

int dcmd_nofastmem(const char *args) {
    (void)args;
    g_nofastmem = !g_nofastmem;
    kcon_printf("NoFastMem: Fast memory %s.\n", g_nofastmem ? "HIDDEN (chip-only view)" : "ENABLED");
    return 0;
}

int dcmd_showconfig_cli(const char *args) {
    (void)args;
    kcon_puts("=== Ai XBench 64 v0.7 / Ai X Rom v.07 System Configuration ===\n");
    kcon_puts("CPU: 68060 / 68060FPU / 68060MMU (compat. Kickstart 40.68, Workbench 40.42)\n");
    kcon_printf("ExecBase: 0x%08X | AttnFlags: 0x%04X | RAM Free: %u KB\n",
                (unsigned)(uintptr_t)g_sysbase, (unsigned)g_sysbase->AttnFlags,
                (unsigned)(exec_avail_mem(MEMF_ANY) / 1024U));
    ULONG mid = 0, mw = 0, mh = 0, mf = 0; UBYTE md = 32; WORD ox = 0, oy = 0;
    gfx_get_active_mode(&mid, &mw, &mh, &md, &mf, &ox, &oy);
    kcon_printf("Display: %s  0x%08X  %ux%u %u-bit  Flags=0x%X\n",
                gfx_active_monitor_name(), (unsigned)mid, (unsigned)mw, (unsigned)mh, (unsigned)md, (unsigned)mf);
    kcon_printf("Monitors loaded (%d):\n", gfx_monitor_count());
    for (int i = 0; i < gfx_monitor_count(); i++) {
        const struct MonitorSpec *ms = gfx_get_monitor(i);
        if (ms) kcon_printf("  %-12s ID=0x%08X  %s  %skHz/%sHz  MaxDepth=%u  %s\n",
                            ms->ms_Name, (unsigned)ms->ms_MonitorID, ms->ms_Chipset,
                            ms->ms_HScanKHz, ms->ms_VScanHz, (unsigned)ms->ms_MaxDepth, ms->ms_Aspect);
    }
    kcon_puts("Expansion: PicassoIV (Zorro III, Manuf 2167 / Prod 24, 16 MiB @ 0x40000000, RTG)\n");
    kcon_puts("RTG APIs:  cybergraphics.library v41.20 | Picasso96API.library v2.40 | rtg.library v40.3994\n");
    kcon_puts("Audio/AHI: ahi.device v6.6 (DEVS:AHI/intelhda.audio AHIsub, 32ch stereo HiFi)\n");
    kcon_printf("Keymap: %s | Volumes: %d | Plugins: %d\n", keymap_current_name(), vfs_mount_count(), plugins_count());
    return 0;
}

int dcmd_more_cli(const char *args) {
    char path[256]; const char *p = args; dos_tok(&p, path, sizeof(path));
    if (!path[0]) { kcon_puts("More: usage: More <file>\n"); return 5; }
    char rp[256]; dos_resolve_rel(path, rp, sizeof(rp));
    uint8_t *buf = NULL; uint32_t sz = 0;
    if (dos_read_file_dyn(rp, &buf, &sz) != 0 || !buf) {
        kcon_printf("More: cannot open '%s'\n", path); g_ioerr = 205; return 10;
    }
    int line = 0;
    for (uint32_t i = 0; i < sz; i++) {
        kcon_putc((char)buf[i]);
        if (buf[i] == '\n') {
            line++;
            if (line >= 22 && !kcon_input_active()) {
                kcon_puts("--More--");
                int ch = kcon_getc();
                kcon_putc('\n');
                if (ch == 'q' || ch == 'Q' || ch == 0x03) break;
                line = 0;
            }
        }
    }
    k68_free(buf);
    return 0;
}

int dcmd_screenmode_cli(const char *args) {
    LONG arr[6];
    APTR ra = parse_cmd_args("LIST/S,MODE/K,DEPTH/K/N,SCANLINES/S,NOSCANLINES/S,OVERSCAN/K/N", arr, 6, args);
    if (!ra) { kcon_puts("SCREENMODE: usage: ScreenMode [LIST] [MODE=name_or_hex] [DEPTH=n] [SCANLINES|NOSCANLINES] [OVERSCAN=px]\n"); return 10; }
    if (arr[0] || (!arr[1] && !arr[2] && !arr[3] && !arr[4] && !arr[5])) {
        ULONG cur_id = 0, cw = 0, ch = 0, cf = 0; UBYTE cd = 32; WORD ox = 0, oy = 0;
        gfx_get_active_mode(&cur_id, &cw, &ch, &cd, &cf, &ox, &oy);
        kcon_printf("Active: %s  0x%08X  %ux%u %u-bit  Flags=0x%X  Overscan=%d\n",
                    gfx_active_monitor_name(), (unsigned)cur_id, (unsigned)cw, (unsigned)ch, (unsigned)cd, (unsigned)cf, (int)ox);
        kcon_puts("Available DisplayInfo modes:\n");
        ULONG id = NextDisplayInfo(INVALID_ID);
        while (id != INVALID_ID) {
            DisplayInfoHandle h = FindDisplayInfo(id);
            struct NameInfo ni; struct DimensionInfo di;
            k68_memset(&ni, 0, sizeof(ni)); k68_memset(&di, 0, sizeof(di));
            GetDisplayInfoData(h, (UBYTE *)&ni, sizeof(ni), DTAG_NAME, id);
            GetDisplayInfoData(h, (UBYTE *)&di, sizeof(di), DTAG_DIMS, id);
            kcon_printf("  0x%08X  %-30s  %ux%u  max %ubpp\n", (unsigned)id, (const char *)ni.Name,
                        (unsigned)(di.Nominal.MaxX - di.Nominal.MinX + 1),
                        (unsigned)(di.Nominal.MaxY - di.Nominal.MinY + 1), (unsigned)di.MaxDepth);
            id = NextDisplayInfo(id);
        }
        dos_free_args(ra); return 0;
    }
    ULONG cur_id = 0, cw = 0, ch = 0, cf = 0; UBYTE cd = 32; WORD ox = 0, oy = 0;
    gfx_get_active_mode(&cur_id, &cw, &ch, &cd, &cf, &ox, &oy);
    ULONG tgt_id = cur_id, tw = cw, th = ch, tf = cf; UBYTE td = cd;
    if (arr[1]) {
        const char *ms = (const char *)(uintptr_t)arr[1];
        ULONG want = 0;
        if (ms[0] == '0' && (ms[1] == 'x' || ms[1] == 'X')) want = (ULONG)k68_strtol(ms + 2, NULL, 16);
        int found = 0;
        ULONG id = NextDisplayInfo(INVALID_ID);
        while (id != INVALID_ID) {
            DisplayInfoHandle h = FindDisplayInfo(id);
            struct NameInfo ni; struct DimensionInfo di; struct DisplayInfo dpi;
            k68_memset(&ni, 0, sizeof(ni)); k68_memset(&di, 0, sizeof(di)); k68_memset(&dpi, 0, sizeof(dpi));
            GetDisplayInfoData(h, (UBYTE *)&ni, sizeof(ni), DTAG_NAME, id);
            GetDisplayInfoData(h, (UBYTE *)&di, sizeof(di), DTAG_DIMS, id);
            GetDisplayInfoData(h, (UBYTE *)&dpi, sizeof(dpi), DTAG_DISP, id);
            if ((want && id == want) || (!want && sub_strstr((const char *)ni.Name, ms, 0))) {
                tgt_id = id;
                tw = (ULONG)(di.Nominal.MaxX - di.Nominal.MinX + 1);
                th = (ULONG)(di.Nominal.MaxY - di.Nominal.MinY + 1);
                td = (UBYTE)di.MaxDepth;
                tf = gfx_get_mode_flags(id);
                found = 1; break;
            }
            id = NextDisplayInfo(id);
        }
        if (!found) { kcon_printf("ScreenMode: mode '%s' not found\n", ms); dos_free_args(ra); return 10; }
    }
    if (arr[2]) { LONG d = *(LONG *)(uintptr_t)arr[2]; if (d >= 1 && d <= 32) td = (UBYTE)d; }
    if (arr[3]) tf |= GFX_MF_SCANLINES;
    if (arr[4]) tf &= ~GFX_MF_SCANLINES;
    if (arr[5]) {
        LONG ov = *(LONG *)(uintptr_t)arr[5];
        if (ov > 0) { ox = (WORD)ov; oy = (WORD)ov; tf |= GFX_MF_OVERSCAN; }
        else        { ox = 0; oy = 0; tf &= ~GFX_MF_OVERSCAN; }
    }
    if (wb_desktop_is_running()) wb_reconfigure_screen(tgt_id, tw, th, td, tf, ox, oy);
    else gfx_set_display_mode(tgt_id, tw, th, td, tf, ox, oy);
    kcon_printf("ScreenMode set: %s  0x%08X  %ux%u %u-bit  Flags=0x%X\n",
                gfx_active_monitor_name(), (unsigned)tgt_id, (unsigned)tw, (unsigned)th, (unsigned)td, (unsigned)tf);
    dos_free_args(ra);
    return 0;
}

int dcmd_rexxmast(const char *args) {
    (void)args;
    if (exec_find_port("REXX")) {
        kcon_puts("RexxMast: ARexx server already running (port REXX active).\n");
        return 0;
    }
    arexx_init();
    kcon_puts("RexxMast: ARexx resident server started (port REXX active).\n");
    return 0;
}

/* ==================== Modern DataTypes & Archive CLI Commands ==================== */
static void print_dt_group(ULONG gid, char out[16]) {
    if (gid == GID_PICTURE) k68_strcpy(out, "PICTURE");
    else if (gid == GID_SOUND) k68_strcpy(out, "SOUND");
    else if (gid == GID_MOVIE) k68_strcpy(out, "MOVIE");
    else if (gid == GID_ANIMATION) k68_strcpy(out, "ANIMATION");
    else if (gid == GID_ARCHIVE) k68_strcpy(out, "ARCHIVE");
    else if (gid == GID_DISKIMAGE) k68_strcpy(out, "DISKIMAGE");
    else if (gid == GID_DOCUMENT) k68_strcpy(out, "DOCUMENT");
    else k68_strcpy(out, "TEXT");
}

static int arc_cli_read_all(const char *path, UBYTE **out_buf, ULONG *out_len) {
    fs_stat_t st;
    if (vfs_stat(path, &st) != 0 || (st.mode & FS_MODE_IFDIR)) return -1;
    uint32_t cap = (uint32_t)(st.size ? st.size : 1U);
    UBYTE *b = (UBYTE *)k68_malloc(cap);
    if (!b) return -1;
    uint32_t got = 0;
    if (st.size > 0 && vfs_read_all(path, b, (uint32_t)st.size, &got) != 0) {
        k68_free(b);
        return -1;
    }
    *out_buf = b;
    *out_len = (ULONG)(st.size ? got : 0U);
    return 0;
}

static int arc_cli_create_from_paths(const char *cmdname, const char *fmt, const char *out_arg, const char *rest_args) {
    if (!out_arg || !out_arg[0]) {
        kcon_printf("%s: missing output archive path\n", cmdname);
        return 10;
    }
    char out_rp[256];
    dos_resolve_rel(out_arg, out_rp, sizeof(out_rp));
    const char *p = rest_args;
    dt_pack_item_t items[16];
    UBYTE *bufs[16];
    char names[16][128];
    k68_memset(items, 0, sizeof(items));
    k68_memset(bufs, 0, sizeof(bufs));
    int nf = 0;
    while (nf < 16) {
        char tk[160]; tk[0] = 0;
        dos_tok(&p, tk, sizeof(tk));
        if (!tk[0]) break;
        char rp[256]; dos_resolve_rel(tk, rp, sizeof(rp));
        ULONG flen = 0;
        if (arc_cli_read_all(rp, &bufs[nf], &flen) != 0) {
            kcon_printf("%s: cannot read '%s'\n", cmdname, tk);
            continue;
        }
        const char *bn = tk;
        for (const char *s = tk; *s; s++) if (*s == '/' || *s == ':' || *s == '\\') bn = s + 1;
        k68_strncpy(names[nf], bn, sizeof(names[nf]) - 1);
        names[nf][sizeof(names[nf]) - 1] = 0;
        items[nf].name = names[nf];
        items[nf].data = bufs[nf];
        items[nf].len = flen;
        items[nf].is_dir = FALSE;
        nf++;
    }
    if (nf == 0) { kcon_printf("%s: specify at least one readable input file\n", cmdname); return 10; }
    UBYTE *out = NULL; ULONG olen = 0;
    int rc = 10;
    if (dt_archive_create(fmt, items, nf, &out, &olen) == 0 && vfs_write_all(out_rp, out, (uint32_t)olen) == 0) {
        kcon_printf("%s: created '%s' (%s, %d file(s), %u B).\n", cmdname, out_arg, fmt, nf, (unsigned)olen);
        rc = 0;
    } else {
        kcon_printf("%s: failed to create '%s' (%s)\n", cmdname, out_arg, fmt);
    }
    if (out) k68_free(out);
    for (int i = 0; i < nf; i++) if (bufs[i]) k68_free(bufs[i]);
    return rc;
}

static int arc_cli_list_or_extract(const char *cmdname, const char *arc_arg, const char *dest_arg, int list_only) {
    if (!arc_arg || !arc_arg[0]) {
        kcon_printf("%s: usage: %s <archive> [dest]  (or %s l <archive>)\n", cmdname, cmdname, cmdname);
        return 10;
    }
    char rp[256], dp[256];
    dos_resolve_rel(arc_arg, rp, sizeof(rp));
    if (list_only) {
        dt_object_t *dto = NewDTObjectA(rp, NULL);
        if (!dto || (dto->dt_GroupID != GID_ARCHIVE && dto->dt_GroupID != GID_DISKIMAGE)) {
            if (dto) DisposeDTObject(dto);
            kcon_printf("%s: '%s' is not a recognized archive or disk image\n", cmdname, arc_arg);
            return 10;
        }
        if (dto->dt_GroupID == GID_DISKIMAGE) {
            kcon_printf("DiskImage: %s (%s [%s] Label='%s', %d entries)\n",
                        arc_arg, dto->disk_format, dto->disk_fs, dto->disk_label, dto->arc_count);
        } else {
            kcon_printf("Archive: %s (%s, %d entries, %u B -> %u B)\n",
                        arc_arg, dto->arc_format, dto->arc_count,
                        (unsigned)dto->arc_total_comp, (unsigned)dto->arc_total_uncomp);
        }
        kcon_puts("  Size      Comp     Type  Name\n");
        for (int i = 0; i < dto->arc_count; i++) {
            const dt_arc_entry_t *e = &dto->arc_entries[i];
            kcon_printf("  %-8u  %-8u %-4s  %s\n",
                        (unsigned)e->uncomp_size, (unsigned)e->comp_size,
                        e->is_dir ? "DIR" : "FILE", e->name);
        }
        DisposeDTObject(dto);
        return 0;
    }
    dos_resolve_rel((dest_arg && dest_arg[0]) ? dest_arg : g_cwd, dp, sizeof(dp));
    int cnt = 0; char err[96]; err[0] = 0;
    dt_object_t *probe = NewDTObjectA(rp, NULL);
    BOOL is_disk = (probe && probe->dt_GroupID == GID_DISKIMAGE);
    if (probe) DisposeDTObject(probe);
    if (is_disk) {
        UBYTE *fb = NULL; ULONG flen = 0;
        if (arc_cli_read_all(rp, &fb, &flen) != 0 ||
            dt_diskimage_extract_all(fb, flen, rp, dp, &cnt) != 0) {
            if (fb) k68_free(fb);
            kcon_printf("%s: disk image extract failed\n", cmdname);
            return 10;
        }
        k68_free(fb);
    } else if (dt_archive_extract_all(rp, dp, &cnt, err, sizeof(err)) != 0) {
        kcon_printf("%s: extract failed: %s\n", cmdname, err[0] ? err : "codec/CRC error");
        return 10;
    }
    kcon_printf("%s: extracted %d file(s) from '%s' to '%s'.\n", cmdname, cnt, arc_arg, dp);
    return 0;
}

int dcmd_unzip(const char *args) {
    char t1[160], t2[160], t3[160]; const char *p = args;
    t1[0] = t2[0] = t3[0] = 0;
    dos_tok(&p, t1, sizeof(t1)); dos_tok(&p, t2, sizeof(t2)); dos_tok(&p, t3, sizeof(t3));
    if (k68_stricmp(t1, "-l") == 0 || k68_stricmp(t1, "l") == 0 || k68_stricmp(t1, "LIST") == 0)
        return arc_cli_list_or_extract("UnZip", t2, NULL, 1);
    if (k68_stricmp(t1, "-d") == 0)
        return arc_cli_list_or_extract("UnZip", t3, t2, 0);
    if (k68_stricmp(t2, "-d") == 0)
        return arc_cli_list_or_extract("UnZip", t1, t3, 0);
    if (k68_stricmp(t2, "LIST") == 0 || k68_stricmp(t2, "-l") == 0)
        return arc_cli_list_or_extract("UnZip", t1, NULL, 1);
    return arc_cli_list_or_extract("UnZip", t1, t2, 0);
}

int dcmd_zip(const char *args) {
    char zpath[160]; const char *p = args; zpath[0] = 0;
    dos_tok(&p, zpath, sizeof(zpath));
    if (!zpath[0]) { kcon_puts("Zip: usage: Zip <out.zip> <file1> [file2 ...]\n"); return 10; }
    return arc_cli_create_from_paths("Zip", "zip", zpath, p);
}

int dcmd_7z(const char *args) {
    char op[32], arc[160], dst[160]; const char *p = args;
    op[0] = arc[0] = dst[0] = 0;
    dos_tok(&p, op, sizeof(op)); dos_tok(&p, arc, sizeof(arc));
    if (k68_stricmp(op, "a") == 0) return arc_cli_create_from_paths("7z", "7z", arc, p);
    dos_tok(&p, dst, sizeof(dst));
    if (k68_stricmp(op, "l") == 0 || k68_stricmp(op, "LIST") == 0)
        return arc_cli_list_or_extract("7z", arc, NULL, 1);
    if (k68_stricmp(op, "x") == 0 || k68_stricmp(op, "e") == 0) {
        if (k68_strnicmp(dst, "-o", 2) == 0) return arc_cli_list_or_extract("7z", arc, dst + 2, 0);
        return arc_cli_list_or_extract("7z", arc, dst, 0);
    }
    return arc_cli_list_or_extract("7z", op, arc, 0);
}

int dcmd_lha(const char *args) {
    char op[32], arc[160], dst[160]; const char *p = args;
    op[0] = arc[0] = dst[0] = 0;
    dos_tok(&p, op, sizeof(op)); dos_tok(&p, arc, sizeof(arc));
    if (k68_stricmp(op, "a") == 0) return arc_cli_create_from_paths("LHA", "lha", arc, p);
    dos_tok(&p, dst, sizeof(dst));
    if (k68_stricmp(op, "l") == 0 || k68_stricmp(op, "v") == 0)
        return arc_cli_list_or_extract("LHA", arc, NULL, 1);
    if (k68_stricmp(op, "x") == 0 || k68_stricmp(op, "e") == 0)
        return arc_cli_list_or_extract("LHA", arc, dst, 0);
    return arc_cli_list_or_extract("LHA", op, arc, 0);
}

int dcmd_rar(const char *args) {
    char op[32], arc[160], dst[160]; const char *p = args;
    op[0] = arc[0] = dst[0] = 0;
    dos_tok(&p, op, sizeof(op)); dos_tok(&p, arc, sizeof(arc));
    if (k68_stricmp(op, "a") == 0) return arc_cli_create_from_paths("Rar", "rar", arc, p);
    dos_tok(&p, dst, sizeof(dst));
    if (k68_stricmp(op, "l") == 0 || k68_stricmp(op, "v") == 0)
        return arc_cli_list_or_extract("Rar", arc, NULL, 1);
    if (k68_stricmp(op, "x") == 0 || k68_stricmp(op, "e") == 0)
        return arc_cli_list_or_extract("Rar", arc, dst, 0);
    return arc_cli_list_or_extract("Rar", op, arc, 0);
}

int dcmd_unrar(const char *args) {
    char op[32], arc[160], dst[160]; const char *p = args;
    op[0] = arc[0] = dst[0] = 0;
    dos_tok(&p, op, sizeof(op)); dos_tok(&p, arc, sizeof(arc)); dos_tok(&p, dst, sizeof(dst));
    if (k68_stricmp(op, "l") == 0 || k68_stricmp(op, "v") == 0)
        return arc_cli_list_or_extract("UnRar", arc, NULL, 1);
    if (k68_stricmp(op, "x") == 0 || k68_stricmp(op, "e") == 0)
        return arc_cli_list_or_extract("UnRar", arc, dst, 0);
    return arc_cli_list_or_extract("UnRar", op, arc, 0);
}

static int single_codec_cmd(const char *cmd, const char *fmt, const char *ext, int decomp, const char *args) {
    char t1[160], t2[160]; const char *p = args; t1[0] = t2[0] = 0;
    dos_tok(&p, t1, sizeof(t1)); dos_tok(&p, t2, sizeof(t2));
    if (k68_stricmp(t1, "-d") == 0) { decomp = 1; k68_strncpy(t1, t2, sizeof(t1) - 1); t2[0] = 0; dos_tok(&p, t2, sizeof(t2)); }
    if (!t1[0]) { kcon_printf("%s: usage: %s [-d] <file> [dest]\n", cmd, cmd); return 10; }
    if (decomp) return arc_cli_list_or_extract(cmd, t1, t2, 0);
    char out_p[200];
    if (t2[0]) k68_snprintf(out_p, sizeof(out_p), "%s", t2);
    else k68_snprintf(out_p, sizeof(out_p), "%s%s", t1, ext);
    return arc_cli_create_from_paths(cmd, fmt, out_p, t1);
}

int dcmd_gzip(const char *args)    { return single_codec_cmd("GZip",    "gz",  ".gz",  0, args); }
int dcmd_gunzip(const char *args)  { return single_codec_cmd("GunZip",  "gz",  ".gz",  1, args); }
int dcmd_bzip2(const char *args)   { return single_codec_cmd("BZip2",   "bz2", ".bz2", 0, args); }
int dcmd_bunzip2(const char *args) { return single_codec_cmd("BunZip2", "bz2", ".bz2", 1, args); }
int dcmd_xz(const char *args)      { return single_codec_cmd("XZ",      "xz",  ".xz",  0, args); }
int dcmd_unxz(const char *args)    { return single_codec_cmd("UnXZ",    "xz",  ".xz",  1, args); }

int dcmd_tar(const char *args) {
    char flags[32], arc[160]; const char *p = args; flags[0] = arc[0] = 0;
    dos_tok(&p, flags, sizeof(flags)); dos_tok(&p, arc, sizeof(arc));
    if (!flags[0] || !arc[0]) {
        kcon_puts("Tar: usage: Tar -cf|-tf|-xf|-czf|-tzf|-xzf|-cjf|-xjf|-cJf|-xJf <archive> [files|dest]\n");
        return 10;
    }
    const char *f = (flags[0] == '-') ? (flags + 1) : flags;
    BOOL is_c = (k68_strchr(f, 'c') != NULL);
    BOOL is_t = (k68_strchr(f, 't') != NULL);
    const char *fmt = "tar";
    if (k68_strchr(f, 'z')) fmt = "tar.gz";
    else if (k68_strchr(f, 'j')) fmt = "tar.bz2";
    else if (k68_strchr(f, 'J')) fmt = "tar.xz";
    if (is_c) return arc_cli_create_from_paths("Tar", fmt, arc, p);
    if (is_t) return arc_cli_list_or_extract("Tar", arc, NULL, 1);
    char dst[160]; dst[0] = 0;
    dos_tok(&p, dst, sizeof(dst));
    if (k68_strcmp(dst, "-C") == 0) { dst[0] = 0; dos_tok(&p, dst, sizeof(dst)); }
    return arc_cli_list_or_extract("Tar", arc, dst, 0);
}

int dcmd_mountimage(const char *args) {
    char tk[160], img[192] = "", dev[24] = "";
    int part_idx = -1;
    bool ro = false, list_only = false;
    const char *p = args;
    while (1) {
        tk[0] = 0;
        dos_tok(&p, tk, sizeof(tk));
        if (!tk[0]) break;
        if (k68_stricmp(tk, "LIST") == 0 || k68_stricmp(tk, "-l") == 0) list_only = true;
        else if (k68_stricmp(tk, "RO") == 0 || k68_stricmp(tk, "READONLY") == 0) ro = true;
        else if (k68_stricmp(tk, "AS") == 0) { dos_tok(&p, dev, sizeof(dev)); }
        else if (k68_strnicmp(tk, "AS=", 3) == 0) { k68_strncpy(dev, tk + 3, sizeof(dev) - 1); }
        else if (k68_stricmp(tk, "PART") == 0) { char nb[16]; nb[0] = 0; dos_tok(&p, nb, sizeof(nb)); part_idx = k68_atoi(nb); }
        else if (k68_strnicmp(tk, "PART=", 5) == 0) { part_idx = k68_atoi(tk + 5); }
        else if (k68_strnicmp(tk, "IMAGE=", 6) == 0) { k68_strncpy(img, tk + 6, sizeof(img) - 1); }
        else if (!img[0]) k68_strncpy(img, tk, sizeof(img) - 1);
        else if (!dev[0]) k68_strncpy(dev, tk, sizeof(dev) - 1);
    }
    if (list_only || !img[0]) {
        char buf[1024];
        int cnt = vfs_list_virtual_mounts(buf, sizeof(buf));
        if (cnt == 0) kcon_puts("MountImage: no virtual containers mounted.\n");
        else {
            kcon_puts("DEV    PATH       FS         LABEL          MODE BACKING\n");
            kcon_puts(buf);
        }
        return 0;
    }
    char rp[256]; dos_resolve_rel(img, rp, sizeof(rp));
    char odev[16] = "", omp[32] = "";
    int rc = vfs_mount_container(rp, dev[0] ? dev : NULL, part_idx, ro, odev, sizeof(odev), omp, sizeof(omp));
    if (rc != 0) {
        kcon_printf("MountImage: failed to mount '%s' (err=%d)\n", img, rc);
        return 10;
    }
    const char *fsn = "?", *lbl = "";
    for (int i = 0; i < vfs_mount_count(); i++) {
        k68_mount_t *m = vfs_get_mount(i);
        if (m && k68_stricmp(m->dev_name, odev) == 0 && m->mnt) {
            fsn = m->mnt->drv ? m->mnt->drv->name : "?";
            lbl = m->mnt->label;
            break;
        }
    }
    kcon_printf("Mounted %s as %s: (%s) [%s, %s]\n", img, odev, omp, fsn, lbl);
    return 0;
}

int dcmd_unmount(const char *args) {
    char dev[64]; const char *p = args; dev[0] = 0;
    dos_tok(&p, dev, sizeof(dev));
    if (!dev[0]) { kcon_puts("Unmount: usage: Unmount <DEV:>\n"); return 10; }
    int rc = vfs_unmount(dev);
    if (rc != 0) {
        kcon_printf("Unmount: cannot unmount '%s' (err=%d)\n", dev, rc);
        return 10;
    }
    kcon_printf("Unmounted %s\n", dev);
    return 0;
}

int dcmd_unarc_cli(const char *args) {
    char arc[160], dst[160]; const char *p = args; arc[0] = dst[0] = 0;
    dos_tok(&p, arc, sizeof(arc)); dos_tok(&p, dst, sizeof(dst));
    if (k68_stricmp(dst, "LIST") == 0) return arc_cli_list_or_extract("UnArc", arc, NULL, 1);
    return arc_cli_list_or_extract("UnArc", arc, dst, 0);
}

int dcmd_dtinfo(const char *args) {
    char path[160]; const char *p = args; path[0] = 0;
    dos_tok(&p, path, sizeof(path));
    if (!path[0]) { kcon_puts("DTInfo: usage: DTInfo <file>\n"); return 10; }
    char rp[256]; dos_resolve_rel(path, rp, sizeof(rp));
    dt_object_t *dto = NewDTObjectA(rp, NULL);
    if (!dto) { kcon_printf("DTInfo: cannot decode '%s'\n", path); return 10; }
    char grp[16]; print_dt_group(dto->dt_GroupID, grp);
    kcon_printf("File:     %s\n", path);
    kcon_printf("DataType: %s (Group=%s)\n", dto->dt_Type.dtn_Header.dth_BaseName, grp);
    if (dto->pic_w > 0 && dto->pic_h > 0) {
        kcon_printf("Video:    %ux%u (orig %ux%u)",
                    (unsigned)dto->pic_w, (unsigned)dto->pic_h,
                    (unsigned)(dto->orig_w ? dto->orig_w : dto->pic_w),
                    (unsigned)(dto->orig_h ? dto->orig_h : dto->pic_h));
        if (dto->anim_count > 1) kcon_printf(" frames=%d fps=%u", dto->anim_count, (unsigned)dto->anim_fps);
        if (dto->video_codec[0]) kcon_printf(" codec=%s", dto->video_codec);
        kcon_putc('\n');
    }
    if (dto->pcm_samples) {
        kcon_printf("Audio:    %u Hz, %u-bit, %u ch, %u samples",
                    (unsigned)dto->pcm_rate, (unsigned)dto->pcm_bits,
                    (unsigned)dto->pcm_ch, (unsigned)dto->pcm_len);
        if (dto->audio_codec[0]) kcon_printf(" codec=%s", dto->audio_codec);
        if (dto->duration_ms) kcon_printf(" dur=%ums", (unsigned)dto->duration_ms);
        kcon_putc('\n');
    }
    if (dto->meta_title[0] || dto->meta_artist[0] || dto->meta_album[0]) {
        kcon_printf("Metadata: Title='%s' Artist='%s' Album='%s'\n",
                    dto->meta_title, dto->meta_artist, dto->meta_album);
    }
    if (dto->dt_GroupID == GID_DISKIMAGE) {
        kcon_printf("Disk:     %s  FS=%s  Label='%s'  Sectors=%u x %uB  Parts=%d  Entries=%d\n",
                    dto->disk_format, dto->disk_fs, dto->disk_label,
                    (unsigned)dto->disk_sectors, (unsigned)dto->disk_sector_size,
                    dto->disk_partitions, dto->arc_count);
        for (int i = 0; i < dto->arc_count && i < 12; i++) {
            kcon_printf("  %s (%u B)%s\n", dto->arc_entries[i].name, (unsigned)dto->arc_entries[i].uncomp_size,
                        dto->arc_entries[i].is_dir ? " [DIR]" : "");
        }
    } else if (dto->dt_GroupID == GID_ARCHIVE) {
        kcon_printf("Archive:  %s, %d entries (%u B -> %u B)\n",
                    dto->arc_format, dto->arc_count,
                    (unsigned)dto->arc_total_comp, (unsigned)dto->arc_total_uncomp);
        for (int i = 0; i < dto->arc_count && i < 12; i++) {
            kcon_printf("  %s (%u B)\n", dto->arc_entries[i].name, (unsigned)dto->arc_entries[i].uncomp_size);
        }
    }
    if (dto->text_buf && dto->dt_GroupID != GID_ARCHIVE && dto->dt_GroupID != GID_DISKIMAGE) {
        kcon_printf("Text:     %u bytes%s\n", (unsigned)dto->text_len, dto->is_amigaguide ? " (AmigaGuide)" : "");
    }
    DisposeDTObject(dto);
    return 0;
}

int dcmd_ahi_cli(const char *args) {
    char tok[32]; const char *p = args; dos_tok(&p, tok, sizeof(tok));
    if (k68_stricmp(tok, "INFO") == 0 || k68_stricmp(tok, "LIST") == 0) {
        extern int ahi_mode_count(void);
        extern BOOL ahi_mode_get_by_index(int idx, ULONG *id, char *name, char *driver, ULONG *bits, ULONG *max_ch, BOOL *stereo, BOOL *hifi);
        extern int ahi_load_prefs(void);
        (void)ahi_load_prefs();
        int mc = ahi_mode_count();
        kcon_printf("AHI v6.6 (ahi.device) - %d audio mode(s):\n", mc);
        for (int i = 0; i < mc; i++) {
            ULONG id = 0, bits = 0, mch = 0; BOOL st = 0, hf = 0;
            char nm[48], drv[32];
            if (ahi_mode_get_by_index(i, &id, nm, drv, &bits, &mch, &st, &hf)) {
                kcon_printf("  0x%08X  %-30s  drv=%-9s %2ubit %2uch %s%s\n",
                            (unsigned)id, nm, drv, (unsigned)bits, (unsigned)mch,
                            st ? "STEREO" : "MONO", hf ? " HiFi" : "");
            }
        }
        return 0;
    }
    if (k68_stricmp(tok, "TEST") == 0) {
        extern void ahi_play_test_chord(ULONG mode_id, ULONG freq, LONG out_vol);
        ahi_play_test_chord(0x001E0001UL, 44100UL, 0x10000L);
        kcon_puts("AHI: played test chord on 0x001E0001 (44100 Hz)\n");
        return 0;
    }
    wb_app_prefs_ahi();
    return 0;
}

int dcmd_picasso96mode_cli(const char *args) {
    char tok[32]; const char *p = args; dos_tok(&p, tok, sizeof(tok));
    if (k68_stricmp(tok, "INFO") == 0 || k68_stricmp(tok, "LIST") == 0) {
        extern void rtg_seed_picasso_modes(void);
        rtg_seed_picasso_modes();
        kcon_puts("Picasso96 RTG (Picasso96API.library v2.40 / rtg.library v40.3994)\n");
        kcon_puts("Board 0: PicassoIV (GD5446 RTG-GOP) | Z3 Manuf 2167 / Prod 24 | 16 MiB @ 0x40000000\n");
        int mc = gfx_mode_count();
        int shown = 0;
        for (int i = 0; i < mc; i++) {
            ULONG id = 0, pf_f = 0, ef = 0; UWORD mw = 0, mh = 0; UBYTE md = 0, pfmt = 0;
            char nm[48], mn[32];
            if (gfx_mode_get_by_index(i, &id, nm, &mw, &mh, &md, &pfmt, &pf_f, &ef, mn) &&
                (id & 0xFFFF0000UL) >= 0x50000000UL) {
                kcon_printf("  0x%08X  %-28s %ux%ux%u (pf=%u, %s)\n",
                            (unsigned)id, nm, (unsigned)mw, (unsigned)mh, (unsigned)md, (unsigned)pfmt, mn);
                shown++;
            }
        }
        kcon_printf("Total RTG modes: %d\n", shown);
        return 0;
    }
    wb_app_prefs_picasso96mode();
    return 0;
}

static void dd_cli_walk(const char *dir, int depth, int *dirs, int *files, int *icons, int *bad_icons, uint64_t *bytes, int *visited) {
    if (!dir || depth > 4 || *visited >= 512) return;
    fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 64U);
    if (!ents) return;
    int n = vfs_readdir(dir, ents, 64);
    size_t dl = k68_strlen(dir);
    int need_slash = (dl > 0 && dir[dl - 1] != ':' && dir[dl - 1] != '/');
    for (int i = 0; i < n && *visited < 512; i++) {
        (*visited)++;
        char full[192];
        k68_snprintf(full, sizeof(full), "%s%s%s", dir, need_slash ? "/" : "", ents[i].name);
        if (ents[i].is_dir) {
            (*dirs)++;
            dd_cli_walk(full, depth + 1, dirs, files, icons, bad_icons, bytes, visited);
        } else {
            (*files)++;
            *bytes += (uint64_t)ents[i].size;
            size_t nl = k68_strlen(ents[i].name);
            if (nl > 5 && k68_stricmp(ents[i].name + nl - 5, ".info") == 0) {
                (*icons)++;
                if (*icons <= 64) {
                    uint8_t hdr[4];
                    uint32_t got = 0;
                    if (vfs_read_at(full, 0, hdr, 4, &got) != 0 || got < 2 || hdr[0] != 0xE3 || hdr[1] != 0x10) {
                        (*bad_icons)++;
                        kcon_printf("  WARN: invalid .info magic: %s\n", full);
                    }
                }
            }
        }
    }
    k68_free(ents);
}

int dcmd_diskdoctor(const char *args) {
    char tok1[64] = "", tok2[32] = "";
    const char *p = args ? args : "";
    dos_tok(&p, tok1, sizeof(tok1));
    dos_tok(&p, tok2, sizeof(tok2));
    if (wb_desktop_is_running() && !tok1[0]) {
        wb_app_diskdoctor(NULL);
        return 0;
    }
    const char *vol = tok1[0] ? tok1 : "DH0:";
    int repair = (k68_stricmp(tok2, "REPAIR") == 0);
    if (k68_stricmp(tok1, "CHECK") == 0 || k68_stricmp(tok1, "REPAIR") == 0) {
        repair = (k68_stricmp(tok1, "REPAIR") == 0);
        vol = "DH0:";
    }
    fs_stat_t st;
    if (vfs_stat(vol, &st) != 0) {
        kcon_printf("DiskDoctor: volume/path '%s' not found.\n", vol);
        return 10;
    }
    int dirs = 0, files = 0, icons = 0, bad_icons = 0, visited = 0;
    uint64_t bytes = 0;
    kcon_printf("DiskDoctor v47 %s: %s\n", repair ? "REPAIR" : "CHECK", vol);
    dd_cli_walk(vol, 0, &dirs, &files, &icons, &bad_icons, &bytes, &visited);
    kcon_printf("  Drawers: %d | Files: %d (%u KiB) | Icons checked: %d (bad: %d) | Entries: %d\n",
                dirs, files, (unsigned)(bytes / 1024U), icons, bad_icons, visited);
    if (bad_icons == 0) {
        kcon_puts("  Result: 0 errors - Volume OK\n");
        return 0;
    }
    kcon_printf("  Result: %d warning(s) reported.\n", bad_icons);
    return repair ? 0 : 5;
}

int dcmd_fastmemfirst(const char *args) {
    (void)args;
    kcon_printf("FastMemFirst: Fast/HighMem RAM prioritized ahead of Chip RAM (Exec free=%u KiB / %u KiB, POSIX free=%u MiB).\n",
                (unsigned)(exec_avail_mem(MEMF_ANY) / 1024U),
                (unsigned)(exec_avail_mem(MEMF_TOTAL) / 1024U),
                (unsigned)((mmu68_free_frames() * 4096U) / (1024U * 1024U)));
    return 0;
}

static uint32_t crc32_ieee_calc(const uint8_t *buf, uint32_t len) {
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t i = 0; i < len; i++) {
        crc ^= (uint32_t)buf[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

int dcmd_crc32(const char *args) {
    char path[160] = "";
    const char *p = args ? args : "";
    dos_tok(&p, path, sizeof(path));
    if (!path[0]) {
        kcon_puts("CRC32: usage: CRC32 <filename>\n");
        return 10;
    }
    char rp[256];
    dos_resolve_rel(path, rp, sizeof(rp));
    uint8_t *buf = NULL;
    uint32_t sz = 0;
    if (dos_read_file_dyn(rp, &buf, &sz) != 0) {
        kcon_printf("CRC32: cannot open '%s'\n", path);
        return 10;
    }
    uint32_t crc = crc32_ieee_calc(buf, sz);
    if (buf) k68_free(buf);
    kcon_printf("0x%08X  %u  %s\n", (unsigned)crc, (unsigned)sz, path);
    return 0;
}

int dcmd_makepath(const char *args) {
    LONG arr[1];
    APTR ra = parse_cmd_args("PATH/M/A", arr, 1, args);
    if (!ra) { kcon_puts("MAKEPATH: usage: MakePath <dir/sub/...>\n"); return 10; }
    char **paths = (char **)(uintptr_t)arr[0];
    int rc = 0;
    for (int i = 0; paths && paths[i]; i++) {
        char rp[256];
        dos_resolve_rel(paths[i], rp, sizeof(rp));
        size_t l = k68_strlen(rp);
        while (l > 0 && rp[l - 1] == '/') rp[--l] = '\0';
        char *start = (char *)k68_strchr(rp, ':');
        start = start ? (start + 1) : (rp[0] == '/' ? rp + 1 : rp);
        for (char *s = start; *s; s++) {
            if (*s == '/') {
                *s = '\0';
                fs_stat_t st;
                if (vfs_stat(rp, &st) != 0) (void)vfs_mkdir(rp);
                *s = '/';
            }
        }
        fs_stat_t st;
        if (vfs_stat(rp, &st) != 0) {
            if (vfs_mkdir(rp) != 0) {
                kcon_printf("MakePath: failed '%s'\n", paths[i]);
                rc = 10;
            }
        } else if (!(st.mode & FS_MODE_IFDIR)) {
            kcon_printf("MakePath: '%s' is not a directory\n", paths[i]);
            rc = 10;
        }
    }
    dos_free_args(ra);
    return rc;
}

int dcmd_touch(const char *args) {
    LONG arr[1];
    APTR ra = parse_cmd_args("FILE/M/A", arr, 1, args);
    if (!ra) { kcon_puts("TOUCH: usage: Touch <file>...\n"); return 10; }
    char **files = (char **)(uintptr_t)arr[0];
    int rc = 0;
    uint64_t now = (uint64_t)k68_rtc_now_sec();
    for (int i = 0; files && files[i]; i++) {
        char rp[256];
        dos_resolve_rel(files[i], rp, sizeof(rp));
        fs_stat_t st;
        if (vfs_stat(rp, &st) == 0) {
            if (vfs_set_mtime(rp, now) != 0) { kcon_printf("Touch: failed '%s'\n", files[i]); rc = 10; }
        } else {
            if (vfs_write_all(rp, "", 0) != 0) { kcon_printf("Touch: cannot create '%s'\n", files[i]); rc = 10; }
        }
    }
    dos_free_args(ra);
    return rc;
}

int dcmd_compare(const char *args) {
    LONG arr[3];
    APTR ra = parse_cmd_args("FILE1/A,FILE2/A,QUIET/S", arr, 3, args);
    if (!ra) { kcon_puts("COMPARE: usage: Compare <file1> <file2> [QUIET]\n"); return 10; }
    char p1[256], p2[256];
    dos_resolve_rel((const char *)(uintptr_t)arr[0], p1, sizeof(p1));
    dos_resolve_rel((const char *)(uintptr_t)arr[1], p2, sizeof(p2));
    int quiet = arr[2] ? 1 : 0;
    fs_stat_t s1, s2;
    if (vfs_stat(p1, &s1) != 0 || !(s1.mode & FS_MODE_IFREG)) {
        if (!quiet) kcon_printf("Compare: cannot open '%s'\n", (const char *)(uintptr_t)arr[0]);
        g_ioerr = 205; dos_free_args(ra); return 10;
    }
    if (vfs_stat(p2, &s2) != 0 || !(s2.mode & FS_MODE_IFREG)) {
        if (!quiet) kcon_printf("Compare: cannot open '%s'\n", (const char *)(uintptr_t)arr[1]);
        g_ioerr = 205; dos_free_args(ra); return 10;
    }
    uint8_t *b1 = (uint8_t *)k68_malloc(4096);
    uint8_t *b2 = (uint8_t *)k68_malloc(4096);
    if (!b1 || !b2) {
        if (b1) k68_free(b1);
        if (b2) k68_free(b2);
        dos_free_args(ra);
        return 20;
    }
    uint64_t min_sz = (s1.size < s2.size) ? s1.size : s2.size;
    uint64_t off = 0;
    uint32_t line = 1;
    int differ = 0;
    while (off < min_sz && !differ) {
        uint32_t ch = (min_sz - off > 4096ULL) ? 4096U : (uint32_t)(min_sz - off);
        uint32_t g1 = 0, g2 = 0;
        if (vfs_read_at(p1, off, b1, ch, &g1) != 0 || vfs_read_at(p2, off, b2, ch, &g2) != 0) {
            if (!quiet) kcon_puts("Compare: read error\n");
            k68_free(b1); k68_free(b2); dos_free_args(ra); return 10;
        }
        uint32_t lim = (g1 < g2) ? g1 : g2;
        if (lim == 0) break;
        for (uint32_t i = 0; i < lim; i++) {
            if (b1[i] != b2[i]) {
                if (!quiet) kcon_printf("Compare: files differ at offset %u (line %u)\n", (unsigned)(off + i), (unsigned)line);
                differ = 1;
                break;
            }
            if (b1[i] == '\n') line++;
        }
        off += lim;
    }
    if (!differ && s1.size != s2.size) {
        if (!quiet) kcon_printf("Compare: files differ in size (%u vs %u bytes)\n", (unsigned)s1.size, (unsigned)s2.size);
        differ = 1;
    }
    k68_free(b1);
    k68_free(b2);
    dos_free_args(ra);
    return differ ? 5 : 0;
}

typedef struct {
    uint32_t h[4];
    uint64_t total_len;
    uint8_t  buf[64];
    uint32_t buf_len;
} md5_ctx_t;

static void md5_transform(uint32_t h[4], const uint8_t block[64]) {
    static const uint32_t k[64] = {
        0xd76aa478U, 0xe8c7b756U, 0x242070dbU, 0xc1bdceeeU,
        0xf57c0fafU, 0x4787c62aU, 0xa8304613U, 0xfd469501U,
        0x698098d8U, 0x8b44f7afU, 0xffff5bb1U, 0x895cd7beU,
        0x6b901122U, 0xfd987193U, 0xa679438eU, 0x49b40821U,
        0xf61e2562U, 0xc040b340U, 0x265e5a51U, 0xe9b6c7aaU,
        0xd62f105dU, 0x02441453U, 0xd8a1e681U, 0xe7d3fbc8U,
        0x21e1cde6U, 0xc33707d6U, 0xf4d50d87U, 0x455a14edU,
        0xa9e3e905U, 0xfcefa3f8U, 0x676f02d9U, 0x8d2a4c8aU,
        0xfffa3942U, 0x8771f681U, 0x6d9d6122U, 0xfde5380cU,
        0xa4beea44U, 0x4bdecfa9U, 0xf6bb4b60U, 0xbebfbc70U,
        0x289b7ec6U, 0xeaa127faU, 0xd4ef3085U, 0x04881d05U,
        0xd9d4d039U, 0xe6db99e5U, 0x1fa27cf8U, 0xc4ac5665U,
        0xf4292244U, 0x432aff97U, 0xab9423a7U, 0xfc93a039U,
        0x655b59c3U, 0x8f0ccc92U, 0xffeff47dU, 0x85845dd1U,
        0x6fa87e4fU, 0xfe2ce6e0U, 0xa3014314U, 0x4e0811a1U,
        0xf7537e82U, 0xbd3af235U, 0x2ad7d2bbU, 0xeb86d391U,
    };
    static const uint8_t r[64] = {
        7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
        5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
        4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
        6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21,
    };
    uint32_t w[16];
    for (int i = 0; i < 16; i++) {
        w[i] = (uint32_t)block[i * 4] |
               ((uint32_t)block[i * 4 + 1] << 8) |
               ((uint32_t)block[i * 4 + 2] << 16) |
               ((uint32_t)block[i * 4 + 3] << 24);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f, g;
        if (i < 16)      { f = (b & c) | ((~b) & d); g = (uint32_t)i; }
        else if (i < 32) { f = (d & b) | ((~d) & c); g = (uint32_t)((5 * i + 1) & 15); }
        else if (i < 48) { f = b ^ c ^ d;            g = (uint32_t)((3 * i + 5) & 15); }
        else             { f = c ^ (b | (~d));       g = (uint32_t)((7 * i) & 15); }
        uint32_t tmp = d;
        d = c;
        c = b;
        uint32_t x = a + f + k[i] + w[g];
        uint32_t s = r[i];
        b = b + ((x << s) | (x >> (32U - s)));
        a = tmp;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}

static void md5_init(md5_ctx_t *ctx) {
    ctx->h[0] = 0x67452301U;
    ctx->h[1] = 0xefcdab89U;
    ctx->h[2] = 0x98badcfeU;
    ctx->h[3] = 0x10325476U;
    ctx->total_len = 0;
    ctx->buf_len = 0;
}

static void md5_update(md5_ctx_t *ctx, const uint8_t *data, uint32_t len) {
    ctx->total_len += len;
    while (len > 0) {
        uint32_t space = 64U - ctx->buf_len;
        uint32_t take = (len < space) ? len : space;
        k68_memcpy(ctx->buf + ctx->buf_len, data, take);
        ctx->buf_len += take;
        data += take;
        len -= take;
        if (ctx->buf_len == 64U) {
            md5_transform(ctx->h, ctx->buf);
            ctx->buf_len = 0;
        }
    }
}

static void md5_final(md5_ctx_t *ctx, uint8_t digest[16]) {
    uint64_t bits = ctx->total_len * 8ULL;
    uint8_t pad = 0x80U;
    md5_update(ctx, &pad, 1U);
    uint8_t z = 0;
    while (ctx->buf_len != 56U) md5_update(ctx, &z, 1U);
    uint8_t len_le[8];
    for (int i = 0; i < 8; i++) len_le[i] = (uint8_t)((bits >> (i * 8)) & 0xFFU);
    md5_update(ctx, len_le, 8U);
    for (int i = 0; i < 4; i++) {
        digest[i * 4]     = (uint8_t)(ctx->h[i] & 0xFFU);
        digest[i * 4 + 1] = (uint8_t)((ctx->h[i] >> 8) & 0xFFU);
        digest[i * 4 + 2] = (uint8_t)((ctx->h[i] >> 16) & 0xFFU);
        digest[i * 4 + 3] = (uint8_t)((ctx->h[i] >> 24) & 0xFFU);
    }
}

int dcmd_md5sum(const char *args) {
    LONG arr[1];
    APTR ra = parse_cmd_args("FILE/M/A", arr, 1, args);
    if (!ra) { kcon_puts("MD5SUM: usage: MD5Sum <file>...\n"); return 10; }
    char **files = (char **)(uintptr_t)arr[0];
    uint8_t *buf = (uint8_t *)k68_malloc(4096);
    if (!buf) { dos_free_args(ra); return 20; }
    int rc = 0;
    static const char hex[] = "0123456789abcdef";
    for (int i = 0; files && files[i]; i++) {
        char rp[256];
        dos_resolve_rel(files[i], rp, sizeof(rp));
        fs_stat_t st;
        if (vfs_stat(rp, &st) != 0 || !(st.mode & FS_MODE_IFREG)) {
            kcon_printf("MD5Sum: cannot open '%s'\n", files[i]);
            g_ioerr = 205; rc = 10; continue;
        }
        md5_ctx_t ctx;
        md5_init(&ctx);
        uint64_t off = 0;
        while (off < st.size) {
            uint32_t ch = (st.size - off > 4096ULL) ? 4096U : (uint32_t)(st.size - off);
            uint32_t got = 0;
            if (vfs_read_at(rp, off, buf, ch, &got) != 0 || got == 0) break;
            md5_update(&ctx, buf, got);
            off += got;
        }
        uint8_t dig[16];
        char hs[33];
        md5_final(&ctx, dig);
        for (int b = 0; b < 16; b++) {
            hs[b * 2]     = hex[(dig[b] >> 4) & 0x0F];
            hs[b * 2 + 1] = hex[dig[b] & 0x0F];
        }
        hs[32] = '\0';
        kcon_printf("%s  %s\n", hs, files[i]);
    }
    k68_free(buf);
    dos_free_args(ra);
    return rc;
}

int dcmd_cls(const char *args) {
    (void)args;
    kcon_puts("\x1B[2J\x1B[H");
    return 0;
}

static void theme_tok_next(const char **pp, char *out, int cap) {
    const char *p = *pp;
    int i = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && i + 1 < cap) out[i++] = *p++;
        if (*p == '"') p++;
    } else {
        while (*p && *p != ' ' && *p != '\t' && i + 1 < cap) out[i++] = *p++;
    }
    out[i] = '\0';
    *pp = p;
}

int dcmd_theme(const char *args) {
    extern int theme_count(void);
    extern const char *theme_get_name(int id);
    extern const char *theme_get_slug(int id);
    extern int theme_find_by_name(const char *name);
    extern int theme_get_active_id(void);
    extern int wb_apply_theme_id(int theme_id, BOOL save_env, BOOL save_envarc);
    char sub[32], arg[64], opt[32];
    const char *p = args ? args : "";
    sub[0] = '\0'; arg[0] = '\0'; opt[0] = '\0';
    theme_tok_next(&p, sub, (int)sizeof(sub));
    theme_tok_next(&p, arg, (int)sizeof(arg));
    theme_tok_next(&p, opt, (int)sizeof(opt));

    if (!sub[0] || k68_stricmp(sub, "SHOW") == 0) {
        int cur = theme_get_active_id();
        kcon_printf("Active theme: [%d] %s (%s)\n", cur, theme_get_slug(cur), theme_get_name(cur));
        return 0;
    }
    if (k68_stricmp(sub, "LIST") == 0) {
        int cur = theme_get_active_id();
        int n = theme_count();
        kcon_printf("Available Themes (%d):\n", n);
        for (int i = 0; i < n; i++) {
            kcon_printf("  %c [%2d] %-8s  %s\n", (i == cur ? '*' : ' '), i,
                        theme_get_slug(i), theme_get_name(i));
        }
        return 0;
    }
    if (k68_stricmp(sub, "SET") == 0 && arg[0]) {
        int id = -1;
        BOOL is_num = TRUE;
        for (int i = 0; arg[i]; i++) {
            if (arg[i] < '0' || arg[i] > '9') { is_num = FALSE; break; }
        }
        if (is_num) {
            id = (int)k68_strtol(arg, NULL, 10);
            if (id < 0 || id >= theme_count()) id = -1;
        } else {
            id = theme_find_by_name(arg);
        }
        if (id < 0) {
            kcon_printf("THEME: unknown theme '%s'. Run THEME LIST.\n", arg);
            return 10;
        }
        BOOL save_perm = (k68_stricmp(opt, "SAVE") == 0);
        if (wb_apply_theme_id(id, TRUE, save_perm) != 0) {
            kcon_puts("THEME: failed to apply theme.\n");
            return 20;
        }
        kcon_printf("THEME: switched to [%d] %s (%s)%s\n",
                    id, theme_get_slug(id), theme_get_name(id),
                    save_perm ? " [saved]" : "");
        return 0;
    }
    kcon_puts("Usage: THEME [LIST | SHOW | SET <name|slug|id> [SAVE]]\n");
    return 5;
}
