/* 1.2.14: addresses (src/addr.c) */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "addr.h"
static const char *fix(const char *s) { static char b[600]; snprintf(b, sizeof b, "%s", s); addr_fix(b); return b; }
static const char *full(const char *s) { static char b[IPTV_URL_MAX]; return addr_full(s, b, sizeof b) ? b : "-"; }
static const char *name(const char *s) { static char b[IPTV_NAME_MAX]; addr_name(s, b, sizeof b); return b; }
int main(void)
{
    assert(!strcmp(fix("https://"), "") && !strcmp(fix(" http:// "), "") && !strcmp(fix("https://http://a.b/c"), "http://a.b/c") && !strcmp(fix("https://https://https://a.b"), "https://a.b"));
    assert(!strcmp(fix("https:// a.b/x "), "https://a.b/x") && !strcmp(fix("https://ux0:video/a.mp4"), "ux0:video/a.mp4") && !strcmp(fix("words here"), "words here") && !strcmp(fix("https://a.b/http://c.d"), "https://a.b/http://c.d"));
    assert(!strcmp(full("site.com/a b"), "https://site.com/a%20b") && !strcmp(full("192.168.1.5:8080/x"), "http://192.168.1.5:8080/x") && !strcmp(full("8.8.8.8"), "https://8.8.8.8"));
    assert(!strcmp(full("https://192.168.1.5"), "https://192.168.1.5") && !strcmp(full("nas:8096"), "https://nas:8096"));
    assert(!strcmp(full("kedi videolari"), "-") && !strcmp(full("rtmp://a.b/c"), "-") && !strcmp(full("https://"), "-") && !strcmp(full("kedi"), "-") && !strcmp(full("a.b/<x"), "-"));
    assert(!strcmp(name("https://www.site.com/v/1?token=5"), "site.com/v/1") && !strcmp(name("http://u:p@h.com:80/"), "h.com:80") && !strcmp(name("http://h.com/live/user/pass/1.ts"), "h.com") && !strcmp(name("ux0:video/a.mp4"), "a.mp4"));
    assert(addr_kind_url("https://a.b/x.mp4?t=1") == ADDR_STREAM && addr_kind_url("https://a.b/x.m3u8") == ADDR_ASK && addr_kind_url("https://a.b/x.mpd") == ADDR_STREAM && addr_kind_url("ux0:data/a.m3u") == ADDR_FILE);
    assert(addr_kind_url("http://a.b/get.php?username=u&password=p&type=m3u_plus") == ADDR_XTREAM && addr_kind_url("https://archive.org/details/x") == ADDR_ARCHIVE && addr_kind_url("https://a.b/") == ADDR_ASK);
    int f;
    assert(addr_kind_data((const unsigned char *)"\n #EXTM3U\n#EXTINF:1,a\n", 22, &f) == ADDR_M3U && addr_kind_data((const unsigned char *)"ID3\x03", 4, &f) == ADDR_STREAM && f);
    assert(addr_kind_data((const unsigned char *)"", 0, &f) == ADDR_WEB && addr_kind_data((const unsigned char *)"{\"a\":1}", 7, &f) == ADDR_WEB && !f);
    AddrBook *b = calloc(1, sizeof *b), *c = calloc(1, sizeof *c);
    char u[64];
    for (int i = 0; i < 40; i++) { snprintf(u, sizeof u, "https://a.b/%d", i); addr_recent(b, i % 2 ? "Ad\tı" : "", u); }
    assert(b->nrecent == ADDR_RECENT_MAX && !strcmp(b->recent[0].url, "https://a.b/39") && !strcmp(b->recent[0].name, "Ad ı") && !strcmp(b->recent[1].name, "a.b/38"));
    addr_recent(b, "yeni", "https://a.b/30");
    assert(b->nrecent == ADDR_RECENT_MAX && !strcmp(b->recent[0].name, "yeni") && !strcmp(b->recent[1].url, "https://a.b/39") && !strcmp(b->recent[10].url, "https://a.b/29"));
    addr_recent(b, b->recent[3].name, b->recent[3].url);     /* (its own row, as the screen gives it) */
    assert(!strcmp(b->recent[0].url, "https://a.b/37") && !strcmp(b->recent[1].url, "https://a.b/30"));
    for (int i = 0; i < ADDR_MARK_MAX; i++) { snprintf(u, sizeof u, "https://m/%d", i); assert(addr_mark(b, "m", u) == 1); }
    assert(addr_mark(b, "x", "https://m/x") == -1 && addr_mark(b, "ad", "https://m/5") == 0 && !strcmp(b->mark[5].name, "ad"));
    addr_remove(b, 1, 0); addr_remove(b, 1, 500); addr_remove(b, 0, 0);
    assert(addr_marked(b, "https://m/5") == 4 && b->nrecent == ADDR_RECENT_MAX - 1);
    char *t = addr_format(b);
    assert(t && addr_parse(t, c) == b->nmark + b->nrecent && !memcmp(b, c, sizeof *b) == !memcmp(b, c, sizeof *b));
    assert(c->nmark == b->nmark && !strcmp(c->mark[98].url, b->mark[98].url) && !strcmp(c->recent[28].name, b->recent[28].name));
    size_t n = strlen(t);
    for (size_t k = 0; k < n; k += 7) { char *z = malloc(k + 1); memcpy(z, t, k); z[k] = 0; addr_parse(z, c); free(z); }
    addr_parse("X\ta\tb\nR\t\thttps://a.b/c\r\nR\tq\t\nM\nR\t", c);
    assert(c->nrecent == 1 && !strcmp(c->recent[0].name, "a.b/c") && !c->nmark);
    free(t); free(b); free(c);
    puts("all addr tests passed");
    return 0;
}
