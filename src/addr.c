/* 1.2.14: see addr.h */
#include "addr.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static size_t scheme_len(const char *u) { return !strncasecmp(u, "https://", 8) ? 8 : !strncasecmp(u, "http://", 7) ? 7 : 0; }
void addr_fix(char *u)
{
    size_t n = strlen(u), k = 0;
    while (n && isspace((unsigned char)u[n - 1])) u[--n] = 0;
    while (isspace((unsigned char)u[k])) k++;
    if (k) memmove(u, u + k, n - k + 1);
    for (;;) {                                               /* a whole address written after the ready "https://" */
        size_t s = scheme_len(u);
        const char *r = u + s;
        while (s && isspace((unsigned char)*r)) r++;
        if (!s) break;
        if (!*r) { u[0] = 0; break; }
        if (!scheme_len(r) && !iptv_is_local_path(r) && r == u + s) break;
        if (scheme_len(r) || iptv_is_local_path(r)) memmove(u, r, strlen(r) + 1);
        else { memmove(u + s, r, strlen(r) + 1); break; }
    }
}
static int lan_host(const char *h)                           /* an address of a home network: these servers seldom have https */
{
    unsigned a, b, c, d;
    char t;
    int n = sscanf(h, "%3u.%3u.%3u.%3u%c", &a, &b, &c, &d, &t);
    if (n < 4 || (n == 5 && !strchr(":/?#", t))) return 0;
    return a == 10 || a == 127 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b < 32);
}
int addr_full(const char *in, char *out, size_t cap)
{
    char t[IPTV_URL_MAX];
    if (strlen(in) >= sizeof t) return 0;
    snprintf(t, sizeof t, "%s", in);
    addr_fix(t);
    if (!t[0]) return 0;
    for (const char *p = t; *p; p++) if ((unsigned char)*p < 32 || strchr("\"<>", *p)) return 0;
    if (iptv_is_local_path(t)) return snprintf(out, cap, "%s", t) < (int)cap;
    size_t s = scheme_len(t), h = strcspn(t + s, "/?#");
    if (!s && strstr(t, "://")) return 0;                    /* (rtmp://, ftp://: not played) */
    int dot = 0;
    for (size_t i = 0; i < h; i++) {
        if (t[s + i] == ' ') return 0;                       /* (words, not an address) */
        if (t[s + i] == '.') dot = 1;
    }
    if (!h || t[s] == '.' || (!dot && strncasecmp(t + s, "localhost", 9) && !memchr(t + s, ':', h) && !s)) return 0;
    size_t o = (size_t)snprintf(out, cap, "%s", s ? "" : lan_host(t) ? "http://" : "https://");
    for (const char *p = t; *p; p++) {                       /* (a blank in the path: as a browser sends it) */
        if (o + 4 >= cap) return 0;
        if (*p == ' ') { memcpy(out + o, "%20", 3); o += 3; } else out[o++] = *p;
    }
    out[o] = 0;
    return 1;
}
void addr_name(const char *url, char *out, size_t cap)
{
    const char *p = url + scheme_len(url);
    if (iptv_is_local_path(url)) { const char *s = strrchr(url, '/'); snprintf(out, cap, "%s", s && s[1] ? s + 1 : url); return; }
    size_t h = strcspn(p, "/?#");
    const char *at = memchr(p, '@', h);
    if (at) { h -= (size_t)(at + 1 - p); p = at + 1; }
    if (h > 4 && !strncasecmp(p, "www.", 4)) { p += 4; h -= 4; }
    size_t n = h + strcspn(p + h, "?#|");
    if (strstr(url, "/live/") || strstr(url, "/movie/") || strstr(url, "/series/")) n = h;   /* (an account's: user and password in the path) */
    while (n > h && p[n - 1] == '/') n--;
    size_t k = n < cap ? n : cap - 1;
    while (k && k < n && ((unsigned char)p[k] & 0xC0) == 0x80) k--;
    snprintf(out, cap, "%.*s", (int)k, p);
}
static int ends(const char *u, size_t n, const char *x) { size_t k = strlen(x); return n > k && !strncasecmp(u + n - k, x, k); }
int addr_kind_url(const char *u)
{
    char h[IPTV_URL_MAX], a[IPTV_CRED_MAX], b[IPTV_CRED_MAX];
    size_t n = strcspn(u, "?#|");
    if (iptv_is_local_path(u)) return ends(u, n, ".m3u") || ends(u, n, ".m3u8") ? ADDR_FILE : ADDR_STREAM;
    if (strstr(u, "archive.org/details/") || strstr(u, "archive.org/search")) return ADDR_ARCHIVE;
    if (xtream_from_url(u, h, sizeof h, a, sizeof a, b, sizeof b)) return ADDR_XTREAM;
    if (iptv_is_film_url(u) || ends(u, n, ".ts") || ends(u, n, ".mpd") || ends(u, n, ".flv")) return ADDR_STREAM;
    return ADDR_ASK;
}
static int has(const unsigned char *b, size_t n, const char *t)
{
    size_t k = strlen(t);
    for (size_t i = 0; i + k <= n; i++) if (!strncasecmp((const char *)b + i, t, k)) return 1;
    return 0;
}
int addr_kind_data(const unsigned char *b, size_t n, int *film)
{
    *film = 0;
    if (n >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) { b += 3; n -= 3; }
    if (n >= 189 && b[0] == 0x47 && b[188] == 0x47) return ADDR_STREAM;
    if (n >= 8 && !memcmp(b + 4, "ftyp", 4)) { *film = 1; return ADDR_STREAM; }
    if (n >= 4 && !memcmp(b, "\x1A\x45\xDF\xA3", 4)) { *film = 1; return ADDR_STREAM; }                    /* MKV / WebM */
    if (n >= 12 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "AVI", 3)) { *film = 1; return ADDR_STREAM; }
    if (n >= 4 && !memcmp(b, "\0\0\1\xBA", 4)) { *film = 1; return ADDR_STREAM; }                           /* MPEG program stream */
    if (n >= 3 && !memcmp(b, "ID3", 3)) { *film = 1; return ADDR_STREAM; }
    if (n >= 3 && !memcmp(b, "FLV", 3)) return ADDR_STREAM;
    if (n >= 2 && b[0] == 0xFF && (b[1] & 0xE0) == 0xE0) { *film = 1; return ADDR_STREAM; }                 /* MP3 */
    while (n && isspace(*b)) { b++; n--; }
    if (n >= 7 && !memcmp(b, "#EXTM3U", 7)) return has(b, n, "#EXT-X-") ? ADDR_STREAM : ADDR_M3U;
    if (n >= 7 && !memcmp(b, "#EXTINF", 7)) return ADDR_M3U;
    if (n && *b == '<' && has(b, n, "<MPD") && !has(b, n, "<html")) return ADDR_STREAM;
    return ADDR_WEB;
}

/* ---- the last ones and the bookmarks ---- */
static void clean(char *o, size_t cap, const char *s, size_t n)
{
    if (n >= cap) { n = cap - 1; while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--; }
    for (size_t i = 0; i < n; i++) o[i] = (unsigned char)s[i] < 32 ? ' ' : s[i];
    o[n] = 0;
}
int addr_parse(const char *t, AddrBook *b)
{
    memset(b, 0, sizeof *b);
    while (t && *t) {
        size_t n = strcspn(t, "\r\n");
        const char *a = n > 2 && t[1] == '\t' ? memchr(t + 2, '\t', n - 2) : NULL;
        int m = *t == 'M', *k = m ? &b->nmark : &b->nrecent;
        if (a && (m || *t == 'R') && *k < (m ? ADDR_MARK_MAX : ADDR_RECENT_MAX) && (size_t)(t + n - a) - 1 < IPTV_URL_MAX && a + 1 < t + n) {
            AddrItem *x = m ? &b->mark[(*k)++] : &b->recent[(*k)++];
            clean(x->name, sizeof x->name, t + 2, (size_t)(a - t) - 2);
            clean(x->url, sizeof x->url, a + 1, (size_t)(t + n - a) - 1);
            if (!x->name[0]) addr_name(x->url, x->name, sizeof x->name);
        }
        t += n;
        while (*t == '\r' || *t == '\n') t++;
    }
    return b->nmark + b->nrecent;
}
char *addr_format(const AddrBook *b)
{
    size_t cap = (size_t)(b->nmark + b->nrecent) * (sizeof(AddrItem) + 8) + 128, o = 0;
    char *t = malloc(cap);
    if (!t) return NULL;
    o += (size_t)snprintf(t, cap, "# Vita IPTV: bookmarks (M) and the last addresses opened (R)\n");
    for (int i = 0; i < b->nmark; i++) o += (size_t)snprintf(t + o, cap - o, "M\t%s\t%s\n", b->mark[i].name, b->mark[i].url);
    for (int i = 0; i < b->nrecent; i++) o += (size_t)snprintf(t + o, cap - o, "R\t%s\t%s\n", b->recent[i].name, b->recent[i].url);
    return t;
}
static void set_item(AddrItem *x, const char *name, const char *url)
{
    char nm[IPTV_NAME_MAX];
    if (name && name[0]) clean(nm, sizeof nm, name, strlen(name)); else addr_name(url, nm, sizeof nm);
    memmove(x->url, url, strlen(url) + 1);
    memcpy(x->name, nm, sizeof nm);
}
void addr_recent(AddrBook *b, const char *name, const char *url)
{
    AddrItem x;
    if (strlen(url) >= sizeof x.url || !url[0]) return;
    memset(&x, 0, sizeof x);
    set_item(&x, name, url);
    int i = 0;
    while (i < b->nrecent && strcmp(b->recent[i].url, x.url)) i++;
    if (i == b->nrecent) { if (b->nrecent < ADDR_RECENT_MAX) b->nrecent++; else i--; }
    memmove(&b->recent[1], &b->recent[0], sizeof x * (size_t)i);
    b->recent[0] = x;
}
int addr_marked(const AddrBook *b, const char *url)
{
    for (int i = 0; i < b->nmark; i++) if (!strcmp(b->mark[i].url, url)) return i;
    return -1;
}
int addr_mark(AddrBook *b, const char *name, const char *url)
{
    int i = addr_marked(b, url);
    if (strlen(url) >= IPTV_URL_MAX || !url[0]) return -1;
    if (i >= 0) { set_item(&b->mark[i], name, url); return 0; }
    if (b->nmark == ADDR_MARK_MAX) return -1;
    set_item(&b->mark[b->nmark++], name, url);
    return 1;
}
void addr_remove(AddrBook *b, int mark, int i)
{
    AddrItem *v = mark ? b->mark : b->recent;
    int *n = mark ? &b->nmark : &b->nrecent;
    if (i < 0 || i >= *n) return;
    memmove(&v[i], &v[i + 1], sizeof *v * (size_t)(*n - i - 1));
    (*n)--;
}
