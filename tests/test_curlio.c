#include <time.h>
/* curlio against a local HTTPS server (tests/run_curlio_test.py starts it). usage: test_curlio port file */
#include "curlio.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

typedef struct { size_t n; unsigned long sum; int stop_after; int polls; } Acc;
static int on_data(void *ctx, const uint8_t *d, size_t n)
{
    Acc *a = ctx;
    for (size_t i = 0; i < n; i++) a->sum = a->sum * 31 + d[i];
    a->n += n;
    return a->stop_after && a->n >= (size_t)a->stop_after;
}
static int stop_now(void *ctx) { Acc *a = ctx; return ++a->polls > 3 && a->stop_after < 0; }

typedef struct { char buf[64]; size_t n; } Txt;   /* 1.2.4r: a short answer, kept */
static int on_txt(void *ctx, const uint8_t *d, size_t n)
{
    Txt *t = ctx;
    for (size_t k = 0; k < n && t->n + 1 < sizeof t->buf; k++) t->buf[t->n++] = (char)d[k];
    t->buf[t->n] = 0;
    return 0;
}
static int slow_reused;
static void *slow_shared(void *p)
{
    char u[128];
    snprintf(u, sizeof u, "https://127.0.0.1:%d/held", *(int *)p);
    Txt a = { "", 0 };
    int st = 0, ru = 0;
    char e[96];
    CioRequest rq = { u, NULL, NULL, 10, 5, on_txt, NULL, &a, 0, 0, 0, NULL, NULL, NULL, NULL, 0, NULL, 1, &ru };
    int r = cio_get(&rq, &st, e, sizeof e);
    assert(r == 0 && st == 200);
    slow_reused = ru;
    return NULL;
}
static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static double stop_at;
static int stop_later(void *ctx) { (void)ctx; return now_s() >= stop_at; }

static size_t gz_n, gz_stop;
static unsigned gz_s;
static int gz_sum(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    for (size_t i = 0; i < n; i++) gz_s = gz_s * 31 + d[i];
    gz_n += n;
    return gz_stop && gz_n >= gz_stop;
}

int main(int argc, char **argv)
{
    assert(argc == 4 || argc == 6 || argc == 8 || argc == 9);
    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);                                    /* 1.2.4m: (a server closing first: an error, not a kill) */
    int port = atoi(argv[1]);
    FILE *f = fopen(argv[2], "rb"); assert(f);
    Acc want = { 0 }; int ch; while ((ch = fgetc(f)) != EOF) { uint8_t b = (uint8_t)ch; on_data(&want, &b, 1); } fclose(f);
    cio_init();
    assert(cio_available());
    char url[256], err[128]; int status;

    Acc a = { 0 };
    snprintf(url, sizeof url, "https://127.0.0.1:%d/file.ts", port);
    CioRequest rq = { url, NULL, NULL, 5, 5, on_data, NULL, &a };
    int r = cio_get(&rq, &status, err, sizeof err);
    printf("https get: r=%d status=%d bytes=%zu err='%s'\n", r, status, a.n, err);
    assert(r == 0 && status == 200 && a.n == want.n && a.sum == want.sum);

    memset(&a, 0, sizeof a);                                     /* http -> https redirect, like tinyurl */
    snprintf(url, sizeof url, "https://127.0.0.1:%d/redirect", port);
    r = cio_get(&rq, &status, err, sizeof err);
    printf("redirect: r=%d status=%d bytes=%zu\n", r, status, a.n);
    assert(r == 0 && status == 200 && a.n == want.n);

    {   /* 1.2.4u: the request line: "/" before a query with no path, no fragment; a port that is not a number: the
         * scheme's (here: 443, nobody there); IPv6 in brackets: said so */
        static const char *const cases[][2] = { { "https://127.0.0.1:%d?x=1#frag", "/?x=1" },
                                                { "https://127.0.0.1:%d/echo/a?b=2#c", "/echo/a?b=2" },
                                                { "https://u:p@127.0.0.1:%d#only", "/" } };
        for (int k = 0; k < 3; k++) {
            Txt t = { "", 0 };
            char u[160];
            snprintf(u, sizeof u, cases[k][0], port);
            CioRequest tq = { u, NULL, NULL, 5, 5, on_txt, NULL, &t };
            r = cio_get(&tq, &status, err, sizeof err);
            printf("path of %s: r=%d status=%d '%s'\n", u, r, status, t.buf);
            if (k < 2) assert(r == 0 && status == 200 && !strcmp(t.buf, cases[k][1]));
            else assert(r == 0 && status == 404);           /* (asked "/": the test server has no page there) */
        }
        Txt t = { "", 0 };
        CioRequest tq = { "https://[::1]:8443/x", NULL, NULL, 2, 2, on_txt, NULL, &t };
        r = cio_get(&tq, &status, err, sizeof err);
        printf("IPv6: r=%d '%s'\n", r, err);
        assert(r < 0 && strstr(err, "IPv6"));
        tq.url = "https://127.0.0.1:abc/x";
        r = cio_get(&tq, &status, err, sizeof err);
        printf("port abc: r=%d '%s'\n", r, err);
        assert(r < 0);                                       /* (443 on this machine: nobody; not port 0) */
    }

    memset(&a, 0, sizeof a);
    snprintf(url, sizeof url, "https://127.0.0.1:%d/missing", port);
    r = cio_get(&rq, &status, err, sizeof err);
    printf("404: r=%d status=%d bytes=%zu\n", r, status, a.n);
    assert(status == 404 && a.n == 0);

    memset(&a, 0, sizeof a);                                     /* basic auth reaches the server */
    snprintf(url, sizeof url, "https://127.0.0.1:%d/auth", port);
    CioRequest ra = { url, "user", "p@ss", 5, 5, on_data, NULL, &a };
    r = cio_get(&ra, &status, err, sizeof err);
    printf("auth: r=%d status=%d bytes=%zu\n", r, status, a.n);
    assert(r == 0 && status == 200 && a.n == 2);

    memset(&a, 0, sizeof a); a.stop_after = 100000;             /* data() stops a long stream */
    snprintf(url, sizeof url, "https://127.0.0.1:%d/slow", port);
    r = cio_get(&rq, &status, err, sizeof err);
    printf("stop by data: r=%d bytes=%zu\n", r, a.n);
    assert(r == 0 && a.n >= 100000 && a.n < 400000);

    memset(&a, 0, sizeof a); a.stop_after = -1;                 /* stop() aborts while waiting */
    CioRequest rs = { url, NULL, NULL, 5, 30, on_data, stop_now, &a };
    r = cio_get(&rs, &status, err, sizeof err);
    printf("abort: r=%d polls=%d\n", r, a.polls);
    assert(r == -2);

    snprintf(url, sizeof url, "https://127.0.0.1:1/nothing");   /* nobody listening */
    r = cio_get(&rq, &status, err, sizeof err);
    printf("refused: r=%d err='%s'\n", r, err);
    assert(r < -1000 && err[0]);
    memset(&a, 0, sizeof a);                                     /* TLS 1.2 only server */
    snprintf(url, sizeof url, "https://127.0.0.1:%d/file.ts", atoi(argv[3]));
    r = cio_get(&rq, &status, err, sizeof err);
    printf("tls 1.2: r=%d status=%d bytes=%zu err='%s'\n", r, status, a.n, err);
    assert(r == 0 && status == 200 && a.n == want.n && a.sum == want.sum);
    {   /* User-Agent and Referer from the channel (M3U #EXTVLCOPT) */
        snprintf(url, sizeof url, "https://127.0.0.1:%d/hdr", port);
        memset(&a, 0, sizeof a);
        CioRequest rh = { url, NULL, NULL, 5, 5, on_data, NULL, &a, 0, 0, 0, NULL, NULL, NULL };
        r = cio_get(&rh, &status, err, sizeof err);
        printf("headers missing: status %d\n", status);
        assert(status == 403);
        rh.ua = "Mozilla/5.0 (Test; Vita) Chrome/150.0";
        rh.referer = "https://site.example/page";
        r = cio_get(&rh, &status, err, sizeof err);
        printf("headers sent: r=%d status %d\n", r, status);
        assert(r == 0 && status == 200);
    }
    /* a server that never answers the connection (packets dropped): the connect time limit ends it */
    {
        struct timespec t0, t1;
        CioRequest rb = { "https://10.255.255.1:81/x", NULL, NULL, 2, 5, on_data, NULL, &a, 0, 0, 0, NULL };
        clock_gettime(CLOCK_MONOTONIC, &t0);
        r = cio_get(&rb, &status, err, sizeof err);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double s = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
        printf("connect timeout: r=%d after %.1f s err='%s'\n", r, s, err);
        if (strstr(err, "(111)") || s < 1.0) {               /* (a network that refuses or cannot reach the address at once) */
            puts("connect timeout: skipped here (this network refuses the address at once instead of dropping it)");
            goto race;
        }
        assert(r < -1000 && s > 1.5 && s < 4.0);
        a.polls = 0; a.stop_after = -1;                          /* O while connecting: stops at the next tick */
        CioRequest rc = { "https://10.255.255.1:81/x", NULL, NULL, 30, 5, on_data, stop_now, &a, 0, 0, 0, NULL };
        clock_gettime(CLOCK_MONOTONIC, &t0);
        r = cio_get(&rc, &status, err, sizeof err);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        s = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
        printf("stop while connecting: r=%d after %.1f s\n", r, s);
        assert(r == -2 && s < 5.0);
    }
race:
    if (argc > 5) {   /* 1.5.1: a server whose queue is full for a while (its first SYNs dropped): another socket tries too */
        struct timespec t0, t1;
        char ru[96];
        snprintf(ru, sizeof ru, "http://127.0.0.1:%d/ok", atoi(argv[4]));
        memset(&a, 0, sizeof a);
        CioRequest rr = { ru, NULL, NULL, 15, 5, on_data, NULL, &a, 0, 0, 0, NULL, NULL, NULL };
        clock_gettime(CLOCK_MONOTONIC, &t0);
        r = cio_get(&rr, &status, err, sizeof err);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double s = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9, plain = atof(argv[5]);
        printf("silent at first: r=%d status %d after %.2f s, %d sockets (one socket alone: %.2f s)\n", r, status, s, cio_last_connect_tries(), plain);
        if (plain < 1.0) puts("silent at first: skipped here (this system does not drop the first connections of a full queue)");
        else assert(r == 0 && status == 200 && cio_last_connect_tries() >= 2 && s < plain + 0.5);
    }
    if (argc > 7) {   /* 1.2.4m: a handshake that fails once (an alert) is tried again; one that always fails says so */
        char ru[96];
        snprintf(ru, sizeof ru, "https://127.0.0.1:%d/ok", atoi(argv[6]));
        memset(&a, 0, sizeof a);
        CioRequest rt = { ru, NULL, NULL, 10, 5, on_data, NULL, &a, 0, 0, 0, NULL, NULL, NULL };
        r = cio_get(&rt, &status, err, sizeof err);
        printf("TLS failing once: r=%d status %d bytes %zu err='%s'\n", r, status, a.n, err);
        assert(r == 0 && status == 200 && a.n == 2);
        snprintf(ru, sizeof ru, "https://127.0.0.1:%d/ok", atoi(argv[7]));
        memset(&a, 0, sizeof a);
        r = cio_get(&rt, &status, err, sizeof err);
        printf("TLS failing always: r=%d err='%s'\n", r, err);
        assert(r < 0 && strstr(err, "TLS handshake failed") && strstr(err, "(twice)") && strstr(err, "step"));
        for (int k = 0; k < 2 && argc > 8; k++) {            /* 1.2.12: TLS 1.3 fails there: 1.2, and the next time at once */
            snprintf(ru, sizeof ru, "https://localhost:%d/ok", atoi(argv[8]));
            Txt tx = { "", 0 };
            CioRequest r12 = { ru, NULL, NULL, 10, 5, on_txt, NULL, &tx, 0, 0, 0, NULL, NULL, NULL };
            r = cio_get(&r12, &status, err, sizeof err);
            printf("TLS 1.3 failing: r=%d status %d failed ones so far '%.1s' %s\n", r, status, tx.buf, cio_last_suite());
            assert(r == 0 && status == 200 && tx.n == 1 && tx.buf[0] == '1' && !strncmp(cio_last_suite(), "TLS-", 4));
        }
    }
    {   /* 1.2.4p: a kept connection: the same server's next requests go over it (posters), in length and in chunks;
         * one whose server said "close", or closed it without saying so, is not used again */
        CioKeep *kp = cio_keep_new();
        assert(kp);
        char ku[128];
        static const char *const paths[] = { "/conns", "/small", "/chk", "/small", "/chk", "/conns" };
        for (int k = 0; k < 6; k++) {
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d%s", port, paths[k]);
            memset(&a, 0, sizeof a);
            CioRequest rk = { ku, NULL, NULL, 10, 5, on_data, NULL, &a, 0, 0, 0, NULL, NULL, NULL, NULL, 0, kp };
            if (k == 0 || k == 5) rk.data = NULL;
            r = cio_get(&rk, &status, err, sizeof err);
            printf("kept %d %s: r=%d status %d bytes %zu reused %d err='%s'\n", k, paths[k], r, status, a.n, cio_keep_reused(kp), err);
            assert(r == 0 && status == 200);
            if (k > 0) assert(cio_keep_reused(kp));
            if (k == 1 || k == 2 || k == 3 || k == 4) assert(a.n == 5000);
        }
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/b l/K\xC4\xB1%%2Bx.ts?q=\"a\" #f", port);   /* 1.2.16: asked as "/b%20l/K%C4%B1%2Bx.ts?q=%22a%22" */
        memset(&a, 0, sizeof a);
        CioRequest ru8 = { ku, NULL, NULL, 10, 5, on_data, NULL, &a, 0, 0, 0, NULL, NULL, NULL, NULL, 0, kp };
        r = cio_get(&ru8, &status, err, sizeof err);
        printf("blanks and letters in the address: r=%d status %d bytes %zu err='%s'\n", r, status, a.n, err);
        assert(r == 0 && status == 200 && a.n == 5000);
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/close", port);
        memset(&a, 0, sizeof a);
        CioRequest rc = { ku, NULL, NULL, 10, 5, on_data, NULL, &a, 0, 0, 0, NULL, NULL, NULL, NULL, 0, kp };
        r = cio_get(&rc, &status, err, sizeof err);
        assert(r == 0 && status == 200 && cio_keep_reused(kp));
        printf("\"close\": why not kept: '%s'\n", cio_keep_why(kp));
        assert(strstr(cio_keep_why(kp), "close"));          /* 1.2.4t */
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/small", port);
        r = cio_get(&rc, &status, err, sizeof err);
        printf("after \"close\": reused %d\n", cio_keep_reused(kp));
        assert(r == 0 && status == 200 && !cio_keep_reused(kp));
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/bye", port);
        r = cio_get(&rc, &status, err, sizeof err);
        assert(r == 0 && status == 200);
        usleep(200000);                                      /* (the server's close arrives) */
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/small", port);
        memset(&a, 0, sizeof a);
        r = cio_get(&rc, &status, err, sizeof err);
        printf("after a silent close: r=%d status %d bytes %zu err='%s'\n", r, status, a.n, err);
        assert(r == 0 && status == 200 && a.n == 5000 && !cio_keep_reused(kp));
        /* 1.2.4t: a reader that says "enough" with the body's last bytes (a film's header and index: exactly the
         * range asked for) leaves the connection whole: it is kept (on the device not one film request was reused) */
        for (int k = 0; k < 2; k++) {
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d/small", port);
            memset(&a, 0, sizeof a);
            a.stop_after = 5000;
            r = cio_get(&rc, &status, err, sizeof err);
            printf("stopped by the reader at its last byte: r=%d status %d bytes %zu reused %d\n", r, status, a.n, cio_keep_reused(kp));
            assert(r == 0 && status == 200 && a.n == 5000);
            if (k == 1) assert(cio_keep_reused(kp));
        }
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/file.ts", port);   /* (stopped in the middle: not kept) */
        memset(&a, 0, sizeof a);
        a.stop_after = 40000;
        r = cio_get(&rc, &status, err, sizeof err);
        printf("stopped in the middle: why not kept: '%s'\n", cio_keep_why(kp));
        assert(r == 0 && status == 200 && a.n < 100000 && cio_keep_reused(kp) && strstr(cio_keep_why(kp), "before the body"));
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/small", port);
        memset(&a, 0, sizeof a);
        r = cio_get(&rc, &status, err, sizeof err);
        printf("after a stop in the middle: reused %d\n", cio_keep_reused(kp));
        assert(r == 0 && status == 200 && a.n == 5000 && !cio_keep_reused(kp));
        cio_keep_free(kp);
    }
    {   /* 1.2.4r: the shared connection: one per server for all threads; a second request meanwhile waits for it
         * instead of opening another; 403 once more on a new connection; the address kept after a lookup */
        char ku[128];
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/conns", port);
        Txt ca = { "", 0 };
        int reused = 0, c0, c1;
        CioRequest rs = { ku, NULL, NULL, 10, 5, on_txt, NULL, &ca, 0, 0, 0, NULL, NULL, NULL, NULL, 0, NULL, 1, &reused };
        r = cio_get(&rs, &status, err, sizeof err);
        assert(r == 0 && status == 200 && ca.n > 0);
        c0 = atoi(ca.buf);
        pthread_t th;
        assert(pthread_create(&th, NULL, slow_shared, &port) == 0);
        usleep(200000);                                      /* (the other thread has the connection: /held) */
        memset(&ca, 0, sizeof ca);
        double t0 = now_s();
        r = cio_get(&rs, &status, err, sizeof err);
        double waited = now_s() - t0;
        pthread_join(th, NULL);
        assert(r == 0 && status == 200);
        c1 = atoi(ca.buf);
        printf("shared: connections %d -> %d, the second request waited %.2f s, reused %d, the other thread's %d\n",
               c0, c1, waited, reused, slow_reused);
        assert(c1 == c0 && reused && slow_reused && waited > 0.4);
        snprintf(ku, sizeof ku, "https://127.0.0.1:%d/f403", port);
        memset(&ca, 0, sizeof ca);
        r = cio_get(&rs, &status, err, sizeof err);
        printf("403 once: status %d\n", status);
        assert(r == 0 && status == 200);
        assert(cio_pool_open() >= 1);
        cio_pool_close();
        assert(cio_pool_open() == 0);
        {   /* 1.2.4y: an answer cut short (closed before its Content-Length, or in the middle of a chunk): an error, not
             * a success (a list cut short was kept as whole) */
            const char *cut[2] = { "/cut", "/chkcut" };
            for (int k = 0; k < 2; k++) {
                snprintf(ku, sizeof ku, "https://127.0.0.1:%d%s", port, cut[k]);
                memset(&ca, 0, sizeof ca);
                r = cio_get(&rs, &status, err, sizeof err);
                printf("%s: r=%d status %d, %s\n", cut[k], r, status, err);
                assert(r < 0 && status == 200 && strstr(err, "cut short"));
            }
            cio_pool_close();
        }
        {   /* 1.2.5: gzipped lists */
            static struct { unsigned sum; size_t n; } gs[4];
            const char *gp[] = { "/gz", "/gz", "/gzchk", "/gzbad", "/gzcut" };
            uint64_t wire = 0;
            CioRequest rg = rs;
            rg.data = gz_sum; rg.wire = &wire; rg.shared = 1;
            for (int k = 0; k < 5; k++) {
                gz_n = 0; gz_s = 0;
                rg.gzip = k > 0;                             /* (the first: as before, plain) */
                snprintf(ku, sizeof ku, "https://127.0.0.1:%d%s", port, gp[k]);
                rg.url = ku;
                r = cio_get(&rg, &status, err, sizeof err);
                printf("gzip %s asked %d: r=%d, %zu bytes from %llu '%s'\n", gp[k], rg.gzip, r, gz_n, (unsigned long long)wire, err);
                assert(status == 200);
                if (k < 3) { assert(r == 0 && gz_n > 300000 && (k == 0 ? wire == 0 : wire > 0 && wire < gz_n / 3)); gs[k].n = gz_n; gs[k].sum = gz_s; }
                else assert(r == CIO_ERR_GZIP);
            }
            assert(gs[0].n == gs[1].n && gs[0].sum == gs[1].sum && gs[0].n == gs[2].n && gs[0].sum == gs[2].sum);
            gz_stop = 1000;                                  /* (the reader has enough) */
            gz_n = 0;
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d/gz", port);
            r = cio_get(&rg, &status, err, sizeof err);
            assert(r == 0 && gz_n >= 1000 && gz_n <= 16384);
            gz_stop = 0;
            cio_pool_close();
        }
        {   /* 1.2.4z: the web pages' cookies: set by a redirect, sent to the same site only; none without a jar */
            CioJar *j = cio_web_jar();
            cio_jar_clear(j);
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d/needck", port);
            memset(&ca, 0, sizeof ca);
            r = cio_get(&rs, &status, err, sizeof err);
            printf("cookie needed, no jar: status %d '%s'\n", status, err);
            assert(r == 0 && status == 403 && !err[0]);      /* (a plain 403: no robot test said) */
            rs.jar = j;
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d/setck", port);
            memset(&ca, 0, sizeof ca);
            r = cio_get(&rs, &status, err, sizeof err);
            printf("cookie set on a redirect, then sent: status %d '%s', %d kept\n", status, ca.buf, cio_jar_count(j));
            assert(r == 0 && status == 200 && !strcmp(ca.buf, "ok") && cio_jar_count(j) == 2);
            snprintf(ku, sizeof ku, "https://localhost:%d/needck", port);   /* (another host: not sent) */
            memset(&ca, 0, sizeof ca);
            r = cio_get(&rs, &status, err, sizeof err);
            assert(r == 0 && status == 403);
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d/delck", port);    /* (Max-Age=0: removed) */
            memset(&ca, 0, sizeof ca);
            r = cio_get(&rs, &status, err, sizeof err);
            assert(r == 0 && status == 200 && cio_jar_count(j) == 1);
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d/needck", port);
            memset(&ca, 0, sizeof ca);
            r = cio_get(&rs, &status, err, sizeof err);
            assert(r == 0 && status == 403);
            rs.jar = NULL;
            /* the rules alone */
            char h[256];
            cio_jar_clear(j);
            cio_jar_set(j, "www.site.com", "/a/b/page.html", "a=1");                     /* host only, path /a/b */
            cio_jar_set(j, "www.site.com", "/", "b=2; Domain=.site.com; Path=/");        /* the site and its hosts */
            cio_jar_set(j, "www.site.com", "/", "c=3; Domain=other.com; Path=/");        /* another site's: refused */
            cio_jar_set(j, "www.site.com", "/", "d=4; Domain=com; Path=/");              /* a whole ".com": refused */
            cio_jar_set(j, "www.site.com", "/", "e=5; Path=/; Secure; HttpOnly");        /* https only */
            cio_jar_set(j, "www.site.com", "/", "  f = 6 ;Path=/v");
            assert(cio_jar_count(j) == 4);
            cio_jar_header(j, 1, "www.site.com", "/a/b/x.m3u8?t=1", h, sizeof h);
            printf("jar: www https /a/b: '%s'\n", h);
            assert(strstr(h, "a=1") && strstr(h, "b=2") && strstr(h, "e=5") && !strstr(h, "f=6") && !strstr(h, "c=3"));
            cio_jar_header(j, 0, "cdn.site.com", "/a/b/x", h, sizeof h);
            printf("jar: cdn http: '%s'\n", h);
            assert(!strcmp(h, "b=2"));
            cio_jar_header(j, 1, "www.site.com", "/v/1.ts", h, sizeof h);
            assert(strstr(h, "f=6") && !strstr(h, "a=1"));
            cio_jar_header(j, 1, "www.site.com", "/vv", h, sizeof h);     /* (/v is not a prefix of /vv as a path) */
            assert(!strstr(h, "f=6"));
            cio_jar_header(j, 1, "notsite.com", "/", h, sizeof h);
            assert(!h[0]);
            cio_jar_set(j, "WWW.Site.com", "/a/b/c", "a=7");                             /* replaced, not added */
            cio_jar_set(j, "www.site.com", "/", "b=x; Domain=site.com; Path=/; Expires=Thu, 01 Jan 1970 00:00:00 GMT");
            assert(cio_jar_count(j) == 3);
            cio_jar_header(j, 1, "www.site.com", "/a/b/x", h, sizeof h);
            assert(strstr(h, "a=7") && !strstr(h, "b="));
            for (int i = 0; i < 60; i++) { char v[32]; snprintf(v, sizeof v, "n%d=%d; Path=/", i, i); cio_jar_set(j, "x.org", "/", v); }
            assert(cio_jar_count(j) == 48);                  /* (full: the oldest made room) */
            cio_jar_header(j, 1, "x.org", "/", h, 8);        /* (too small: what fits, -1) */
            assert(strlen(h) < 8);
            cio_jar_clear(j);
            assert(cio_jar_count(j) == 0);
            puts("jar rules ok");
        }
        {   /* 1.2.4z: a robot test page: said so (CIO_CHECK_MSG, the status kept), not asked again; a plain 403 page not */
            const char *rp[4] = { "/robot", "/robot503", "/cfm", "/plain403" };
            for (int k = 0; k < 4; k++) {
                snprintf(ku, sizeof ku, "https://127.0.0.1:%d%s", port, rp[k]);
                memset(&ca, 0, sizeof ca);
                r = cio_get(&rs, &status, err, sizeof err);
                printf("%s: r=%d status %d '%s'\n", rp[k], r, status, err);
                assert(r == 0 && status >= 400);
                assert(k < 3 ? !strcmp(err, CIO_CHECK_MSG) : !err[0]);
            }
            snprintf(ku, sizeof ku, "https://127.0.0.1:%d/robots_asked", port);   /* (the shared 403's second try: not for it) */
            memset(&ca, 0, sizeof ca);
            r = cio_get(&rs, &status, err, sizeof err);
            printf("robot test asked: %s times\n", ca.buf);
            assert(r == 0 && status == 200 && !strcmp(ca.buf, "1"));
            const char *page = "<html><form><div class=\"g-recaptcha\"></div></form><video src=a.mp4></html>";
            assert(!cio_check_page(page, strlen(page)));   /* (an ordinary page with a comment form's box) */
            const char *chk = "<html><head><title>Just a moment...</title></head></html>";
            assert(cio_check_page(chk, strlen(chk)));
            /* 1.2.6: Cloudflare's small script in an ordinary page is no test, nor is a big page with a mark */
            const char *jsd = "<html><head><title>JtgFlix</title></head><script>a.src='/cdn-cgi/challenge-platform/scripts/jsd/main.js';</script></html>";
            assert(!cio_check_page(jsd, strlen(jsd)));
            const char *orch = "<script>window._cf_chl_opt={};a.src='/cdn-cgi/challenge-platform/h/b/orchestrate/chl_page/v1'</script>";
            assert(cio_check_page(orch, strlen(orch)) && !strcmp(cio_check_why(orch, strlen(orch)), "_cf_chl_opt"));
            char *big = calloc(1, 1200 * 1024);
            memset(big, ' ', 1200 * 1024 - 1);
            memcpy(big + 5000, orch, strlen(orch));
            assert(!cio_check_page(big, 1200 * 1024 - 1));
            free(big);
            {   /* 1.2.6: the jar by address, for the system's HTTP */
                CioJar *j2 = cio_web_jar();
                char hv[256];
                cio_jar_clear(j2);
                const char *hd = "HTTP/1.1 200 OK\r\nset-cookie:  s=1; Path=/\r\nX: y\r\nSet-Cookie: t=2; Path=/; Secure\r\nSet-Cookie: u=3; Domain=other.com";
                cio_jar_take(j2, "http://me:p@Www.Site.com:8080/a/b?c", hd, strlen(hd));
                assert(cio_jar_count(j2) == 2);
                cio_jar_for_url(j2, "http://www.site.com/x.ts", hv, sizeof hv);
                assert(!strcmp(hv, "s=1"));
                cio_jar_for_url(j2, "https://www.site.com:444?q", hv, sizeof hv);
                assert(strstr(hv, "s=1") && strstr(hv, "t=2"));
                cio_jar_for_url(j2, "http://other.com/", hv, sizeof hv);
                assert(!hv[0]);
                cio_jar_for_url(j2, "http://evil.com/@www.site.com/", hv, sizeof hv);
                assert(!hv[0]);
                cio_jar_for_url(j2, "http://evil.com?@www.site.com/", hv, sizeof hv);
                assert(!hv[0]);
                cio_jar_clear(j2);
                puts("jar by address ok");
            }
            cio_pool_close();
        }
        snprintf(ku, sizeof ku, "https://localhost:%d/small", port);   /* (a name: looked up, then kept) */
        memset(&ca, 0, sizeof ca);
        r = cio_get(&rs, &status, err, sizeof err);
        assert(r == 0 && status == 200 && !reused);
        r = cio_get(&rs, &status, err, sizeof err);
        assert(r == 0 && status == 200 && reused);
        cio_pool_close();
        /* a name lookup that does not end soon: a stop ends the request at once (1.2.4r: the lookup runs on a thread
         * of its own; getaddrinfo could not be stopped, and a player then did not stop in time) */
        Acc da = { 0 };
        CioRequest rd = { "https://name-that-is-not-there.invalid/x", NULL, NULL, 5, 5, on_data, stop_later, &da };
        stop_at = now_s() + 0.3;
        double d0 = now_s();
        r = cio_get(&rd, &status, err, sizeof err);
        printf("lookup with a stop: r=%d in %.2f s (%s)\n", r, now_s() - d0, err);
        assert((r == -2 || r == -1001) && now_s() - d0 < 1.5);
    }
    puts("all curlio tests passed");
    fflush(stdout);
    return 0;
}
