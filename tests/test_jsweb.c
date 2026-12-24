/* 1.2.7: the page browser (src/jsweb.c): pages and what they ask for come from a folder.
 *   test_jsweb DIR page.html [-v]      -> "video KIND URL", "frame URL", "drm" ... lines
 * An address https://site.test/a/b?x=1 is DIR/a/b (the query left out); other hosts: DIR/@host/a/b. "NAME.post":
 * only for POST; "NAME.need": header text the request must have (else 403). */
#include "../src/jsweb.h"
#include "../src/websrc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
static const char *dir;
static int verbose, nreq, stop_at;
static char jar[2048];
static char *rd(const char *p, size_t *n)
{
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    char *b = malloc(16 << 20);
    *n = fread(b, 1, (16 << 20) - 1, f);
    fclose(f);
    b[*n] = 0;
    return b;
}
static int fetch(void *c, const char *m, const char *u, const char *h, const void *body, size_t bl, JsAnswer *a)
{
    (void)c;
    nreq++;
    char p[1200], q[1300];
    const char *s = strstr(u, "://") + 3, *path = strchr(s, '/');
    int hn = (int)(path - s), pn = (int)strcspn(path, "?#");
    if (!strncmp(s, "site.test/", 10)) snprintf(p, sizeof p, "%s%.*s", dir, pn, path);
    else snprintf(p, sizeof p, "%s/@%.*s%.*s", dir, hn, s, pn, path);
    if (verbose) printf("  > %s %s [%s] %.*s\n", m, u, h, (int)bl, body ? (const char *)body : "");
    size_t n;
    snprintf(q, sizeof q, "%.1190s.need", p);
    char *need = rd(q, &n);
    if (need) {
        need[strcspn(need, "\n")] = 0;
        int ok = strstr(h, need) || (body && bl && memmem(body, bl, need, strlen(need))) || strstr(u, need);
        free(need);
        if (!ok) { a->status = 403; return 0; }
    }
    if (!strcmp(m, "POST")) { snprintf(q, sizeof q, "%s.post", p); snprintf(p, sizeof p, "%s", q); }
    a->buf = rd(p, &a->len);
    a->status = a->buf ? 200 : 404;
    return 0;
}
static void logline(void *c, const char *l) { (void)c; if (verbose) printf("  %s\n", l); }
static int stopf(void *c) { (void)c; return stop_at && nreq >= stop_at; }
static void cook(void *c, const char *u, const char *s, char *o, size_t cap)
{
    (void)c; (void)u;
    if (s) { size_t l = strlen(jar); snprintf(jar + l, sizeof jar - l, "%s%.*s", l ? "; " : "", (int)strcspn(s, ";"), s); }
    else snprintf(o, cap, "%s", jar);
}
static JsWebResult R;
static int c_search(void) { return getenv("SEARCH") != NULL; }
static const char *page;
static void *go(void *x)
{
    (void)x;
    char p[1200], u[1200];
    size_t n;
    snprintf(p, sizeof p, "%s/%s", dir, page);
    char *h = rd(p, &n);
    if (!h) { printf("no page\n"); exit(2); }
    snprintf(u, sizeof u, "https://site.test/%s", page);
    JsWebCfg c = { .ua = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/130.0 Safari/537.36", .fetch = fetch, .log = logline, .stop = stopf, .cookie = cook, .stack = 700 * 1024 };
    if (getenv("MAXMS")) c.max_ms = atoi(getenv("MAXMS"));
    if (getenv("MEMMB")) c.mem = (size_t)atoi(getenv("MEMMB")) << 20;
    c.list = getenv("LIST") ? atoi(getenv("LIST")) : 0;       /* 1.2.10 */
    c.max_task = getenv("TASK") ? atoi(getenv("TASK")) : 0;
    c.search = getenv("SEARCH");                             /* 1.2.8 */
    if (getenv("STOPAT")) stop_at = atoi(getenv("STOPAT"));
    int r = js_web_run(h, n, u, &c, &R);
    free(h);
    printf("ret %d\nended %s\n", r, R.ended);
    return NULL;
}
int main(int argc, char **argv)
{
    dir = argv[1]; page = argv[2];
    verbose = argc > 3;
    pthread_t t;                                             /* (as on the Vita: 1 MB of stack) */
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 1 << 20);
    pthread_create(&t, &at, go, NULL);
    pthread_join(t, NULL);
    for (int i = 0; i < R.n; i++) printf("video %s %s\n", R.v[i].kind == WV_HLS ? "hls" : R.v[i].kind == WV_DASH ? "dash" : "file", R.v[i].url);
    for (int i = 0; i < R.nframes; i++) printf("frame %s\n", R.frames[i]);
    if (R.nav[0]) printf("nav %s\n", R.nav);
    if (c_search()) printf("searched %d url %s\n", R.searched, R.url);
    if (R.drm) puts("drm");
    if (R.robot) puts("robot");
    if (R.blob) puts("blob");
    printf("scripts %d errors %d requests %d; %u ms, %u KB; html %u, data %u; first error: %s\n", R.scripts, R.errors, R.requests, R.ms, R.mem_kb,
           (unsigned)R.html_len, (unsigned)R.data_len, R.error);
    if (R.html && getenv("DUMP")) puts(R.html);
    js_web_free(&R);
    return 0;
}
