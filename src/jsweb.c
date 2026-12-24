/* 1.2.7: a web page's own JavaScript: see jsweb.h. One thread, no state kept between pages. */
#include "jsweb.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <strings.h>

void js_web_free(JsWebResult *r) { free(r->html); free(r->data); r->html = r->data = NULL; r->html_len = r->data_len = 0; }

#ifndef HAVE_JS
int js_web_available(void) { return 0; }
int js_web_run(const char *html, size_t len, const char *url, const JsWebCfg *cfg, JsWebResult *out)
{
    (void)html; (void)len; (void)url; (void)cfg;
    memset(out, 0, sizeof *out);
    out->ended = "not built in";
    return -1;
}
#else
#include <ctype.h>
#include <malloc.h>
#include <sys/time.h>
#include "quickjs.h"
#include "websrc.h"
#include "js/browser_js.h"                  /* BROWSER_JS[]: src/js/browser.js, made by tools/js2h.py */

#define MAX_REQUESTS 120
#define MAX_BYTES (24u << 20)               /* all answers together */
#define MAX_DATA (3u << 20)
#define MAX_PLAYLISTS 8

typedef struct {
    const JsWebCfg *cfg;
    JsWebResult *out;
    JSRuntime *rt;
    JSContext *cx;
    char page[IPTV_URL_MAX];
    int page_private;
    int64_t t0;
    int end;                                /* 0, 1 = time, 2 = stopped, 3 = memory */
    size_t used, peak, limit, got, gc_used;
    JSValue resolve;                        /* go.resolveModule */
    char *lists[MAX_PLAYLISTS];             /* playlists loaded (what is named in one is not another video) */
    int nlists;
    int64_t list_at;                        /* 1.2.11: when to look at the list again (0 = not) */
    int list_seen, list_same, listed, list_before;
    int polls;
    int64_t task0;                          /* 1.2.10: the task that runs began (0 = none), the network's time then */
    unsigned task_n0;
    int64_t soft;                           /* 1.2.9: loop() comes back at this time (0 = never), the page goes on after it */
} Run;
#define SLOW_MS 150                         /* 1.2.8: scripts and tasks at least this long are logged */

int js_web_available(void) { return 1; }

static int64_t ms_now(void) { struct timeval tv; gettimeofday(&tv, NULL); return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000; }

/* ---- memory: counted here (newlib tells no block's size to QuickJS) ---- */
typedef struct { size_t n, pad; } Head;     /* (8 or 16 bytes: the block stays aligned) */
static void *m_malloc(void *o, size_t n)
{
    Run *r = o;
    if (n > r->limit || r->used + n > r->limit) { r->end = r->end ? r->end : 3; return NULL; }
    Head *h = malloc(sizeof *h + n);
    if (!h) { r->end = r->end ? r->end : 3; return NULL; }
    h->n = n;
    r->used += n;
    if (r->used > r->peak) r->peak = r->used;
    return h + 1;
}
static void *m_calloc(void *o, size_t c, size_t n)
{
    if (n && c > (size_t)-1 / n) return NULL;
    void *p = m_malloc(o, c * n);
    if (p) memset(p, 0, c * n);
    return p;
}
static void m_free(void *o, void *p)
{
    if (!p) return;
    Head *h = (Head *)p - 1;
    ((Run *)o)->used -= h->n;
    free(h);
}
static void *m_realloc(void *o, void *p, size_t n)
{
    Run *r = o;
    if (!p) return m_malloc(o, n);
    if (!n) { m_free(o, p); return NULL; }
    Head *h = (Head *)p - 1;
    size_t was = h->n;
    if (n > was && (n > r->limit || r->used - was + n > r->limit)) { r->end = r->end ? r->end : 3; return NULL; }
    h = realloc(h, sizeof *h + n);
    if (!h) { r->end = r->end ? r->end : 3; return NULL; }
    h->n = n;
    r->used += n - was;
    if (r->used > r->peak) r->peak = r->used;
    return h + 1;
}
static size_t m_size(const void *p) { return p ? ((const Head *)p - 1)->n : 0; }

static int over(Run *r)
{
    if (r->end) return 1;
    if (r->cfg->stop && r->cfg->stop(r->cfg->ctx)) r->end = 2;
    else if (ms_now() - r->t0 > (r->cfg->max_ms > 0 ? r->cfg->max_ms : 45000)) r->end = 1;
    else if (r->cfg->max_task && r->task0 && ms_now() - r->task0 - (r->out->net_ms - r->task_n0) > r->cfg->max_task) { r->end = 1; r->task0 = 0; }   /* 1.2.10 */
    return r->end != 0;
}
static int on_interrupt(JSContext *cx, void *o) { (void)cx; return over(o); }

static void say(Run *r, const char *s) { if (r->cfg->log) r->cfg->log(r->cfg->ctx, s); }

/* ---- addresses ---- */
static int ci_ends_path(const char *u, const char *ext)      /* the path (before ? and #) ends so */
{
    size_t n = strcspn(u, "?#"), k = strlen(ext);
    return n >= k && !strncasecmp(u + n - k, ext, k);
}
static int url_kind(const char *u, const char *type)
{
    if (ci_ends_path(u, ".m3u8") || (type && (strstr(type, "mpegurl") || strstr(type, "mpegURL") || strstr(type, "MPEGURL")))) return WV_HLS;
    if (ci_ends_path(u, ".mpd") || (type && strstr(type, "dash+xml"))) return WV_DASH;
    if (ci_ends_path(u, ".webm") || ci_ends_path(u, ".ogv") || ci_ends_path(u, ".ogg")) return 0;
    if (ci_ends_path(u, ".mp4") || ci_ends_path(u, ".m4v") || ci_ends_path(u, ".mkv") || ci_ends_path(u, ".mov") || (type && !strncmp(type, "video/", 6))) return WV_FILE;
    return 0;
}
static int host_private(const char *u)       /* this console or the home network: not for a page of the web */
{
    const char *h = strstr(u, "://");
    if (!h) return 1;
    h += 3;
    size_t n = strcspn(h, "/?#");
    for (size_t i = n; i > 0; i--) if (h[i - 1] == '@') { h += i; n -= i; break; }
    char b[80];
    if (n >= sizeof b) return 0;
    memcpy(b, h, n);
    b[n] = 0;
    if (b[0] == '[') return !strncasecmp(b, "[::", 3) || !strncasecmp(b, "[f", 2);
    char *c = strchr(b, ':');
    if (c) *c = 0;
    size_t l = strlen(b);
    while (l && b[l - 1] == '.') b[--l] = 0;
    if (!l || !strcasecmp(b, "localhost") || !strchr(b, '.') || (l > 6 && !strcasecmp(b + l - 6, ".local")) || (l > 4 && !strcasecmp(b + l - 4, ".lan"))) return 1;
    unsigned a1, a2, a3, a4;
    char x;
    if (sscanf(b, "%u.%u.%u.%u%c", &a1, &a2, &a3, &a4, &x) == 4)
        return a1 == 0 || a1 == 10 || a1 == 127 || a1 >= 224 || (a1 == 172 && a2 >= 16 && a2 < 32) || (a1 == 192 && a2 == 168) || (a1 == 169 && a2 == 254) || (a1 == 100 && a2 >= 64 && a2 < 128);
    if (strspn(b, "0123456789abcdefxABCDEFX.") == l && isdigit((unsigned char)b[0])) {   /* (0x7f.1, 127.1, ...: an address in another writing) */
        const char *q = strrchr(b, '.');
        return !q || strspn(q + 1, "0123456789xXabcdefABCDEF") == strlen(q + 1);
    }
    return 0;
}

static int in_list(Run *r, const char *u)    /* named in a playlist that came before: its part, not another video */
{
    size_t n = strcspn(u, "?#");
    const char *b = u + n;
    while (b > u && b[-1] != '/') b--;
    char nm[128];
    size_t l = (size_t)(u + n - b);
    if (!l || l >= sizeof nm) return 0;
    memcpy(nm, b, l);
    nm[l] = 0;
    for (int i = 0; i < r->nlists; i++) if (strstr(r->lists[i], nm)) return 1;
    return 0;
}
static void add_found(Run *r, const char *u, int kind, const char *how)
{
    JsWebResult *o = r->out;
    if (!kind || (strncasecmp(u, "http://", 7) && strncasecmp(u, "https://", 8)) || strlen(u) >= IPTV_URL_MAX) return;
    if (host_private(u) && !r->page_private) return;
    for (int i = 0; i < o->n; i++) if (!strcmp(o->v[i].url, u)) return;
    if (o->n >= JSW_MAX_FOUND) return;
    snprintf(o->v[o->n].url, IPTV_URL_MAX, "%s", u);
    o->v[o->n++].kind = kind;
    char l[IPTV_URL_MAX + 64];
    snprintf(l, sizeof l, "found (%s): %s", how, u);
    say(r, l);
}

/* ---- what the page's browser calls ---- */
#define RUN Run *r = JS_GetContextOpaque(cx)
static JSValue f_utf8(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    size_t n = 0;
    uint8_t *p = c ? JS_GetArrayBuffer(cx, &n, a[0]) : NULL;
    if (!p) return n ? JS_EXCEPTION : JS_NewString(cx, "");
    if (n >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) { p += 3; n -= 3; }
    return JS_NewStringLen(cx, (const char *)p, n);
}
static JSValue f_enc(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    size_t n;
    const char *s = c ? JS_ToCStringLen(cx, &n, a[0]) : NULL;
    if (!s) return JS_EXCEPTION;
    JSValue v = JS_NewArrayBufferCopy(cx, (const uint8_t *)s, n);
    JS_FreeCString(cx, s);
    return v;
}
static void data_add(Run *r, const char *b, size_t n)
{
    JsWebResult *o = r->out;
    if (o->data_len + n + 2 > MAX_DATA) return;
    char *d = realloc(o->data, o->data_len + n + 2);
    if (!d) return;
    o->data = d;
    memcpy(d + o->data_len, b, n);
    o->data_len += n;
    d[o->data_len++] = '\n';
    d[o->data_len] = 0;
}
static JSValue f_net(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    RUN;
    JSValue o = JS_NewObject(cx);
    if (c < 5) return o;
    const char *m = JS_ToCString(cx, a[0]), *u = JS_ToCString(cx, a[1]), *h = JS_ToCString(cx, a[2]), *k = JS_ToCString(cx, a[4]);
    size_t bl = 0;
    const void *body = JS_IsNull(a[3]) || JS_IsUndefined(a[3]) ? NULL : JS_GetArrayBuffer(cx, &bl, a[3]);
    JsAnswer *an = calloc(1, sizeof *an);
    int status = 0;
    unsigned took = 0;
    const char *why = NULL;
    if (m && u && h && k && an) {
        int script = !strcmp(k, "script"), uk = script ? 0 : url_kind(u, NULL);
        if (strncasecmp(u, "http://", 7) && strncasecmp(u, "https://", 8)) why = "not a web address";
        else if (strlen(u) >= IPTV_URL_MAX) why = "address too long";
        else if (host_private(u) && !r->page_private) why = "home network: refused";
        else if (uk == WV_FILE || uk == WV_DASH) { add_found(r, u, uk, k); why = "video"; }   /* (never downloaded here) */
        else if (!script && (ci_ends_path(u, ".ts") || ci_ends_path(u, ".m4s") || ci_ends_path(u, ".aac") || in_list(r, u))) why = "a playlist's part";
        else if (r->out->requests >= MAX_REQUESTS || r->got >= MAX_BYTES) why = "too many requests";
        else if (!over(r)) {
            r->out->requests++;
            snprintf(an->url, sizeof an->url, "%s", u);
            int64_t f0 = ms_now();
            if (r->cfg->fetch(r->cfg->ctx, m, u, h, body, bl, an) == 0) status = an->status;
            took = (unsigned)(ms_now() - f0);
            r->out->net_ms += took;
            r->got += an->len;
            const char *b = an->buf;
            size_t n = an->len;
            if (b && n >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) { b += 3; n -= 3; }
            if (!script && b && status >= 200 && status < 300) {
                while (n && isspace((unsigned char)*b)) { b++; n--; }
                if (n >= 7 && !memcmp(b, "#EXTM3U", 7)) {
                    if (!in_list(r, u)) add_found(r, u, WV_HLS, k);
                    char *cp = r->nlists < MAX_PLAYLISTS && n < (1u << 20) ? malloc(n + 1) : NULL;
                    if (cp) { memcpy(cp, b, n); cp[n] = 0; r->lists[r->nlists++] = cp; }
                } else if (n && (*b == '{' || *b == '[' || *b == '<')) data_add(r, b, n);
            } else if (uk == WV_HLS && !script) add_found(r, u, WV_HLS, k);   /* (it said no to this request: listed, tried by the player) */
        }
        char l[300];
        snprintf(l, sizeof l, "%s %s %.200s: %s%d%s, %u KB, %u ms", k, m, u, why ? why : "", status, why ? " (not asked)" : "", (unsigned)(an->len / 1024), took);
        say(r, l);
    }
    JS_SetPropertyStr(cx, o, "status", JS_NewInt32(cx, status));
    JS_SetPropertyStr(cx, o, "url", JS_NewString(cx, an && an->url[0] ? an->url : u ? u : ""));
    JS_SetPropertyStr(cx, o, "buf", an && an->buf && status ? JS_NewArrayBufferCopy(cx, (const uint8_t *)an->buf, an->len) : JS_NULL);
    if (an) free(an->buf);
    free(an);
    JS_FreeCString(cx, m); JS_FreeCString(cx, u); JS_FreeCString(cx, h); JS_FreeCString(cx, k);
    return o;
}
static JSValue f_found(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    RUN;
    if (c < 3) return JS_UNDEFINED;
    const char *u = JS_ToCString(cx, a[0]), *t = JS_ToCString(cx, a[1]), *h = JS_ToCString(cx, a[2]);
    if (u && t && h && !in_list(r, u)) add_found(r, u, url_kind(u, t), h);
    JS_FreeCString(cx, u); JS_FreeCString(cx, t); JS_FreeCString(cx, h);
    return JS_UNDEFINED;
}
static JSValue f_frame(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    RUN;
    const char *u = c ? JS_ToCString(cx, a[0]) : NULL;
    JsWebResult *o = r->out;
    if (u && !strncasecmp(u, "http", 4) && strlen(u) < IPTV_URL_MAX && strcmp(u, r->page) && (r->page_private || !host_private(u))) {
        int k = url_kind(u, NULL), i = 0;
        if (k) add_found(r, u, k, "frame");
        else {
            while (i < o->nframes && strcmp(o->frames[i], u)) i++;
            if (i == o->nframes && i < JSW_MAX_FRAMES) snprintf(o->frames[o->nframes++], IPTV_URL_MAX, "%s", u);
        }
    }
    JS_FreeCString(cx, u);
    return JS_UNDEFINED;
}
/* 1.2.8: the page goes somewhere else (location = ..., a form sent) */
static JSValue f_nav(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    RUN;
    const char *u = c ? JS_ToCString(cx, a[0]) : NULL;
    if (u && !strncasecmp(u, "http", 4) && strlen(u) < IPTV_URL_MAX && (r->page_private || !host_private(u))) snprintf(r->out->nav, sizeof r->out->nav, "%s", u);
    JS_FreeCString(cx, u);
    return f_frame(cx, self, c, a);
}
static JSValue f_flag(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    RUN;
    const char *u = c ? JS_ToCString(cx, a[0]) : NULL;
    if (u && !strcmp(u, "drm")) r->out->drm = 1;
    if (u && !strcmp(u, "robot")) r->out->robot = 1;
    JS_FreeCString(cx, u);
    return JS_UNDEFINED;
}
static JSValue f_cookie(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    RUN;
    char out[4096] = "";
    const char *u = c ? JS_ToCString(cx, a[0]) : NULL, *s = c > 1 ? JS_ToCString(cx, a[1]) : NULL;
    if (u && r->cfg->cookie) r->cfg->cookie(r->cfg->ctx, u, s, out, sizeof out);
    JS_FreeCString(cx, u); JS_FreeCString(cx, s);
    return JS_NewString(cx, out);
}
static JSValue f_log(JSContext *cx, JSValueConst self, int c, JSValueConst *a)
{
    (void)self;
    RUN;
    const char *u = c ? JS_ToCString(cx, a[0]) : NULL;
    if (u) {
        if (!strncmp(u, "error in ", 9) || !strncmp(u, "promise", 7)) { r->out->errors++; if (!r->out->error[0]) snprintf(r->out->error, sizeof r->out->error, "%s", u); }
        if (strstr(u, "made inside the page (blob)")) r->out->blob = 1;
        char l[400];
        snprintf(l, sizeof l, "%s", u);
        say(r, l);
    }
    JS_FreeCString(cx, u);
    return JS_UNDEFINED;
}
/* 1.2.8: where the time goes (without the network's) */
static void slow(Run *r, const char *what, const char *name, int64_t t0, unsigned n0)
{
    unsigned t = (unsigned)(ms_now() - t0), n = r->out->net_ms - n0;
    t = t > n ? t - n : 0;
    if (t < SLOW_MS) return;
    char l[300];
    snprintf(l, sizeof l, "%s %.200s ran %u ms", what, name, t);
    say(r, l);
}
static JSValue f_run(JSContext *cx, JSValueConst self, int c, JSValueConst *a, int module)
{
    (void)self;
    RUN;
    if (c < 2) return JS_UNDEFINED;
    size_t n;
    const char *s = JS_ToCStringLen(cx, &n, a[0]), *u = JS_ToCString(cx, a[1]);
    JSValue v = JS_UNDEFINED;
    if (s && u) {
        r->out->scripts++;
        int64_t t0 = ms_now();
        unsigned n0 = r->out->net_ms;
        if (!module) v = JS_Eval(cx, s, n, u, JS_EVAL_TYPE_GLOBAL);
        else {
            v = JS_Eval(cx, s, n, u, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
            if (!JS_IsException(v)) {
                JSValue meta = JS_GetImportMeta(cx, JS_VALUE_GET_PTR(v));
                if (JS_IsObject(meta)) JS_SetPropertyStr(cx, meta, "url", JS_NewString(cx, u));
                JS_FreeValue(cx, meta);
                v = JS_EvalFunction(cx, v);
            }
        }
        slow(r, "script", u, t0, n0);
    }
    JS_FreeCString(cx, s); JS_FreeCString(cx, u);
    if (JS_IsException(v)) return v;
    JS_FreeValue(cx, v);
    return JS_UNDEFINED;
}
static JSValue f_script(JSContext *cx, JSValueConst s, int c, JSValueConst *a) { return f_run(cx, s, c, a, 0); }
static void jobs(Run *r);
static JSValue f_jobs(JSContext *cx, JSValueConst s, int c, JSValueConst *a) { (void)s; (void)c; (void)a; RUN; jobs(r); return JS_UNDEFINED; }   /* 1.2.8 */
static JSValue f_module(JSContext *cx, JSValueConst s, int c, JSValueConst *a) { return f_run(cx, s, c, a, 1); }

/* import ... from "x" */
static char *mod_name(JSContext *cx, const char *base, const char *name, void *o)
{
    Run *r = o;
    JSValue a[2] = { JS_NewString(cx, base), JS_NewString(cx, name) };
    JSValue v = JS_Call(cx, r->resolve, JS_UNDEFINED, 2, (JSValueConst *)a);
    JS_FreeValue(cx, a[0]); JS_FreeValue(cx, a[1]);
    if (JS_IsException(v)) return NULL;
    const char *s = JS_ToCString(cx, v);
    char *d = s ? js_strdup(cx, s) : NULL;
    JS_FreeCString(cx, s);
    JS_FreeValue(cx, v);
    return d;
}
static JSModuleDef *mod_load(JSContext *cx, const char *name, void *o)
{
    Run *r = o;
    JsAnswer *an = calloc(1, sizeof *an);
    JSModuleDef *m = NULL;
    int ok = 0;
    if (an && !over(r) && r->out->requests < MAX_REQUESTS && r->got < MAX_BYTES && !strncasecmp(name, "http", 4) &&
        strlen(name) < IPTV_URL_MAX && (r->page_private || !host_private(name))) {
        r->out->requests++;
        int64_t f0 = ms_now();
        ok = r->cfg->fetch(r->cfg->ctx, "GET", name, "", NULL, 0, an) == 0 && an->status >= 200 && an->status < 300 && an->buf;
        r->out->net_ms += (unsigned)(ms_now() - f0);
        r->got += an->len;
        char l[300];
        snprintf(l, sizeof l, "module %.200s: %d, %u KB", name, an->status, (unsigned)(an->len / 1024));
        say(r, l);
    }
    if (ok) {
        r->out->scripts++;
        JSValue v = JS_Eval(cx, an->buf, an->len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);   /* (buf ends with a 0) */
        if (!JS_IsException(v)) {
            m = JS_VALUE_GET_PTR(v);
            JSValue meta = JS_GetImportMeta(cx, m);
            if (JS_IsObject(meta)) JS_SetPropertyStr(cx, meta, "url", JS_NewString(cx, name));
            JS_FreeValue(cx, meta);
            JS_FreeValue(cx, v);
        }
    } else JS_ThrowReferenceError(cx, "module %.120s not loaded", name);
    if (an) free(an->buf);
    free(an);
    return m;
}

static void note_error(Run *r, const char *where)            /* the pending exception, into the log */
{
    JSValue e = JS_GetException(r->cx);
    const char *s = JS_ToCString(r->cx, e);
    char l[300];
    snprintf(l, sizeof l, "%s: %s", where, s ? s : "?");
    r->out->errors++;
    if (!r->out->error[0]) snprintf(r->out->error, sizeof r->out->error, "%.*s", (int)sizeof r->out->error - 1, l);
    say(r, l);
    JS_FreeCString(r->cx, s);
    JS_FreeValue(r->cx, e);
}
static void on_reject(JSContext *cx, JSValueConst promise, JSValueConst reason, bool handled, void *o)
{
    (void)promise;
    Run *r = o;
    if (handled || r->end) return;
    const char *s = JS_ToCString(cx, reason);
    if (!s) JS_FreeValue(cx, JS_GetException(cx));
    char l[300];
    snprintf(l, sizeof l, "promise: %s", s ? s : "?");
    r->out->errors++;
    if (!r->out->error[0]) snprintf(r->out->error, sizeof r->out->error, "%.*s", (int)sizeof r->out->error - 1, l);
    say(r, l);
    JS_FreeCString(cx, s);
}

static void jobs(Run *r)
{
    JSContext *c;
    int k;
    while (!over(r) && (k = JS_ExecutePendingJob(r->rt, &c)) != 0) if (k < 0) note_error(r, "error in a promise");
}
static int list_count(Run *r, JSValue go)                    /* the page's pictured links now */
{
    int32_t n = 0;
    JSValue a = JS_NewBool(r->cx, r->cfg->home), f = JS_GetPropertyStr(r->cx, go, "list"), v = JS_Call(r->cx, f, go, 1, (JSValueConst *)&a);
    if (JS_IsException(v)) note_error(r, "list"); else JS_ToInt32(r->cx, &n, v);
    JS_FreeValue(r->cx, v);
    JS_FreeValue(r->cx, f);
    return n;
}
#ifndef LIST_LOOK
#define LIST_LOOK 2000
#endif
/* tasks in their order until none is due before "until" (the page's time, ms). Its time then; -1: it must end */
static double loop(Run *r, JSValue go, double until)
{
    double at = 0;
    for (;;) {
        jobs(r);
        if (over(r)) return -1;
        if (r->soft && ms_now() > r->soft) return at;
        /* 1.2.11: the page's own time stands still while its requests and scripts run (on the device 40 s of them after
         * the list stood): every 2 s of real time: enough links, and the same ones as 2 s ago: it ends */
        if (r->list_at && ms_now() > r->list_at) {
            int n = list_count(r, go);
            if (r->cfg->search) {                            /* 1.2.12: the search's results: another list than before the words, twice the same */
                if (n && n != r->list_before && n == r->list_seen) return at;
                r->list_seen = n;
                r->list_at = ms_now() + LIST_LOOK / 2;
                continue;
            }
            r->list_same = n >= r->cfg->list && n == r->list_seen ? r->list_same + 1 : 0;
            r->listed = r->list_same >= (r->cfg->home || r->cfg->look ? 1 : 2);   /* (another page may still get its player: 4 s) */
            r->list_seen = n;
            if (r->listed) return at;
            r->list_at = ms_now() + LIST_LOOK;
        }
        /* 1.2.10: what is not used any more goes before the limit is near (by itself QuickJS waits for half as much again:
         * a page of 32 MB failed at 48 with most of it to spare) */
        size_t room = r->limit > r->used ? r->limit - r->used : 0;
        if (room < r->used && r->used > r->gc_used + room / 4) { JS_RunGC(r->rt); r->gc_used = r->used; room = r->limit > r->used ? r->limit - r->used : 0; }
        JS_SetGCThreshold(r->rt, r->used + (room / 2 < r->used / 2 ? room / 2 : r->used / 2) + (1u << 20));
        JSValue a = JS_NewFloat64(r->cx, until), f = JS_GetPropertyStr(r->cx, go, "step");
        int64_t t0 = ms_now();
        unsigned n0 = r->out->net_ms;
        r->task0 = t0;
        r->task_n0 = n0;
        int sc0 = r->out->scripts;
        JSValue v = JS_Call(r->cx, f, go, 1, (JSValueConst *)&a);
        JS_FreeValue(r->cx, f);
        if (r->out->scripts == sc0) slow(r, "a task", "of the page", t0, n0);   /* 1.2.8 */
        double t = -1;
        if (JS_IsException(v)) { note_error(r, "error in a task"); if (r->end) return -1; continue; }
        JS_ToFloat64(r->cx, &t, v);
        JS_FreeValue(r->cx, v);
        if (t < 0) return at;
        at = t;
    }
}

int js_web_run(const char *html, size_t len, const char *url, const JsWebCfg *cfg, JsWebResult *out)
{
    static const JSMallocFunctions MF = { .js_calloc = m_calloc, .js_malloc = m_malloc, .js_free = m_free, .js_realloc = m_realloc, .js_malloc_usable_size = m_size };
    memset(out, 0, sizeof *out);
    out->ended = "it could not start";
    Run *r = calloc(1, sizeof *r);
    if (!r) return -1;
    r->cfg = cfg;
    r->out = out;
    r->t0 = ms_now();
    r->limit = cfg->mem ? cfg->mem : 40u << 20;
    snprintf(r->page, sizeof r->page, "%s", url);
    r->page_private = host_private(url);
    int ret = -1;
    r->rt = JS_NewRuntime2(&MF, r);
    r->cx = r->rt ? JS_NewContext(r->rt) : NULL;
    if (!r->cx) goto done;
    JSContext *cx = r->cx;
    JS_SetMaxStackSize(r->rt, cfg->stack ? cfg->stack : 256 * 1024);
    JS_SetGCThreshold(r->rt, 4u << 20);
    JS_SetContextOpaque(cx, r);
    r->resolve = JS_UNDEFINED;
    {
        static const struct { const char *n; JSCFunction *f; int c; } F[] = {
            { "__net", f_net, 5 }, { "__utf8", f_utf8, 1 }, { "__enc", f_enc, 1 }, { "__found", f_found, 3 }, { "__frame", f_frame, 1 },
            { "__flag", f_flag, 1 }, { "__cookie", f_cookie, 2 }, { "__log", f_log, 1 }, { "__run", f_script, 2 }, { "__runModule", f_module, 2 }, { "__jobs", f_jobs, 0 }, { "__nav", f_nav, 1 } };
        JSValue g = JS_GetGlobalObject(cx);
        for (size_t i = 0; i < sizeof F / sizeof F[0]; i++) JS_SetPropertyStr(cx, g, F[i].n, JS_NewCFunction(cx, F[i].f, F[i].n, F[i].c));
        JS_SetPropertyStr(cx, g, "__ua", JS_NewString(cx, cfg->ua ? cfg->ua : ""));
        JSValue mk = JS_Eval(cx, (const char *)BROWSER_JS, BROWSER_JS_LEN, "browser.js", JS_EVAL_TYPE_GLOBAL);
        JSValue go = JS_IsException(mk) ? JS_EXCEPTION : JS_Call(cx, mk, JS_UNDEFINED, 1, (JSValueConst *)&g);
        JS_FreeValue(cx, mk);
        JS_FreeValue(cx, g);
        if (JS_IsException(go)) { note_error(r, "browser.js"); goto done; }
        r->resolve = JS_GetPropertyStr(cx, go, "resolveModule");
        JS_SetModuleLoaderFunc(r->rt, mod_name, mod_load, r);
        JS_SetInterruptHandler(r->rt, on_interrupt, r);
        JS_SetHostPromiseRejectionTracker(r->rt, on_reject, r);
        ret = 0;
        JSValue a[3] = { JS_NewStringLen(cx, html, len), JS_NewString(cx, url), JS_NewString(cx, cfg->referer ? cfg->referer : "") };
        JSValue f = JS_GetPropertyStr(cx, go, "load"), v = JS_Call(cx, f, go, 3, (JSValueConst *)a);
        if (JS_IsException(v)) note_error(r, "the page");
        JS_FreeValue(cx, v);
        JS_FreeValue(cx, f);
        for (int i = 0; i < 3; i++) JS_FreeValue(cx, a[i]);
        /* 12 s of the page's time (its waits are skipped); then "play" is pressed; a video found: 1.5 s more of it */
        double at = 0;
        if (cfg->search) {                                   /* 1.2.8: 2.5 s of it, the words into its search box, 10 s more */
            /* 1.2.9: a slow page does not use up the search's time: at most 40% of it before the words, 10% for a "search" button */
            int whole = cfg->max_ms > 0 ? cfg->max_ms : 45000;
            r->soft = r->t0 + whole * 4 / 10;
            at = loop(r, go, 2500);
            for (int k = 0; k < 3 && at >= 0 && !out->searched; k++) {
                int32_t n = -1;
                r->list_before = list_count(r, go);
                a[0] = JS_NewString(cx, cfg->search);
                f = JS_GetPropertyStr(cx, go, "search");
                v = JS_Call(cx, f, go, 1, (JSValueConst *)a);
                if (JS_IsException(v)) note_error(r, "search");
                else JS_ToInt32(cx, &n, v);
                JS_FreeValue(cx, v);
                JS_FreeValue(cx, f);
                JS_FreeValue(cx, a[0]);
                if (n == 1) out->searched = 1;
                out->nav[0] = 0;
                double until = 3000 + 1500 * k;
                r->soft = n == 1 ? 0 : ms_now() + whole / 10;
                if (n != 1) { at = loop(r, go, until + 1000); if (n < 0 && k) break; continue; }
                /* 1.2.9: until its requests are answered and 1.5 s went without a new one; 35% of the time at most */
                r->soft = ms_now() + whole * 35 / 100;
                int q0 = out->requests, last = q0, quiet = 0;
                r->list_seen = -1;
                r->list_at = ms_now() + LIST_LOOK;           /* 1.2.12 */
                for (int t = 500; t <= 10000 && at >= 0 && !out->nav[0] && quiet < 3 && ms_now() < r->soft; t += 500) {
                    at = loop(r, go, until + t);
                    quiet = out->requests > q0 && out->requests == last ? quiet + 1 : 0;
                    last = out->requests;
                    int now = list_count(r, go);             /* 1.2.12 */
                    if (at >= 0 && now && now != r->list_before && now == r->list_seen && out->requests == last && t > 1000) break;
                    r->list_seen = now;
                }
                r->list_at = 0;
            }
        }
        int listed = 0, seen = 0, q0 = -1;
        r->list_at = cfg->list && !cfg->search ? ms_now() + LIST_LOOK : 0;   /* 1.2.11 */
        for (int t = 500; !cfg->search && !listed && t <= (cfg->look ? 8000 : 12000) && at >= 0 && (!out->n || cfg->look); t += 500) {
            at = loop(r, go, t);
            if (r->listed) { listed = 1; break; }            /* 1.2.11 */
            if (!cfg->list || at < 0) continue;
            int32_t n = list_count(r, go);                   /* 1.2.10: the page is a list, and half a second brought nothing new */
            listed = n >= cfg->list && n == seen && out->requests == q0;
            seen = n;
            q0 = out->requests;
        }
        for (int k = 0; k < 2 && !cfg->search && !cfg->look && !listed && at >= 0 && !out->n && !out->drm; k++) {
            int32_t n = 0;
            f = JS_GetPropertyStr(cx, go, "press");
            v = JS_Call(cx, f, go, 0, NULL);
            if (JS_IsException(v)) note_error(r, "play");
            else JS_ToInt32(cx, &n, v);
            JS_FreeValue(cx, v);
            JS_FreeValue(cx, f);
            if (n) { char l[64]; snprintf(l, sizeof l, "\"play\" pressed (%d)", (int)n); say(r, l); }
            for (int t = 500; t <= 6000 && at >= 0 && !out->n; t += 500) at = loop(r, go, 12000 + 6000 * k + t);
            if (!n) break;
        }
        if (out->n && at >= 0 && !cfg->search && !cfg->look) loop(r, go, 1500 + at);
        out->ended = r->end == 1 ? "time" : r->end == 2 ? "stopped" : r->end == 3 ? "memory" : out->n ? "found" : listed ? "list" : "finished";
        r->task0 = 0;
        if (r->end != 2) {                                   /* the page as it is now (some time and memory more for it) */
            r->end = 0;
            out->ms = (unsigned)(ms_now() - r->t0);
            r->t0 = ms_now();
            r->limit += 6u << 20;
            f = JS_GetPropertyStr(cx, go, "html");
            v = JS_Call(cx, f, go, 0, NULL);
            size_t n = 0;
            const char *s = JS_IsException(v) ? NULL : JS_ToCStringLen(cx, &n, v);
            if (s && (out->html = malloc(n + 1))) { memcpy(out->html, s, n); out->html[n] = 0; out->html_len = n; }
            if (!s) JS_FreeValue(cx, JS_GetException(cx));
            JS_FreeCString(cx, s);
            JS_FreeValue(cx, v);
            JS_FreeValue(cx, f);
            f = JS_GetPropertyStr(cx, go, "url");            /* 1.2.8 */
            v = JS_Call(cx, f, go, 0, NULL);
            s = JS_IsException(v) ? NULL : JS_ToCString(cx, v);
            if (s && strlen(s) < sizeof out->url) memcpy(out->url, s, strlen(s) + 1);
            if (!s) JS_FreeValue(cx, JS_GetException(cx));
            JS_FreeCString(cx, s);
            JS_FreeValue(cx, v);
            JS_FreeValue(cx, f);
        }
        JS_FreeValue(cx, go);
    }
done:
    if (r->cx) { JS_FreeValue(r->cx, r->resolve); JS_SetInterruptHandler(r->rt, NULL, NULL); JS_FreeContext(r->cx); }
    if (r->rt) JS_FreeRuntime(r->rt);
    for (int i = 0; i < r->nlists; i++) free(r->lists[i]);
    if (!out->ms) out->ms = (unsigned)(ms_now() - r->t0);
    out->mem_kb = (unsigned)(r->peak / 1024);
    free(r);
    return ret;
}
#endif
