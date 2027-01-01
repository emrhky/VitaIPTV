/* 1.2.14: see dlna.h */
#include "dlna.h"
#include "websrc.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#ifndef SSDP_IP
#define SSDP_IP "239.255.255.250"
#define SSDP_PORT 1900
#endif

/* ---- small XML: a tag by its name without the prefix ("dc:title" = "title") ---- */
/* the next <name ...> in [p, end): its '<'; *body: after its '>'; *close: its </name> (or the end); *self: <name/> */
static const char *tag(const char *p, const char *end, const char *name, const char **body, const char **close)
{
    size_t nl = strlen(name);
    for (; p < end && (p = memchr(p, '<', (size_t)(end - p))); p++) {
        const char *n = p + 1, *q = n;
        while (q < end && *q && (isalnum((unsigned char)*q) || strchr("_-.:", *q))) { if (*q == ':') n = q + 1; q++; }
        if ((size_t)(q - n) != nl || strncasecmp(n, name, nl)) continue;
        const char *g = memchr(q, '>', (size_t)(end - q));
        if (!g) return NULL;
        *body = g + 1;
        *close = g + 1;
        if (g[-1] == '/') return p;
        for (const char *c = g + 1; c < end && (c = memchr(c, '<', (size_t)(end - c))); c++) {   /* (none of these is inside itself) */
            if (c + 1 >= end || c[1] != '/') continue;
            const char *m = c + 2, *r = m;
            while (r < end && *r && (isalnum((unsigned char)*r) || strchr("_-.:", *r))) { if (*r == ':') m = r + 1; r++; }
            if ((size_t)(r - m) == nl && !strncasecmp(m, name, nl)) { *close = c; return p; }
        }
        *close = end;
        return p;
    }
    return NULL;
}
static size_t utf8_put(unsigned c, char *o)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    if (c > 0x10FFFF) c = 0xFFFD;
    if (c < 0x10000) return utf8_put(c, o);
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}
/* [p, p+n) with its entities replaced, into o (never longer than it was: it may be the same place). Returns the length */
static size_t unesc(const char *p, size_t n, char *o, size_t cap)
{
    static const struct { const char *t; char c; } E[] = { { "amp;", '&' }, { "lt;", '<' }, { "gt;", '>' }, { "quot;", '"' }, { "apos;", '\'' } };
    size_t k = 0;
    for (size_t i = 0; i < n && k + 5 < cap; ) {
        if (p[i] != '&') { o[k++] = p[i++]; continue; }
        size_t left = n - i - 1, e;
        for (e = 0; e < 5; e++) if (left >= strlen(E[e].t) && !memcmp(p + i + 1, E[e].t, strlen(E[e].t))) break;
        if (e < 5) { o[k++] = E[e].c; i += 1 + strlen(E[e].t); continue; }
        if (left > 2 && p[i + 1] == '#') {
            int hex = p[i + 2] == 'x' || p[i + 2] == 'X';
            size_t j = i + 2 + (size_t)hex, j0 = j;
            unsigned v = 0;
            while (j < n && j - j0 < 7 && (hex ? isxdigit((unsigned char)p[j]) : isdigit((unsigned char)p[j]))) {
                int c = tolower((unsigned char)p[j++]);
                v = v * (hex ? 16u : 10u) + (unsigned)(c <= '9' ? c - '0' : c - 'a' + 10);
            }
            if (j > j0 && j < n && p[j] == ';') { k += v ? utf8_put(v, o + k) : 0; i = j + 1; continue; }
        }
        o[k++] = p[i++];
    }
    if (k < cap) o[k] = 0;
    return k;
}
static void text(const char *b, const char *e, char *o, size_t cap)
{
    if (e - b > 12 && !memcmp(b, "<![CDATA[", 9)) {
        b += 9;
        while (e > b && *e != ']') e--;
        if (e > b && e[-1] == ']') e--;
        size_t n = (size_t)(e - b) < cap ? (size_t)(e - b) : cap - 1;
        memcpy(o, b, n);
        o[n] = 0;
        return;
    }
    while (b < e && isspace((unsigned char)*b)) b++;
    while (e > b && isspace((unsigned char)e[-1])) e--;
    char t[1200];
    size_t n = unesc(b, (size_t)(e - b), t, sizeof t);
    if (n >= cap) { n = cap - 1; while (n && ((unsigned char)t[n] & 0xC0) == 0x80) n--; }
    memcpy(o, t, n);
    o[n] = 0;
    for (char *c = o; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
}
static int child(const char *b, const char *e, const char *name, char *o, size_t cap)
{
    const char *x, *y;
    o[0] = 0;
    if (!tag(b, e, name, &x, &y)) return 0;
    text(x, y, o, cap);
    return o[0] != 0;
}
static int attr(const char *t, const char *te, const char *name, char *o, size_t cap)   /* of the tag that starts at t */
{
    size_t nl = strlen(name);
    o[0] = 0;
    for (const char *p = t + 1; p + nl + 2 < te; p++) {
        if (!isspace((unsigned char)p[-1]) || strncasecmp(p, name, nl)) continue;
        const char *q = p + nl;
        while (q < te && isspace((unsigned char)*q)) q++;
        if (q >= te || *q != '=') continue;
        q++;
        while (q < te && isspace((unsigned char)*q)) q++;
        if (q >= te || (*q != '"' && *q != '\'')) continue;
        const char *z = memchr(q + 1, *q, (size_t)(te - q - 1));
        if (!z) return 0;
        text(q + 1, z, o, cap);
        return 1;
    }
    return 0;
}

/* ---- finding them ---- */
int dlna_location(const char *a, size_t len, char *out, size_t cap)
{
    const char *end = a + len;
    out[0] = 0;
    for (const char *p = a; p && p < end; ) {
        const char *nl = memchr(p, '\n', (size_t)(end - p)), *e = nl ? nl : end;
        if (e - p > 9 && !strncasecmp(p, "location:", 9)) {
            p += 9;
            while (p < e && isspace((unsigned char)*p)) p++;
            while (e > p && isspace((unsigned char)e[-1])) e--;
            if ((size_t)(e - p) >= cap || e - p < 10 || strncasecmp(p, "http://", 7)) return 0;
            memcpy(out, p, (size_t)(e - p));
            out[e - p] = 0;
            return 1;
        }
        p = nl ? nl + 1 : NULL;
    }
    return 0;
}
int dlna_find(char (*loc)[256], int max, int ms, int (*stop)(void *), void *ctx)
{
    static const char *const ST[] = { "urn:schemas-upnp-org:device:MediaServer:1", "urn:schemas-upnp-org:service:ContentDirectory:1" };
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP), n = 0;
    if (fd < 0) return -1;
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons(SSDP_PORT);
    unsigned q[4] = { 0, 0, 0, 0 };                          /* (as curlio.c does it) */
    sscanf(SSDP_IP, "%u.%u.%u.%u", &q[0], &q[1], &q[2], &q[3]);
    to.sin_addr.s_addr = htonl((q[0] << 24) | (q[1] << 16) | (q[2] << 8) | q[3]);
    int sent = 0;
    for (int t = 0; t < ms && !(stop && stop(ctx)); t += 100) {
        if (t % 1000 == 0 && t + 1000 <= ms)                 /* (UDP: asked again each second) */
            for (int k = 0; k < 2; k++) {
                char rq[300];
                int l = snprintf(rq, sizeof rq, "M-SEARCH * HTTP/1.1\r\nHOST: %s:%d\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: %s\r\n\r\n", SSDP_IP, SSDP_PORT, ST[k]);
                if (sendto(fd, rq, (size_t)l, 0, (struct sockaddr *)&to, sizeof to) == l) sent++;
            }
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int r = poll(&p, 1, 100);
        while (r > 0 && (p.revents & POLLIN)) {
            char b[2048], u[256];
            int g = (int)recv(fd, b, sizeof b - 1, 0);
            if (g <= 0) break;
            b[g] = 0;
            if (dlna_location(b, (size_t)g, u, sizeof u)) {
                int k = 0;
                while (k < n && strcmp(loc[k], u)) k++;
                if (k == n && n < max) snprintf(loc[n++], 256, "%s", u);
            }
            p.revents = 0;
            r = poll(&p, 1, 0);
        }
    }
    close(fd);
    return sent || n ? n : -1;
}
int dlna_server(const char *xml, size_t len, const char *loc, DlnaServer *o)
{
    const char *end = xml + len, *b, *e;
    char base[IPTV_URL_MAX], t[IPTV_URL_MAX];
    memset(o, 0, sizeof *o);
    if (!child(xml, end, "URLBase", base, sizeof base) || strncasecmp(base, "http://", 7)) snprintf(base, sizeof base, "%s", loc);
    if (!child(xml, end, "friendlyName", o->name, sizeof o->name)) snprintf(o->name, sizeof o->name, "DLNA");
    for (const char *p = xml; (p = tag(p, end, "service", &b, &e)); p = e > p ? e : p + 1) {
        if (!child(b, e, "serviceType", t, sizeof t) || !strstr(t, ":ContentDirectory:")) continue;
        const char *v = strrchr(t, ':');
        o->ver = atoi(v + 1) > 0 ? atoi(v + 1) : 1;
        if (child(b, e, "controlURL", t, sizeof t)) web_resolve(base, t, o->ctl, sizeof o->ctl);
        break;
    }
    for (const char *p = xml; (p = tag(p, end, "icon", &b, &e)); p = e > p ? e : p + 1) {      /* its picture: a JPEG / PNG */
        char mt[40];
        if (!child(b, e, "mimetype", mt, sizeof mt) || (strcasecmp(mt, "image/jpeg") && strcasecmp(mt, "image/png")) || !child(b, e, "url", t, sizeof t)) continue;
        web_resolve(base, t, o->icon, sizeof o->icon);
        if (!strcasecmp(mt, "image/jpeg")) break;
    }
    return o->ctl[0] != 0;
}

/* ---- reading a folder ---- */
int dlna_browse(const char *id, int start, int ver, char *o, size_t cap)
{
    char e[1600];
    size_t k = 0;
    for (const char *p = id; *p; p++) {                      /* (the id as XML text) */
        const char *r = *p == '&' ? "&amp;" : *p == '<' ? "&lt;" : *p == '>' ? "&gt;" : NULL;
        if (k + 6 >= sizeof e) return 0;
        if (r) { memcpy(e + k, r, strlen(r)); k += strlen(r); } else e[k++] = *p;
    }
    e[k] = 0;
    int n = snprintf(o, cap, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                     "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:Browse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:%d\">"
                     "<ObjectID>%s</ObjectID><BrowseFlag>BrowseDirectChildren</BrowseFlag><Filter>*</Filter><StartingIndex>%d</StartingIndex>"
                     "<RequestedCount>%d</RequestedCount><SortCriteria></SortCriteria></u:Browse></s:Body></s:Envelope>", ver, e, start, DLNA_PAGE);
    return n > 0 && (size_t)n < cap;
}
static int dur(const char *t)                                /* "H:MM:SS.fff" */
{
    int h = 0, m = 0, s = 0;
    return sscanf(t, "%5d:%2d:%2d", &h, &m, &s) == 3 && h >= 0 ? h * 3600 + m * 60 + s : 0;
}
static int res_score(const char *pi, int audio)              /* protocolInfo "http-get:*:video/mp4:DLNA.ORG_PN=..;DLNA.ORG_CI=1": the file itself before a converted copy */
{
    char mt[64];
    if (strncasecmp(pi, "http-get:", 9)) return 0;
    const char *m = strchr(pi + 9, ':');
    if (!m) return 0;
    snprintf(mt, sizeof mt, "%.*s", (int)strcspn(m + 1, ":;"), m + 1);
    if (strncasecmp(mt, audio ? "audio/" : "video/", 6) && strcasecmp(mt, "application/octet-stream") && strcasecmp(mt, "*") && strcasecmp(mt, "application/ogg")) return 0;
    int sc = 10;
    if (strstr(pi, "DLNA.ORG_CI=1")) sc -= 6;
    if (!strcasecmp(mt, "video/webm") || !strcasecmp(mt, "video/x-ms-wmv") || !strcasecmp(mt, "video/x-ms-asf")) sc -= 3;
    return sc;
}
int dlna_items(char *xml, size_t len, const char *base, DlnaItem *out, int max, int *ret, int *total)
{
    const char *end = xml + len, *b, *e, *cb, *ce;
    char t[64];
    int n = 0;
    *ret = child(xml, end, "NumberReturned", t, sizeof t) ? atoi(t) : 0;
    *total = child(xml, end, "TotalMatches", t, sizeof t) ? atoi(t) : 0;
    if (!tag(xml, end, "Result", &b, &e)) return -1;
    char *d = xml + (b - xml);
    if (e - b > 12 && !memcmp(b, "<![CDATA[", 9)) { d += 9; end = e; }
    else end = d + unesc(b, (size_t)(e - b), d, (size_t)(e - b) + 6 <= len - (size_t)(b - xml) ? (size_t)(e - b) + 6 : (size_t)(e - b));
    for (const char *p = d; n < max && p < end; ) {          /* the folders and the files in the server's order */
        const char *c = tag(p, end, "container", &cb, &ce), *i = tag(p, end, "item", &b, &e);
        int dir = c && (!i || c < i);
        if (!c && !i) break;
        const char *at = dir ? c : i;
        if (dir) { b = cb; e = ce; }
        p = e > at ? e : at + 1;
        DlnaItem *x = &out[n];
        memset(x, 0, sizeof *x);
        x->dir = dir;
        attr(at, b, "id", x->id, sizeof x->id);
        if (!child(b, e, "title", x->title, sizeof x->title)) continue;
        char u[IPTV_URL_MAX], cls[120], pi[300];
        if (child(b, e, "albumArtURI", u, sizeof u)) web_resolve(base, u, x->img, sizeof x->img);
        if (dir) { if (x->id[0]) n++; continue; }
        child(b, e, "class", cls, sizeof cls);
        if (strstr(cls, "imageItem")) continue;
        int audio = strstr(cls, "audioItem") != NULL, best = 0;
        x->live = strstr(cls, "Broadcast") != NULL;
        for (const char *r = b, *rb, *re; (r = tag(r, e, "res", &rb, &re)); r = re > r ? re : r + 1) {
            if (!attr(r, rb, "protocolInfo", pi, sizeof pi)) continue;
            int sc = res_score(pi, audio);
            text(rb, re, u, sizeof u);
            if (sc <= best || strncasecmp(u, "http", 4) || re - rb >= (long)sizeof u * 2) continue;
            best = sc;
            memcpy(x->url, u, sizeof u);
            if (attr(r, rb, "duration", pi, sizeof pi)) x->dur_s = dur(pi);
        }
        if (x->url[0]) n++;
    }
    return n;
}
int dlna_pack(char *o, size_t cap, int start, int ver, const char *id, const char *ctl)
{
    static const char hx[] = "0123456789ABCDEF";
    int h = snprintf(o, cap, "dlna:%d:%d:", start, ver);
    size_t k = h > 0 ? (size_t)h : cap;
    for (const unsigned char *p = (const unsigned char *)id; *p; p++) {
        if (k + 5 >= cap) return 0;
        if (isalnum(*p) || strchr("-_.$/", *p)) o[k++] = (char)*p;
        else { o[k++] = '%'; o[k++] = hx[*p >> 4]; o[k++] = hx[*p & 15]; }
    }
    if (k >= cap || k + 1 + strlen(ctl) >= cap) return 0;
    o[k++] = ':';
    memcpy(o + k, ctl, strlen(ctl) + 1);
    return 1;
}
int dlna_unpack(const char *in, int *start, int *ver, char *id, size_t icap, char *ctl, size_t ccap)
{
    int h = 0;
    if (sscanf(in, "dlna:%d:%d:%n", start, ver, &h) != 2 || !h) return 0;
    const char *p = in + h, *c = strchr(p, ':');
    size_t k = 0;
    if (!c || strlen(c + 1) >= ccap || !c[1]) return 0;
    while (p < c) {
        unsigned v;
        if (k + 1 >= icap) return 0;
        if (*p == '%' && c - p > 2 && sscanf(p + 1, "%2x", &v) == 1) { id[k++] = (char)v; p += 3; } else id[k++] = *p++;
    }
    id[k] = 0;
    memcpy(ctl, c + 1, strlen(c + 1) + 1);
    return 1;
}
