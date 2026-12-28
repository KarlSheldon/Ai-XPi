#include "amigados_int.h"
#include "workbench_apps.h"
#include "datatypes/datatypes.h"
#include "libraries/diskfont.h"
#include "utility/date.h"

/* Complete Clean-Room AmigaDOS 3.1/3.2 Shell, Variable/Backtick Expansion,
 * Universal Redirection, Pipelines, Aliases, Resident Table, Search Path,
 * +s Script Auto-Exec, and Full Execute Scripting Engine! */

extern int rx_cli_rx(const char *args);
extern int rx_cli_rxc(const char *args);
extern int rx_cli_rxlib(const char *args);
extern int rx_cli_rxset(const char *args);
extern int rx_cli_trace(int on);
extern int rx_cli_hi(void);
extern int rx_cli_tco(void);
extern int rx_cli_tcc(void);
extern int rx_cli_waitforport(const char *name);
extern BPTR dos_Open(const char *name, LONG mode);
extern BOOL dos_Close(BPTR fh_b);
extern LONG dos_Read(BPTR fh_b, APTR buf, LONG len);
extern LONG dos_Write(BPTR fh_b, CONST_APTR buf, LONG len);
extern BOOL dos_IsFileSystem(const char *name);

char g_cwd[256]    = "SYS:";
char g_prompt[64]  = "%N.%S> ";
int  g_last_rc     = 0;
int  g_failat      = 10;
int  g_ioerr       = 0;
int  g_dos_stack_sz = 32768;
static int g_quit_shell = 0;

dos_kv_t g_dos_local_vars[DOS_MAX_VARS];
int      g_dos_lvar_cnt = 0;
dos_kv_t g_dos_aliases[DOS_MAX_VARS];
int      g_dos_alias_cnt = 0;
char     g_dos_residents[DOS_MAX_RESIDENTS][32];
BPTR     g_dos_res_segs[DOS_MAX_RESIDENTS];
char     g_dos_res_paths[DOS_MAX_RESIDENTS][128];
int      g_dos_res_cnt = 0;
char     g_dos_paths[DOS_MAX_PATHS][96];
int      g_dos_path_cnt = 0;

static int g_alias_depth = 0;

/* Interactive command history ring buffer */
#define DOS_HIST_MAX 32
static char g_dos_hist[DOS_HIST_MAX][256];
static int  g_dos_hist_cnt = 0;

void dos_history_record(const char *line) {
    if (!line || !line[0]) return;
    if (g_dos_hist_cnt > 0 && k68_strcmp(g_dos_hist[g_dos_hist_cnt - 1], line) == 0) return;
    if (g_dos_hist_cnt < DOS_HIST_MAX) {
        k68_strncpy(g_dos_hist[g_dos_hist_cnt], line, sizeof(g_dos_hist[0]) - 1);
        g_dos_hist[g_dos_hist_cnt][sizeof(g_dos_hist[0]) - 1] = '\0';
        g_dos_hist_cnt++;
    } else {
        for (int i = 1; i < DOS_HIST_MAX; i++) {
            k68_strcpy(g_dos_hist[i - 1], g_dos_hist[i]);
        }
        k68_strncpy(g_dos_hist[DOS_HIST_MAX - 1], line, sizeof(g_dos_hist[0]) - 1);
        g_dos_hist[DOS_HIST_MAX - 1][sizeof(g_dos_hist[0]) - 1] = '\0';
    }
}

/* Nested IF stack frame */
#define MAX_IF_DEPTH 16
typedef struct {
    int parent_skip;
    int active;   /* 1 if this branch is currently executing */
    int taken;    /* 1 if a branch of this IF has already executed */
} if_frame_t;

/* Interactive (top-level) IF stack */
static if_frame_t g_top_if[MAX_IF_DEPTH];
static int        g_top_if_depth = 0;

/* Script context stack (heap-allocated per Execute call, max depth 8) */
#define MAX_SCRIPT_DEPTH 8
#define MAX_SCRIPT_LINES 512
#define MAX_SCRIPT_LABS  64
#define MAX_SCRIPT_KEYS  16
#define MAX_SKIP_JUMPS   10000

typedef struct {
    char name[32];
    int  line_idx;
} script_lab_t;

typedef struct {
    char name[32];
    char alias[32];
    char def_val[96];
    char val[160];
    int  is_s, is_n, is_m, is_f;
} script_key_t;

typedef struct {
    char        *raw;
    char        *lines[MAX_SCRIPT_LINES];
    int          nlines;
    int          pc;
    int          next_pc;
    int          jumped;
    int          quit_req;
    int          quit_rc;
    int          skip_jumps;
    char         bra;
    char         ket;
    char         dol;
    char         dot;
    script_key_t keys[MAX_SCRIPT_KEYS];
    int          nkeys;
    script_lab_t labs[MAX_SCRIPT_LABS];
    int          nlabs;
    if_frame_t   ifs[MAX_IF_DEPTH];
    int          if_depth;
} script_ctx_t;

static script_ctx_t *g_script_stk[MAX_SCRIPT_DEPTH];
static int           g_script_depth = 0;

/* ==================== Shared Helpers (exported via amigados_int.h) ==================== */
void dos_tok(const char **p, char *out, size_t max) {
    if (!p || !*p || !out || max == 0) return;
    while (**p == ' ' || **p == '\t') (*p)++;
    size_t i = 0;
    if (**p == '"') {
        (*p)++;
        while (**p && **p != '"' && i + 1 < max) {
            if (**p == '*' && (*p)[1]) {
                (*p)++;
                char c = *(*p)++;
                if (c == 'n' || c == 'N') c = '\n';
                else if (c == 'e' || c == 'E') c = 0x1B;
                else if (c == 't' || c == 'T') c = '\t';
                out[i++] = c;
            } else {
                out[i++] = *(*p)++;
            }
        }
        if (**p == '"') (*p)++;
    } else {
        while (**p && **p != ' ' && **p != '\t' && **p != '\r' && **p != '\n' && i + 1 < max) {
            out[i++] = *(*p)++;
        }
    }
    out[i] = '\0';
}

void dos_trim_nl(char *s) {
    if (!s) return;
    size_t l = k68_strlen(s);
    while (l && (s[l - 1] == '\n' || s[l - 1] == '\r' || s[l - 1] == ' ' || s[l - 1] == '\t')) {
        s[--l] = '\0';
    }
}

void dos_unescape(const char *in, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    size_t o = 0;
    for (const char *p = in ? in : ""; *p && o + 1 < out_sz; ) {
        if (*p == '*' && p[1]) {
            p++;
            char c = *p++;
            if (c == 'n' || c == 'N') c = '\n';
            else if (c == 'e' || c == 'E') c = 0x1B;
            else if (c == 't' || c == 'T') c = '\t';
            out[o++] = c;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
}

int dos_has_wildcard(const char *s) {
    if (!s) return 0;
    for (; *s; s++) {
        if (*s == '#' || *s == '?' || *s == '*' || *s == '(' || *s == ')' ||
            *s == '|' || *s == '~' || *s == '[' || *s == ']' || *s == '%') {
            return 1;
        }
    }
    return 0;
}

void dos_resolve_rel(const char *in, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (!in || !in[0]) { k68_strncpy(out, g_cwd, out_sz); return; }
    if (k68_strchr(in, ':') || in[0] == '/') {
        k68_strncpy(out, in, out_sz);
        return;
    }
    dos_join_amiga(g_cwd, in, out, out_sz);
}

void dos_join_amiga(const char *base, const char *name, char *out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    if (!base || !base[0]) { k68_strncpy(out, name ? name : "", out_sz); return; }
    if (!name || !name[0]) { k68_strncpy(out, base, out_sz); return; }
    size_t bl = k68_strlen(base);
    int need_slash = (base[bl - 1] != ':' && base[bl - 1] != '/');
    k68_snprintf(out, out_sz, "%s%s%s", base, need_slash ? "/" : "", name);
}

void dos_split_dir_pat(const char *spec, char *dir_out, size_t dsz, char *pat_out, size_t psz) {
    if (!spec || !spec[0]) {
        k68_strncpy(dir_out, g_cwd, dsz);
        k68_strncpy(pat_out, "#?", psz);
        return;
    }
    const char *last_sep = NULL;
    for (const char *s = spec; *s; s++) {
        if (*s == '/' || *s == ':') last_sep = s;
    }
    if (!last_sep) {
        k68_strncpy(dir_out, g_cwd, dsz);
        k68_strncpy(pat_out, spec, psz);
        return;
    }
    size_t dl = (size_t)(last_sep - spec) + 1;
    if (*last_sep == '/' && dl > 1 && spec[dl - 2] != ':') dl--;
    if (dl >= dsz) dl = dsz - 1;
    k68_memcpy(dir_out, spec, dl);
    dir_out[dl] = '\0';
    if (dir_out[0] != '/' && !k68_strchr(dir_out, ':')) {
        char tmp[256];
        dos_join_amiga(g_cwd, dir_out, tmp, sizeof(tmp));
        k68_strncpy(dir_out, tmp, dsz);
    }
    k68_strncpy(pat_out, last_sep + 1, psz);
}

void dos_format_prot(uint32_t prot, char out[9]) {
    /* AmigaOS active-high: h=0x80, s=0x40, p=0x20, a=0x10; active-low: r=0x08, w=0x04, e=0x02, d=0x01 */
    out[0] = (prot & 0x80U) ? 'h' : '-';
    out[1] = (prot & 0x40U) ? 's' : '-';
    out[2] = (prot & 0x20U) ? 'p' : '-';
    out[3] = (prot & 0x10U) ? 'a' : '-';
    out[4] = (prot & 0x08U) ? '-' : 'r';
    out[5] = (prot & 0x04U) ? '-' : 'w';
    out[6] = (prot & 0x02U) ? '-' : 'e';
    out[7] = (prot & 0x01U) ? '-' : 'd';
    out[8] = '\0';
}

void dos_format_amiga_date(uint64_t unix_sec, char *date_out, size_t dsz, char *time_out, size_t tsz, int with_day) {
    static const char *const days[7] = { "Sunday","Monday","Tuesday","Wednesday","Thursday","Friday","Saturday" };
    static const char *const mons[12] = { "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec" };
    uint32_t am = (unix_sec > 252460800ULL) ? (uint32_t)(unix_sec - 252460800ULL) : 0U;
    struct ClockData cd;
    Amiga2Date(am, &cd);
    const char *mon = (cd.month >= 1 && cd.month <= 12) ? mons[cd.month - 1] : "Jan";
    const char *day = (cd.wday < 7) ? days[cd.wday] : "Sunday";
    if (date_out && dsz) {
        if (with_day) k68_snprintf(date_out, dsz, "%s %02u-%s-%02u", day, cd.mday, mon, cd.year % 100U);
        else          k68_snprintf(date_out, dsz, "%02u-%s-%02u", cd.mday, mon, cd.year % 100U);
    }
    if (time_out && tsz) {
        k68_snprintf(time_out, tsz, "%02u:%02u:%02u", cd.hour, cd.min, cd.sec);
    }
}

int dos_read_file_dyn(const char *path, uint8_t **out_buf, uint32_t *out_sz) {
    if (out_buf) *out_buf = NULL;
    if (out_sz)  *out_sz = 0;
    fs_stat_t st;
    if (vfs_stat(path, &st) != 0 || !(st.mode & FS_MODE_IFREG)) return -1;
    uint32_t sz = (st.size > 262144ULL) ? 262144U : (uint32_t)st.size;
    uint8_t *buf = (uint8_t *)k68_malloc(sz + 1U);
    if (!buf) return -1;
    uint32_t got = 0;
    if (sz > 0 && vfs_read_at(path, 0, buf, sz, &got) != 0) {
        k68_free(buf);
        return -1;
    }
    buf[got] = '\0';
    *out_buf = buf;
    *out_sz  = got;
    return 0;
}

int dos_append_file(const char *path, const void *data, uint32_t len) {
    fs_stat_t st;
    uint64_t off = 0;
    if (vfs_stat(path, &st) == 0 && (st.mode & FS_MODE_IFREG)) {
        off = st.size;
    } else {
        return vfs_write_all(path, data, len);
    }
    uint32_t wr = 0;
    return vfs_write_at(path, off, data, len, &wr);
}

/* ==================== Variables & Initialization ==================== */
int dos_get_var(const char *name, char *out, size_t sz, int global) {
    if (!name || !out || sz == 0) return -1;
    if (!global) {
        for (int i = 0; i < g_dos_lvar_cnt; i++) {
            if (k68_stricmp(g_dos_local_vars[i].name, name) == 0) {
                k68_strncpy(out, g_dos_local_vars[i].val, sz);
                return 0;
            }
        }
    }
    char ep[96];
    k68_snprintf(ep, sizeof(ep), "ENV:%s", name);
    uint32_t got = 0;
    if (vfs_read_all(ep, out, (uint32_t)(sz - 1), &got) == 0) {
        out[got] = '\0';
        return 0;
    }
    return -1;
}

int dos_set_var(const char *name, const char *val, int global) {
    if (!name || !name[0]) return -1;
    if (!val) val = "";
    if (global) {
        char ep[96];
        k68_snprintf(ep, sizeof(ep), "ENV:%s", name);
        return vfs_write_all(ep, val, (uint32_t)k68_strlen(val));
    }
    for (int i = 0; i < g_dos_lvar_cnt; i++) {
        if (k68_stricmp(g_dos_local_vars[i].name, name) == 0) {
            k68_strncpy(g_dos_local_vars[i].val, val, sizeof(g_dos_local_vars[i].val) - 1);
            return 0;
        }
    }
    if (g_dos_lvar_cnt < DOS_MAX_VARS) {
        k68_strncpy(g_dos_local_vars[g_dos_lvar_cnt].name, name, 31);
        k68_strncpy(g_dos_local_vars[g_dos_lvar_cnt].val, val, sizeof(g_dos_local_vars[0].val) - 1);
        g_dos_lvar_cnt++;
        return 0;
    }
    return -1;
}

int dos_unset_var(const char *name, int global) {
    if (!name || !name[0]) return -1;
    if (global) {
        char ep[96];
        k68_snprintf(ep, sizeof(ep), "ENV:%s", name);
        return vfs_unlink(ep);
    }
    for (int i = 0; i < g_dos_lvar_cnt; i++) {
        if (k68_stricmp(g_dos_local_vars[i].name, name) == 0) {
            g_dos_local_vars[i] = g_dos_local_vars[--g_dos_lvar_cnt];
            return 0;
        }
    }
    return -1;
}

void dos_init(void) {
    k68_strcpy(g_cwd, "SYS:");
    k68_strcpy(g_prompt, "%N.%S> ");
    g_last_rc = 0; g_failat = 10; g_ioerr = 0;
    g_dos_lvar_cnt = g_dos_alias_cnt = g_dos_res_cnt = 0;
    g_top_if_depth = 0;
    g_script_depth = 0;
    g_dos_path_cnt = 0;
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:C");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:System");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:Utilities");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:Tools");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:Prefs");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:Rexxc");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:REXX");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:Tests");
    k68_strcpy(g_dos_paths[g_dos_path_cnt++], "SYS:S");
    dos_set_var("Workbench", "40.42", 1);
    dos_set_var("Kickstart", "40.68", 1);
    dos_set_var("Language", "english", 1);
}

static void print_prompt(void) {
    char out[128];
    size_t o = 0;
    for (const char *p = g_prompt; *p && o + 2 < sizeof(out); ) {
        if (*p == '%' && p[1]) {
            p++;
            char c = *p++;
            if (c == 'N' || c == 'n') { out[o++] = '1'; }
            else if (c == 'S' || c == 's') {
                size_t l = k68_strlen(g_cwd);
                if (o + l >= sizeof(out)) l = sizeof(out) - 1 - o;
                k68_memcpy(out + o, g_cwd, l);
                o += l;
            } else if (c == 'R' || c == 'r') {
                char num[16];
                k68_snprintf(num, sizeof(num), "%d", g_last_rc);
                size_t l = k68_strlen(num);
                if (o + l >= sizeof(out)) l = sizeof(out) - 1 - o;
                k68_memcpy(out + o, num, l);
                o += l;
            } else if (c == 'E' || c == 'e') {
                out[o++] = 0x1B;
            } else if (c == 'D' || c == 'd') {
                char dstr[24], tstr[16];
                dos_format_amiga_date(k68_rtc_now_sec(), dstr, sizeof(dstr), tstr, sizeof(tstr), 0);
                size_t l = k68_strlen(dstr);
                if (o + l >= sizeof(out)) l = sizeof(out) - 1 - o;
                k68_memcpy(out + o, dstr, l);
                o += l;
            } else if (c == 'T' || c == 't') {
                char dstr[24], tstr[16];
                dos_format_amiga_date(k68_rtc_now_sec(), dstr, sizeof(dstr), tstr, sizeof(tstr), 0);
                size_t l = k68_strlen(tstr);
                if (o + l >= sizeof(out)) l = sizeof(out) - 1 - o;
                k68_memcpy(out + o, tstr, l);
                o += l;
            } else if (c == 'F' || c == 'f') {
                char num[16];
                k68_snprintf(num, sizeof(num), "%d", g_failat);
                size_t l = k68_strlen(num);
                if (o + l >= sizeof(out)) l = sizeof(out) - 1 - o;
                k68_memcpy(out + o, num, l);
                o += l;
            } else if (c == '%') {
                out[o++] = '%';
            } else {
                out[o++] = '%';
                out[o++] = c;
            }
        } else if (*p == '*' && (p[1] == 'N' || p[1] == 'n')) {
            out[o++] = '\n';
            p += 2;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    kcon_puts(out);
}

/* ==================== IF Stack Helpers ==================== */
static if_frame_t *cur_if_stk(int **depth_out) {
    if (g_script_depth > 0) {
        script_ctx_t *sc = g_script_stk[g_script_depth - 1];
        *depth_out = &sc->if_depth;
        return sc->ifs;
    }
    *depth_out = &g_top_if_depth;
    return g_top_if;
}

static int cur_if_skipping(void) {
    int *dp = NULL;
    if_frame_t *stk = cur_if_stk(&dp);
    return (*dp > 0) ? !stk[*dp - 1].active : 0;
}

static int eval_if_condition(const char *args) {
    const char *p = args;
    char t[10][128];
    int nt = 0;
    int use_val = 0;
    while (nt < 10) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        dos_tok(&p, t[nt], sizeof(t[nt]));
        if (k68_stricmp(t[nt], "NOREQ") == 0) continue;
        if (k68_stricmp(t[nt], "VAL") == 0) { use_val = 1; continue; }
        nt++;
    }
    if (nt == 0) return 0;
    int idx = 0;
    int neg = 0;
    if (k68_stricmp(t[idx], "NOT") == 0) { neg = 1; idx++; }
    if (idx >= nt) return 0;

    int res = 0;
    if (k68_stricmp(t[idx], "WARN") == 0)       res = (g_last_rc >= 5);
    else if (k68_stricmp(t[idx], "ERROR") == 0) res = (g_last_rc >= 10);
    else if (k68_stricmp(t[idx], "FAIL") == 0)  res = (g_last_rc >= 20);
    else if (k68_stricmp(t[idx], "EXISTS") == 0 && idx + 1 < nt) {
        char spec[256];
        dos_resolve_rel(t[idx + 1], spec, sizeof(spec));
        if (dos_has_wildcard(spec)) {
            char dir[256], pat[128], pbuf[256];
            dos_split_dir_pat(spec, dir, sizeof(dir), pat, sizeof(pat));
            dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
            fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 128);
            if (ents) {
                int n = vfs_readdir(dir, ents, 128);
                for (int i = 0; i < n; i++) {
                    if (dos_match_pattern(pbuf, ents[i].name, TRUE)) { res = 1; break; }
                }
                k68_free(ents);
            }
        } else {
            fs_stat_t st;
            res = (vfs_stat(spec, &st) == 0);
        }
    } else if (idx + 2 < nt) {
        const char *lhs = t[idx];
        const char *op  = t[idx + 1];
        const char *rhs = t[idx + 2];
        long lv = k68_strtol(lhs, NULL, 0);
        long rv = k68_strtol(rhs, NULL, 0);
        int cmp = use_val ? (lv < rv ? -1 : (lv > rv ? 1 : 0)) : k68_stricmp(lhs, rhs);
        if (k68_stricmp(op, "EQ") == 0)      res = (cmp == 0);
        else if (k68_stricmp(op, "NE") == 0) res = (cmp != 0);
        else if (k68_stricmp(op, "GT") == 0) res = (cmp > 0);
        else if (k68_stricmp(op, "GE") == 0) res = (cmp >= 0);
        else if (k68_stricmp(op, "LT") == 0) res = (cmp < 0);
        else if (k68_stricmp(op, "LE") == 0) res = (cmp <= 0);
        else res = (k68_atoi(lhs) != 0);
    } else {
        res = (k68_atoi(t[idx]) != 0);
    }
    return neg ? !res : res;
}

/* ==================== Variable & Backtick Expansion ==================== */
static void lookup_var_value(const char *name, char *out, size_t sz, int *found) {
    *found = 0;
    if (k68_stricmp(name, "RC") == 0) {
        k68_snprintf(out, sz, "%d", g_last_rc); *found = 1; return;
    }
    if (k68_stricmp(name, "Result2") == 0) {
        k68_snprintf(out, sz, "%d", g_ioerr); *found = 1; return;
    }
    if (k68_stricmp(name, "Process") == 0) {
        k68_strcpy(out, "1"); *found = 1; return;
    }
    if (k68_stricmp(name, "Prompt") == 0) {
        k68_strncpy(out, g_prompt, sz - 1); out[sz - 1] = '\0'; *found = 1; return;
    }
    if (k68_stricmp(name, "FailAt") == 0) {
        k68_snprintf(out, sz, "%d", g_failat); *found = 1; return;
    }
    if (dos_get_var(name, out, sz, 0) == 0) {
        *found = 1;
    }
}

static void expand_vars_and_backticks(const char *in, char *out, size_t out_sz) {
    char tmp[512];
    size_t o = 0;
    int in_dq = 0;
    for (const char *p = in; *p && o + 1 < sizeof(tmp); ) {
        if (*p == '"' && (p == in || p[-1] != '*')) { in_dq = !in_dq; tmp[o++] = *p++; continue; }
        /* Literal escapes for writing scripts via Echo */
        if (*p == '*' && p[1] == '`') { tmp[o++] = '`'; p += 2; continue; }
        if (*p == '$' && p[1] == '$') { tmp[o++] = '$'; p += 2; continue; }
        /* Backtick command substitution */
        if (*p == '`') {
            const char *end = k68_strchr(p + 1, '`');
            if (end) {
                char sub[256];
                size_t sl = (size_t)(end - (p + 1));
                if (sl >= sizeof(sub)) sl = sizeof(sub) - 1;
                k68_memcpy(sub, p + 1, sl);
                sub[sl] = '\0';
                char *cap = (char *)k68_malloc(4096);
                size_t clen = 0;
                if (cap) {
                    int saved_rc = g_last_rc;
                    kcon_capture_push(cap, 4095, &clen, 0);
                    (void)dos_run_command_line(sub);
                    kcon_capture_pop();
                    g_last_rc = saved_rc;
                    while (clen > 0 && (cap[clen - 1] == '\n' || cap[clen - 1] == '\r')) clen--;
                    for (size_t i = 0; i < clen && o + 1 < sizeof(tmp); i++) {
                        tmp[o++] = (cap[i] == '\n' || cap[i] == '\r') ? ' ' : cap[i];
                    }
                    k68_free(cap);
                }
                p = end + 1;
                continue;
            }
        }
        /* Variable expansion: $var or ${var} */
        if (*p == '$') {
            const char *np = p + 1;
            int braced = 0;
            if (*np == '{') { braced = 1; np++; }
            char vname[40];
            size_t vi = 0;
            while (*np && vi + 1 < sizeof(vname)) {
                char c = *np;
                int ok = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-');
                if (!ok) break;
                vname[vi++] = *np++;
            }
            vname[vi] = '\0';
            if (vi > 0 && (!braced || *np == '}')) {
                if (braced) np++;
                char vval[160];
                int found = 0;
                lookup_var_value(vname, vval, sizeof(vval), &found);
                if (found) {
                    size_t vl = k68_strlen(vval);
                    if (o + vl >= sizeof(tmp)) vl = sizeof(tmp) - 1 - o;
                    k68_memcpy(tmp + o, vval, vl);
                    o += vl;
                    p = np;
                    continue;
                }
            }
        }
        tmp[o++] = *p++;
    }
    tmp[o] = '\0';
    (void)in_dq;
    k68_strncpy(out, tmp, out_sz);
}

/* Strip ';' comments outside double quotes (apostrophes are normal chars in AmigaDOS) */
static void strip_comment(char *line) {
    int in_dq = 0;
    for (char *q = line; *q; q++) {
        if (*q == '*' && in_dq && q[1]) { q++; continue; }
        if (*q == '"') in_dq = !in_dq;
        else if (*q == ';' && !in_dq) { *q = '\0'; break; }
    }
    dos_trim_nl(line);
}

/* ==================== Execute Scripting Engine ==================== */
static void script_subst_params(const script_ctx_t *sc, const char *in, char *out, size_t out_sz) {
    size_t o = 0;
    for (const char *p = in; *p && o + 1 < out_sz; ) {
        if (*p == sc->bra) {
            const char *end = k68_strchr(p + 1, sc->ket);
            if (end) {
                char spec[128];
                size_t sl = (size_t)(end - (p + 1));
                if (sl >= sizeof(spec)) sl = sizeof(spec) - 1;
                k68_memcpy(spec, p + 1, sl);
                spec[sl] = '\0';

                /* {$$} / <$$> unique script process/depth ID */
                if (spec[0] == sc->dol && spec[1] == sc->dol && spec[2] == '\0') {
                    char idb[16];
                    k68_snprintf(idb, sizeof(idb), "%d", g_script_depth);
                    size_t il = k68_strlen(idb);
                    if (o + il >= out_sz) il = out_sz - 1 - o;
                    k68_memcpy(out + o, idb, il);
                    o += il;
                    p = end + 1;
                    continue;
                }

                char *dol = k68_strchr(spec, sc->dol);
                char inline_def[96] = "";
                if (dol) {
                    *dol = '\0';
                    k68_strncpy(inline_def, dol + 1, sizeof(inline_def) - 1);
                }
                int matched = 0;
                for (int i = 0; i < sc->nkeys; i++) {
                    if (k68_stricmp(sc->keys[i].name, spec) == 0 ||
                        (sc->keys[i].alias[0] && k68_stricmp(sc->keys[i].alias, spec) == 0)) {
                        const char *v = sc->keys[i].val[0] ? sc->keys[i].val :
                                        (inline_def[0] ? inline_def : sc->keys[i].def_val);
                        size_t vl = k68_strlen(v);
                        if (o + vl >= out_sz) vl = out_sz - 1 - o;
                        k68_memcpy(out + o, v, vl);
                        o += vl;
                        matched = 1;
                        break;
                    }
                }
                if (!matched && inline_def[0]) {
                    size_t vl = k68_strlen(inline_def);
                    if (o + vl >= out_sz) vl = out_sz - 1 - o;
                    k68_memcpy(out + o, inline_def, vl);
                    o += vl;
                } else if (!matched) {
                    int has_redir_chars = (k68_strchr(spec, ' ') != NULL ||
                                           k68_strchr(spec, '\t') != NULL ||
                                           k68_strchr(spec, ':') != NULL ||
                                           k68_strchr(spec, '/') != NULL);
                    if (sc->nkeys == 0 || has_redir_chars) {
                        /* Leave untouched so shell redirection like <RAM:in >RAM:out is preserved */
                        out[o++] = *p++;
                        continue;
                    }
                }
                p = end + 1;
                continue;
            }
        }
        out[o++] = *p++;
    }
    out[o] = '\0';
}

static int parse_script_dot_directive(script_ctx_t *sc, const char *line, const char *argstr) {
    const char *p = line + 1;
    char dir[24];
    dos_tok(&p, dir, sizeof(dir));
    while (*p == ' ' || *p == '\t') p++;
    if (k68_stricmp(dir, "BRA") == 0 && *p) { sc->bra = *p; return 0; }
    if (k68_stricmp(dir, "KET") == 0 && *p) { sc->ket = *p; return 0; }
    if ((k68_stricmp(dir, "DOL") == 0 || k68_stricmp(dir, "DOLLAR") == 0) && *p) { sc->dol = *p; return 0; }
    if (k68_stricmp(dir, "DOT") == 0 && *p) { sc->dot = *p; return 0; }
    if (k68_stricmp(dir, "DEF") == 0 || k68_stricmp(dir, "DEFAULT") == 0) {
        char kname[32], dval[96];
        dos_tok(&p, kname, sizeof(kname));
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '"') {
            dos_tok(&p, dval, sizeof(dval));
        } else {
            k68_strncpy(dval, p, sizeof(dval) - 1);
            dval[sizeof(dval) - 1] = '\0';
            dos_trim_nl(dval);
        }
        for (int i = 0; i < sc->nkeys; i++) {
            if (k68_stricmp(sc->keys[i].name, kname) == 0 ||
                (sc->keys[i].alias[0] && k68_stricmp(sc->keys[i].alias, kname) == 0)) {
                k68_strncpy(sc->keys[i].def_val, dval, sizeof(sc->keys[i].def_val) - 1);
                return 0;
            }
        }
        return 0;
    }
    if (k68_stricmp(dir, "KEY") == 0 || k68_stricmp(dir, "K") == 0) {
        /* Parse comma-separated template names/aliases/modifiers and match via dos_read_args! */
        char tmpl[192];
        k68_strncpy(tmpl, p, sizeof(tmpl) - 1);
        tmpl[sizeof(tmpl) - 1] = '\0';
        dos_trim_nl(tmpl);
        const char *tp = tmpl;
        sc->nkeys = 0;
        while (*tp && sc->nkeys < MAX_SCRIPT_KEYS) {
            while (*tp == ' ' || *tp == '\t' || *tp == ',') tp++;
            if (!*tp) break;
            char seg[64];
            size_t si = 0;
            while (*tp && *tp != ',' && si + 1 < sizeof(seg)) seg[si++] = *tp++;
            seg[si] = '\0';
            script_key_t *sk = &sc->keys[sc->nkeys];
            k68_memset(sk, 0, sizeof(*sk));
            /* Extract /S /N /M /F modifiers */
            char *sl = seg;
            while ((sl = (char *)k68_strchr(sl, '/')) != NULL) {
                char mc = sl[1];
                if (mc >= 'a' && mc <= 'z') mc = (char)(mc - 32);
                if (mc == 'S') sk->is_s = 1;
                else if (mc == 'N') sk->is_n = 1;
                else if (mc == 'M') sk->is_m = 1;
                else if (mc == 'F') sk->is_f = 1;
                *sl = '\0';
                sl++;
            }
            char *eq = (char *)k68_strchr(seg, '=');
            if (eq) {
                *eq = '\0';
                char *n1 = seg;
                char *n2 = eq + 1;
                while (*n1 == ' ' || *n1 == '\t') n1++;
                dos_trim_nl(n1);
                while (*n2 == ' ' || *n2 == '\t') n2++;
                dos_trim_nl(n2);
                k68_strncpy(sk->name, n2[0] ? n2 : n1, 31);
                if (n2[0] && n1[0]) k68_strncpy(sk->alias, n1, 31);
            } else {
                char *n1 = seg;
                while (*n1 == ' ' || *n1 == '\t') n1++;
                dos_trim_nl(n1);
                k68_strncpy(sk->name, n1, 31);
            }
            if (sk->name[0]) sc->nkeys++;
        }
        if (sc->nkeys > 0) {
            LONG arr[MAX_SCRIPT_KEYS];
            k68_memset(arr, 0, sizeof(arr));
            APTR ra = dos_read_args(tmpl, arr, argstr ? argstr : "");
            if (!ra) {
                LONG err = dos_ioerr();
                char fbuf[128];
                dos_Fault(err, NULL, fbuf, sizeof(fbuf));
                g_ioerr = (int)err;
                kcon_printf("Execute: %s\n", fbuf);
                return 10;
            }
            for (int i = 0; i < sc->nkeys; i++) {
                if (!arr[i]) continue;
                script_key_t *sk = &sc->keys[i];
                if (sk->is_s) {
                    if (arr[i] != 0) k68_strncpy(sk->val, sk->name, sizeof(sk->val) - 1);
                } else if (sk->is_n) {
                    LONG nv = *(LONG *)(uintptr_t)arr[i];
                    k68_snprintf(sk->val, sizeof(sk->val), "%ld", (long)nv);
                } else if (sk->is_m) {
                    char **mv = (char **)(uintptr_t)arr[i];
                    size_t vo = 0;
                    sk->val[0] = '\0';
                    for (int m = 0; mv && mv[m] && vo + 1 < sizeof(sk->val); m++) {
                        if (m > 0 && vo + 1 < sizeof(sk->val)) sk->val[vo++] = ' ';
                        size_t ml = k68_strlen(mv[m]);
                        if (vo + ml >= sizeof(sk->val)) ml = sizeof(sk->val) - 1 - vo;
                        k68_memcpy(sk->val + vo, mv[m], ml);
                        vo += ml;
                    }
                    sk->val[vo] = '\0';
                } else {
                    k68_strncpy(sk->val, (const char *)(uintptr_t)arr[i], sizeof(sk->val) - 1);
                }
            }
            dos_free_args(ra);
        }
    }
    return 0;
}

int dos_exec_script_file(const char *path, const char *argstr) {
    if (!path || !path[0]) return 10;
    if (g_script_depth >= MAX_SCRIPT_DEPTH) {
        kcon_puts("Execute: script nesting too deep\n");
        return 20;
    }
    char full[256];
    dos_resolve_rel(path, full, sizeof(full));
    uint8_t *raw = NULL;
    uint32_t sz = 0;
    if (dos_read_file_dyn(full, &raw, &sz) != 0) {
        kcon_printf("Execute: cannot open '%s'\n", path);
        g_ioerr = 205;
        return 10;
    }
    script_ctx_t *sc = (script_ctx_t *)k68_zalloc(sizeof(*sc));
    if (!sc) { k68_free(raw); return 20; }
    sc->raw = (char *)raw;
    sc->bra = '<'; sc->ket = '>'; sc->dol = '$'; sc->dot = '.';

    /* Split into line array and pre-scan LAB labels */
    char *s = sc->raw;
    while (*s && sc->nlines < MAX_SCRIPT_LINES) {
        sc->lines[sc->nlines] = s;
        while (*s && *s != '\n') s++;
        if (*s == '\n') *s++ = '\0';
        size_t ll = k68_strlen(sc->lines[sc->nlines]);
        if (ll > 0 && sc->lines[sc->nlines][ll - 1] == '\r') sc->lines[sc->nlines][ll - 1] = '\0';

        const char *lp = sc->lines[sc->nlines];
        while (*lp == ' ' || *lp == '\t') lp++;
        char kw[32];
        dos_tok(&lp, kw, sizeof(kw));
        if (k68_stricmp(kw, "LAB") == 0 && sc->nlabs < MAX_SCRIPT_LABS) {
            char lname[32];
            dos_tok(&lp, lname, sizeof(lname));
            if (lname[0]) {
                k68_strncpy(sc->labs[sc->nlabs].name, lname, 31);
                sc->labs[sc->nlabs].line_idx = sc->nlines;
                sc->nlabs++;
            }
        }
        sc->nlines++;
    }

    int saved_failat = g_failat;
    g_script_stk[g_script_depth++] = sc;

    int rc = 0;
    for (sc->pc = 0; sc->pc < sc->nlines; ) {
        sc->next_pc = sc->pc + 1;
        sc->jumped = 0;
        const char *raw_ln = sc->lines[sc->pc];
        const char *lp = raw_ln;
        while (*lp == ' ' || *lp == '\t') lp++;
        if (!*lp || *lp == ';') { sc->pc = sc->next_pc; continue; }
        if (*lp == sc->dot) {
            int drc = parse_script_dot_directive(sc, lp, argstr);
            if (drc != 0) { rc = drc; break; }
            sc->pc = sc->next_pc;
            continue;
        }
        /* Assemble '+' line continuations (not preceded by '*', not comments/directives) */
        char joined[768];
        k68_strncpy(joined, raw_ln, sizeof(joined) - 1);
        joined[sizeof(joined) - 1] = '\0';
        for (;;) {
            size_t jl = k68_strlen(joined);
            while (jl > 0 && (joined[jl - 1] == ' ' || joined[jl - 1] == '\t' || joined[jl - 1] == '\r')) {
                joined[--jl] = '\0';
            }
            if (jl > 0 && joined[jl - 1] == '+' && (jl == 1 || joined[jl - 2] != '*') && sc->next_pc < sc->nlines) {
                joined[--jl] = '\0';
                const char *cont = sc->lines[sc->next_pc++];
                while (*cont == ' ' || *cont == '\t') cont++;
                if (jl + 1 < sizeof(joined)) joined[jl++] = ' ';
                size_t cl = k68_strlen(cont);
                if (jl + cl >= sizeof(joined)) cl = sizeof(joined) - 1 - jl;
                k68_memcpy(joined + jl, cont, cl);
                joined[jl + cl] = '\0';
            } else {
                break;
            }
        }
        char sub_ln[768];
        script_subst_params(sc, joined, sub_ln, sizeof(sub_ln));
        if (!cur_if_skipping()) {
            char eb[16];
            if (dos_get_var("Echo", eb, sizeof(eb), 0) == 0 && k68_stricmp(eb, "ON") == 0) {
                kcon_printf("%s\n", sub_ln);
            }
        }
        rc = dos_run_command_line(sub_ln);
        if (sc->quit_req) { rc = sc->quit_rc; break; }
        if (sc->jumped) {
            sc->pc = sc->next_pc;
            continue;
        }
        if (rc >= g_failat && g_failat > 0) {
            kcon_printf("%s failed returncode %d\n", sub_ln, rc);
            break;
        }
        sc->pc = sc->next_pc;
    }

    g_script_depth--;
    g_failat = saved_failat;
    g_last_rc = rc;
    k68_free(sc->raw);
    k68_free(sc);
    return rc;
}

static int c_execute(const char *args) {
    char path[128];
    const char *p = args;
    dos_tok(&p, path, sizeof(path));
    if (!path[0]) { kcon_puts("Execute: missing script name\n"); return 10; }
    while (*p == ' ' || *p == '\t') p++;
    char full[256];
    dos_resolve_rel(path, full, sizeof(full));
    fs_stat_t st;
    if (vfs_stat(full, &st) != 0 && !k68_strchr(path, ':') && path[0] != '/') {
        char spath[256];
        k68_snprintf(spath, sizeof(spath), "S:%s", path);
        if (vfs_stat(spath, &st) == 0) return dos_exec_script_file(spath, p);
    }
    return dos_exec_script_file(path, p);
}

/* ==================== Built-In Command Table ==================== */
static const char *const g_builtin_names[] = {
    "DIR","LS","LIST","CD","ASSIGN","MAKEDIR","MKDIR","MAKEPATH","DELETE","RM","COPY","RENAME",
    "MAKELINK","PROTECT","FILENOTE","SETDATE","TOUCH","TYPE","SEARCH","SORT","JOIN",
    "COMPARE","DIFF","MD5SUM","CRC32","ECHO","EVAL","DATE","VERSION","CPU","AVAIL","INFO",
    "SET","GET","UNSET","SETENV","GETENV","UNSETENV","ALIAS","UNALIAS","RESIDENT","PATH",
    "PROMPT","FAILAT","STACK","WHY","FAULT","STATUS","WHICH","WAIT","IF","ELSE","ENDIF",
    "EXECUTE","LAB","SKIP","ENDSKIP","ASK","QUIT","ENDCLI","ENDSHELL","RUN",
    "SETECHO","HISTORY","CLS","SHELL","CLI",
    "LOADWB","ADDDATATYPES","IPREFS","CONCLIP","FIXFONTS","MOUNT","LIBS","DEVS",
    "RELABEL","LOCK","ADDBUFFERS","BINDDRIVERS","SETPATCH","SETCLOCK","SETFONT",
    "SETKEYBOARD","SETMAP","INSTALL","DISKCHANGE","CHANGETASKPRI","BREAK",
    "MAGTAPE","NEWCLI","NEWSHELL","ED","EDIT","OPEN","WBRUN","FLUSH",
    "GROUP","OWNER","ICONX","LOADMONDRVS","REMRAD","REQUESTCHOICE","REQUESTFILE",
    "REQUESTSTRING","CPUCHECK","SETCPU","LOADMODULE","LOADRESOURCE","DACONTROL",
    "FIND","HELP","DISKCOPY","DISKDOCTOR","NOFASTMEM","FASTMEMFIRST","SHOWCONFIG","MORE","SCREENMODE","REXXMAST",
    "UNZIP","ZIP","7Z","UN7Z","LHA","DTINFO","UNARC",
    "MOUNTIMAGE","UNMOUNT","DISMOUNT","RAR","UNRAR","GZIP","GUNZIP","BZIP2","BUNZIP2","XZ","UNXZ","TAR",
    "HDPART","FORMAT","HDINSTALL","KMODCTL","PLUGINCTL","POSIXSH",
    "IFCONFIG","PING","NETSTAT","WGET","NSLOOKUP","HTTPSERVE",
    "INITPRINTER","PRINTFILES","GRAPHICDUMP","PRINTPREVIEW","PRINTDIALOG",
    "PRINTERPREFS","PRINTER","PRINTERGFX",
    "MIDICTL","MIDIPLAY","MIDIPREFS","MIDI","SCANNER","SCANNERPREFS","SCAN",
    "DOWNLOADSPREFS","GDRIVEPREFS","MOUNTGDRIVE","DOWNLOADS",
    "AMIGAWEB","AMIGAWEBIRC","AMITELNET","AMIGAFTP60","AMIJS","AMIWORK",
    "AMIGAMARKDOWN","AMIGAJSON","AMIGAPDF",
    "BP7IDE","BP","FP","BPC","TPC","FPC",
    "MUI","MUIPREFS","PSI","HIGHMEM","RAD","MEMPREFS",
    "AHI","PICASSO96MODE","PICASSO96",
    "RX","RXC","RXLIB","RXSET","TS","TE","HI","TCO","TCC","WAITFORPORT",
    "SHUTDOWN","REBOOT",
    NULL
};

static const struct { const char *cmd; const char *tmpl; } g_cmd_templates[] = {
    { "DIR", "DIR,OPT/K,ALL/S,DIRS/S,FILES/S,INTER/S,WIDE/S" },
    { "LS",  "DIR,OPT/K,ALL/S,DIRS/S,FILES/S,INTER/S,WIDE/S" },
    { "LIST", "DIR/M,P=PAT/K,KEYS/S,DATES/S,NODATES/S,TO/K,SUB/K,SINCE/K,UPTO/K,QUICK/S,BLOCK/S,NOHEAD/S,FILES/S,DIRS/S,LFORMAT/K,ALL/S,SORT/K" },
    { "CD", "DIR" },
    { "ASSIGN", "NAME,TARGET/M,LIST/S,EXISTS/S,DISMOUNT/S,DEFER/S,PATH/S,ADD/S,REMOVE/S,VOLS/S,DIRS/S,DEVICES/S" },
    { "MAKEDIR", "NAME/M/A" },
    { "MKDIR", "NAME/M/A" },
    { "MAKEPATH", "PATH/M/A" },
    { "DELETE", "FILE/M/A,ALL/S,QUIET/S,FORCE/S" },
    { "RM", "FILE/M/A,ALL/S,QUIET/S,FORCE/S" },
    { "COPY", "FROM/M,TO,ALL/S,QUIET/S,BUF=BUFFER/K/N,CLONE/S,DATES/S,NOPRO/S,COM/S,NOREQ/S,MAKEDIR/S" },
    { "RENAME", "FROM/M,TO=AS,QUIET/S" },
    { "MAKELINK", "FROM/A,TO/A,HARD/S,SOFT/S,FORCE/S" },
    { "PROTECT", "FILE/A,FLAGS,ADD/S,SUB/S,ALL/S,QUIET/S,GROUP/S,OTHER/S" },
    { "FILENOTE", "FILE/A,COMMENT,ALL/S,QUIET/S" },
    { "SETDATE", "FILE/A,DATE,TIME,ALL/S" },
    { "TOUCH", "FILE/M/A" },
    { "TYPE", "FROM/M/A,TO/K,OPT/K,HEX/S,NUMBER/S" },
    { "SEARCH", "FROM/M,SEARCH,ALL/S,NONUM/S,QUIET/S,QUICK/S,FILE/S,PATTERN/S,CASE/S" },
    { "SORT", "FROM/A,TO/A,COLSTART/K/N,CASE/S,NUMERIC/S,REVERSE/S" },
    { "JOIN", "FILE/M/A,AS=TO/K/A" },
    { "COMPARE", "FILE1/A,FILE2/A,QUIET/S" },
    { "DIFF", "FILE1/A,FILE2/A,QUIET/S" },
    { "MD5SUM", "FILE/M/A" },
    { "CRC32", "FILE/A" },
    { "ECHO", "STRING/M,NOLINE/S,FIRST/K/N,LEN/K/N,TO/K" },
    { "EVAL", "VALUE1/A,OP,VALUE2,TO/K,LFORMAT/K" },
    { "DATE", "DAY,DATE,TIME,TO/K" },
    { "VERSION", "NAME,VERSION/N,REVISION/N,FILE/S,FULL/S,UNIT/N,RES/S" },
    { "CPU", "CACHE/S,NOCACHE/S,INSTCACHE/S,NOINSTCACHE/S,DATACACHE/S,NODATACACHE/S,BURST/S,NOBURST/S,COPYBACK/S,NOCOPYBACK/S,FASTROM/S,NOFASTROM/S,CHECK/K" },
    { "AVAIL", "CHIP/S,FAST/S,TOTAL/S,FLUSH/S,HUMAN/S" },
    { "INFO", "DEVICE" },
    { "SET", "NAME,STRING/F" },
    { "GET", "NAME/A" },
    { "UNSET", "NAME/A" },
    { "SETENV", "SAVE/S,NAME,STRING/F" },
    { "GETENV", "NAME/A" },
    { "UNSETENV", "NAME/A,SAVE/S" },
    { "ALIAS", "NAME,STRING/F" },
    { "UNALIAS", "NAME/A" },
    { "RESIDENT", "NAME,FILE,REMOVE/S,ADD/S,REPLACE/S,PURE/S,SYSTEM/S" },
    { "PATH", "PATH/M,ADD/S,SHOW/S,RESET/S,REMOVE/S,QUIET/S" },
    { "PROMPT", "PROMPT" },
    { "FAILAT", "RCLIM/N" },
    { "STACK", "SIZE/N" },
    { "WHY", "" },
    { "FAULT", "CODES/M/N" },
    { "STATUS", "PROCESS/N,FULL/S,TCB/S,CLI=ALL/S,COM=COMMAND/K" },
    { "WHICH", "FILE/A,NORES/S,RES/S,ALL/S" },
    { "WAIT", "TIME/N,SEC/S,MIN/S,UNTIL/K" },
    { "IF", "NOT/S,WARN/S,ERROR/S,FAIL/S,EQ/K,NE/K,GT/K,GE/K,LT/K,LE/K,VAL/S,EXISTS/S,NOREQ/S" },
    { "EXECUTE", "FILE/A,ARGS/F" },
    { "LAB", "LABEL/A" },
    { "SKIP", "LABEL,BACK/S" },
    { "ENDSKIP", "" },
    { "ASK", "PROMPT/A" },
    { "QUIT", "RC/N" },
    { "RUN", "QUIET/S,COMMAND/F" },
    { "SETECHO", "ON/S,OFF/S" },
    { "HISTORY", "CLEAR/S" },
    { "CLS", "" },
    { "ADDBUFFERS", "DRIVE/A,BUFFERS/N" },
    { "BREAK", "PROCESS/A,C/S,D/S,E/S,F/S,ALL/S" },
    { "CHANGETASKPRI", "PRI/A/N,PROCESS" },
    { "INSTALL", "DRIVE/A,NOBOOT/S,CHECK/S" },
    { "LOCK", "DRIVE/A,ON/S,OFF/S,PASSKEY" },
    { "RELABEL", "DRIVE/A,NAME/A" },
    { "SETCLOCK", "OPT,LOAD/S,SAVE/S" },
    { "SETFONT", "NAME/A,SIZE/A/N,SCALE/S" },
    { "SETKEYBOARD", "KEYMAP" },
    { "GROUP", "FILE/A,GROUP/A,ALL/S" },
    { "OWNER", "FILE/A,OWNER/A,ALL/S" },
    { "REQUESTCHOICE", "TITLE/A,BODY/A,GADGETS/A,PUBSCREEN/K" },
    { "REQUESTFILE", "DRAWER,FILE,TITLE/K" },
    { "REQUESTSTRING", "TITLE/A,BODY/A,DEFAULT/K" },
    { "OPEN", "PATH/A" },
    { "WBRUN", "APP/A,ARGS/F" },
    { "FIND", "PATH,PATTERN" },
    { "HELP", "TOPIC" },
    { "DISKCOPY", "FROM/A,TO/A" },
    { "DISKDOCTOR", "VOL,CHECK/S,REPAIR/S" },
    { "FASTMEMFIRST", "" },
    { "NOFASTMEM", "" },
    { "FLUSH", "" },
    { "MOUNT", "DEVICE/M,FROM/K,QUIET/S" },
    { "DACONTROL", "UNIT/N,INSERT/K,EJECT/S,START/S,STOP/S,WRITEPROTECT/S,INFO/S" },
    { "SETCPU", "CPU,FPU/K,MMU/K,FPCR/K,MAP/K,CHECK/K,RUN/F,RESET/S,DUMP/S,CACHE/S,NOCACHE/S,INSTCACHE/S,NOINSTCACHE/S,DATACACHE/S,NODATACACHE/S,COPYBACK/S,NOCOPYBACK/S,BRANCHCACHE/S,NOBRANCHCACHE/S,SUPERSCALAR/S,NOSUPERSCALAR/S,JIT/S,NOJIT/S,MOVESR/S,NOMOVESR/S,ADDR24/S,NOADDR24/S,SELFMOD/S,NOSELFMOD/S,ISP/S,NOISP/S,FPSP/S,NOFPSP/S,FASTROM/S,NOFASTROM/S,ENFORCER/S,NOENFORCER/S,QUIET/S" },
    { "FORMAT", "DRIVE/A,NAME/K,FFS/S,PFS3/S,QUICK/S" },
    { NULL, NULL }
};

int dcmd_setecho(const char *args) {
    char tok[16]; tok[0] = '\0';
    const char *p = args ? args : "";
    dos_tok(&p, tok, sizeof(tok));
    if (!tok[0]) {
        char v[16];
        if (dos_get_var("Echo", v, sizeof(v), 0) == 0 && k68_stricmp(v, "ON") == 0) kcon_puts("ON\n");
        else kcon_puts("OFF\n");
        return 0;
    }
    if (k68_stricmp(tok, "ON") == 0) { (void)dos_set_var("Echo", "ON", 0); return 0; }
    if (k68_stricmp(tok, "OFF") == 0) { (void)dos_set_var("Echo", "OFF", 0); return 0; }
    kcon_puts("SetEcho: usage: SetEcho [ON|OFF]\n");
    return 10;
}

int dcmd_history(const char *args) {
    char tok[16]; tok[0] = '\0';
    const char *p = args ? args : "";
    dos_tok(&p, tok, sizeof(tok));
    if (k68_stricmp(tok, "CLEAR") == 0) {
        g_dos_hist_cnt = 0;
        return 0;
    }
    for (int i = 0; i < g_dos_hist_cnt; i++) {
        kcon_printf("%d: %s\n", i + 1, g_dos_hist[i]);
    }
    return 0;
}

int dos_is_builtin_cmd(const char *cmd) {
    if (!cmd || !cmd[0]) return 0;
    for (int i = 0; g_builtin_names[i]; i++) {
        if (k68_stricmp(g_builtin_names[i], cmd) == 0) return 1;
    }
    return 0;
}

static int c_skip(const char *args) {
    if (g_script_depth <= 0) return 5;
    script_ctx_t *sc = g_script_stk[g_script_depth - 1];
    const char *p = args;
    char t1[32], t2[32];
    t1[0] = '\0'; t2[0] = '\0';
    dos_tok(&p, t1, sizeof(t1));
    dos_tok(&p, t2, sizeof(t2));
    int back = 0;
    const char *label = t1;
    if (k68_stricmp(t1, "BACK") == 0) { back = 1; label = t2; }
    else if (k68_stricmp(t2, "BACK") == 0) { back = 1; label = t1; }
    /* No-label SKIP: jump to next ENDSKIP line, or EOF if none exists */
    if (!label[0]) {
        int found = -1;
        for (int i = sc->pc + 1; i < sc->nlines; i++) {
            const char *lp = sc->lines[i];
            while (*lp == ' ' || *lp == '\t') lp++;
            char kw[24]; kw[0] = '\0';
            dos_tok(&lp, kw, sizeof(kw));
            if (k68_stricmp(kw, "ENDSKIP") == 0) { found = i; break; }
        }
        sc->if_depth = 0;
        sc->next_pc = (found >= 0) ? (found + 1) : sc->nlines;
        sc->jumped = 1;
        return 0;
    }
    int target = -1;
    if (back) {
        for (int i = sc->nlabs - 1; i >= 0; i--) {
            if (k68_stricmp(sc->labs[i].name, label) == 0 && sc->labs[i].line_idx <= sc->pc) {
                target = sc->labs[i].line_idx;
                break;
            }
        }
    } else {
        for (int i = 0; i < sc->nlabs; i++) {
            if (k68_stricmp(sc->labs[i].name, label) == 0 && sc->labs[i].line_idx >= sc->pc) {
                target = sc->labs[i].line_idx;
                break;
            }
        }
    }
    if (target < 0) {
        kcon_printf("SKIP: label '%s' not found\n", label);
        g_ioerr = 205;
        return 20;
    }
    if (++sc->skip_jumps > MAX_SKIP_JUMPS) {
        kcon_puts("SKIP: loop limit exceeded\n");
        return 20;
    }
    sc->if_depth = 0; /* Clear any IF frames opened inside skipped scope */
    sc->next_pc = target + 1;
    sc->jumped = 1;
    return 0;
}

static int c_ask(const char *args) {
    if (args && args[0]) {
        char pr[192];
        const char *p = args;
        dos_tok(&p, pr, sizeof(pr));
        kcon_puts(pr);
        kcon_putc(' ');
    }
    char line[64];
    kcon_readline(line, sizeof(line));
    if (line[0] == 'y' || line[0] == 'Y') return 5; /* Authentic AmigaDOS Ask WARN=5 */
    return 0;
}

/* ==================== Core Command Dispatch (no pipes/redir) ==================== */
int dos_dispatch_builtin_cmd(const char *cmd, const char *args) {
    /* Universal <Command> ? ReadArgs template help */
    if (args) {
        const char *qp = args;
        while (*qp == ' ' || *qp == '\t') qp++;
        if (qp[0] == '?') {
            const char *qr = qp + 1;
            while (*qr == ' ' || *qr == '\t') qr++;
            if (*qr == '\0') {
                for (int i = 0; g_cmd_templates[i].cmd; i++) {
                    if (k68_stricmp(g_cmd_templates[i].cmd, cmd) == 0) {
                        kcon_printf("%s\n", g_cmd_templates[i].tmpl);
                        return 0;
                    }
                }
            }
        }
    }
    if (k68_stricmp(cmd, "DIR") == 0 || k68_stricmp(cmd, "LS") == 0) return dcmd_dir(args);
    if (k68_stricmp(cmd, "LIST") == 0)      return dcmd_list(args);
    if (k68_stricmp(cmd, "CD") == 0)        return dcmd_cd(args);
    if (k68_stricmp(cmd, "ASSIGN") == 0)    return dcmd_assign(args);
    if (k68_stricmp(cmd, "MAKEDIR") == 0 || k68_stricmp(cmd, "MKDIR") == 0) return dcmd_makedir(args);
    if (k68_stricmp(cmd, "MAKEPATH") == 0)  return dcmd_makepath(args);
    if (k68_stricmp(cmd, "DELETE") == 0 || k68_stricmp(cmd, "RM") == 0)     return dcmd_delete(args);
    if (k68_stricmp(cmd, "COPY") == 0)      return dcmd_copy(args);
    if (k68_stricmp(cmd, "RENAME") == 0)    return dcmd_rename(args);
    if (k68_stricmp(cmd, "MAKELINK") == 0)  return dcmd_makelink(args);
    if (k68_stricmp(cmd, "PROTECT") == 0)   return dcmd_protect(args);
    if (k68_stricmp(cmd, "FILENOTE") == 0)  return dcmd_filenote(args);
    if (k68_stricmp(cmd, "SETDATE") == 0)   return dcmd_setdate(args);
    if (k68_stricmp(cmd, "TOUCH") == 0)     return dcmd_touch(args);
    if (k68_stricmp(cmd, "COMPARE") == 0 || k68_stricmp(cmd, "DIFF") == 0) return dcmd_compare(args);
    if (k68_stricmp(cmd, "MD5SUM") == 0)    return dcmd_md5sum(args);
    if (k68_stricmp(cmd, "CLS") == 0)       return dcmd_cls(args);
    if (k68_stricmp(cmd, "SETECHO") == 0)   return dcmd_setecho(args);
    if (k68_stricmp(cmd, "HISTORY") == 0)   return dcmd_history(args);
    if (k68_stricmp(cmd, "SHELL") == 0 || k68_stricmp(cmd, "CLI") == 0) return dcmd_newcli(args);
    if (k68_stricmp(cmd, "TYPE") == 0)      return dcmd_type(args);
    if (k68_stricmp(cmd, "SEARCH") == 0)    return dcmd_search(args);
    if (k68_stricmp(cmd, "SORT") == 0)      return dcmd_sort(args);
    if (k68_stricmp(cmd, "JOIN") == 0)      return dcmd_join(args);
    if (k68_stricmp(cmd, "ECHO") == 0)      return dcmd_echo(args);
    if (k68_stricmp(cmd, "EVAL") == 0)      return dcmd_eval(args);
    if (k68_stricmp(cmd, "DATE") == 0)      return dcmd_date(args);
    if (k68_stricmp(cmd, "VERSION") == 0)   return dcmd_version(args);
    if (k68_stricmp(cmd, "CPU") == 0)       return dcmd_cpu(args);
    if (k68_stricmp(cmd, "AVAIL") == 0)     return dcmd_avail(args);
    if (k68_stricmp(cmd, "INFO") == 0)      return dcmd_info(args);
    if (k68_stricmp(cmd, "SET") == 0)       return dcmd_set(args);
    if (k68_stricmp(cmd, "GET") == 0)       return dcmd_get(args);
    if (k68_stricmp(cmd, "UNSET") == 0)     return dcmd_unset(args);
    if (k68_stricmp(cmd, "SETENV") == 0)    return dcmd_setenv(args);
    if (k68_stricmp(cmd, "GETENV") == 0)    return dcmd_getenv(args);
    if (k68_stricmp(cmd, "UNSETENV") == 0)  return dcmd_unsetenv(args);
    if (k68_stricmp(cmd, "PATH") == 0)      return dcmd_path(args);
    if (k68_stricmp(cmd, "RESIDENT") == 0)  return dcmd_resident(args);
    if (k68_stricmp(cmd, "WHICH") == 0)     return dcmd_which(args);
    if (k68_stricmp(cmd, "FAULT") == 0)     return dcmd_fault(args);
    if (k68_stricmp(cmd, "WHY") == 0)       return dcmd_why(args);
    if (k68_stricmp(cmd, "STATUS") == 0)    return dcmd_status(args);
    if (k68_stricmp(cmd, "WAIT") == 0)      return dcmd_wait(args);
    if (k68_stricmp(cmd, "ALIAS") == 0) {
        if (!args[0]) {
            for (int i = 0; i < g_dos_alias_cnt; i++) {
                kcon_printf("%s\t%s\n", g_dos_aliases[i].name, g_dos_aliases[i].val);
            }
            return 0;
        }
        char n[32]; const char *ap = args; dos_tok(&ap, n, sizeof(n));
        while (*ap == ' ' || *ap == '\t') ap++;
        for (int i = 0; i < g_dos_alias_cnt; i++) {
            if (k68_stricmp(g_dos_aliases[i].name, n) == 0) {
                k68_strncpy(g_dos_aliases[i].val, ap, sizeof(g_dos_aliases[i].val) - 1);
                return 0;
            }
        }
        if (g_dos_alias_cnt < DOS_MAX_VARS) {
            k68_strncpy(g_dos_aliases[g_dos_alias_cnt].name, n, 31);
            k68_strncpy(g_dos_aliases[g_dos_alias_cnt].val, ap, sizeof(g_dos_aliases[0].val) - 1);
            g_dos_alias_cnt++;
        }
        return 0;
    }
    if (k68_stricmp(cmd, "UNALIAS") == 0) {
        char n[32]; const char *ap = args; dos_tok(&ap, n, sizeof(n));
        for (int i = 0; i < g_dos_alias_cnt; i++) {
            if (k68_stricmp(g_dos_aliases[i].name, n) == 0) {
                g_dos_aliases[i] = g_dos_aliases[--g_dos_alias_cnt];
                return 0;
            }
        }
        return 5;
    }
    if (k68_stricmp(cmd, "PROMPT") == 0) {
        if (args[0]) {
            char pr[64]; const char *ap = args; dos_tok(&ap, pr, sizeof(pr));
            k68_strncpy(g_prompt, pr, sizeof(g_prompt) - 1);
        } else {
            kcon_printf("%s\n", g_prompt);
        }
        return 0;
    }
    if (k68_stricmp(cmd, "FAILAT") == 0) {
        if (args[0]) g_failat = k68_atoi(args);
        else kcon_printf("%d\n", g_failat);
        return 0;
    }
    if (k68_stricmp(cmd, "STACK") == 0) {
        if (args[0]) g_dos_stack_sz = k68_atoi(args);
        else kcon_printf("Current stack size is %d bytes.\n", g_dos_stack_sz);
        return 0;
    }
    if (k68_stricmp(cmd, "EXECUTE") == 0) return c_execute(args);
    if (k68_stricmp(cmd, "LAB") == 0)     return 0;
    if (k68_stricmp(cmd, "SKIP") == 0)    return c_skip(args);
    if (k68_stricmp(cmd, "ENDSKIP") == 0) return 5;
    if (k68_stricmp(cmd, "ASK") == 0)     return c_ask(args);
    if (k68_stricmp(cmd, "QUIT") == 0) {
        int qrc = args[0] ? k68_atoi(args) : 0;
        if (g_script_depth > 0) {
            script_ctx_t *sc = g_script_stk[g_script_depth - 1];
            sc->quit_req = 1;
            sc->quit_rc = qrc;
            return qrc;
        }
        g_quit_shell = 1;
        return qrc;
    }
    if (k68_stricmp(cmd, "ENDCLI") == 0 || k68_stricmp(cmd, "ENDSHELL") == 0) {
        g_quit_shell = 1; return 0;
    }
    if (k68_stricmp(cmd, "RUN") == 0) {
        const char *ra = args;
        while (*ra == ' ' || *ra == '\t') ra++;
        if (k68_strnicmp(ra, "QUIET", 5) == 0 && (ra[5] == ' ' || ra[5] == '\t' || ra[5] == '\0')) {
            ra += 5;
            while (*ra == ' ' || *ra == '\t') ra++;
            size_t dummy = 0;
            kcon_capture_push(NULL, 0, &dummy, 1);
            int rrc = ra[0] ? dos_run_command_line(ra) : 0;
            kcon_capture_pop();
            return rrc;
        }
        return ra[0] ? dos_run_command_line(ra) : 0;
    }
    if (k68_stricmp(cmd, "LOADWB") == 0) {
        struct Library *wb = exec_open_library("workbench.library", 40);
        wb_desktop_run();
        if (wb) exec_close_library(wb);
        return 0;
    }
    if (k68_stricmp(cmd, "ADDDATATYPES") == 0) {
        int n = datatypes_refresh("SYS:Devs/DataTypes");
        if (k68_strstr(args, "LIST") || k68_strstr(args, "list")) {
            kcon_printf("AddDataTypes: %d datatype descriptor(s) loaded:\n", n);
            for (int i = 0; i < n; i++) {
                const struct DataType *dt = datatypes_get(i);
                if (dt) kcon_printf("  %-12s %-20s %s\n",
                                    dt->dtn_Header.dth_BaseName,
                                    dt->dtn_Header.dth_Name,
                                    dt->dtn_Header.dth_Pattern);
            }
        } else if (!k68_strstr(args, "QUIET") && !k68_strstr(args, "quiet")) {
            kcon_printf("AddDataTypes: %d datatype descriptor(s) loaded.\n", n);
        }
        return 0;
    }
    if (k68_stricmp(cmd, "IPREFS") == 0) {
        fs_stat_t st;
        if (vfs_stat("ENV:Sys", &st) != 0) (void)vfs_mkdir("ENV:Sys");
        static fs_dirent_t ents[96];
        int n = vfs_readdir("ENVARC:Sys", ents, 96);
        for (int i = 0; i < n; i++) {
            if (ents[i].is_dir) continue;
            size_t nl = k68_strlen(ents[i].name);
            if (nl < 7 || k68_stricmp(ents[i].name + nl - 6, ".prefs") != 0) continue;
            char src[160], dst[160];
            k68_snprintf(src, sizeof(src), "ENVARC:Sys/%s", ents[i].name);
            k68_snprintf(dst, sizeof(dst), "ENV:Sys/%s", ents[i].name);
            if (vfs_stat(dst, &st) == 0 && st.size > 0) continue;
            if (vfs_stat(src, &st) == 0 && st.size > 0 && st.size <= 32768U) {
                uint8_t *buf = (uint8_t *)k68_malloc((size_t)st.size);
                if (buf) {
                    uint32_t got = 0;
                    if (vfs_read_at(src, 0, buf, (uint32_t)st.size, &got) == 0 && got > 0) {
                        (void)vfs_write_all(dst, buf, got);
                    }
                    k68_free(buf);
                }
            }
        }
        wb_prefs_apply_all();
        if (wb_desktop_is_running()) { wb_desktop_apply_prefs(); wb_desktop_redraw_all(); }
        return 0;
    }
    if (k68_stricmp(cmd, "FONT") == 0 || k68_stricmp(cmd, "PALETTE") == 0 ||
        k68_stricmp(cmd, "WBPATTERN") == 0 || k68_stricmp(cmd, "OVERSCAN") == 0 ||
        k68_stricmp(cmd, "POINTER") == 0 || k68_stricmp(cmd, "INPUT") == 0 ||
        k68_stricmp(cmd, "LOCALE") == 0 || k68_stricmp(cmd, "ICONTROL") == 0 ||
        k68_stricmp(cmd, "SOUND") == 0 || k68_stricmp(cmd, "SERIAL") == 0 ||
        k68_stricmp(cmd, "PRINTERGFX") == 0 || k68_stricmp(cmd, "PRINTERPS") == 0 ||
        k68_stricmp(cmd, "ASL") == 0 || k68_stricmp(cmd, "WORKBENCH") == 0 ||
        k68_stricmp(cmd, "REACTION") == 0 ||
        k68_stricmp(cmd, "MENU") == 0 || k68_stricmp(cmd, "MENUPREFS") == 0 || k68_stricmp(cmd, "MAGICMENU") == 0 ||
        k68_stricmp(cmd, "USB") == 0 || k68_stricmp(cmd, "USBPREFS") == 0 ||
        k68_stricmp(cmd, "NETWORK") == 0 || k68_stricmp(cmd, "NETPREFS") == 0 ||
        k68_stricmp(cmd, "WIFI") == 0 || k68_stricmp(cmd, "WIFIPREFS") == 0 ||
        k68_stricmp(cmd, "GDRIVEPREFS") == 0 || k68_stricmp(cmd, "TASKMANAGER") == 0 || k68_stricmp(cmd, "TASKMAN") == 0 ||
        k68_stricmp(cmd, "BLUETOOTH") == 0 || k68_stricmp(cmd, "BTPREFS") == 0 ||
        k68_stricmp(cmd, "JOYPAD") == 0 || k68_stricmp(cmd, "CONTROLLER") == 0 || k68_stricmp(cmd, "JOYPADPREFS") == 0 ||
        k68_stricmp(cmd, "SHARES") == 0 || k68_stricmp(cmd, "SHAREPREFS") == 0 || k68_stricmp(cmd, "NETANNOUNCE") == 0 ||
        k68_stricmp(cmd, "DEVICESETUP") == 0 || k68_stricmp(cmd, "SETUPDEVICES") == 0 ||
        k68_stricmp(cmd, "X86APPS") == 0 || k68_stricmp(cmd, "X64APPS") == 0) {
        if ((args && args[0]) || !wb_desktop_is_running()) {
            return wb_prefs_cli(cmd, args);
        }
        wb_launch_named_app(cmd, args);
        return 0;
    }
    if (k68_stricmp(cmd, "CONCLIP") == 0)   return dcmd_conclip(args);
    if (k68_stricmp(cmd, "FIXFONTS") == 0) {
        if (wb_desktop_is_running()) wb_app_fixfonts();
        else {
            df_fix_stats_t fst;
            diskfont_fix_fonts_stats("SYS:Fonts", &fst);
            kcon_printf("FixFonts: %d bitmap .font, %d outline .otag (%d new), %d total in SYS:Fonts/.\n",
                        fst.bitmap_fonts, fst.otags_total, fst.otags_created, fst.total_fonts);
        }
        return 0;
    }
    if (k68_stricmp(cmd, "SHOWCONFIG") == 0) {
        if (wb_desktop_is_running() && (!args || !args[0])) { wb_launch_named_app("SHOWCONFIG", args); return 0; }
        return dcmd_showconfig_cli(args);
    }
    if (k68_stricmp(cmd, "MORE") == 0) {
        if (wb_desktop_is_running()) { wb_launch_named_app("MORE", args); return 0; }
        return dcmd_more_cli(args);
    }
    if (k68_stricmp(cmd, "SCREENMODE") == 0) {
        if (wb_desktop_is_running() && (!args || !args[0])) { wb_launch_named_app("SCREENMODE", args); return 0; }
        return dcmd_screenmode_cli(args);
    }
    if (wb_desktop_is_running() && (
        k68_stricmp(cmd, "MULTIVIEW") == 0 || k68_stricmp(cmd, "CLOCK") == 0 ||
        k68_stricmp(cmd, "CALCULATOR") == 0 || k68_stricmp(cmd, "FONTVIEWER") == 0 ||
        k68_stricmp(cmd, "EXCHANGE") == 0 || k68_stricmp(cmd, "KEYSHOW") == 0 ||
        k68_stricmp(cmd, "ICONEDIT") == 0 || k68_stricmp(cmd, "TEXTEDIT") == 0 ||
        k68_stricmp(cmd, "MEMACS") == 0 || k68_stricmp(cmd, "EDITPAD") == 0 ||
        k68_stricmp(cmd, "HDTOOLBOX") == 0 || k68_stricmp(cmd, "INTELLIFONT") == 0 ||
        k68_stricmp(cmd, "AMIGAGUIDE") == 0 || k68_stricmp(cmd, "FONT") == 0 ||
        k68_stricmp(cmd, "PALETTE") == 0 || k68_stricmp(cmd, "WBPATTERN") == 0 ||
        k68_stricmp(cmd, "COLORS") == 0 || k68_stricmp(cmd, "SAY") == 0 ||
        k68_stricmp(cmd, "UNARC") == 0 || k68_stricmp(cmd, "INSTALLER") == 0 ||
        k68_stricmp(cmd, "OVERSCAN") == 0 || k68_stricmp(cmd, "POINTER") == 0 ||
        k68_stricmp(cmd, "TIME") == 0 || k68_stricmp(cmd, "INPUT") == 0 ||
        k68_stricmp(cmd, "LOCALE") == 0 || k68_stricmp(cmd, "ICONTROL") == 0 ||
        k68_stricmp(cmd, "SOUND") == 0 || k68_stricmp(cmd, "SERIAL") == 0 ||
        k68_stricmp(cmd, "PRINTERPS") == 0 || k68_stricmp(cmd, "ASL") == 0 ||
        k68_stricmp(cmd, "DEFICONS") == 0 || k68_stricmp(cmd, "WORKBENCH") == 0 ||
        k68_stricmp(cmd, "REACTION") == 0 || k68_stricmp(cmd, "LACER") == 0 ||
        k68_stricmp(cmd, "PREPCARD") == 0 || k68_stricmp(cmd, "BLANKER") == 0 ||
        k68_stricmp(cmd, "FKEY") == 0 || k68_stricmp(cmd, "CROSSDOS") == 0 ||
        k68_stricmp(cmd, "HDBACKUP") == 0 || k68_stricmp(cmd, "DISKIMAGE") == 0 ||
        k68_stricmp(cmd, "IHELP") == 0)) {
        wb_launch_named_app(cmd, args);
        return 0;
    }
    if (k68_stricmp(cmd, "MOUNT") == 0) {
        extern LONG TFStartUnitTagList(LONG which_unit, const struct TagItem *tags);
        int drv_cnt = 0;
        int quiet = 0;
        char from_file[256] = "";
        char devs[8][160];
        int ndevs = 0;
        const char *mp = args ? args : "";
        char tok[160];
        while (1) {
            tok[0] = '\0';
            dos_tok(&mp, tok, sizeof(tok));
            if (!tok[0]) break;
            if (k68_stricmp(tok, "QUIET") == 0) { quiet = 1; continue; }
            if (k68_stricmp(tok, "FROM") == 0) { dos_tok(&mp, from_file, sizeof(from_file)); continue; }
            if (k68_strnicmp(tok, "FROM=", 5) == 0) { k68_strncpy(from_file, tok + 5, sizeof(from_file) - 1); continue; }
            if (ndevs < 8) { k68_strncpy(devs[ndevs], tok, sizeof(devs[ndevs]) - 1); devs[ndevs][sizeof(devs[ndevs]) - 1] = '\0'; ndevs++; }
        }
        /* Parse key=value lines into dos_mount_spec_t (supports 0x... hex, ;, #, and block comments) */
        #define MNT_PARSE_U32(s) ((uint32_t)k68_strtol((s), NULL, 0))
        #define MNT_APPLY_KV(sp, key, val) do { \
            if (k68_stricmp((key), "Handler") == 0) k68_strncpy((sp)->handler, (val), sizeof((sp)->handler) - 1); \
            else if (k68_stricmp((key), "FileSystem") == 0) { k68_strncpy((sp)->filesystem, (val), sizeof((sp)->filesystem) - 1); (sp)->is_filesystem = 1U; } \
            else if (k68_stricmp((key), "Device") == 0) k68_strncpy((sp)->device, (val), sizeof((sp)->device) - 1); \
            else if (k68_stricmp((key), "Unit") == 0) (sp)->unit = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "Flags") == 0) (sp)->flags = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "StackSize") == 0) (sp)->stack_size = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "Priority") == 0) (sp)->priority = (LONG)k68_strtol((val), NULL, 0); \
            else if (k68_stricmp((key), "GlobVec") == 0) (sp)->globvec = (LONG)k68_strtol((val), NULL, 0); \
            else if (k68_stricmp((key), "Surfaces") == 0) (sp)->surfaces = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "BlocksPerTrack") == 0) (sp)->blocks_per_track = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "BlockSize") == 0) (sp)->block_size = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "LowCyl") == 0) (sp)->low_cyl = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "HighCyl") == 0) (sp)->high_cyl = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "Buffers") == 0) (sp)->buffers = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "BufMemType") == 0) (sp)->buf_mem_type = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "MaxTransfer") == 0) (sp)->max_transfer = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "Mask") == 0) (sp)->mask = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "Reserved") == 0) (sp)->reserved = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "PreAlloc") == 0) (sp)->prealloc = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "DosType") == 0) (sp)->dos_type = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "Activate") == 0) (sp)->activate = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "BootPri") == 0) (sp)->boot_pri = (LONG)k68_strtol((val), NULL, 0); \
            else if (k68_stricmp((key), "Startup") == 0) k68_strncpy((sp)->startup, (val), sizeof((sp)->startup) - 1); \
            else if (k68_stricmp((key), "Control") == 0) (sp)->control = MNT_PARSE_U32(val); \
            else if (k68_stricmp((key), "Interleave") == 0 || k68_stricmp((key), "SectorPerBlock") == 0 || k68_stricmp((key), "Mount") == 0) { /* accepted */ } \
        } while (0)
        #define MNT_COMMIT(sp) do { \
            if ((sp).filesystem[0] && k68_stricmp((sp).filesystem, "GDRIVE") == 0) k68_strcpy((sp).handler, "L:GDrive-Handler"); \
            if ((sp).device[0] && (k68_stricmp((sp).device, "trackfile.device") == 0 || k68_stricmp((sp).device, "DEVS:trackfile.device") == 0)) { \
                (void)TFStartUnitTagList((LONG)(sp).unit, NULL); \
            } \
            (void)dos_register_mount_entry(&(sp)); \
            drv_cnt++; \
            if (!quiet) { \
                const char *src = (sp).handler[0] ? (sp).handler : ((sp).device[0] ? (sp).device : ((sp).filesystem[0] ? (sp).filesystem : "builtin")); \
                kcon_printf("Mounted %s: (%s%s%u%s%s%s%u)\n", (sp).dev_name, src, \
                            (sp).device[0] ? " unit=" : " pri=", (sp).device[0] ? (unsigned)(sp).unit : (unsigned)(sp).priority, \
                            (sp).filesystem[0] ? " fs=" : "", (sp).filesystem, \
                            (sp).buffers ? " buffers=" : " stack=", (sp).buffers ? (unsigned)(sp).buffers : (unsigned)(sp).stack_size); \
            } \
            if (k68_strstr((sp).handler, "GDrive") || k68_strstr((sp).handler, "gdrive")) { \
                (void)cmd_mountgdrive("--mount"); \
            } \
        } while (0)

        if (from_file[0]) {
            char rp[256]; dos_resolve_rel(from_file, rp, sizeof(rp));
            uint8_t *mb = NULL; uint32_t msz = 0;
            if (dos_read_file_dyn(rp, &mb, &msz) != 0 || !mb) {
                if (!quiet) kcon_printf("Mount: cannot open '%s'\n", from_file);
                return 10;
            }
            const char *s = (const char *)mb;
            dos_mount_spec_t sp; k68_memset(&sp, 0, sizeof(sp));
            int in_blk = 0;
            int in_cmt = 0;
            while (*s) {
                if (in_cmt) {
                    if (s[0] == '*' && s[1] == '/') { in_cmt = 0; s += 2; }
                    else s++;
                    continue;
                }
                while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
                if (!*s) break;
                if (s[0] == '/' && s[1] == '*') { in_cmt = 1; s += 2; continue; }
                if (*s == ';') { while (*s && *s != '\n') s++; continue; }
                if (*s == '#') {
                    if (in_blk && sp.dev_name[0]) {
                        int want = (ndevs == 0);
                        for (int di = 0; di < ndevs; di++) {
                            char dn[24]; k68_strncpy(dn, devs[di], sizeof(dn) - 1); dn[sizeof(dn) - 1] = '\0';
                            size_t dl = k68_strlen(dn); if (dl > 0 && dn[dl - 1] == ':') dn[dl - 1] = '\0';
                            if (k68_stricmp(dn, sp.dev_name) == 0) want = 1;
                        }
                        if (want) MNT_COMMIT(sp);
                    }
                    k68_memset(&sp, 0, sizeof(sp));
                    in_blk = 0;
                    s++;
                    continue;
                }
                char line[192]; size_t k = 0;
                while (*s && *s != '\r' && *s != '\n' && k + 1 < sizeof(line)) {
                    if (s[0] == '/' && s[1] == '*') { in_cmt = 1; s += 2; break; }
                    if (*s == ';') { while (*s && *s != '\n') s++; break; }
                    line[k++] = *s++;
                }
                line[k] = '\0';
                while (k > 0 && (line[k - 1] == ' ' || line[k - 1] == '\t')) line[--k] = '\0';
                if (!line[0]) continue;
                char *eq = (char *)k68_strchr(line, '=');
                if (!eq) {
                    if (line[k - 1] == ':') {
                        if (in_blk && sp.dev_name[0]) {
                            int want = (ndevs == 0);
                            for (int di = 0; di < ndevs; di++) {
                                char dn[24]; k68_strncpy(dn, devs[di], sizeof(dn) - 1); dn[sizeof(dn) - 1] = '\0';
                                size_t dl = k68_strlen(dn); if (dl > 0 && dn[dl - 1] == ':') dn[dl - 1] = '\0';
                                if (k68_stricmp(dn, sp.dev_name) == 0) want = 1;
                            }
                            if (want) MNT_COMMIT(sp);
                        }
                        k68_memset(&sp, 0, sizeof(sp));
                        line[k - 1] = '\0';
                        k68_strncpy(sp.dev_name, line, sizeof(sp.dev_name) - 1);
                        sp.stack_size = 4096U; sp.globvec = -1; sp.activate = 1U;
                        in_blk = 1;
                    }
                    continue;
                }
                *eq++ = '\0';
                char *ke = eq - 1;
                while (ke > line && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = '\0';
                while (*eq == ' ' || *eq == '\t') eq++;
                if (!in_blk) {
                    const char *auto_nm = (ndevs > 0) ? devs[0] : from_file;
                    const char *bn = auto_nm;
                    for (const char *q = auto_nm; *q; q++) if (*q == '/' || *q == ':') bn = q + 1;
                    k68_memset(&sp, 0, sizeof(sp));
                    k68_strncpy(sp.dev_name, bn[0] ? bn : auto_nm, sizeof(sp.dev_name) - 1);
                    size_t dl = k68_strlen(sp.dev_name);
                    if (dl > 0 && sp.dev_name[dl - 1] == ':') sp.dev_name[dl - 1] = '\0';
                    sp.stack_size = 4096U; sp.globvec = -1; sp.activate = 1U;
                    in_blk = 1;
                }
                if (in_blk) MNT_APPLY_KV(&sp, line, eq);
            }
            if (in_blk && sp.dev_name[0]) {
                int want = (ndevs == 0);
                for (int di = 0; di < ndevs; di++) {
                    char dn[24]; k68_strncpy(dn, devs[di], sizeof(dn) - 1); dn[sizeof(dn) - 1] = '\0';
                    size_t dl = k68_strlen(dn); if (dl > 0 && dn[dl - 1] == ':') dn[dl - 1] = '\0';
                    if (k68_stricmp(dn, sp.dev_name) == 0) want = 1;
                }
                if (want) MNT_COMMIT(sp);
            }
            k68_free(mb);
            if (!quiet) kcon_printf("Mounted %d volume(s), %d DOSDriver(s).\n", vfs_mount_count(), drv_cnt);
            return 0;
        }

        if (ndevs == 0) {
            vfs_rescan_and_mount();
            k68_strcpy(devs[0], "DEVS:DOSDrivers/#?");
            ndevs = 1;
        }
        for (int di = 0; di < ndevs; di++) {
            const char *cur_tok = devs[di];
            if (dos_has_wildcard(cur_tok)) {
                char dir[256], pat[128], pbuf[256];
                dos_split_dir_pat(cur_tok, dir, sizeof(dir), pat, sizeof(pat));
                dos_parse_pattern(pat, pbuf, sizeof(pbuf), TRUE);
                fs_dirent_t *ents = (fs_dirent_t *)k68_malloc(sizeof(fs_dirent_t) * 64);
                if (ents) {
                    int n = vfs_readdir(dir, ents, 64);
                    for (int i = 0; i < n; i++) {
                        if (ents[i].is_dir) continue;
                        size_t nl = k68_strlen(ents[i].name);
                        if (nl > 5 && k68_stricmp(ents[i].name + nl - 5, ".info") == 0) continue;
                        if (!dos_match_pattern(pbuf, ents[i].name, TRUE)) continue;
                        char fp[256];
                        dos_join_amiga(dir, ents[i].name, fp, sizeof(fp));
                        uint8_t *db = NULL; uint32_t dsz = 0;
                        if (dos_read_file_dyn(fp, &db, &dsz) == 0 && db) {
                            dos_mount_spec_t sp; k68_memset(&sp, 0, sizeof(sp));
                            k68_strncpy(sp.dev_name, ents[i].name, sizeof(sp.dev_name) - 1);
                            sp.stack_size = 4096U; sp.globvec = -1; sp.activate = 1U;
                            const char *s = (const char *)db;
                            int in_cmt = 0;
                            while (*s) {
                                if (in_cmt) { if (s[0] == '*' && s[1] == '/') { in_cmt = 0; s += 2; } else s++; continue; }
                                while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
                                if (!*s) break;
                                if (s[0] == '/' && s[1] == '*') { in_cmt = 1; s += 2; continue; }
                                if (*s == ';' || *s == '#') { while (*s && *s != '\n') s++; continue; }
                                char line[192]; size_t k = 0;
                                while (*s && *s != '\r' && *s != '\n' && k + 1 < sizeof(line)) {
                                    if (s[0] == '/' && s[1] == '*') { in_cmt = 1; s += 2; break; }
                                    if (*s == ';') { while (*s && *s != '\n') s++; break; }
                                    line[k++] = *s++;
                                }
                                line[k] = '\0';
                                char *eq = (char *)k68_strchr(line, '=');
                                if (!eq) continue;
                                *eq++ = '\0';
                                char *ke = eq - 1;
                                while (ke > line && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = '\0';
                                while (*eq == ' ' || *eq == '\t') eq++;
                                MNT_APPLY_KV(&sp, line, eq);
                            }
                            MNT_COMMIT(sp);
                            k68_free(db);
                        }
                    }
                    k68_free(ents);
                }
            } else {
                char rp[256];
                dos_resolve_rel(cur_tok, rp, sizeof(rp));
                size_t rl = k68_strlen(rp);
                if (!(rl > 5 && k68_stricmp(rp + rl - 5, ".info") == 0)) {
                    if ((rl >= 4 && (k68_stricmp(rp + rl - 4, ".adf") == 0 || k68_stricmp(rp + rl - 4, ".adz") == 0 ||
                                     k68_stricmp(rp + rl - 4, ".hdf") == 0 || k68_stricmp(rp + rl - 4, ".iso") == 0 ||
                                     k68_stricmp(rp + rl - 4, ".bin") == 0 || k68_stricmp(rp + rl - 4, ".cue") == 0 ||
                                     k68_stricmp(rp + rl - 4, ".img") == 0 || k68_stricmp(rp + rl - 4, ".ima") == 0 ||
                                     k68_stricmp(rp + rl - 4, ".zip") == 0 || k68_stricmp(rp + rl - 4, ".rar") == 0 ||
                                     k68_stricmp(rp + rl - 4, ".lha") == 0 || k68_stricmp(rp + rl - 4, ".lzh") == 0 ||
                                     k68_stricmp(rp + rl - 4, ".lhz") == 0 || k68_stricmp(rp + rl - 4, ".tar") == 0 ||
                                     k68_stricmp(rp + rl - 4, ".tgz") == 0 || k68_stricmp(rp + rl - 4, ".bz2") == 0 ||
                                     k68_stricmp(rp + rl - 3, ".7z") == 0  || k68_stricmp(rp + rl - 3, ".gz") == 0  ||
                                     k68_stricmp(rp + rl - 3, ".xz") == 0)) ||
                        k68_stricmp(cur_tok, "IMAGE") == 0 || k68_stricmp(cur_tok, "LIST") == 0) {
                        return dcmd_mountimage(args);
                    }
                    uint8_t *db = NULL; uint32_t dsz = 0;
                    if (dos_read_file_dyn(rp, &db, &dsz) == 0 && db) {
                        dos_mount_spec_t sp; k68_memset(&sp, 0, sizeof(sp));
                        const char *bn = cur_tok;
                        for (const char *q = cur_tok; *q; q++) if (*q == '/' || *q == ':') bn = q + 1;
                        k68_strncpy(sp.dev_name, bn[0] ? bn : cur_tok, sizeof(sp.dev_name) - 1);
                        sp.stack_size = 4096U; sp.globvec = -1; sp.activate = 1U;
                        const char *s = (const char *)db;
                        int in_cmt = 0;
                        while (*s) {
                            if (in_cmt) { if (s[0] == '*' && s[1] == '/') { in_cmt = 0; s += 2; } else s++; continue; }
                            while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
                            if (!*s) break;
                            if (s[0] == '/' && s[1] == '*') { in_cmt = 1; s += 2; continue; }
                            if (*s == ';' || *s == '#') { while (*s && *s != '\n') s++; continue; }
                            char line[192]; size_t k = 0;
                            while (*s && *s != '\r' && *s != '\n' && k + 1 < sizeof(line)) {
                                if (s[0] == '/' && s[1] == '*') { in_cmt = 1; s += 2; break; }
                                if (*s == ';') { while (*s && *s != '\n') s++; break; }
                                line[k++] = *s++;
                            }
                            line[k] = '\0';
                            char *eq = (char *)k68_strchr(line, '=');
                            if (!eq) continue;
                            *eq++ = '\0';
                            char *ke = eq - 1;
                            while (ke > line && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = '\0';
                            while (*eq == ' ' || *eq == '\t') eq++;
                            MNT_APPLY_KV(&sp, line, eq);
                        }
                        MNT_COMMIT(sp);
                        k68_free(db);
                    } else if (vfs_stat("Devs:MountList", &(fs_stat_t){0}) == 0) {
                        uint8_t *mb = NULL; uint32_t msz = 0;
                        if (dos_read_file_dyn("Devs:MountList", &mb, &msz) == 0 && mb) {
                            char clean[24]; k68_strncpy(clean, cur_tok, sizeof(clean) - 1); clean[sizeof(clean) - 1] = '\0';
                            size_t cl = k68_strlen(clean); if (cl > 0 && clean[cl - 1] == ':') clean[cl - 1] = '\0';
                            const char *s = (const char *)mb;
                            dos_mount_spec_t sp; k68_memset(&sp, 0, sizeof(sp));
                            int in_blk = 0, in_cmt = 0;
                            while (*s) {
                                if (in_cmt) { if (s[0] == '*' && s[1] == '/') { in_cmt = 0; s += 2; } else s++; continue; }
                                while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
                                if (!*s) break;
                                if (s[0] == '/' && s[1] == '*') { in_cmt = 1; s += 2; continue; }
                                if (*s == ';') { while (*s && *s != '\n') s++; continue; }
                                if (*s == '#') {
                                    if (in_blk && k68_stricmp(sp.dev_name, clean) == 0) { MNT_COMMIT(sp); break; }
                                    k68_memset(&sp, 0, sizeof(sp)); in_blk = 0; s++; continue;
                                }
                                char line[192]; size_t k = 0;
                                while (*s && *s != '\r' && *s != '\n' && k + 1 < sizeof(line)) { line[k++] = *s++; }
                                line[k] = '\0';
                                while (k > 0 && (line[k - 1] == ' ' || line[k - 1] == '\t')) line[--k] = '\0';
                                char *eq = (char *)k68_strchr(line, '=');
                                if (!eq && k > 0 && line[k - 1] == ':') {
                                    k68_memset(&sp, 0, sizeof(sp));
                                    line[k - 1] = '\0';
                                    k68_strncpy(sp.dev_name, line, sizeof(sp.dev_name) - 1);
                                    sp.stack_size = 4096U; sp.globvec = -1; sp.activate = 1U;
                                    in_blk = 1;
                                } else if (eq && in_blk) {
                                    *eq++ = '\0';
                                    char *ke = eq - 1;
                                    while (ke > line && (ke[-1] == ' ' || ke[-1] == '\t')) *--ke = '\0';
                                    while (*eq == ' ' || *eq == '\t') eq++;
                                    MNT_APPLY_KV(&sp, line, eq);
                                }
                            }
                            k68_free(mb);
                        }
                    }
                }
            }
        }
        #undef MNT_PARSE_U32
        #undef MNT_APPLY_KV
        #undef MNT_COMMIT
        if (!quiet) kcon_printf("Mounted %d volume(s), %d DOSDriver(s).\n", vfs_mount_count(), drv_cnt);
        return 0;
    }
    if (k68_stricmp(cmd, "LIBS") == 0) {
        kcon_puts("=== Ai X Rom v.07 Libraries (KS 3.1/3.2 compat v40-v47) ===\n");
        for (struct Node *n = g_sysbase->LibList.lh_Head; n && n->ln_Succ; n = n->ln_Succ) {
            struct Library *lib = (struct Library *)n;
            kcon_printf("  %-26s v%u.%u\n", n->ln_Name, lib->lib_Version, lib->lib_Revision);
        }
        return 0;
    }
    if (k68_stricmp(cmd, "DEVS") == 0) {
        kcon_puts("=== Ai X Rom v.07 Devices (KS 3.1/3.2 compat v40-v47) ===\n");
        for (struct Node *n = g_sysbase->DeviceList.lh_Head; n && n->ln_Succ; n = n->ln_Succ)
            kcon_printf("  %s\n", n->ln_Name);
        kcon_puts("=== Ai X Rom v.07 Resources (KS 3.1/3.2 compat v40-v47) ===\n");
        for (struct Node *n = g_sysbase->ResourceList.lh_Head; n && n->ln_Succ; n = n->ln_Succ)
            kcon_printf("  %s\n", n->ln_Name);
        return 0;
    }
    /* Former v40 stubs + new OS 3.1/3.2 C:/System: Commands */
    if (k68_stricmp(cmd, "ADDBUFFERS") == 0)    return dcmd_addbuffers(args);
    if (k68_stricmp(cmd, "BINDDRIVERS") == 0)   return dcmd_binddrivers(args);
    if (k68_stricmp(cmd, "BREAK") == 0)         return dcmd_break(args);
    if (k68_stricmp(cmd, "CHANGETASKPRI") == 0) return dcmd_changetaskpri(args);
    if (k68_stricmp(cmd, "DISKCHANGE") == 0)    return dcmd_diskchange(args);
    if (k68_stricmp(cmd, "ED") == 0)            return dcmd_ed(args);
    if (k68_stricmp(cmd, "EDIT") == 0)          return dcmd_edit(args);
    if (k68_stricmp(cmd, "INSTALL") == 0)       return dcmd_install(args);
    if (k68_stricmp(cmd, "LOCK") == 0)          return dcmd_lock(args);
    if (k68_stricmp(cmd, "MAGTAPE") == 0)       return dcmd_magtape(args);
    if (k68_stricmp(cmd, "NEWCLI") == 0 || k68_stricmp(cmd, "NEWSHELL") == 0) return dcmd_newcli(args);
    if (k68_stricmp(cmd, "RELABEL") == 0)       return dcmd_relabel(args);
    if (k68_stricmp(cmd, "SETCLOCK") == 0)      return dcmd_setclock(args);
    if (k68_stricmp(cmd, "SETFONT") == 0)       return dcmd_setfont(args);
    if (k68_stricmp(cmd, "SETKEYBOARD") == 0 || k68_stricmp(cmd, "SETMAP") == 0) return dcmd_setkeyboard(args);
    if (k68_stricmp(cmd, "SETPATCH") == 0)      return dcmd_setpatch(args);
    if (k68_stricmp(cmd, "GROUP") == 0)         return dcmd_group(args);
    if (k68_stricmp(cmd, "OWNER") == 0)         return dcmd_owner(args);
    if (k68_stricmp(cmd, "ICONX") == 0)         return dcmd_iconx(args);
    if (k68_stricmp(cmd, "LOADMONDRVS") == 0)   return dcmd_loadmondrvs(args);
    if (k68_stricmp(cmd, "REMRAD") == 0)        return dcmd_remrad(args);
    if (k68_stricmp(cmd, "REQUESTCHOICE") == 0) return dcmd_requestchoice(args);
    if (k68_stricmp(cmd, "REQUESTFILE") == 0)   return dcmd_requestfile(args);
    if (k68_stricmp(cmd, "REQUESTSTRING") == 0) return dcmd_requeststring(args);
    if (k68_stricmp(cmd, "OPEN") == 0)          return dcmd_open(args);
    if (k68_stricmp(cmd, "WBRUN") == 0)         return dcmd_wbrun(args);
    if (k68_stricmp(cmd, "FLUSH") == 0)         return dcmd_flush(args);
    if (k68_stricmp(cmd, "CPUCHECK") == 0)      return dcmd_cpucheck(args);
    if (k68_stricmp(cmd, "SETCPU") == 0)        return dcmd_setcpu(args);
    if (k68_stricmp(cmd, "LOADMODULE") == 0)    return dcmd_loadmodule(args);
    if (k68_stricmp(cmd, "LOADRESOURCE") == 0)  return dcmd_loadresource(args);
    if (k68_stricmp(cmd, "DACONTROL") == 0)     return dcmd_dacontrol(args);
    if (k68_stricmp(cmd, "FIND") == 0)          return dcmd_find(args);
    if (k68_stricmp(cmd, "HELP") == 0)          return dcmd_help(args);
    if (k68_stricmp(cmd, "DISKCOPY") == 0)      return dcmd_diskcopy(args);
    if (k68_stricmp(cmd, "NOFASTMEM") == 0)     return dcmd_nofastmem(args);
    if (k68_stricmp(cmd, "FASTMEMFIRST") == 0)  return dcmd_fastmemfirst(args);
    if (k68_stricmp(cmd, "DISKDOCTOR") == 0)    return dcmd_diskdoctor(args);
    if (k68_stricmp(cmd, "CRC32") == 0)         return dcmd_crc32(args);
    if (k68_stricmp(cmd, "REXXMAST") == 0)      return dcmd_rexxmast(args);
    if (k68_stricmp(cmd, "UNZIP") == 0)         return dcmd_unzip(args);
    if (k68_stricmp(cmd, "ZIP") == 0)           return dcmd_zip(args);
    if (k68_stricmp(cmd, "7Z") == 0 || k68_stricmp(cmd, "UN7Z") == 0) return dcmd_7z(args);
    if (k68_stricmp(cmd, "LHA") == 0)           return dcmd_lha(args);
    if (k68_stricmp(cmd, "RAR") == 0)           return dcmd_rar(args);
    if (k68_stricmp(cmd, "UNRAR") == 0)         return dcmd_unrar(args);
    if (k68_stricmp(cmd, "GZIP") == 0)          return dcmd_gzip(args);
    if (k68_stricmp(cmd, "GUNZIP") == 0)        return dcmd_gunzip(args);
    if (k68_stricmp(cmd, "BZIP2") == 0)         return dcmd_bzip2(args);
    if (k68_stricmp(cmd, "BUNZIP2") == 0)       return dcmd_bunzip2(args);
    if (k68_stricmp(cmd, "XZ") == 0)            return dcmd_xz(args);
    if (k68_stricmp(cmd, "UNXZ") == 0)          return dcmd_unxz(args);
    if (k68_stricmp(cmd, "TAR") == 0)           return dcmd_tar(args);
    if (k68_stricmp(cmd, "MOUNTIMAGE") == 0)    return dcmd_mountimage(args);
    if (k68_stricmp(cmd, "UNMOUNT") == 0 || k68_stricmp(cmd, "DISMOUNT") == 0) return dcmd_unmount(args);
    if (k68_stricmp(cmd, "DTINFO") == 0)        return dcmd_dtinfo(args);
    if (k68_stricmp(cmd, "UNARC") == 0)         return dcmd_unarc_cli(args);
    /* System Extension & Storage Commands */
    if (k68_stricmp(cmd, "HDPART") == 0)       return cmd_hdpart(args);
    if (k68_stricmp(cmd, "FORMAT") == 0)       return cmd_format(args);
    if (k68_stricmp(cmd, "HDINSTALL") == 0)    return cmd_hdinstall(args);
    if (k68_stricmp(cmd, "KMODCTL") == 0)      return cmd_kmodctl(args);
    if (k68_stricmp(cmd, "PLUGINCTL") == 0)    return cmd_pluginctl(args);
    if (k68_stricmp(cmd, "POSIXSH") == 0)      return cmd_posixsh(args);
    /* Networking Commands */
    if (k68_stricmp(cmd, "IFCONFIG") == 0)     { extern int cmd_ifconfig(const char *); return cmd_ifconfig(args); }
    if (k68_stricmp(cmd, "PING") == 0)         { extern int cmd_ping(const char *);     return cmd_ping(args); }
    if (k68_stricmp(cmd, "NETSTAT") == 0)      { extern int cmd_netstat(const char *);  return cmd_netstat(args); }
    if (k68_stricmp(cmd, "WGET") == 0)         { extern int cmd_wget(const char *);     return cmd_wget(args); }
    if (k68_stricmp(cmd, "NSLOOKUP") == 0)     { extern int cmd_nslookup(const char *); return cmd_nslookup(args); }
    if (k68_stricmp(cmd, "HTTPSERVE") == 0)    { extern int cmd_httpserve(const char *); return cmd_httpserve(args); }
    /* Printer Spooler & Preferences Commands */
    if (k68_stricmp(cmd, "INITPRINTER") == 0)  return cmd_initprinter(args);
    if (k68_stricmp(cmd, "PRINTFILES") == 0)   return cmd_printfiles(args);
    if (k68_stricmp(cmd, "GRAPHICDUMP") == 0)  return cmd_graphicdump(args);
    if (k68_stricmp(cmd, "PRINTPREVIEW") == 0) return cmd_printpreview(args);
    if (k68_stricmp(cmd, "PRINTDIALOG") == 0)  return cmd_printdialog(args);
    if (k68_stricmp(cmd, "MIDICTL") == 0)      return cmd_midictl(args);
    if (k68_stricmp(cmd, "MIDIPLAY") == 0)     return cmd_midiplay(args);
    if (k68_stricmp(cmd, "MIDIPREFS") == 0 || k68_stricmp(cmd, "MIDI") == 0) return cmd_midiprefs(args);
    if (k68_stricmp(cmd, "SCANNER") == 0)      return cmd_scanner(args);
    if (k68_stricmp(cmd, "SCANNERPREFS") == 0) return cmd_scannerprefs(args);
    if (k68_stricmp(cmd, "SCAN") == 0)         return cmd_scan(args);
    if (k68_stricmp(cmd, "DOWNLOADSPREFS") == 0) return cmd_downloadsprefs(args);
    if (k68_stricmp(cmd, "GDRIVEPREFS") == 0)    return cmd_gdriveprefs(args);
    if (k68_stricmp(cmd, "MOUNTGDRIVE") == 0)    return cmd_mountgdrive(args);
    if (k68_stricmp(cmd, "DOWNLOADS") == 0)    return cmd_downloads(args);
    if (k68_stricmp(cmd, "AMIGAWEB") == 0)     return cmd_amigaweb(args);
    if (k68_stricmp(cmd, "AMIGAWEBIRC") == 0)  { extern int cmd_amigawebirc(const char *); return cmd_amigawebirc(args); }
    if (k68_stricmp(cmd, "AMITELNET") == 0)    { extern int cmd_amitelnet(const char *); return cmd_amitelnet(args); }
    if (k68_stricmp(cmd, "AMIGAFTP60") == 0)   { extern int cmd_amigaftp60(const char *); return cmd_amigaftp60(args); }
    if (k68_stricmp(cmd, "AMIJS") == 0)        { extern int cmd_amijs(const char *); return cmd_amijs(args); }
    if (k68_stricmp(cmd, "AMIWORK") == 0)      { extern int cmd_amiwork(const char *); return cmd_amiwork(args); }
    if (k68_stricmp(cmd, "AMIGAMARKDOWN") == 0){ extern int cmd_amigamarkdown(const char *); return cmd_amigamarkdown(args); }
    if (k68_stricmp(cmd, "AMIGAJSON") == 0)    { extern int cmd_amigajson(const char *); return cmd_amigajson(args); }
    if (k68_stricmp(cmd, "AMIGAPDF") == 0)     { extern int cmd_amigapdf(const char *); return cmd_amigapdf(args); }
    if (k68_stricmp(cmd, "AMIDOCK") == 0)      { extern int cmd_amidock(const char *); return cmd_amidock(args); }
    if (k68_stricmp(cmd, "SYSSPEED") == 0)     { extern int cmd_sysspeed(const char *); return cmd_sysspeed(args); }
    if (k68_stricmp(cmd, "AMINETSEARCH") == 0) { extern int cmd_aminetsearch(const char *); return cmd_aminetsearch(args); }
    if (k68_stricmp(cmd, "AIXDEV") == 0)       { extern int cmd_aixdev(const char *); return cmd_aixdev(args); }
    if (k68_stricmp(cmd, "AIXASM") == 0 ||
        k68_stricmp(cmd, "ASM60") == 0 ||
        k68_stricmp(cmd, "DISASM60") == 0 ||
        k68_stricmp(cmd, "AIXMON") == 0 ||
        k68_stricmp(cmd, "MONITOR") == 0 ||
        k68_stricmp(cmd, "HUNKVIEW") == 0)     { extern int cmd_aixasm(const char *); return cmd_aixasm(args); }
    if (k68_stricmp(cmd, "AIXHELP") == 0)      { extern int cmd_aixhelp(const char *); return cmd_aixhelp(args); }
    if (k68_stricmp(cmd, "THEME") == 0)        return dcmd_theme(args);
    if (k68_stricmp(cmd, "THEMES") == 0)       { extern int wb_prefs_cli(const char *, const char *); return wb_prefs_cli("themes", args); }
    if (k68_stricmp(cmd, "ICONSET") == 0)      return dcmd_iconset(args);
    if (k68_stricmp(cmd, "ICONSETS") == 0)     { extern int wb_prefs_cli(const char *, const char *); return wb_prefs_cli("iconsets", args); }
    if (k68_stricmp(cmd, "BP7IDE") == 0 || k68_stricmp(cmd, "BP") == 0) return cmd_bp7ide(args);
    if (k68_stricmp(cmd, "FP") == 0)           return exec_any_binary("/usr/bin/fp", (args && args[0]) ? args : "");
    if (k68_stricmp(cmd, "BPC") == 0)          return cmd_bpc(args);
    if (k68_stricmp(cmd, "TPC") == 0)          return cmd_tpc(args);
    if (k68_stricmp(cmd, "FPC") == 0)          return cmd_fpc(args);
    if (k68_stricmp(cmd, "MUI") == 0 || k68_stricmp(cmd, "MUIPREFS") == 0) { extern int cmd_mui(const char *); return cmd_mui(args); }
    if (k68_stricmp(cmd, "PSI") == 0)          { extern int cmd_psi(const char *); return cmd_psi(args); }
    if (k68_stricmp(cmd, "HIGHMEM") == 0)      return dcmd_highmem(args);
    if (k68_stricmp(cmd, "RAD") == 0)          return dcmd_rad(args);
    if (k68_stricmp(cmd, "MEMPREFS") == 0)     { extern int cmd_memprefs(const char *); return cmd_memprefs(args); }
    if (k68_stricmp(cmd, "PRINTERPREFS") == 0 ||
        k68_stricmp(cmd, "PRINTER") == 0 ||
        k68_stricmp(cmd, "PRINTERGFX") == 0)   return cmd_printerprefs(args);
    /* RTG / Picasso96 & AHI Commands */
    if (k68_stricmp(cmd, "AHI") == 0)          return dcmd_ahi_cli(args);
    if (k68_stricmp(cmd, "PICASSO96MODE") == 0 ||
        k68_stricmp(cmd, "PICASSO96") == 0)    return dcmd_picasso96mode_cli(args);
    /* ARexx / REXX Commands */
    if (k68_stricmp(cmd, "RX") == 0)           return rx_cli_rx(args);
    if (k68_stricmp(cmd, "RXC") == 0)          return rx_cli_rxc(args);
    if (k68_stricmp(cmd, "RXLIB") == 0)        return rx_cli_rxlib(args);
    if (k68_stricmp(cmd, "RXSET") == 0)        return rx_cli_rxset(args);
    if (k68_stricmp(cmd, "TS") == 0)           return rx_cli_trace(1);
    if (k68_stricmp(cmd, "TE") == 0)           return rx_cli_trace(0);
    if (k68_stricmp(cmd, "HI") == 0)           return rx_cli_hi();
    if (k68_stricmp(cmd, "TCO") == 0)          return rx_cli_tco();
    if (k68_stricmp(cmd, "TCC") == 0)          return rx_cli_tcc();
    if (k68_stricmp(cmd, "WAITFORPORT") == 0)  return rx_cli_waitforport(args);
    if (k68_stricmp(cmd, "SHUTDOWN") == 0) { kcon_puts("Shutting down...\n"); pv_w32(KPV_SYS_BASE + 0x20, 1); return 0; }
    if (k68_stricmp(cmd, "REBOOT") == 0)   { kcon_puts("Rebooting...\n");     pv_w32(KPV_SYS_BASE + 0x20, 2); return 0; }
    return -999;
}

/* ==================== Redirection & Pipeline Execution ==================== */
static int run_single_stage(const char *raw_stage) {
    char line[512];
    k68_strncpy(line, raw_stage, sizeof(line));
    strip_comment(line);
    if (!line[0]) return 0;

    /* Peek command word first for IF/ELSE/ENDIF handling BEFORE expansion inside skipped blocks! */
    const char *peek = line;
    char pcmd[64];
    dos_tok(&peek, pcmd, sizeof(pcmd));
    if (k68_stricmp(pcmd, "ENDIF") == 0) {
        int *dp = NULL;
        (void)cur_if_stk(&dp);
        if (*dp > 0) (*dp)--;
        return g_last_rc;
    }
    if (k68_stricmp(pcmd, "ELSE") == 0) {
        int *dp = NULL;
        if_frame_t *stk = cur_if_stk(&dp);
        if (*dp > 0) {
            if_frame_t *f = &stk[*dp - 1];
            if (!f->parent_skip && !f->taken) { f->active = 1; f->taken = 1; }
            else f->active = 0;
        }
        return g_last_rc;
    }
    if (k68_stricmp(pcmd, "IF") == 0) {
        int *dp = NULL;
        if_frame_t *stk = cur_if_stk(&dp);
        int pskip = cur_if_skipping();
        if (!pskip) {
            const char *qp = peek;
            while (*qp == ' ' || *qp == '\t') qp++;
            if (qp[0] == '?') {
                const char *qr = qp + 1;
                while (*qr == ' ' || *qr == '\t') qr++;
                if (*qr == '\0') {
                    kcon_puts("NOT/S,WARN/S,ERROR/S,FAIL/S,EQ/K,NE/K,GT/K,GE/K,LT/K,LE/K,VAL/S,EXISTS/S,NOREQ/S\n");
                    return 0;
                }
            }
        }
        if (*dp < MAX_IF_DEPTH) {
            int cond = 0;
            if (!pskip) {
                char exp_args[384];
                expand_vars_and_backticks(peek, exp_args, sizeof(exp_args));
                cond = eval_if_condition(exp_args);
            }
            stk[*dp].parent_skip = pskip;
            stk[*dp].active = (!pskip && cond);
            stk[*dp].taken  = (!pskip && cond);
            (*dp)++;
        }
        return g_last_rc; /* Preserve prior RC across IF evaluation */
    }
    if (cur_if_skipping()) return 0;

    /* Expand $vars and `backticks` */
    char expanded[512];
    expand_vars_and_backticks(line, expanded, sizeof(expanded));

    /* Parse universal redirection tokens anywhere on line (>, >>, <, <>, *>, >NIL:) */
    char clean[512];
    char out_path[128] = "";
    char in_path[128]  = "";
    int out_append = 0, out_null = 0, has_out = 0, has_in = 0;
    size_t co = 0;
    int in_dq = 0;
    for (const char *q = expanded; *q; ) {
        if (*q == '*' && in_dq && q[1]) {
            if (co + 2 < sizeof(clean)) { clean[co++] = *q++; clean[co++] = *q++; }
            else q += 2;
            continue;
        }
        if (*q == '"') { in_dq = !in_dq; if (co + 1 < sizeof(clean)) clean[co++] = *q++; continue; }
        if (!in_dq && (*q == '>' || *q == '<' || (*q == '*' && q[1] == '>'))) {
            int is_out = 0, is_in = 0, app = 0;
            if (*q == '*' && q[1] == '>' && q[2] == '>') { is_out = 1; app = 1; q += 3; }
            else if (*q == '*' && q[1] == '>') { is_out = 1; q += 2; }
            else if (*q == '>' && q[1] == '>') { is_out = 1; app = 1; q += 2; }
            else if (*q == '>' && q[1] == '<') { is_in = 1; is_out = 1; q += 2; }
            else if (*q == '>') { is_out = 1; q++; }
            else if (*q == '<' && q[1] == '>') { is_in = 1; is_out = 1; q += 2; }
            else if (*q == '<') { is_in = 1; q++; }
            char tgt[128];
            dos_tok(&q, tgt, sizeof(tgt));
            if (is_out) {
                has_out = 1; out_append = app;
                k68_strncpy(out_path, tgt, sizeof(out_path) - 1);
                if (k68_stricmp(tgt, "NIL:") == 0 || k68_stricmp(tgt, "NULL:") == 0 || k68_strcmp(tgt, "/dev/null") == 0) out_null = 1;
            }
            if (is_in && !is_out) {
                has_in = 1;
                k68_strncpy(in_path, tgt, sizeof(in_path) - 1);
            }
            continue;
        }
        if (co + 1 < sizeof(clean)) clean[co++] = *q++;
        else q++;
    }
    clean[co] = '\0';
    dos_trim_nl(clean);
    if (!clean[0]) return 0;

    const char *p = clean;
    char cmd[64];
    dos_tok(&p, cmd, sizeof(cmd));
    while (*p == ' ' || *p == '\t') p++;
    const char *args = p;

    /* Check aliases (supports [] placeholder substitution!) */
    if (g_alias_depth < 8) {
        for (int i = 0; i < g_dos_alias_cnt; i++) {
            if (k68_stricmp(g_dos_aliases[i].name, cmd) == 0) {
                char ax[512];
                const char *ph = k68_strstr(g_dos_aliases[i].val, "[]");
                if (ph) {
                    size_t pl = (size_t)(ph - g_dos_aliases[i].val);
                    if (pl >= sizeof(ax)) pl = sizeof(ax) - 1;
                    k68_memcpy(ax, g_dos_aliases[i].val, pl);
                    ax[pl] = '\0';
                    k68_snprintf(ax + pl, sizeof(ax) - pl, "%s%s", args, ph + 2);
                } else {
                    k68_snprintf(ax, sizeof(ax), "%s %s", g_dos_aliases[i].val, args);
                }
                g_alias_depth++;
                int arc = dos_run_command_line(ax);
                g_alias_depth--;
                return arc;
            }
        }
    }

    /* Setup input & output redirection */
    uint8_t *in_buf = NULL; uint32_t in_sz = 0;
    if (has_in && in_path[0]) {
        if (!dos_IsFileSystem(in_path)) {
            BPTR ifh = dos_Open(in_path, 1005 /* MODE_OLDFILE */);
            if (!ifh) {
                kcon_printf("Cannot open input '%s'\n", in_path);
                g_ioerr = 205;
                return 10;
            }
            in_buf = (uint8_t *)k68_malloc(65536);
            if (in_buf) {
                LONG got = 0;
                while (in_sz < 65535U && (got = dos_Read(ifh, in_buf + in_sz, (LONG)(65535U - in_sz))) > 0) {
                    in_sz += (uint32_t)got;
                }
                in_buf[in_sz] = '\0';
            }
            (void)dos_Close(ifh);
            if (in_buf) kcon_input_push((const char *)in_buf, in_sz);
        } else {
            char rip[256]; dos_resolve_rel(in_path, rip, sizeof(rip));
            if (dos_read_file_dyn(rip, &in_buf, &in_sz) != 0) {
                kcon_printf("Cannot open input '%s'\n", in_path);
                g_ioerr = 205;
                return 10;
            }
            kcon_input_push((const char *)in_buf, in_sz);
        }
    }

    char *cap_buf = NULL; size_t cap_len = 0;
    if (has_out) {
        if (out_null) {
            kcon_capture_push(NULL, 0, &cap_len, 1);
        } else {
            cap_buf = (char *)k68_malloc(65536);
            if (cap_buf) kcon_capture_push(cap_buf, 65535, &cap_len, 0);
        }
    }

    int rc = -999;
    int has_path_prefix = (k68_strchr(cmd, ':') != NULL || k68_strchr(cmd, '/') != NULL);

    /* 0. If path-prefixed (e.g. C:Dir, SYS:C/Copy, REXXC:RX), resolve disk file FIRST */
    if (has_path_prefix) {
        char rp[256]; dos_resolve_rel(cmd, rp, sizeof(rp));
        fs_stat_t st;
        if (vfs_stat(rp, &st) == 0 && (st.mode & FS_MODE_IFREG)) {
            char hdr[160]; uint32_t hgot = 0;
            if (vfs_read_at(rp, 0, hdr, sizeof(hdr) - 1, &hgot) == 0 && hgot > 0) {
                hdr[hgot] = '\0';
                if (k68_strnicmp(hdr, "#!AMIGACMD ", 11) == 0) {
                    const char *hp = hdr + 11;
                    char bname[48]; dos_tok(&hp, bname, sizeof(bname));
                    rc = dos_dispatch_builtin_cmd(bname, args);
                    if (rc == -999) { kcon_printf("Unknown command %s\n", cmd); g_ioerr = 205; rc = 20; }
                } else if (k68_strnicmp(hdr, "WBAPP=", 6) == 0) {
                    const char *hp = hdr + 6;
                    char aname[48]; dos_tok(&hp, aname, sizeof(aname));
                    if (wb_desktop_is_running()) { wb_launch_named_app(aname, args); rc = 0; }
                    else { rc = dos_dispatch_builtin_cmd(aname, args); if (rc == -999) { kcon_printf("%s requires Ai XBench 64 v0.7\n", cmd); rc = 10; } }
                }
            }
            if (rc == -999) {
                if (st.amiga_prot & 0x40U) {
                    rc = dos_exec_script_file(rp, args);
                } else {
                    int erc = exec_any_binary(rp, args);
                    if (erc != -1) rc = erc;
                }
            }
        }
        if (rc == -999) {
            kcon_printf("Unknown command %s\n", cmd);
            g_ioerr = 205;
            rc = 20;
        }
    } else {
        /* 1. Resident commands with loaded Hunk SegList */
        for (int ri = 0; ri < g_dos_res_cnt; ri++) {
            if (g_dos_res_segs[ri] && k68_stricmp(g_dos_residents[ri], cmd) == 0) {
                char abuf[512];
                uint32_t al = 0;
                if (args && args[0]) {
                    while (args[al] && al < sizeof(abuf) - 2U) { abuf[al] = args[al]; al++; }
                }
                abuf[al++] = '\n';
                abuf[al] = '\0';
                rc = (int)dos_RunCommand(g_dos_res_segs[ri], g_dos_stack_sz, abuf, (LONG)al);
                break;
            }
        }
        /* 2. Built-in C: commands */
        int brc = (rc == -999) ? dos_dispatch_builtin_cmd(cmd, args) : rc;
        if (rc != -999) {
            /* already executed from resident SegList */
        } else if (brc != -999) {
            rc = brc;
        } else {
            /* 2. AMPL OS Plugins */
            int prc = plugins_try_run_cmd(cmd, args);
            if (prc != -999) {
                rc = prc;
            } else {
                /* 3. Search CWD, Path entries, /usr/bin, /bin, S:, C: for descriptor, Hunk/ELF OR +s script! */
                char cands[24][160];
                int nc = 0;
                char rel[160]; dos_resolve_rel(cmd, rel, sizeof(rel));
                k68_strncpy(cands[nc++], rel, 159);
                if (k68_stricmp(rel, cmd) != 0 && nc < 24) k68_strncpy(cands[nc++], cmd, 159);
                for (int i = 0; i < g_dos_path_cnt && nc < 24; i++) {
                    dos_join_amiga(g_dos_paths[i], cmd, cands[nc++], 159);
                }
                if (nc < 24) k68_snprintf(cands[nc++], 159, "S:%s", cmd);
                if (nc < 24) k68_snprintf(cands[nc++], 159, "/usr/bin/%s", cmd);
                if (nc < 24) k68_snprintf(cands[nc++], 159, "/bin/%s", cmd);

                for (int i = 0; i < nc; i++) {
                    fs_stat_t st;
                    if (vfs_stat(cands[i], &st) == 0 && (st.mode & FS_MODE_IFREG)) {
                        char hdr[160]; uint32_t hgot = 0;
                        if (vfs_read_at(cands[i], 0, hdr, sizeof(hdr) - 1, &hgot) == 0 && hgot > 0) {
                            hdr[hgot] = '\0';
                            if (k68_strnicmp(hdr, "#!AMIGACMD ", 11) == 0) {
                                const char *hp = hdr + 11;
                                char bname[48]; dos_tok(&hp, bname, sizeof(bname));
                                int drc = dos_dispatch_builtin_cmd(bname, args);
                                if (drc != -999) { rc = drc; break; }
                            } else if (k68_strnicmp(hdr, "WBAPP=", 6) == 0) {
                                const char *hp = hdr + 6;
                                char aname[48]; dos_tok(&hp, aname, sizeof(aname));
                                if (wb_desktop_is_running()) { wb_launch_named_app(aname, args); rc = 0; break; }
                                int drc = dos_dispatch_builtin_cmd(aname, args);
                                if (drc != -999) { rc = drc; break; }
                            }
                        }
                        if (st.amiga_prot & 0x40U) { /* FIBF_SCRIPT (+s) auto-exec! */
                            rc = dos_exec_script_file(cands[i], args);
                            break;
                        }
                        int erc = exec_any_binary(cands[i], args);
                        if (erc != -1) { rc = erc; break; }
                    }
                }
                if (rc == -999) {
                    kcon_printf("Unknown command %s\n", cmd);
                    g_ioerr = 205;
                    rc = 20;
                }
            }
        }
    }

    if (has_out) {
        if (out_null) {
            kcon_capture_pop();
        } else if (cap_buf) {
            kcon_capture_pop();
            if (!dos_IsFileSystem(out_path)) {
                BPTR ofh = dos_Open(out_path, 1006 /* MODE_NEWFILE */);
                if (ofh) {
                    if (cap_len > 0) (void)dos_Write(ofh, cap_buf, (LONG)cap_len);
                    (void)dos_Close(ofh);
                }
            } else {
                char rop[256]; dos_resolve_rel(out_path, rop, sizeof(rop));
                if (out_append) (void)dos_append_file(rop, cap_buf, (uint32_t)cap_len);
                else            (void)vfs_write_all(rop, cap_buf, (uint32_t)cap_len);
            }
            k68_free(cap_buf);
        }
    }
    if (has_in && in_buf) {
        kcon_input_pop();
        k68_free(in_buf);
    }

    g_last_rc = rc;
    return rc;
}

static char *find_unquoted_sep(char *str, const char *sep) {
    if (!str || !sep || !sep[0]) return NULL;
    size_t sl = k68_strlen(sep);
    int in_dq = 0, in_bt = 0;
    for (char *q = str; *q; q++) {
        if (*q == '*' && in_dq && q[1]) { q++; continue; }
        if (*q == '"' && !in_bt) in_dq = !in_dq;
        else if (*q == '`') in_bt = !in_bt;
        else if (!in_dq && !in_bt && k68_strncmp(q, sep, sl) == 0) return q;
    }
    return NULL;
}

int dos_run_command_line(const char *raw_line) {
    if (!raw_line) return 0;
    char full[768];
    k68_strncpy(full, raw_line, sizeof(full) - 1);
    full[sizeof(full) - 1] = '\0';
    strip_comment(full);
    if (!full[0]) return 0;

    /* Guard skipped IF blocks BEFORE splitting pipelines or multi-commands */
    if (cur_if_skipping()) {
        const char *pk = full;
        char pcmd[32]; pcmd[0] = '\0';
        dos_tok(&pk, pcmd, sizeof(pcmd));
        if (k68_stricmp(pcmd, "IF") != 0 && k68_stricmp(pcmd, "ELSE") != 0 && k68_stricmp(pcmd, "ENDIF") != 0) {
            return 0;
        }
    }

    /* Configurable multi-command separator (_mchar, e.g. Set _mchar "||") */
    char mchar[16]; mchar[0] = '\0';
    if (dos_get_var("_mchar", mchar, sizeof(mchar), 0) == 0 && mchar[0]) {
        char *mpos = find_unquoted_sep(full, mchar);
        if (mpos) {
            size_t ml = k68_strlen(mchar);
            *mpos = '\0';
            char *rhs = mpos + ml;
            int rc1 = dos_run_command_line(full);
            if (g_quit_shell) return rc1;
            if (g_script_depth > 0) {
                script_ctx_t *sc = g_script_stk[g_script_depth - 1];
                if (sc->quit_req || sc->jumped) return rc1;
            }
            return dos_run_command_line(rhs);
        }
    }

    /* Configurable pipeline separator (_pchar, default "|") */
    char pchar[16]; k68_strcpy(pchar, "|");
    char pv[16]; pv[0] = '\0';
    if (dos_get_var("_pchar", pv, sizeof(pv), 0) == 0 && pv[0]) {
        k68_strncpy(pchar, pv, sizeof(pchar) - 1);
        pchar[sizeof(pchar) - 1] = '\0';
    }
    char *pipe_pos = find_unquoted_sep(full, pchar);
    if (!pipe_pos) {
        int rc = run_single_stage(full);
        if (k68_strnicmp(full, "MOUNTGDRIVE", 11) != 0 &&
            k68_strnicmp(full, "GDRIVEPREFS", 11) != 0) {
            gdrive_vfs_auto_sync_if_dirty();
        }
        return rc;
    }

    /* Pipeline: stage1 <pchar> stage2 */
    size_t pl_sep = k68_strlen(pchar);
    *pipe_pos = '\0';
    char *rhs = pipe_pos + pl_sep;
    char *pbuf = (char *)k68_malloc(32768);
    if (!pbuf) return 20;
    size_t plen = 0;
    kcon_capture_push(pbuf, 32767, &plen, 0);
    int rc1 = run_single_stage(full);
    kcon_capture_pop();
    pbuf[plen] = '\0';

    kcon_input_push(pbuf, plen);
    int rc2 = dos_run_command_line(rhs);
    kcon_input_pop();
    k68_free(pbuf);
    g_last_rc = (rc2 != 0) ? rc2 : rc1;
    gdrive_vfs_auto_sync_if_dirty();
    return g_last_rc;
}

void dos_shell_loop(void) {
    char line[512];
    g_quit_shell = 0;
    while (!g_quit_shell) {
        print_prompt();
        kcon_readline(line, sizeof(line));
        dos_trim_nl(line);
        if (k68_strcmp(line, "!!") == 0) {
            if (g_dos_hist_cnt > 0) {
                k68_strncpy(line, g_dos_hist[g_dos_hist_cnt - 1], sizeof(line) - 1);
                line[sizeof(line) - 1] = '\0';
                kcon_printf("%s\n", line);
            } else {
                kcon_puts("History: empty\n");
                continue;
            }
        } else if (line[0] == '!' && line[1] >= '0' && line[1] <= '9') {
            int idx = k68_atoi(line + 1);
            if (idx >= 1 && idx <= g_dos_hist_cnt) {
                k68_strncpy(line, g_dos_hist[idx - 1], sizeof(line) - 1);
                line[sizeof(line) - 1] = '\0';
                kcon_printf("%s\n", line);
            } else {
                kcon_printf("History: event %d not found\n", idx);
                continue;
            }
        }
        if (line[0]) dos_history_record(line);
        g_last_rc = dos_run_command_line(line);
    }
}
