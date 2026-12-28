#define _POSIX_C_SOURCE 200809L
#include "aw_common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <malloc.h>
#include <quickjs.h>
#include <wasm3/wasm3.h>
#include <wasm3/m3_env.h>
#include <lua.h>
#include <lualib.h>
#include <lauxlib.h>
#include "aw_fast_ascii.h"

#define AW_MAX_SCRIPT_BYTES (256U * 1024U)

typedef struct aw_js_ctx {
    aw_app_t *app;
    aw_tab_t *tab;
} aw_js_ctx_t;

/* ==================== QuickJS-NG Bindings ==================== */
static JSValue js_console_common(JSContext *ctx, int argc, JSValueConst *argv, char lvl) {
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    char buf[220];
    buf[0] = 0;
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (s) {
            if (i > 0 && strlen(buf) + 1 < sizeof(buf)) strcat(buf, " ");
            strncat(buf, s, sizeof(buf) - 1 - strlen(buf));
            JS_FreeCString(ctx, s);
        }
    }
    if (sc && sc->app) aw_log_console(sc->app, lvl, buf);
    return JS_UNDEFINED;
}
static JSValue js_console_log(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; return js_console_common(ctx, argc, argv, 'I');
}
static JSValue js_console_warn(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; return js_console_common(ctx, argc, argv, 'W');
}
static JSValue js_console_err(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; return js_console_common(ctx, argc, argv, 'E');
}

static JSValue js_el_set_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    int32_t idx = -1;
    JSValue iv = JS_GetPropertyStr(ctx, this_val, "__nodeIdx");
    JS_ToInt32(ctx, &idx, iv);
    JS_FreeValue(ctx, iv);
    if (sc && sc->tab && idx >= 0 && argc >= 1) {
        const char *s = JS_ToCString(ctx, argv[0]);
        if (s) {
            aw_dom_set_text(sc->tab, idx, s);
            JS_FreeCString(ctx, s);
        }
    }
    return JS_UNDEFINED;
}

static JSValue js_el_get_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)argc; (void)argv;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    int32_t idx = -1;
    JSValue iv = JS_GetPropertyStr(ctx, this_val, "__nodeIdx");
    JS_ToInt32(ctx, &idx, iv);
    JS_FreeValue(ctx, iv);
    char buf[1024] = "";
    if (sc && sc->tab && idx >= 0) aw_dom_get_text(sc->tab, idx, buf, sizeof(buf));
    return JS_NewString(ctx, buf);
}

static JSValue js_noop(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)ctx; (void)this_val; (void)argc; (void)argv;
    return JS_UNDEFINED;
}

static JSValue js_el_return_arg0(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc >= 1) return JS_DupValue(ctx, argv[0]);
    return JS_UNDEFINED;
}

static JSValue js_el_get_attr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    int32_t idx = -1;
    JSValue iv = JS_GetPropertyStr(ctx, this_val, "__nodeIdx");
    JS_ToInt32(ctx, &idx, iv);
    JS_FreeValue(ctx, iv);
    if (!sc || !sc->tab || idx < 0 || idx >= sc->tab->node_count || argc < 1) return JS_NULL;
    const char *an = JS_ToCString(ctx, argv[0]);
    if (!an) return JS_NULL;
    aw_dom_node_t *dn = &sc->tab->nodes[idx];
    const char *val = NULL;
    if (strcasecmp(an, "id") == 0) val = dn->id_attr;
    else if (strcasecmp(an, "class") == 0) val = dn->class_attr;
    else if (strcasecmp(an, "href") == 0) val = dn->href;
    else if (strcasecmp(an, "src") == 0) val = dn->src;
    else if (strcasecmp(an, "style") == 0) val = dn->style_attr;
    JS_FreeCString(ctx, an);
    return val ? JS_NewString(ctx, val) : JS_NULL;
}

static JSValue js_el_set_attr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    int32_t idx = -1;
    JSValue iv = JS_GetPropertyStr(ctx, this_val, "__nodeIdx");
    JS_ToInt32(ctx, &idx, iv);
    JS_FreeValue(ctx, iv);
    if (!sc || !sc->tab || idx < 0 || idx >= sc->tab->node_count || argc < 2) return JS_UNDEFINED;
    const char *an = JS_ToCString(ctx, argv[0]);
    const char *av = JS_ToCString(ctx, argv[1]);
    if (an && av) {
        aw_dom_node_t *dn = &sc->tab->nodes[idx];
        char *dup = aw_arena_strdup(&sc->tab->doc_arena, av);
        if (strcasecmp(an, "id") == 0) dn->id_attr = dup;
        else if (strcasecmp(an, "class") == 0) dn->class_attr = dup;
        else if (strcasecmp(an, "href") == 0) dn->href = dup;
        else if (strcasecmp(an, "src") == 0) dn->src = dup;
        else if (strcasecmp(an, "style") == 0) dn->style_attr = dup;
    }
    if (an) JS_FreeCString(ctx, an);
    if (av) JS_FreeCString(ctx, av);
    return JS_UNDEFINED;
}

static JSValue js_cl_contains(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    int32_t idx = -1;
    JSValue iv = JS_GetPropertyStr(ctx, this_val, "__nodeIdx");
    JS_ToInt32(ctx, &idx, iv);
    JS_FreeValue(ctx, iv);
    if (!sc || !sc->tab || idx < 0 || idx >= sc->tab->node_count || argc < 1) return JS_FALSE;
    const char *cls = sc->tab->nodes[idx].class_attr;
    const char *tok = JS_ToCString(ctx, argv[0]);
    if (!tok || !cls) { if (tok) JS_FreeCString(ctx, tok); return JS_FALSE; }
    size_t tl = strlen(tok);
    bool found = false;
    const char *p = cls;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n') p++;
        const char *st = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n') p++;
        if ((size_t)(p - st) == tl && strncmp(st, tok, tl) == 0) { found = true; break; }
    }
    JS_FreeCString(ctx, tok);
    return JS_NewBool(ctx, found);
}

static JSValue js_doc_query(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);
static JSValue js_doc_query_all(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv);

static JSValue js_make_element_d(JSContext *ctx, int node_idx, int depth) {
    JSValue el = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, el, "__nodeIdx", JS_NewInt32(ctx, node_idx));
    JSAtom a_tc = JS_NewAtom(ctx, "textContent");
    JS_DefinePropertyGetSet(ctx, el, a_tc,
        JS_NewCFunction(ctx, js_el_get_text, "get_textContent", 0),
        JS_NewCFunction(ctx, js_el_set_text, "set_textContent", 1),
        JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, a_tc);
    JSAtom a_ih = JS_NewAtom(ctx, "innerHTML");
    JS_DefinePropertyGetSet(ctx, el, a_ih,
        JS_NewCFunction(ctx, js_el_get_text, "get_innerHTML", 0),
        JS_NewCFunction(ctx, js_el_set_text, "set_innerHTML", 1),
        JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, a_ih);
    JSValue ch = JS_NewArray(ctx);
    if (depth > 0 && node_idx >= 0) {
        aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
        if (sc && sc->tab && node_idx < sc->tab->node_count) {
            int ci = sc->tab->nodes[node_idx].first_child;
            uint32_t out_i = 0;
            while (ci >= 0 && ci < sc->tab->node_count && out_i < 16) {
                if (!sc->tab->nodes[ci].is_text) {
                    JS_SetPropertyUint32(ctx, ch, out_i++, js_make_element_d(ctx, ci, depth - 1));
                }
                ci = sc->tab->nodes[ci].next_sibling;
            }
        }
    }
    JS_SetPropertyStr(ctx, el, "children", JS_DupValue(ctx, ch));
    JS_SetPropertyStr(ctx, el, "childNodes", ch);
    JS_SetPropertyStr(ctx, el, "style", JS_NewObject(ctx));
    JS_SetPropertyStr(ctx, el, "dataset", JS_NewObject(ctx));
    JSValue cl = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, cl, "__nodeIdx", JS_NewInt32(ctx, node_idx));
    JS_SetPropertyStr(ctx, cl, "add", JS_NewCFunction(ctx, js_noop, "add", 1));
    JS_SetPropertyStr(ctx, cl, "remove", JS_NewCFunction(ctx, js_noop, "remove", 1));
    JS_SetPropertyStr(ctx, cl, "toggle", JS_NewCFunction(ctx, js_noop, "toggle", 1));
    JS_SetPropertyStr(ctx, cl, "contains", JS_NewCFunction(ctx, js_cl_contains, "contains", 1));
    JS_SetPropertyStr(ctx, el, "classList", cl);
    JS_SetPropertyStr(ctx, el, "appendChild", JS_NewCFunction(ctx, js_el_return_arg0, "appendChild", 1));
    JS_SetPropertyStr(ctx, el, "removeChild", JS_NewCFunction(ctx, js_noop, "removeChild", 1));
    JS_SetPropertyStr(ctx, el, "insertAdjacentHTML", JS_NewCFunction(ctx, js_noop, "insertAdjacentHTML", 2));
    JS_SetPropertyStr(ctx, el, "prepend", JS_NewCFunction(ctx, js_noop, "prepend", 1));
    JS_SetPropertyStr(ctx, el, "append", JS_NewCFunction(ctx, js_noop, "append", 1));
    JS_SetPropertyStr(ctx, el, "remove", JS_NewCFunction(ctx, js_noop, "remove", 0));
    JS_SetPropertyStr(ctx, el, "querySelector", JS_NewCFunction(ctx, js_doc_query, "querySelector", 1));
    JS_SetPropertyStr(ctx, el, "querySelectorAll", JS_NewCFunction(ctx, js_doc_query_all, "querySelectorAll", 1));
    JS_SetPropertyStr(ctx, el, "addEventListener", JS_NewCFunction(ctx, js_noop, "addEventListener", 2));
    JS_SetPropertyStr(ctx, el, "getAttribute", JS_NewCFunction(ctx, js_el_get_attr, "getAttribute", 1));
    JS_SetPropertyStr(ctx, el, "setAttribute", JS_NewCFunction(ctx, js_el_set_attr, "setAttribute", 2));
    return el;
}

static JSValue js_make_element(JSContext *ctx, int node_idx) {
    return js_make_element_d(ctx, node_idx, 1);
}

static JSValue js_doc_get_by_id(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    if (!sc || !sc->tab || argc < 1) return JS_NULL;
    const char *id = JS_ToCString(ctx, argv[0]);
    if (!id) return JS_NULL;
    int idx = aw_dom_find_by_id(sc->tab, id);
    JS_FreeCString(ctx, id);
    return (idx >= 0) ? js_make_element(ctx, idx) : JS_NULL;
}

static JSValue js_doc_query(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    if (!sc || !sc->tab || argc < 1) return JS_NULL;
    const char *sel = JS_ToCString(ctx, argv[0]);
    if (!sel) return JS_NULL;
    int idx = aw_dom_find_selector(sc->tab, sel);
    JS_FreeCString(ctx, sel);
    return (idx >= 0) ? js_make_element(ctx, idx) : JS_NULL;
}

static JSValue js_doc_query_all(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    JSValue arr = JS_NewArray(ctx);
    if (!sc || !sc->tab || argc < 1) return arr;
    const char *sel = JS_ToCString(ctx, argv[0]);
    if (!sel) return arr;
    int idxs[64];
    int cnt = aw_dom_find_all_selector(sc->tab, sel, idxs, 64);
    JS_FreeCString(ctx, sel);
    for (int i = 0; i < cnt; i++) {
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, js_make_element(ctx, idxs[i]));
    }
    return arr;
}

static JSValue js_doc_create_el(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return js_make_element(ctx, -1);
}

static JSValue js_fetch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    if (!sc || !sc->app || !sc->tab || argc < 1) return JS_NULL;
    const char *u = JS_ToCString(ctx, argv[0]);
    if (!u) return JS_NULL;
    char full[AW_MAX_URL];
    aw_resolve_url(sc->tab->url, u, full, sizeof(full));
    JS_FreeCString(ctx, u);

    aw_net_resp_t resp;
    aw_net_fetch(sc->app, full, "GET", NULL, 0, &resp);
    JSValue ro = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, ro, "status", JS_NewInt32(ctx, (int32_t)resp.status));
    JS_SetPropertyStr(ctx, ro, "ok", JS_NewBool(ctx, resp.status >= 200 && resp.status < 300));
    JS_SetPropertyStr(ctx, ro, "body", JS_NewString(ctx, resp.body ? (const char *)resp.body : ""));
    JS_SetPropertyStr(ctx, ro, "text", JS_NewString(ctx, resp.body ? (const char *)resp.body : ""));
    aw_net_resp_free(&resp);
    return ro;
}

static JSValue js_ws_roundtrip(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    if (!sc || !sc->app || argc < 2) return JS_NewString(ctx, "");
    const char *u = JS_ToCString(ctx, argv[0]);
    const char *m = JS_ToCString(ctx, argv[1]);
    char reply[256] = "";
    if (u && m) aw_net_ws_roundtrip(sc->app, u, m, reply, sizeof(reply));
    if (u) JS_FreeCString(ctx, u);
    if (m) JS_FreeCString(ctx, m);
    return JS_NewString(ctx, reply);
}

static JSValue js_downloads_dir(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    if (!sc || !sc->app) return JS_NewString(ctx, "SYS:Downloads");
    aw_refresh_downloads_dir(sc->app);
    return JS_NewString(ctx, sc->app->downloads_dir_amiga);
}

static JSValue js_wasm_run_i32(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    aw_js_ctx_t *sc = (aw_js_ctx_t *)JS_GetContextOpaque(ctx);
    if (argc < 2) return JS_NewInt32(ctx, -1);
    uint32_t blen = 0;
    JSValue lv = JS_GetPropertyStr(ctx, argv[0], "length");
    JS_ToUint32(ctx, &blen, lv);
    JS_FreeValue(ctx, lv);
    if (blen < 8 || blen > 65536) return JS_NewInt32(ctx, -1);
    uint8_t *bytes = (uint8_t *)malloc(blen);
    if (!bytes) return JS_NewInt32(ctx, -1);
    for (uint32_t i = 0; i < blen; i++) {
        JSValue ev = JS_GetPropertyUint32(ctx, argv[0], i);
        uint32_t b = 0;
        JS_ToUint32(ctx, &b, ev);
        JS_FreeValue(ctx, ev);
        bytes[i] = (uint8_t)(b & 0xFFU);
    }
    const char *fname = JS_ToCString(ctx, argv[1]);
    int32_t a = 0, b = 0;
    if (argc >= 3) JS_ToInt32(ctx, &a, argv[2]);
    if (argc >= 4) JS_ToInt32(ctx, &b, argv[3]);

    IM3Environment env = m3_NewEnvironment();
    IM3Runtime rt = env ? m3_NewRuntime(env, 16 * 1024, NULL) : NULL;
    IM3Module mod = NULL;
    M3Result mr = (env && rt) ? m3_ParseModule(env, &mod, bytes, blen) : "init failed";
    if (!mr) mr = m3_LoadModule(rt, mod);
    IM3Function fn = NULL;
    if (!mr) mr = m3_FindFunction(&fn, rt, fname ? fname : "add");
    int32_t out_val = 0;
    if (!mr && fn) {
        if (argc >= 4) mr = m3_CallV(fn, a, b);
        else if (argc == 3) mr = m3_CallV(fn, a);
        else mr = m3_CallV(fn);
        if (!mr) mr = m3_GetResultsV(fn, &out_val);
    }
    if (mr && sc && sc->app) {
        char em[192];
        snprintf(em, sizeof(em), "Wasm3 error: %s", mr);
        aw_log_console(sc->app, 'E', em);
    } else if (sc && sc->app) {
        char om[192];
        snprintf(om, sizeof(om), "Wasm3 %s(%d,%d) = %d", fname ? fname : "add", a, b, out_val);
        aw_log_console(sc->app, 'M', om);
    }
    if (fname) JS_FreeCString(ctx, fname);
    if (rt) m3_FreeRuntime(rt);
    if (env) m3_FreeEnvironment(env);
    free(bytes);
    return JS_NewInt32(ctx, out_val);
}

static JSRuntime *aw_js_create_env(aw_app_t *app, aw_tab_t *tab, aw_js_ctx_t *sc, JSContext **out_ctx) {
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return NULL;
    size_t jlim = (app && app->js_mem_limit) ? app->js_mem_limit : (app && app->low_mem ? 4U * 1024U * 1024U : 16U * 1024U * 1024U);
    JS_SetMemoryLimit(rt, jlim);
    JS_SetGCThreshold(rt, jlim >= (16U * 1024U * 1024U) ? (1024U * 1024U) : (256U * 1024U));
    JS_SetMaxStackSize(rt, 256U * 1024U);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) { JS_FreeRuntime(rt); return NULL; }
    sc->app = app;
    sc->tab = tab;
    JS_SetContextOpaque(ctx, sc);

    JSValue g = JS_GetGlobalObject(ctx);
    JSValue con = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, con, "log", JS_NewCFunction(ctx, js_console_log, "log", 1));
    JS_SetPropertyStr(ctx, con, "warn", JS_NewCFunction(ctx, js_console_warn, "warn", 1));
    JS_SetPropertyStr(ctx, con, "error", JS_NewCFunction(ctx, js_console_err, "error", 1));
    JS_SetPropertyStr(ctx, g, "console", con);

    JSValue doc = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, doc, "title", JS_NewString(ctx, tab->title));
    JS_SetPropertyStr(ctx, doc, "getElementById", JS_NewCFunction(ctx, js_doc_get_by_id, "getElementById", 1));
    JS_SetPropertyStr(ctx, doc, "querySelector", JS_NewCFunction(ctx, js_doc_query, "querySelector", 1));
    JS_SetPropertyStr(ctx, doc, "querySelectorAll", JS_NewCFunction(ctx, js_doc_query_all, "querySelectorAll", 1));
    JS_SetPropertyStr(ctx, doc, "getElementsByTagName", JS_NewCFunction(ctx, js_doc_query_all, "getElementsByTagName", 1));
    JS_SetPropertyStr(ctx, doc, "getElementsByClassName", JS_NewCFunction(ctx, js_doc_query_all, "getElementsByClassName", 1));
    JS_SetPropertyStr(ctx, doc, "createElement", JS_NewCFunction(ctx, js_doc_create_el, "createElement", 1));
    JS_SetPropertyStr(ctx, doc, "createTextNode", JS_NewCFunction(ctx, js_doc_create_el, "createTextNode", 1));
    JS_SetPropertyStr(ctx, doc, "addEventListener", JS_NewCFunction(ctx, js_noop, "addEventListener", 2));
    int body_idx = aw_dom_find_selector(tab, "body");
    int head_idx = aw_dom_find_selector(tab, "head");
    JS_SetPropertyStr(ctx, doc, "body", js_make_element(ctx, body_idx));
    JS_SetPropertyStr(ctx, doc, "head", js_make_element(ctx, head_idx));
    JS_SetPropertyStr(ctx, doc, "documentElement", js_make_element(ctx, 0));
    JS_SetPropertyStr(ctx, doc, "readyState", JS_NewString(ctx, "complete"));
    JS_SetPropertyStr(ctx, g, "document", doc);

    JS_SetPropertyStr(ctx, g, "fetch", JS_NewCFunction(ctx, js_fetch, "fetch", 1));
    JS_SetPropertyStr(ctx, g, "amigaWsEcho", JS_NewCFunction(ctx, js_ws_roundtrip, "amigaWsEcho", 2));

    JSValue am = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, am, "downloadsDir", JS_NewCFunction(ctx, js_downloads_dir, "downloadsDir", 0));
    JS_SetPropertyStr(ctx, g, "amiga", am);

    JSValue wa = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, wa, "runI32", JS_NewCFunction(ctx, js_wasm_run_i32, "runI32", 4));
    JS_SetPropertyStr(ctx, g, "WebAssembly", wa);

    static const char k_boot[] =
        "var window=globalThis,self=globalThis;"
        "var navigator={userAgent:'AmigaWeb/2.0 (AmigaOS68k MC68060)',language:'en-US',languages:['en-US','en']};"
        "window.addEventListener=function(){};"
        "window.matchMedia=function(q){var m=/prefers-color-scheme:\\s*light/i.test(String(q||''));return{matches:m,media:String(q||''),addListener:function(){},removeListener:function(){},addEventListener:function(){},removeEventListener:function(){}};};"
        "function WebSocket(u){this.url=u;this.onmessage=null;this.onopen=null;}"
        "WebSocket.prototype.send=function(m){var r=amigaWsEcho(this.url,String(m));"
        "if(this.onmessage)this.onmessage({data:r});return r;};"
        "WebSocket.prototype.close=function(){};"
        "WebAssembly.instantiate=function(b){"
        "var obj={instance:{exports:{add:function(x,y){return WebAssembly.runI32(b,'add',x,y);},"
        "call:function(n,x,y){return WebAssembly.runI32(b,n,x,y);}}}};"
        "obj.then=function(cb){return cb(obj);};return obj;};";
    JSValue br = JS_Eval(ctx, k_boot, sizeof(k_boot) - 1, "<boot>", JS_EVAL_TYPE_GLOBAL);
    JS_FreeValue(ctx, br);
    /* Populate real location object from tab->url */
    {
        JSValue loc = JS_NewObject(ctx);
        const char *u = tab->url;
        const char *proto = (strncasecmp(u, "https://", 8) == 0) ? "https:" :
                            (strncasecmp(u, "http://", 7) == 0) ? "http:" : "about:";
        const char *hp = strstr(u, "://");
        char host[160] = "", path[256] = "/";
        if (hp) {
            hp += 3;
            const char *sl = strchr(hp, '/');
            size_t hl = sl ? (size_t)(sl - hp) : strlen(hp);
            if (hl >= sizeof(host)) hl = sizeof(host) - 1;
            memcpy(host, hp, hl); host[hl] = 0;
            if (sl) snprintf(path, sizeof(path), "%s", sl);
        }
        JS_SetPropertyStr(ctx, loc, "href", JS_NewString(ctx, u));
        JS_SetPropertyStr(ctx, loc, "protocol", JS_NewString(ctx, proto));
        JS_SetPropertyStr(ctx, loc, "host", JS_NewString(ctx, host));
        JS_SetPropertyStr(ctx, loc, "hostname", JS_NewString(ctx, host));
        JS_SetPropertyStr(ctx, loc, "pathname", JS_NewString(ctx, path));
        JS_SetPropertyStr(ctx, g, "location", loc);
    }
    JS_FreeValue(ctx, g);
    *out_ctx = ctx;
    return rt;
}

static void aw_eval_js(JSRuntime *rt, JSContext *ctx, aw_app_t *app, const char *code, size_t len) {
    JSValue res = JS_Eval(ctx, code, len, "<script>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(res)) {
        JSValue exc = JS_GetException(ctx);
        const char *es = JS_ToCString(ctx, exc);
        if (es) {
            aw_log_console(app, 'E', es);
            JS_FreeCString(ctx, es);
        }
        JS_FreeValue(ctx, exc);
    }
    JS_FreeValue(ctx, res);
}

/* ==================== Lua 5.4 Bindings ==================== */
static aw_app_t *g_lua_app = NULL;
static aw_tab_t *g_lua_tab = NULL;

static int lua_aw_print(lua_State *L) {
    int n = lua_gettop(L);
    char buf[220];
    buf[0] = 0;
    for (int i = 1; i <= n; i++) {
        size_t sl = 0;
        const char *s = luaL_tolstring(L, i, &sl);
        if (s) {
            if (i > 1 && strlen(buf) + 1 < sizeof(buf)) strcat(buf, " ");
            strncat(buf, s, sizeof(buf) - 1 - strlen(buf));
        }
        lua_pop(L, 1);
    }
    if (g_lua_app) aw_log_console(g_lua_app, 'L', buf);
    return 0;
}

static int lua_doc_set_text(lua_State *L) {
    const char *id = luaL_checkstring(L, 1);
    const char *txt = luaL_checkstring(L, 2);
    if (g_lua_tab) {
        int idx = aw_dom_find_by_id(g_lua_tab, id);
        if (idx >= 0) aw_dom_set_text(g_lua_tab, idx, txt);
    }
    return 0;
}

static void aw_run_lua(aw_app_t *app, aw_tab_t *tab, const char *code) {
    g_lua_app = app;
    g_lua_tab = tab;
    lua_State *L = luaL_newstate();
    if (!L) return;
    luaL_openlibs(L);
    lua_pushcfunction(L, lua_aw_print);
    lua_setglobal(L, "print");
    lua_newtable(L);
    lua_pushcfunction(L, lua_doc_set_text);
    lua_setfield(L, -2, "set_text");
    lua_setglobal(L, "document");
    if (luaL_dostring(L, code) != LUA_OK) {
        const char *e = lua_tostring(L, -1);
        if (e) aw_log_console(app, 'E', e);
    }
    lua_close(L);
    g_lua_app = NULL;
    g_lua_tab = NULL;
}

static void aw_run_mujs(aw_app_t *app, const char *code, size_t len) {
    if (!app || !code || len == 0) return;
    const char *tp = "/ram/.aw_js.tmp";
    FILE *fp = fopen(tp, "wb");
    if (!fp) {
        tp = "/tmp/.aw_js.tmp";
        fp = fopen(tp, "wb");
    }
    if (!fp) {
        aw_log_console(app, 'E', "MuJS: cannot write temp script");
        return;
    }
    (void)fwrite(code, 1, len, fp);
    fclose(fp);
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "/usr/bin/amijs --cli %s 2>&1", tp);
    FILE *pp = popen(cmd, "r");
    if (pp) {
        char line[220];
        while (fgets(line, sizeof(line), pp)) {
            size_t ll = strlen(line);
            while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = 0;
            if (line[0]) aw_log_console(app, 'I', line);
        }
        pclose(pp);
    } else {
        aw_log_console(app, 'E', "MuJS: failed to spawn /usr/bin/amijs");
    }
    remove(tp);
}

static size_t aw_dom_text_len(aw_tab_t *tab, int node_idx) {
    if (!tab || node_idx < 0 || node_idx >= tab->node_count) return 0;
    aw_dom_node_t *n = &tab->nodes[node_idx];
    if (n->is_text) return n->text_len ? (size_t)n->text_len : (n->text ? strlen(n->text) : 0);
    size_t total = 0;
    for (int c = n->first_child; c >= 0; c = tab->nodes[c].next_sibling) {
        total += aw_dom_text_len(tab, c);
        if (total >= AW_MAX_SCRIPT_BYTES) return AW_MAX_SCRIPT_BYTES;
    }
    return total;
}

static bool aw_is_public_remote_url(const char *u) {
    if (!u) return false;
    const char *p = NULL;
    if (strncasecmp(u, "https://", 8) == 0) p = u + 8;
    else if (strncasecmp(u, "http://", 7) == 0) p = u + 7;
    else return false;
    if (strncmp(p, "10.0.2.2", 8) == 0 && (p[8] == ':' || p[8] == '/' || p[8] == 0)) return false;
    if (strncmp(p, "127.0.0.1", 9) == 0 && (p[9] == ':' || p[9] == '/' || p[9] == 0)) return false;
    if (strncasecmp(p, "localhost", 9) == 0 && (p[9] == ':' || p[9] == '/' || p[9] == 0)) return false;
    return true;
}

void aw_run_page_scripts(aw_app_t *app, aw_tab_t *tab) {
    if (!app || !tab) return;
    JSRuntime *js_rt = NULL;
    JSContext *js_ctx = NULL;
    aw_js_ctx_t sc = { app, tab };
    bool ran_any = false;
    bool logged_skip_ext = false;
    bool logged_skip_inline = false;

    for (int i = 0; i < tab->node_count; i++) {
        aw_dom_node_t *n = &tab->nodes[i];
        if (n->is_text || !n->tag || strcasecmp(n->tag, "script") != 0) continue;
        const char *st = n->script_type ? n->script_type : "";
        bool is_lua = (strcasecmp(st, "text/lua") == 0 || strcasecmp(st, "application/lua") == 0);
        if (!is_lua && app->js_engine == AW_JS_ENGINE_OFF) continue;
        if (!is_lua && st[0] &&
            strcasecmp(st, "text/javascript") != 0 &&
            strcasecmp(st, "application/javascript") != 0 &&
            strcasecmp(st, "application/x-javascript") != 0 &&
            strcasecmp(st, "text/ecmascript") != 0 &&
            strcasecmp(st, "application/ecmascript") != 0 &&
            strcasecmp(st, "module") != 0) {
            continue;
        }

        char *code = NULL;
        size_t code_len = 0;
        if (n->src && n->src[0]) {
            char full[AW_MAX_URL];
            aw_resolve_url(tab->url, n->src, full, sizeof(full));
            if (!is_lua && aw_is_public_remote_url(full)) {
                if (!logged_skip_ext) {
                    aw_log_console(app, 'I', "Skipped remote external script for speed");
                    logged_skip_ext = true;
                }
                continue;
            }
            aw_net_resp_t resp;
            if (aw_net_fetch_sub(app, full, &resp) == 0 && resp.body && resp.body_len > 0) {
                code_len = resp.body_len < AW_MAX_SCRIPT_BYTES - 1 ? resp.body_len : AW_MAX_SCRIPT_BYTES - 1;
                code = (char *)malloc(code_len + 1U);
                if (code) {
                    memcpy(code, resp.body, code_len);
                    code[code_len] = 0;
                }
            }
            aw_net_resp_free(&resp);
        } else {
            size_t est = aw_dom_text_len(tab, i);
            if (est == 0) continue;
            if (!is_lua && aw_is_public_remote_url(tab->url)) {
                if (!logged_skip_inline) {
                    aw_log_console(app, 'I', "Skipped remote inline script for speed");
                    logged_skip_inline = true;
                }
                continue;
            }
            size_t cap = est + 1U;
            if (cap > AW_MAX_SCRIPT_BYTES) cap = AW_MAX_SCRIPT_BYTES;
            code = (char *)malloc(cap);
            if (code) {
                aw_dom_get_text(tab, i, code, cap);
                code_len = strlen(code);
            }
        }
        if (!code || code_len == 0) { free(code); continue; }
        ran_any = true;
        if (is_lua) {
            aw_run_lua(app, tab, code);
        } else if (app->js_engine == AW_JS_ENGINE_MUJS) {
            aw_run_mujs(app, code, code_len);
        } else {
            if (!js_rt) js_rt = aw_js_create_env(app, tab, &sc, &js_ctx);
            if (js_rt && js_ctx) aw_eval_js(js_rt, js_ctx, app, code, code_len);
        }
        free(code);
    }
    if (js_ctx) JS_FreeContext(js_ctx);
    if (js_rt) JS_FreeRuntime(js_rt);
    if (ran_any) malloc_trim(0);
}
