/* 1.2.7: load_web itself (src/app/loading.c, cut out by run_jsweb_test.py as loadweb_part.h) with the real downloader
 * (curlio) against a local server: test_loadweb URL JS(0/1) */
#define _GNU_SOURCE
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <unistd.h>
#include "curlio.h"
#include "hlsaes.h"
#include "iptv.h"
#include "jsweb.h"
#include "urlhdr.h"
#include "websrc.h"
#include "addr.h"
#include "dlna.h"
#define APP_VERSION "test"
#define WEB_REPORT "webcheck.txt"
typedef struct { char *buf; size_t len, cap; int overflow; } Mem;
static int mem_data(void *c, const uint8_t *d, size_t n)
{
    Mem *m = c;
    m->buf = realloc(m->buf, m->len + n + 1);
    memcpy(m->buf + m->len, d, n);
    m->len += n;
    m->buf[m->len] = 0;
    return 0;
}
static volatile int net_cancel, no_gzip;
static int net_stop_cb(void *c) { (void)c; return net_cancel; }
static const char *http_ua, *http_referer;
static CioJar *http_jar;
static char *http_final;
static size_t http_final_cap;
static Settings settings;
static int64_t now_unix(void) { return 0; }
static unsigned now_ms(void) { struct timeval t; gettimeofday(&t, NULL); return (unsigned)(t.tv_sec * 1000 + t.tv_usec / 1000); }
static unsigned mem_free_kb(void) { return 80 * 1024; }
static void set_stage(const char *s) { (void)s; }
#define plog(...) (printf(__VA_ARGS__), puts(""))
int hlsaes_available(void) { return 1; }
static const char *http_body, *http_hdrs;
static int http_get(const char *url, const char *user, const char *pass, Mem *m, char *err, size_t cap)
{
    CioRequest rq = { url, user, pass, 5, 5, mem_data, net_stop_cb, m };
    int st = 0;
    rq.ua = http_ua; rq.referer = http_referer; rq.jar = http_jar;
    if (http_body) { rq.method = "POST"; rq.body = http_body; rq.body_len = strlen(http_body); }
    rq.headers = http_hdrs;
    if (http_final) { rq.final_url = http_final; rq.final_cap = http_final_cap; }
    int r = cio_get(&rq, &st, err, cap);
    if (st >= 400 && !strcmp(err, CIO_CHECK_MSG)) return -1;   /* (kept, as the app does) */
    if (st >= 400) { snprintf(err, cap, "Server answered HTTP %d", st); return -1; }
    return r < 0 || !m->buf ? -1 : 0;
}
/* the Vita's threads */
typedef int SceUID;
typedef unsigned SceSize;
static pthread_t th;
static int (*thf)(SceSize, void *);
static void *tha;
static void *thm(void *x) { (void)x; void *a = tha; thf(sizeof a, &a); return NULL; }
#define sceKernelExitThread(x) (x)
static int sceKernelCreateThread(const char *n, int (*f)(SceSize, void *), int p, int st, int a, int c, void *o) { (void)n; (void)p; (void)st; (void)a; (void)c; (void)o; thf = f; return 1; }
static int sceKernelStartThread(int t, SceSize n, void *a) { (void)t; (void)n; tha = *(void **)a; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 1 << 20); return pthread_create(&th, &at, thm, NULL); }
static int sceKernelWaitThreadEnd(int t, void *a, void *b) { (void)t; (void)a; (void)b; return pthread_join(th, NULL); }
#define sceKernelDeleteThread(t) (void)(t)
#define sceKernelDelayThread(us) usleep(us)
/* the app's list (1.2.8: a page's links, the search, O) */
#define T(x) (x)
#include "hls.h"
#include "dash.h"
#include "srt.h"
static const struct SrtList *now_subs;
static int hevc_on;
static int tsp_hevc_on(void) { return hevc_on; }
static int tsp_hevc_built(void) { return 1; }
static void tsp_set_ext_subs(const struct SrtList *s, int n) { (void)n; now_subs = s; }
enum { SEC_LIVE, SEC_FILMS };
static int section, cur_src, nsources = 1, job_active, focus, sel, nvis, vis[2000], cur_group, g_all, ia_sel_after = -1, ia_keep_on;
static Source sources[1];
static ChannelList chans, ia_keep;
static void guide_reset(void) {}
static void guide_setup(void) {}
static void poster_drop(void) {}
static void rebuild_visible(void) { nvis = 0; for (int i = 0; i < chans.count && i < 2000; i++) vis[nvis++] = i; }
static void build_groups(void) { sel = 0; rebuild_visible(); }
static int list_reload(void);
#include "loadweb_part.h"
#include "address_part.h"
static char err[200], note[200];
static int show(int r)
{
    printf("RESULT %d %s\nNOTE %s\nSEL %d SINGLE %d\n", r, err, note, sel, web_single);
    for (int i = 0; i < chans.count; i++) if (chans.items[i].kind == CH_FILM) printf("FILM %d\n", i);
    for (int k = 0; k < web_nsubs; k++) printf("SUBS %s %d %s\n", web_subs[k].lang, web_subs[k].n, !strcmp(web_subs_for, chans.items[0].url) ? "for it" : "for another");
    for (int i = 0; i < chans.count; i++) {
        const char *p = channel_extra(&chans, &chans.items[i], CX_POSTER);
        printf("ITEM %s | %s%s%s\n", chans.items[i].name, chans.items[i].url, p ? " | poster " : "", p ? p : "");
    }
    return r;
}
static int list_reload(void)                /* (as load_run and load_poll do) */
{
    ia_keep = chans;
    channel_list_init(&chans);
    ia_keep_on = 1;
    err[0] = note[0] = 0;
    ia_sel_after = -1;
    int r = load_web(&sources[0], &chans, err, sizeof err, note, sizeof note);
    if (r != 0) { channel_list_free(&chans); chans = ia_keep; build_groups(); sel = web_sel; }
    else {
        if (web_req.what != WEB_MORE) web_push(&ia_keep); else channel_list_free(&ia_keep);
        build_groups();
        sel = ia_sel_after >= 0 ? ia_sel_after : 0;
        web_single = web_found_one && nvis == 1;
    }
    channel_list_init(&ia_keep);
    ia_keep_on = 0;
    show(r);
    return 0;
}
/* test_loadweb URL JS(0/1) [search address or -] [what to do: a row's number, "s=words", "o" (O)]... */
int main(int argc, char **argv)
{
    Source *s = &sources[0];
    cio_init();
    settings.web_js = atoi(argv[2]);
    snprintf(s->url, sizeof s->url, "%s", argv[1]);
    snprintf(s->name, sizeof s->name, "Test");
    if (argc > 3 && strcmp(argv[3], "-")) snprintf(s->user, sizeof s->user, "%s", argv[3]);
    s->type = SRC_WEB;
    if (getenv("JF")) {                                      /* 1.2.13: "user|password" */
        s->type = SRC_JELLYFIN;
        snprintf(s->user, sizeof s->user, "%.*s", (int)strcspn(getenv("JF"), "|"), getenv("JF"));
        snprintf(s->pass, sizeof s->pass, "%s", strchr(getenv("JF"), '|') + 1);
    }
    if (getenv("ADR")) {                                     /* 1.2.14: what an address is (address.c) */
        char u[IPTV_URL_MAX], at[IPTV_URL_MAX];
        unsigned char b[8192];
        int st, film = 0, http = 0, n;
        snprintf(u, sizeof u, "%s", argv[1]);
        n = adr_ask_server(u, b, sizeof b, &st, at, sizeof at, err, sizeof err);
        if (n < 0 && (http = adr_only_http(u, sizeof u))) n = adr_ask_server(u, b, sizeof b, &st, at, sizeof at, err, sizeof err);
        int kind = n > 0 && st < 400 ? addr_kind_data(b, (size_t)n, &film) : -1;
        printf("ADR n %d st %d http %d kind %d film %d %s\n", n > 0, st, http, kind, film, u);
        cio_pool_close();
        return 0;
    }
    if (getenv("DLNA")) { s->type = SRC_DLNA; s->url[0] = 0; }
    int r = load_web(s, &chans, err, sizeof err, note, sizeof note);
    build_groups();
    show(r);
    for (int i = 4; i < argc; i++) {
        printf("== %s\n", argv[i]);
        if (argv[i][0] == 's') web_go(WEB_SEARCH, NULL, argv[i] + 2);
        else if (argv[i][0] == 'o') { if (web_back()) show(0); else puts("NOBACK"); }
        else if (atoi(argv[i]) < nvis && web_row(&chans.items[vis[atoi(argv[i])]])) web_row_open(atoi(argv[i]));
        else puts("PLAY");
    }
    web_clear();
    web_subs_clear();
    channel_list_free(&chans);
    cio_pool_close();
    return 0;
}
