#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _MSC_VER
#include <io.h>
#else
#include <unistd.h>
#endif
#include <errno.h>

#include "mujs.h"

static char *xoptarg; /* Global argument pointer. */
static int xoptind = 0; /* Global argv index. */
static int xgetopt(int argc, char *argv[], char *optstring)
{
	static char *scan = NULL; /* Private scan pointer. */

	char c;
	char *place;

	xoptarg = NULL;

	if (!scan || *scan == '\0') {
		if (xoptind == 0)
			xoptind++;

		if (xoptind >= argc || argv[xoptind][0] != '-' || argv[xoptind][1] == '\0')
			return EOF;
		if (argv[xoptind][1] == '-' && argv[xoptind][2] == '\0') {
			xoptind++;
			return EOF;
		}

		scan = argv[xoptind]+1;
		xoptind++;
	}

	c = *scan++;
	place = strchr(optstring, c);

	if (!place || c == ':') {
		fprintf(stderr, "%s: unknown option -%c\n", argv[0], c);
		return '?';
	}

	place++;
	if (*place == ':') {
		if (*scan != '\0') {
			xoptarg = scan;
			scan = NULL;
		} else if (xoptind < argc) {
			xoptarg = argv[xoptind];
			xoptind++;
		} else {
			fprintf(stderr, "%s: option requires argument -%c\n", argv[0], c);
			return ':';
		}
	}

	return c;
}

#ifdef HAVE_READLINE
#include <readline/readline.h>
#include <readline/history.h>
#else
void using_history(void) { }
void add_history(const char *string) { }
void rl_bind_key(int key, void (*fun)(void)) { }
void rl_insert(void) { }
char *readline(const char *prompt)
{
	static char line[500], *p;
	int n;
	fputs(prompt, stdout);
	p = fgets(line, sizeof line, stdin);
	if (p) {
		n = strlen(line);
		if (n > 0 && line[n-1] == '\n')
			line[--n] = 0;
		p = malloc(n+1);
		memcpy(p, line, n+1);
		return p;
	}
	return NULL;
}
#endif

#define PS1 "> "

#ifdef __AMIGAOS68K_POSIX__
#include <stdint.h>
#include <time.h>
#include <amigaos68k/amiga_lvo.h>
#include "bp_font_cp437.h"

#define AMIJS_W 720
#define AMIJS_H 480

static uint32_t g_js_fb[AMIJS_W * AMIJS_H];
static char g_js_editor[4096];
static int  g_js_ed_len = 0;
static char g_js_out[4096];
static int  g_js_out_len = 0;
static int  g_js_gui_active = 0;

static uint32_t js_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL);
}

static void js_out_append(const char *s) {
    if (!s) return;
    while (*s) {
        if (g_js_out_len >= (int)sizeof(g_js_out) - 2) {
            memmove(g_js_out, g_js_out + 1024, (size_t)(g_js_out_len - 1024));
            g_js_out_len -= 1024;
        }
        g_js_out[g_js_out_len++] = *s++;
    }
    g_js_out[g_js_out_len] = 0;
}

static void js_rect(int x, int y, int w, int h, uint32_t col) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > AMIJS_W) w = AMIJS_W - x;
    if (y + h > AMIJS_H) h = AMIJS_H - y;
    for (int yy = 0; yy < h; yy++) {
        uint32_t *row = g_js_fb + (y + yy) * AMIJS_W + x;
        for (int xx = 0; xx < w; xx++) row[xx] = col;
    }
}

static void js_draw_str(int x, int y, const char *s, uint32_t col, int max_chars) {
    int n = 0;
    while (*s && (max_chars < 0 || n < max_chars)) {
        unsigned char c = (unsigned char)*s++;
        if (c >= 32 && c <= 126) {
            const uint8_t *g = g_bp_ascii_8x16[c - 32];
            for (int r = 0; r < 16; r++) {
                int py = y + r;
                if (py < 0 || py >= AMIJS_H) continue;
                uint8_t bits = g[r];
                for (int b = 0; b < 8; b++) {
                    if (bits & (0x80U >> b)) {
                        int px = x + b;
                        if (px >= 0 && px < AMIJS_W) g_js_fb[py * AMIJS_W + px] = col;
                    }
                }
            }
        }
        x += 8; n++;
    }
}

static void js_draw_text_box(int x, int y, int w, int h, const char *txt, uint32_t bg, uint32_t fg) {
    js_rect(x, y, w, h, 0xFF5A6575U);
    js_rect(x + 1, y + 1, w - 2, h - 2, bg);
    int maxc = (w - 16) / 8;
    int maxr = (h - 10) / 16;
    const char *p = txt;
    int row = 0;
    while (*p && row < maxr) {
        const char *eol = strchr(p, '\n');
        int len = eol ? (int)(eol - p) : (int)strlen(p);
        if (len > maxc) len = maxc;
        js_draw_str(x + 8, y + 5 + row * 16, p, fg, len);
        row++;
        if (!eol) break;
        p = eol + 1;
    }
}

static void js_gui_render(int win) {
    js_rect(0, 0, AMIJS_W, AMIJS_H, 0xFFE6EAF0U);
    js_draw_str(12, 8, "Script Editor (ES5 JavaScript) — Ctrl+R / Toolbar Run:", 0xFF1A3568U, 86);
    js_draw_text_box(10, 28, AMIJS_W - 20, 224, g_js_editor, 0xFFFFFFFFU, 0xFF111111U);
    js_draw_str(12, 260, "REPL / Console Output:", 0xFF1A3568U, 86);
    js_draw_text_box(10, 280, AMIJS_W - 20, 168, g_js_out, 0xFF121822U, 0xFF88EE99U);
    js_rect(0, AMIJS_H - 24, AMIJS_W, 24, 0xFFD0D6E0U);
    js_draw_str(12, AMIJS_H - 20, "AmiJS / MuJS ES5  |  [New] [Run] [Clear] [GC] [Sample]  |  ESC/Close to exit", 0xFF222222U, 86);
    amiga_wb_win_blit(win, g_js_fb, AMIJS_W, AMIJS_H);
}

static void js_gui_run_script(js_State *J) {
    js_out_append(">>> Running script...\n");
    if (js_ploadstring(J, "[editor]", g_js_editor)) {
        js_out_append("ERROR: ");
        js_out_append(js_trystring(J, -1, "SyntaxError"));
        js_out_append("\n");
        js_pop(J, 1);
        return;
    }
    js_pushundefined(J);
    if (js_pcall(J, 0)) {
        js_out_append("ERROR: ");
        js_out_append(js_trystring(J, -1, "RuntimeError"));
        js_out_append("\n");
        js_pop(J, 1);
        return;
    }
    if (js_isdefined(J, -1)) {
        js_out_append("=> ");
        js_out_append(js_tryrepr(J, -1, "[object]"));
        js_out_append("\n");
    }
    js_pop(J, 1);
}

static void js_gui_load_sample(void) {
    const char *smp =
        "// AmiJS ES5 Sample Script\n"
        "function fib(n) {\n"
        "  return n <= 1 ? n : fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "print('AmI x64 v0.7 JavaScript Engine Ready!');\n"
        "for (var i = 0; i <= 8; i++) print('fib(' + i + ') = ' + fib(i));\n";
    strncpy(g_js_editor, smp, sizeof(g_js_editor) - 1);
    g_js_editor[sizeof(g_js_editor) - 1] = 0;
    g_js_ed_len = (int)strlen(g_js_editor);
}

static int run_amijs_gui(js_State *J, uint32_t hold_ms) {
    int win = amiga_wb_win_open("AmiJS - JavaScript ES5 IDE & REPL", AMIJS_W, AMIJS_H, AMIGA_WB_WIN_MENU);
    if (win < 0) return 1;
    amiga_wb_menu_spec_t ms;
    memset(&ms, 0, sizeof(ms));
    ms.attach_to_win = 1;
    ms.menu_count = 4;
    strcpy(ms.menu_titles[0], "File");
    strcpy(ms.menu_titles[1], "Edit");
    strcpy(ms.menu_titles[2], "Run");
    strcpy(ms.menu_titles[3], "Help");
    ms.item_count = 6;
    ms.items[0].menu_idx = 0; strcpy(ms.items[0].label, "New");
    ms.items[1].menu_idx = 0; strcpy(ms.items[1].label, "Load Sample");
    ms.items[2].menu_idx = 0; strcpy(ms.items[2].label, "Quit");
    ms.items[3].menu_idx = 1; strcpy(ms.items[3].label, "Clear Output");
    ms.items[4].menu_idx = 2; strcpy(ms.items[4].label, "Run Script");
    ms.items[5].menu_idx = 2; strcpy(ms.items[5].label, "Garbage Collect");
    (void)amiga_wb_win_chrome(win, 0, &ms, 1);

    amiga_wb_tb_strip_spec_t tb;
    memset(&tb, 0, sizeof(tb));
    tb.dock_edge = 0; tb.tile_w = 56; tb.tile_h = 28; tb.pad = 4; tb.gap = 4; tb.count = 5;
    tb.tiles[0].tile_id = 1; tb.tiles[0].menu_code = 0xFFFF; tb.tiles[0].flags = 0x0010; tb.tiles[0].gfx_type = 3; tb.tiles[0].gfx_ptr = 1; strcpy(tb.tiles[0].label, "New");
    tb.tiles[1].tile_id = 2; tb.tiles[1].menu_code = 0xFFFF; tb.tiles[1].flags = 0x0010; tb.tiles[1].gfx_type = 3; tb.tiles[1].gfx_ptr = 15; strcpy(tb.tiles[1].label, "Run");
    tb.tiles[2].tile_id = 3; tb.tiles[2].menu_code = 0xFFFF; tb.tiles[2].flags = 0x0010; tb.tiles[2].gfx_type = 3; tb.tiles[2].gfx_ptr = 8; strcpy(tb.tiles[2].label, "Clear");
    tb.tiles[3].tile_id = 4; tb.tiles[3].menu_code = 0xFFFF; tb.tiles[3].flags = 0x0010; tb.tiles[3].gfx_type = 3; tb.tiles[3].gfx_ptr = 14; strcpy(tb.tiles[3].label, "GC");
    tb.tiles[4].tile_id = 5; tb.tiles[4].menu_code = 0xFFFF; tb.tiles[4].flags = 0x0010; tb.tiles[4].gfx_type = 3; tb.tiles[4].gfx_ptr = 2; strcpy(tb.tiles[4].label, "Sample");
    (void)amiga_wb_win_chrome(win, 1, &tb, 0);

    g_js_gui_active = 1;
    g_js_out[0] = 0; g_js_out_len = 0;
    js_gui_load_sample();
    js_gui_run_script(J);
    js_gui_render(win);

    uint32_t start_ms = js_now_ms();
    int running = 1;
    while (running) {
        if (hold_ms > 0 && (js_now_ms() - start_ms) >= hold_ms) break;
        amiga_wb_event_t ev;
        if (amiga_wb_win_poll_event(win, &ev, 25) > 0) {
            if (ev.type == AMIGA_WB_EV_CLOSE) { running = 0; }
            else if (ev.type == AMIGA_WB_EV_TOOLBAR) {
                if (ev.code == 1) { g_js_editor[0] = 0; g_js_ed_len = 0; }
                else if (ev.code == 2) { js_gui_run_script(J); }
                else if (ev.code == 3) { g_js_out[0] = 0; g_js_out_len = 0; }
                else if (ev.code == 4) { js_gc(J, 0); js_out_append("[GC complete]\n"); }
                else if (ev.code == 5) { js_gui_load_sample(); }
                js_gui_render(win);
            } else if (ev.type == AMIGA_WB_EV_MENUPICK) {
                uint16_t mn = (uint16_t)(ev.code & 0x1F);
                uint16_t it = (uint16_t)((ev.code >> 5) & 0x3F);
                if (mn == 0 && it == 0) { g_js_editor[0] = 0; g_js_ed_len = 0; }
                else if (mn == 0 && it == 1) { js_gui_load_sample(); }
                else if (mn == 0 && it == 2) { running = 0; }
                else if (mn == 1 && it == 0) { g_js_out[0] = 0; g_js_out_len = 0; }
                else if (mn == 2 && it == 0) { js_gui_run_script(J); }
                else if (mn == 2 && it == 1) { js_gc(J, 0); js_out_append("[GC complete]\n"); }
                js_gui_render(win);
            } else if (ev.type == AMIGA_WB_EV_KEY) {
                unsigned char ch = (unsigned char)ev.code;
                if (ch == 0x1B) { running = 0; }
                else if (ch == 18) { js_gui_run_script(J); js_gui_render(win); }
                else if ((ch == 8 || ch == 127) && g_js_ed_len > 0) {
                    g_js_editor[--g_js_ed_len] = 0; js_gui_render(win);
                } else if (ch == '\r' || ch == '\n') {
                    if (g_js_ed_len < (int)sizeof(g_js_editor) - 2) {
                        g_js_editor[g_js_ed_len++] = '\n'; g_js_editor[g_js_ed_len] = 0;
                    }
                    js_gui_render(win);
                } else if (ch >= 32 && ch <= 126 && g_js_ed_len < (int)sizeof(g_js_editor) - 2) {
                    g_js_editor[g_js_ed_len++] = (char)ch; g_js_editor[g_js_ed_len] = 0;
                    js_gui_render(win);
                }
            }
        }
    }
    g_js_gui_active = 0;
    amiga_wb_win_close(win);
    return 0;
}
#endif


static void jsB_gc(js_State *J)
{
	int report = js_toboolean(J, 1);
	js_gc(J, report);
	js_pushundefined(J);
}

static void jsB_load(js_State *J)
{
	int i, n = js_gettop(J);
	for (i = 1; i < n; ++i) {
		js_loadfile(J, js_tostring(J, i));
		js_pushundefined(J);
		js_call(J, 0);
		js_pop(J, 1);
	}
	js_pushundefined(J);
}

static void jsB_compile(js_State *J)
{
	const char *source = js_tostring(J, 1);
	const char *filename = js_isdefined(J, 2) ? js_tostring(J, 2) : "[string]";
	js_loadstring(J, filename, source);
}

static void jsB_print(js_State *J)
{
	int i, top = js_gettop(J);
	for (i = 1; i < top; ++i) {
		const char *s = js_tostring(J, i);
		if (i > 1) { putchar(' ');
#ifdef __AMIGAOS68K_POSIX__
			if (g_js_gui_active) js_out_append(" ");
#endif
		}
		fputs(s, stdout);
#ifdef __AMIGAOS68K_POSIX__
		if (g_js_gui_active) js_out_append(s);
#endif
	}
	putchar('\n');
#ifdef __AMIGAOS68K_POSIX__
	if (g_js_gui_active) js_out_append("\n");
#endif
	js_pushundefined(J);
}

static void jsB_write(js_State *J)
{
	int i, top = js_gettop(J);
	for (i = 1; i < top; ++i) {
		const char *s = js_tostring(J, i);
		if (i > 1) putchar(' ');
		fputs(s, stdout);
	}
	js_pushundefined(J);
}

static void jsB_read(js_State *J)
{
	const char *filename = js_tostring(J, 1);
	FILE *f;
	char *s;
	int n, t;

	f = fopen(filename, "rb");
	if (!f) {
		js_error(J, "cannot open file '%s': %s", filename, strerror(errno));
	}

	if (fseek(f, 0, SEEK_END) < 0) {
		fclose(f);
		js_error(J, "cannot seek in file '%s': %s", filename, strerror(errno));
	}

	n = ftell(f);
	if (n < 0) {
		fclose(f);
		js_error(J, "cannot tell in file '%s': %s", filename, strerror(errno));
	}

	if (fseek(f, 0, SEEK_SET) < 0) {
		fclose(f);
		js_error(J, "cannot seek in file '%s': %s", filename, strerror(errno));
	}

	s = malloc(n + 1);
	if (!s) {
		fclose(f);
		js_error(J, "out of memory");
	}

	t = fread(s, 1, n, f);
	if (t != n) {
		free(s);
		fclose(f);
		js_error(J, "cannot read data from file '%s': %s", filename, strerror(errno));
	}
	s[n] = 0;

	js_pushstring(J, s);
	free(s);
	fclose(f);
}

static void jsB_readline(js_State *J)
{
	char *line = readline("");
	if (!line) {
		js_pushnull(J);
		return;
	}
	js_pushstring(J, line);
	if (*line)
		add_history(line);
	free(line);
}

static void jsB_quit(js_State *J)
{
	exit(js_tonumber(J, 1));
}

static void jsB_repr(js_State *J)
{
	js_repr(J, 1);
}

static const char *require_js =
	"function require(name) {\n"
	"var cache = require.cache;\n"
	"if (name in cache) return cache[name];\n"
	"var exports = {};\n"
	"cache[name] = exports;\n"
	"Function('exports', read(name+'.js'))(exports);\n"
	"return exports;\n"
	"}\n"
	"require.cache = Object.create(null);\n"
;


static const char *stacktrace_js =
	"Error.prototype.toString = function() { return this.stack }\n"
;

static const char *console_js =
	"var console = { log: print, debug: print, warn: print, error: print };"
;

static int eval_print(js_State *J, const char *source)
{
	if (js_ploadstring(J, "[stdin]", source)) {
		fprintf(stderr, "%s\n", js_trystring(J, -1, "Error"));
		js_pop(J, 1);
		return 1;
	}
	js_pushundefined(J);
	if (js_pcall(J, 0)) {
		fprintf(stderr, "%s\n", js_trystring(J, -1, "Error"));
		js_pop(J, 1);
		return 1;
	}
	if (js_isdefined(J, -1)) {
		printf("%s\n", js_tryrepr(J, -1, "can't convert to string"));
	}
	js_pop(J, 1);
	return 0;
}

static char *read_stdin(void)
{
	int n = 0;
	int t = 512;
	char *s = NULL;

	for (;;) {
		char *ss = realloc(s, t);
		if (!ss) {
			free(s);
			fprintf(stderr, "cannot allocate storage for stdin contents\n");
			return NULL;
		}
		s = ss;
		n += fread(s + n, 1, t - n - 1, stdin);
		if (n < t - 1)
			break;
		t *= 2;
	}

	if (ferror(stdin)) {
		free(s);
		fprintf(stderr, "error reading stdin\n");
		return NULL;
	}

	s[n] = 0;
	return s;
}

static void usage(void)
{
	fprintf(stderr, "Usage: mujs [options] [script [scriptArgs*]]\n");
	fprintf(stderr, "\t-i\tEnter interactive prompt after running code.\n");
	fprintf(stderr, "\t-s\tCheck strictness.\n");
	fprintf(stderr, "\t-e CODE\tEvaluate JavaScript snippet and exit.\n");
	fprintf(stderr, "\t-R -\tSet run limit (number of instructions).\n");
	fprintf(stderr, "\t-M -\tSet memory limit (number of bytes).\n");
	exit(1);
}

int
main(int argc, char **argv)
{
	char *input;
	js_State *J;
	int status = 0;
	int strict = 0;
	int interactive = 0;
	int runlimit = 0;
	int memlimit = 0;
	const char *eval_code = NULL;
	int i, c;
	int gui_mode = 0;
	int no_gui = 0;
	unsigned long hold_ms = 0;
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--gui") == 0) gui_mode = 1;
		else if (strcmp(argv[i], "--cli") == 0 || strcmp(argv[i], "--no-gui") == 0) no_gui = 1;
		else if (strcmp(argv[i], "--hold-ms") == 0 && i + 1 < argc) { hold_ms = strtoul(argv[++i], NULL, 10); }
	}

	if (argc >= 2 && strcmp(argv[1], "--version") == 0) {
		printf("AmiJS / MuJS %d.%d.%d\n",
			JS_VERSION_MAJOR, JS_VERSION_MINOR, JS_VERSION_PATCH);
		return 0;
	}

	if (!gui_mode) {
		for (i = 1; i < argc; i++) {
			if (strcmp(argv[i], "--cli") == 0 || strcmp(argv[i], "--no-gui") == 0) continue;
			if (strcmp(argv[i], "--hold-ms") == 0 && i + 1 < argc) { i++; continue; }
			if (strcmp(argv[i], "-i") == 0) { interactive = 1; continue; }
			if (strcmp(argv[i], "-s") == 0) { strict = 1; continue; }
			if (strcmp(argv[i], "-e") == 0 && i + 1 < argc) { eval_code = argv[++i]; continue; }
			if (strcmp(argv[i], "-R") == 0 && i + 1 < argc) { runlimit = atoi(argv[++i]); continue; }
			if (strcmp(argv[i], "-M") == 0 && i + 1 < argc) { memlimit = atoi(argv[++i]); continue; }
			if (argv[i][0] == '-') usage();
			xoptind = i;
			break;
		}
		if (i >= argc) xoptind = argc;
	}

	J = js_newstate(NULL, NULL, strict ? JS_STRICT : 0);
	if (!J) {
		fprintf(stderr, "Could not initialize MuJS.\n");
		exit(1);
	}

	js_newcfunction(J, jsB_gc, "gc", 0);
	js_setglobal(J, "gc");

	js_newcfunction(J, jsB_load, "load", 1);
	js_setglobal(J, "load");

	js_newcfunction(J, jsB_compile, "compile", 2);
	js_setglobal(J, "compile");

	js_newcfunction(J, jsB_print, "print", 0);
	js_setglobal(J, "print");

	js_newcfunction(J, jsB_write, "write", 0);
	js_setglobal(J, "write");

	js_newcfunction(J, jsB_read, "read", 1);
	js_setglobal(J, "read");

	js_newcfunction(J, jsB_readline, "readline", 0);
	js_setglobal(J, "readline");

	js_newcfunction(J, jsB_repr, "repr", 0);
	js_setglobal(J, "repr");

	js_newcfunction(J, jsB_quit, "quit", 1);
	js_setglobal(J, "quit");

	js_dostring(J, require_js);
	js_dostring(J, stacktrace_js);
	js_dostring(J, console_js);

#ifdef __AMIGAOS68K_POSIX__
	if (!no_gui && (gui_mode || (argc == 1 && !eval_code && isatty(0)))) {
		int grc = run_amijs_gui(J, (uint32_t)hold_ms);
		js_gc(J, 0); js_freestate(J); return grc;
	}
#endif

	if (eval_code) {
		js_setlimit(J, runlimit, memlimit);
		if (eval_print(J, eval_code))
			status = 1;
	} else if (xoptind == argc) {
		interactive = 1;
	} else {
		c = xoptind++;

		js_newarray(J);
		i = 0;
		while (xoptind < argc) {
			js_pushstring(J, argv[xoptind++]);
			js_setindex(J, -2, i++);
		}
		js_setglobal(J, "scriptArgs");

		js_setlimit(J, runlimit, memlimit);
		if (js_dofile(J, argv[c]))
			status = 1;
	}

	if (interactive) {
		printf("Welcome to MuJS %d.%d.%d.\n",
			JS_VERSION_MAJOR, JS_VERSION_MINOR, JS_VERSION_PATCH);
		if (isatty(0)) {
			using_history();
			rl_bind_key('\t', rl_insert);
			input = readline(PS1);
			while (input) {
				js_setlimit(J, runlimit, memlimit);
				eval_print(J, input);
				if (*input)
					add_history(input);
				free(input);
				input = readline(PS1);
			}
			putchar('\n');
		} else {
			input = read_stdin();
			js_setlimit(J, runlimit, memlimit);
			if (!input || js_dostring(J, input))
				status = 1;
			free(input);
		}
	}

	js_gc(J, 0);
	js_freestate(J);

	return status;
}
