#ifndef JSWEB_H
#define JSWEB_H
/* 1.2.7: a web page's own JavaScript (Settings > "JavaScript on web pages", off unless the user turns it on).
 *
 * The page's scripts run in QuickJS (third_party/quickjs) with the small browser of src/js/browser.js around them: a
 * document, timers, fetch / XMLHttpRequest and a <video> that plays nothing. What comes out: the addresses the page
 * gave its player or asked for as a playlist, the page as the scripts left it, and the data (JSON) they loaded.
 * It is for any site and knows none by name. It never answers a robot test (those scripts are not loaded: robot is set)
 * nor DRM (drm is set). A page reaches the web only: not the home network, not the app's files or accounts.
 *
 * Portable C (tests/run_jsweb_test.py); without HAVE_JS js_web_run says "not built in". */
#include <stddef.h>
#include "iptv.h"

#define JSW_MAX_FOUND 16
#define JSW_MAX_FRAMES 8

typedef struct { char *buf; size_t len; int status; char url[IPTV_URL_MAX]; } JsAnswer;   /* (buf: malloc'd) */
/* one request, made while the script waits: method, address, header lines ("Name: value\r\n"...), body (may be NULL).
 * Returns 0 with any HTTP status, -1 = no answer */
typedef int (*JsFetch)(void *ctx, const char *method, const char *url, const char *headers, const void *body, size_t blen, JsAnswer *a);

typedef struct {
    const char *ua, *referer;               /* referer: the page this one is shown in ("" / NULL = none) */
    JsFetch fetch;
    int (*stop)(void *ctx);                 /* polled: non-zero ends it */
    void (*log)(void *ctx, const char *line);
    void (*cookie)(void *ctx, const char *url, const char *set, char *out, size_t cap);   /* set != NULL: keep it; else read */
    void *ctx;
    int max_ms;                             /* real time at most (0 = 45 s) */
    size_t mem;                             /* memory at most (0 = 40 MB) */
    size_t stack;                           /* the thread's stack this may use (0 = 256 KB) */
    int look;                               /* 1.2.8: only for the page as its scripts make it (its links): "play" is not
                                             * pressed, a video does not end it */
    int list;                               /* 1.2.10: this many links with a picture are enough: it ends ("list"); 0 = no */
    int home;                               /* 1.2.10: it is a site's home page (its links count beside a player too) */
    int max_task;                           /* 1.2.10: one script / task may take this long (ms, without the network; 0 = no limit) */
    const char *search;                     /* 1.2.8: words typed into the page's own search box when it is ready (NULL = none);
                                             * then html / nav are the results' (a video does not end it) */
} JsWebCfg;

typedef struct {
    struct { char url[IPTV_URL_MAX]; int kind; } v[JSW_MAX_FOUND];   /* kind: WV_* (websrc.h) */
    int n;
    char frames[JSW_MAX_FRAMES][IPTV_URL_MAX];   /* pages its scripts opened inside it (or wanted to go to) */
    int nframes;
    int drm, robot;
    int scripts, errors, requests;          /* scripts run, errors in them, requests made */
    char nav[IPTV_URL_MAX];                 /* 1.2.8: the page its scripts wanted to go to last ("" = none) */
    char url[IPTV_URL_MAX];                 /* 1.2.8: its address at the end (scripts change it) */
    int searched;                           /* 1.2.8: the search box was found and used */
    unsigned net_ms;                        /* 1.2.8: of ms: waiting for the network */
    int blob;                               /* a playlist made inside the page */
    unsigned ms, mem_kb;                    /* how long, the most memory */
    const char *ended;                      /* why it ended ("finished", "found", "list", "time", "memory", "stopped") */
    char error[200];                        /* the first error */
    char *html; size_t html_len;            /* the page as the scripts left it (malloc'd, may be NULL) */
    char *data; size_t data_len;            /* the JSON / HTML it loaded, one after another (malloc'd, may be NULL) */
} JsWebResult;

int  js_web_available(void);
int  js_web_run(const char *html, size_t len, const char *url, const JsWebCfg *cfg, JsWebResult *out);   /* 0, or -1: it could not start */
void js_web_free(JsWebResult *r);
#endif
