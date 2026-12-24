#include "websrc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

/* ================================================================ small JSON reading (no tree, in place) */

static const char *js_ws(const char *p, const char *end)
{
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

static size_t put_utf8(char *o, unsigned c)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 63)); o[2] = (char)(0x80 | ((c >> 6) & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}

static int hex4(const char *p, const char *end, unsigned *v)
{
    if (end - p < 4) return 0;
    unsigned x = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        x <<= 4;
        if (c >= '0' && c <= '9') x |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') x |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') x |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    *v = x;
    return 1;
}

/* p at '"': the string decoded into out (may be NULL; cut at cap without breaking a letter). Returns the
 * position after it, NULL if broken. */
static const char *js_str(const char *p, const char *end, char *out, size_t cap)
{
    if (p >= end || *p != '"') return NULL;
    p++;
    size_t o = 0;
    while (p < end && *p != '"') {
        char tmp[4];
        size_t tl = 1;
        if (*p == '\\' && p + 1 < end) {
            p++;
            switch (*p) {
            case 'n': tmp[0] = '\n'; break;
            case 't': tmp[0] = '\t'; break;
            case 'r': tmp[0] = '\r'; break;
            case 'b': case 'f': tmp[0] = ' '; break;
            case 'u': {
                unsigned v = 0;
                if (!hex4(p + 1, end, &v)) return NULL;
                p += 4;
                if (v >= 0xD800 && v < 0xDC00 && end - p > 6 && p[1] == '\\' && p[2] == 'u') {
                    unsigned lo = 0;
                    if (hex4(p + 3, end, &lo) && lo >= 0xDC00 && lo < 0xE000) { v = 0x10000 + ((v - 0xD800) << 10) + (lo - 0xDC00); p += 6; }
                }
                tl = put_utf8(tmp, v);
                break;
            }
            default: tmp[0] = *p; break;                     /* \" \\ \/ */
            }
        } else tmp[0] = *p;
        if (out && o + tl < cap) { memcpy(out + o, tmp, tl); o += tl; }
        else if (out && cap) {                              /* full: stop adding, not in the middle of a letter */
            out[o] = 0;
            out = NULL;
        }
        p++;
    }
    if (p >= end) return NULL;
    if (out && cap) out[o] = 0;
    return p + 1;
}

/* any value skipped; returns the position after it */
static const char *js_skip(const char *p, const char *end)
{
    p = js_ws(p, end);
    if (p >= end) return NULL;
    if (*p == '"') return js_str(p, end, NULL, 0);
    if (*p == '{' || *p == '[') {
        int depth = 0;
        while (p < end) {
            if (*p == '"') { p = js_str(p, end, NULL, 0); if (!p) return NULL; continue; }
            if (*p == '{' || *p == '[') depth++;
            else if (*p == '}' || *p == ']') { if (--depth == 0) return p + 1; }
            p++;
        }
        return NULL;
    }
    const char *q = p;
    while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') p++;
    return p > q ? p : p + 1;                                /* 1.2.4y: a stray '}' / ']': past it (a hang before) */
}

/* a value as text: a string as it is, a number / true as written, an array: its strings joined by a space */
static const char *js_text(const char *p, const char *end, char *out, size_t cap)
{
    p = js_ws(p, end);
    if (cap) out[0] = 0;
    if (p >= end) return NULL;
    if (*p == '"') return js_str(p, end, out, cap);
    if (*p == '[') {
        const char *q = p + 1;
        size_t o = 0;
        for (;;) {
            q = js_ws(q, end);
            if (q >= end) return NULL;
            if (*q == ']') return q + 1;
            if (*q == ',') { q++; continue; }
            if (*q == '"' && o + 2 < cap) {
                if (o) out[o++] = ' ';
                q = js_str(q, end, out + o, cap - o);
                if (!q) return NULL;
                o = strlen(out);
            } else {
                q = js_skip(q, end);
                if (!q) return NULL;
            }
        }
    }
    if (*p == '{') return js_skip(p, end);
    const char *s = p;
    p = js_skip(p, end);
    if (!p) return NULL;
    size_t n = (size_t)(p - s);
    if (n >= cap) n = cap ? cap - 1 : 0;
    if (cap) { memcpy(out, s, n); out[n] = 0; if (!strcmp(out, "null")) out[0] = 0; }
    return p;
}

/* p at '{': fn(key, value position) for each member; returns the position after '}' */
typedef void (*js_member_fn)(void *ctx, const char *key, const char *v, const char *end);
static const char *js_object(const char *p, const char *end, js_member_fn fn, void *ctx)
{
    p = js_ws(p, end);
    if (p >= end || *p != '{') return NULL;
    p++;
    for (;;) {
        p = js_ws(p, end);
        if (p >= end) return NULL;
        if (*p == '}') return p + 1;
        if (*p == ',') { p++; continue; }
        char key[48];
        p = js_str(p, end, key, sizeof key);
        if (!p) return NULL;
        p = js_ws(p, end);
        if (p >= end || *p != ':') return NULL;
        p = js_ws(p + 1, end);
        if (fn) fn(ctx, key, p, end);
        p = js_skip(p, end);
        if (!p) return NULL;
    }
}

/* the value of a top-level-ish key: the first "key": in the text (outside strings is not checked: the keys
 * looked for are not words that appear in text) */
static const char *js_find_key(const char *p, const char *end, const char *key)
{
    char k[64];
    snprintf(k, sizeof k, "\"%s\"", key);
    size_t kl = strlen(k);
    for (const char *q = p; q + kl <= end; q++) {
        if (*q != '"' || memcmp(q, k, kl)) continue;
        const char *v = js_ws(q + kl, end);
        if (v < end && *v == ':') return js_ws(v + 1, end);
    }
    return NULL;
}

/* ================================================================ text helpers */

/* strcasestr (not everywhere) */
static const char *ci_str(const char *h, const char *n)
{
    size_t nl = strlen(n);
    for (; *h; h++) if (!strncasecmp(h, n, nl)) return h;
    return NULL;
}

static void url_encode_q(const char *in, char *out, size_t cap, int keep_slash)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && o + 4 < cap; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~' || (keep_slash && *p == '/')) out[o++] = (char)*p;
        else { out[o++] = '%'; out[o++] = hx[*p >> 4]; out[o++] = hx[*p & 15]; }
    }
    out[o] = 0;
}

static void url_decode(const char *in, size_t n, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n && in[i] && o + 1 < cap; i++) {
        if (in[i] == '+') out[o++] = ' ';
        else if (in[i] == '%' && i + 2 < n && isxdigit((unsigned char)in[i + 1]) && isxdigit((unsigned char)in[i + 2])) {
            char h[3] = { in[i + 1], in[i + 2], 0 };
            out[o++] = (char)strtol(h, NULL, 16);
            i += 2;
        } else out[o++] = in[i];
    }
    out[o] = 0;
}

static void trim(char *s)
{
    size_t n = strlen(s), a = 0;
    while (a < n && isspace((unsigned char)s[a])) a++;
    while (n > a && isspace((unsigned char)s[n - 1])) n--;
    memmove(s, s + a, n - a);
    s[n - a] = 0;
}

/* HTML out of a description: tags gone, the usual entities, one space for runs of spaces */
static void html_text(char *s)
{
    char *o = s;
    int sp = 0;
    for (const char *p = s; *p; ) {
        if (*p == '<') {
            const char *q = strchr(p, '>');
            if (!q) break;
            if (!strncasecmp(p, "<br", 3) || !strncasecmp(p, "<p", 2) || !strncasecmp(p, "</p", 3)) { if (!sp && o != s) { *o++ = ' '; sp = 1; } }
            p = q + 1;
            continue;
        }
        if (*p == '&') {
            static const struct { const char *e; char c; } ENT[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' },
                                                                    { "&#39;", '\'' }, { "&apos;", '\'' }, { "&nbsp;", ' ' }, { "&#34;", '"' } };
            size_t k = 0;
            for (; k < sizeof ENT / sizeof ENT[0]; k++) {
                size_t l = strlen(ENT[k].e);
                if (!strncmp(p, ENT[k].e, l)) { p += l; break; }
            }
            if (k == sizeof ENT / sizeof ENT[0] && p[1] == '#') {   /* 1.2.8: any character by its number (&#8217; &#x131;) */
                char *e;
                unsigned long v = p[2] == 'x' || p[2] == 'X' ? strtoul(p + 3, &e, 16) : strtoul(p + 2, &e, 10);
                if (*e == ';' && e > p + 2 && v >= 32 && v < 0x110000 && (v & 0x1FF800) != 0xD800) {
                    if (v == 160) v = ' ';
                    if (v < 0x80) *o++ = (char)v;
                    else if (v < 0x800) { *o++ = (char)(0xC0 | v >> 6); *o++ = (char)(0x80 | (v & 63)); }
                    else if (v < 0x10000) { *o++ = (char)(0xE0 | v >> 12); *o++ = (char)(0x80 | (v >> 6 & 63)); *o++ = (char)(0x80 | (v & 63)); }
                    else { *o++ = (char)(0xF0 | v >> 18); *o++ = (char)(0x80 | (v >> 12 & 63)); *o++ = (char)(0x80 | (v >> 6 & 63)); *o++ = (char)(0x80 | (v & 63)); }
                    sp = v == ' ';
                    p = e + 1;
                    continue;
                }
            }
            if (k < sizeof ENT / sizeof ENT[0]) {
                char c = ENT[k].c;
                if (c == ' ') { if (!sp) { *o++ = ' '; sp = 1; } }
                else { *o++ = c; sp = 0; }
                continue;
            }
        }
        if (isspace((unsigned char)*p)) { if (!sp && o != s) { *o++ = ' '; sp = 1; } p++; continue; }
        *o++ = *p++;
        sp = 0;
    }
    *o = 0;
    trim(s);
}

/* "5400.12", "1:30:00", "90:00" -> seconds */
static int secs_of(const char *s)
{
    int h = 0, m = 0, x = 0;
    if (sscanf(s, "%d:%d:%d", &h, &m, &x) == 3) return h * 3600 + m * 60 + x;
    if (sscanf(s, "%d:%d", &m, &x) == 2) return m * 60 + x;
    double d = atof(s);
    return d > 0 && d < 1e7 ? (int)d : 0;
}

/* ================================================================ Internet Archive */

int ia_query(const char *addr, char *q, size_t cap, char *id, size_t idcap)
{
    char a[IPTV_URL_MAX];
    snprintf(a, sizeof a, "%s", addr);
    trim(a);
    id[0] = 0;
    char base[IPTV_URL_MAX];
    const char *d = strstr(a, "archive.org/details/");
    const char *sq = strstr(a, "archive.org/search");
    if (d) {
        d += 20;
        size_t n = strcspn(d, "/?#&");
        if (!n || n >= idcap) return -1;
        memcpy(id, d, n);
        id[n] = 0;
        snprintf(base, sizeof base, "collection:(%s)", id);
    } else if (sq) {                                         /* archive.org/search?query=... (also search.php) */
        const char *v = strstr(sq, "query=");
        if (!v) return -1;
        v += 6;
        url_decode(v, strcspn(v, "&#"), base, sizeof base);
        trim(base);
        if (!base[0]) return -1;
    } else if (strstr(a, "://") || !a[0]) {
        return -1;
    } else snprintf(base, sizeof base, "%s", a);             /* words */
    int n = snprintf(q, cap, "(%s) AND mediatype:(movies)", base);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

/* 1.5.2: the words as a query: in the title as word beginnings ("odys" finds "Odyssey"), in the title as whole words,
 * or in every field (the description, the subjects...) */
static int ia_words_query(const char *words, int field, char *out, size_t cap)
{
    char w[160];
    snprintf(w, sizeof w, "%s", words);
    for (char *p = w; *p; p++) {                             /* (words, not query syntax) */
        unsigned char c = (unsigned char)*p;
        if (strchr("()\"':*?\\/[]{}^~!+-&|<>=,;", c)) *p = ' ';
        else if (c >= 'A' && c <= 'Z') *p = (char)(c - 'A' + 'a');   /* (the index keeps small letters) */
    }
    trim(w);
    if (!w[0]) return -1;
    if (field == IA_IN_ALL) {
        int n = snprintf(out, cap, "(%s)", w);
        return n > 0 && (size_t)n < cap ? 0 : -1;
    }
    size_t o = 0;
    int nw = 0;
    out[0] = 0;
    for (char *t = strtok(w, " \t"); t && nw < 8; t = strtok(NULL, " \t")) {
        int pre = field == IA_IN_TITLE_START && strlen(t) >= 2;   /* (one letter: a word of its own) */
        int n = snprintf(out + o, cap - o, "%stitle:(%s%s)", nw ? " AND " : "", t, pre ? "*" : "");
        if (n < 0 || (size_t)n >= cap - o) return -1;
        o += (size_t)n;
        nw++;
    }
    if (!nw) return -1;
    if (nw > 1) {                                            /* "(title:(a*) AND title:(b*))" */
        if (o + 3 > cap) return -1;
        memmove(out + 1, out, o + 1);
        out[0] = '(';
        out[o + 1] = ')';
        out[o + 2] = 0;
    }
    return 0;
}

int ia_query_words(const char *addr, const char *words, int all, int field, char *q, size_t cap, char *id, size_t idcap)
{
    char w[400];
    if (!words || ia_words_query(words, field, w, sizeof w) != 0) return ia_query(addr, q, cap, id, idcap);
    if (all || ia_query(addr, q, cap, id, idcap) != 0) {
        id[0] = 0;
        int n = snprintf(q, cap, "%s AND mediatype:(movies)", w);
        return n > 0 && (size_t)n < cap ? 0 : -1;
    }
    char base[IPTV_URL_MAX + 64];
    snprintf(base, sizeof base, "%s", q);                    /* "(collection:(x)) AND mediatype:(movies)" */
    char *m = strstr(base, " AND mediatype:(movies)");
    if (m) *m = 0;
    int n = snprintf(q, cap, "%s AND %s AND mediatype:(movies)", base, w);
    id[0] = 0;                                               /* (not an item of that name: a search) */
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

int ia_search_url(const char *q, int sort, int page, char *out, size_t cap)
{
    static const char *const SORT[IA_SORTS] = { "downloads+desc", "addeddate+desc", "year+desc", "titleSorter+asc" };
    char e[IPTV_URL_MAX * 3];
    url_encode_q(q, e, sizeof e, 0);
    if (sort < 0 || sort >= IA_SORTS) sort = 0;
    if (page < 1) page = 1;
    int n = snprintf(out, cap, "https://archive.org/advancedsearch.php?q=%s&fl%%5B%%5D=identifier&fl%%5B%%5D=title&fl%%5B%%5D=year"
                               "&fl%%5B%%5D=description&sort%%5B%%5D=%s&rows=%d&page=%d&output=json", e, SORT[sort], IA_ROWS, page);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

typedef struct { char id[96], title[IPTV_NAME_MAX], year[16]; char *desc; size_t dcap; } IaDoc;
static void ia_doc_member(void *ctx, const char *key, const char *v, const char *end)
{
    IaDoc *d = ctx;
    if (!strcmp(key, "identifier")) js_text(v, end, d->id, sizeof d->id);
    else if (!strcmp(key, "title")) js_text(v, end, d->title, sizeof d->title);
    else if (!strcmp(key, "year")) js_text(v, end, d->year, sizeof d->year);
    else if (!strcmp(key, "description")) js_text(v, end, d->desc, d->dcap);
}

int ia_parse_search(const char *json, size_t len, const char *group, ChannelList *out, int *found)
{
    const char *end = json + len;
    *found = 0;
    const char *nf = js_find_key(json, end, "numFound");
    if (nf) *found = atoi(nf);
    const char *p = js_find_key(json, end, "docs");
    if (!p || *p != '[') return 0;
    p++;
    int added = 0;
    char *desc = malloc(4096);
    if (!desc) return 0;
    for (;;) {
        p = js_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p = js_skip(p, end); if (!p) break; continue; }
        IaDoc d;
        memset(&d, 0, sizeof d);
        d.desc = desc; d.dcap = 4096; desc[0] = 0;
        p = js_object(p, end, ia_doc_member, &d);
        if (!p) break;
        if (!d.id[0] || strchr(d.id, '/') || strchr(d.id, '|')) continue;
        Channel c;
        memset(&c, 0, sizeof c);
        html_text(d.title);
        if (!d.title[0]) snprintf(d.title, sizeof d.title, "%s", d.id);
        char y[8] = "";
        if (strlen(d.year) >= 4 && isdigit((unsigned char)d.year[0])) { memcpy(y, d.year, 4); y[4] = 0; }
        if (y[0] && !strstr(d.title, y)) snprintf(c.name, sizeof c.name, "%.80s (%s)", d.title, y);
        else snprintf(c.name, sizeof c.name, "%s", d.title);
        snprintf(c.group, sizeof c.group, "%s", group ? group : "");
        c.kind = CH_FILM;
        int dur = 0;
        const char *known = ia_cache_get(d.id, &dur);
        if (known) snprintf(c.url, sizeof c.url, "%s", known);
        else snprintf(c.url, sizeof c.url, "ia:%s", d.id);
        char poster[160], ds[16] = "";
        snprintf(poster, sizeof poster, "https://archive.org/services/img/%s", d.id);
        if (dur > 0) snprintf(ds, sizeof ds, "%d", dur);
        html_text(desc);
        const char *vals[4] = { poster, y, desc, ds };
        if (channel_list_add(out, &c, "pydt", vals, 420) != 0) break;
        added++;
    }
    free(desc);
    return added;
}

typedef struct { char name[256], format[48], height[12], length[24], size[24], source[16], original[256]; } IaFile;
static void ia_file_member(void *ctx, const char *key, const char *v, const char *end)
{
    IaFile *f = ctx;
    if (!strcmp(key, "name")) js_text(v, end, f->name, sizeof f->name);
    else if (!strcmp(key, "format")) js_text(v, end, f->format, sizeof f->format);
    else if (!strcmp(key, "height")) js_text(v, end, f->height, sizeof f->height);
    else if (!strcmp(key, "length")) js_text(v, end, f->length, sizeof f->length);
    else if (!strcmp(key, "size")) js_text(v, end, f->size, sizeof f->size);
    else if (!strcmp(key, "source")) js_text(v, end, f->source, sizeof f->source);   /* 1.2.1 */
    else if (!strcmp(key, "original")) js_text(v, end, f->original, sizeof f->original);
}
typedef struct { char *plot; size_t cap; } IaMeta;
static void ia_meta_member(void *ctx, const char *key, const char *v, const char *end)
{
    IaMeta *m = ctx;
    if (!strcmp(key, "description") && m->plot && m->cap) js_text(v, end, m->plot, m->cap);
}

/* how good a file is for the Vita: -1 not at all */
static int ia_score(const IaFile *f)
{
    size_t n = strlen(f->name);
    if (n < 5) return -1;
    int mov = !strcasecmp(f->name + n - 4, ".mov");          /* (an uploaded H.264 .mov: the same kind of file) */
    if (strcasecmp(f->name + n - 4, ".mp4") && strcasecmp(f->name + n - 4, ".m4v") && !(mov && ci_str(f->format, "h.264"))) return -1;
    int h = atoi(f->height), s;
    if (h > 1088) return -1;                                 /* (above 1080p: the Vita cannot) */
    if (ci_str(f->format, "h.264")) s = 40;             /* the archive's own H.264 copy */
    else if (!strcasecmp(f->format, "MPEG4")) s = 30;       /* the uploaded MP4 (usually H.264) */
    else if (ci_str(f->format, "hires")) s = 20;
    else if (ci_str(f->format, "512kb")) s = 5;         /* (old ones: MPEG-4 part 2, may not play) */
    else if (ci_str(f->format, "mpeg4") || ci_str(f->format, "mp4")) s = 10;
    else return -1;
    if (h > 0) s += h / 40;                                  /* bigger is better up to 1080p */
    return s;
}

int ia_pick_file(const char *json, size_t len, const char *id, char *url, size_t cap, int *dur_s,
                 char *plot, size_t pcap, char *why, size_t wcap)
{
    const char *end = json + len;
    *dur_s = 0;
    if (plot && pcap) plot[0] = 0;
    url[0] = 0;
    const char *p = js_find_key(json, end, "files");
    int best = -1, videos = 0;
    IaFile bf;
    memset(&bf, 0, sizeof bf);
    if (p && *p == '[') {
        p++;
        for (;;) {
            p = js_ws(p, end);
            if (!p || p >= end || *p == ']') break;
            if (*p == ',') { p++; continue; }
            if (*p != '{') { p = js_skip(p, end); if (!p) break; continue; }   /* (1.2.4y: cut off: stop) */
            IaFile f;
            memset(&f, 0, sizeof f);
            p = js_object(p, end, ia_file_member, &f);
            if (!p) break;
            if (ci_str(f.format, "mpeg4") || ci_str(f.format, "h.264") || ci_str(f.format, "matroska") ||
                ci_str(f.format, "avi") || ci_str(f.format, "webm") || ci_str(f.format, "ogg video")) videos++;
            int s = ia_score(&f);
            if (s > best) { best = s; bf = f; }
        }
    }
    const char *md = js_find_key(json, end, "metadata");
    if (md && *md == '{' && plot && pcap) {
        IaMeta m = { plot, pcap };
        js_object(md, end, ia_meta_member, &m);
        html_text(plot);
    }
    if (best < 0) {
        snprintf(why, wcap, "%s", videos ? "This item has no MP4 (H.264) video up to 1080p: the Vita cannot play it"
                                         : "This item has no video file");
        return -1;
    }
    char en[sizeof bf.name * 3];
    url_encode_q(bf.name, en, sizeof en, 1);
    int n = snprintf(url, cap, "https://archive.org/download/%s/%s", id, en);
    if (n <= 0 || (size_t)n >= cap) { snprintf(why, wcap, "%s", "The file's address is too long"); url[0] = 0; return -1; }
    *dur_s = secs_of(bf.length);
    return 0;
}

/* 1.2.1: names in "natural" order (2 before 10) */
static int nat_cmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            while (*a == '0') a++;
            while (*b == '0') b++;
            size_t la = 0, lb = 0;
            while (isdigit((unsigned char)a[la])) la++;
            while (isdigit((unsigned char)b[lb])) lb++;
            if (la != lb) return la < lb ? -1 : 1;
            int c = strncmp(a, b, la);
            if (c) return c;
            a += la; b += lb;
            continue;
        }
        int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
        if (ca != cb) return ca < cb ? -1 : 1;
        a++; b++;
    }
    return *a ? 1 : *b ? -1 : 0;
}
static int is_video_format(const char *f)
{
    return ci_str(f, "mpeg4") || ci_str(f, "h.264") || ci_str(f, "matroska") || ci_str(f, "avi") || ci_str(f, "webm") ||
           ci_str(f, "ogg video") || ci_str(f, "quicktime") || ci_str(f, "mpeg2") || ci_str(f, "mpeg-2") || ci_str(f, "flash video");
}
typedef struct { char key[256]; IaFile best; int score, video; } IaGroup;
static int group_cmp(const void *x, const void *y) { return nat_cmp(((const IaGroup *)x)->key, ((const IaGroup *)y)->key); }

int ia_list_videos(const char *json, size_t len, const char *id, IaVideo *out, int max, int *left)
{
    const char *end = json + len;
    *left = 0;
    const char *p = js_find_key(json, end, "files");
    if (!p || *p != '[') return 0;
    int ng = 0, cap = 64;
    IaGroup *g = malloc(sizeof *g * (size_t)cap);
    if (!g) return 0;
    p++;
    for (;;) {
        p = js_ws(p, end);
        if (!p || p >= end || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p = js_skip(p, end); if (!p) break; continue; }   /* (1.2.4y: cut off: stop) */
        IaFile f;
        memset(&f, 0, sizeof f);
        p = js_object(p, end, ia_file_member, &f);
        if (!p) break;
        /* one uploaded video and the copies the archive made of it: one group, named after the upload */
        const char *key = !strcasecmp(f.source, "derivative") && f.original[0] ? f.original : f.name;
        int video = is_video_format(f.format), sc = ia_score(&f);
        if (!video && sc < 0) continue;
        int k = 0;
        while (k < ng && strcmp(g[k].key, key)) k++;
        if (k == ng) {
            if (ng == cap) {
                IaGroup *ng2 = realloc(g, sizeof *g * (size_t)(cap * 2));
                if (!ng2) break;
                g = ng2;
                cap *= 2;
            }
            memset(&g[ng], 0, sizeof g[ng]);
            snprintf(g[ng].key, sizeof g[ng].key, "%s", key);
            g[ng].score = -1;
            ng++;
        }
        g[k].video |= video;
        if (sc > g[k].score) { g[k].score = sc; g[k].best = f; }
    }
    qsort(g, (size_t)ng, sizeof *g, group_cmp);
    int n = 0;
    for (int k = 0; k < ng; k++) {
        if (!g[k].video && g[k].score < 0) continue;
        if (g[k].score < 0) { (*left)++; continue; }         /* a video the Vita cannot play (no H.264 MP4 of it) */
        if (n >= max) break;
        IaVideo *v = &out[n];
        char en[sizeof g[k].best.name * 3];
        url_encode_q(g[k].best.name, en, sizeof en, 1);
        int w = snprintf(v->url, sizeof v->url, "https://archive.org/download/%s/%s", id, en);
        if (w <= 0 || (size_t)w >= sizeof v->url) continue;
        const char *base = strrchr(g[k].key, '/');           /* its name: the upload's, without folder and extension */
        const char *nm = base ? base + 1 : g[k].key;
        size_t tl = strlen(nm);
        if (tl >= sizeof v->title) {                         /* (cut, not inside a letter) */
            tl = sizeof v->title - 1;
            while (tl && ((unsigned char)nm[tl] & 0xC0) == 0x80) tl--;
        }
        memcpy(v->title, nm, tl);
        v->title[tl] = 0;
        char *dot = strrchr(v->title, '.');
        if (dot && dot != v->title) *dot = 0;
        for (char *c = v->title; *c; c++) if (*c == '_') *c = ' ';
        v->dur_s = secs_of(g[k].best.length);
        n++;
    }
    free(g);
    return n;
}

#define IA_CACHE_MAX 512
static struct { char id[96]; char url[IPTV_URL_MAX]; int dur; } *g_iac;
static int g_niac, g_iac_loaded;

static void iac_set(const char *id, const char *url, int dur)
{
    if (!g_iac && !(g_iac = calloc(IA_CACHE_MAX, sizeof *g_iac))) return;
    int k = 0;
    while (k < g_niac && strcmp(g_iac[k].id, id)) k++;
    if (k == g_niac) {
        if (g_niac < IA_CACHE_MAX) g_niac++;
        else { memmove(&g_iac[0], &g_iac[1], sizeof *g_iac * (IA_CACHE_MAX - 1)); k = IA_CACHE_MAX - 1; }
    }
    snprintf(g_iac[k].id, sizeof g_iac[k].id, "%s", id);
    snprintf(g_iac[k].url, sizeof g_iac[k].url, "%s", url);
    g_iac[k].dur = dur;
}

void ia_cache_load(const char *path)
{
    if (g_iac_loaded) return;
    g_iac_loaded = 1;
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[IPTV_URL_MAX + 160];
    int lines = 0;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *a = strchr(line, '|');
        if (!a) continue;
        *a++ = 0;
        char *b = strchr(a, '|');
        int dur = 0;
        if (b) { *b++ = 0; dur = atoi(b); }
        if (line[0] && !strncmp(a, "https://", 8)) iac_set(line, a, dur);
        lines++;
    }
    fclose(f);
    if (lines > g_niac + 64) {                               /* 1.2.1: only added to before: written again as it is
                                                              * kept (the newest IA_CACHE_MAX films, each once) */
        char tmp[300];
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *w = fopen(tmp, "w");
        if (!w) return;
        int ok = 1;
        for (int k = 0; k < g_niac; k++) ok &= fprintf(w, "%s|%s|%d\n", g_iac[k].id, g_iac[k].url, g_iac[k].dur) > 0;
        if (fclose(w) != 0 || !ok) { remove(tmp); return; }
        remove(path);                                        /* (a rename does not replace a file on the Vita) */
        if (rename(tmp, path) != 0) remove(tmp);
    }
}

const char *ia_cache_get(const char *id, int *dur_s)
{
    for (int k = 0; k < g_niac; k++)
        if (!strcmp(g_iac[k].id, id)) { if (dur_s) *dur_s = g_iac[k].dur; return g_iac[k].url; }
    return NULL;
}

void ia_cache_put(const char *path, const char *id, const char *url, int dur_s)
{
    iac_set(id, url, dur_s);
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%s|%s|%d\n", id, url, dur_s);
    fclose(f);
}

/* ================================================================ web pages */

void web_resolve(const char *base, const char *rel, char *out, size_t cap)
{
    if (!strncasecmp(rel, "http://", 7) || !strncasecmp(rel, "https://", 8)) { snprintf(out, cap, "%s", rel); return; }
    const char *sch = strstr(base, "://");
    if (!sch) { snprintf(out, cap, "%s", rel); return; }
    if (rel[0] == '/' && rel[1] == '/') {                    /* //host/path */
        snprintf(out, cap, "%.*s:%s", (int)(sch - base), base, rel);
        return;
    }
    const char *host = sch + 3, *path = host + strcspn(host, "/?#");
    if (rel[0] == '/') { snprintf(out, cap, "%.*s%s", (int)(path - base), base, rel); return; }
    /* relative to the folder of base */
    char dir[IPTV_URL_MAX * 2];
    size_t pl = strcspn(path, "?#");
    const char *last = NULL;
    for (const char *q = path; q < path + pl; q++) if (*q == '/') last = q;
    size_t dl = last ? (size_t)(last + 1 - base) : (size_t)(path - base);
    if (dl >= sizeof dir - 1) dl = sizeof dir - 2;
    memcpy(dir, base, dl);
    dir[dl] = 0;
    if (!last) { dir[dl++] = '/'; dir[dl] = 0; }
    while (!strncmp(rel, "./", 2)) rel += 2;
    while (!strncmp(rel, "../", 3)) {                        /* one folder up (not above the host) */
        rel += 3;
        size_t n = strlen(dir);
        size_t hostend = (size_t)(path - base);
        if (n > hostend + 1) {
            n--;                                             /* (the last '/') */
            while (n > hostend && dir[n - 1] != '/') n--;
            dir[n] = 0;
        }
    }
    snprintf(out, cap, "%s%s", dir, rel);
}

static const char *ci_find(const char *h, const char *end, const char *n)
{
    size_t nl = strlen(n);
    for (const char *p = h; p + nl <= end; p++) if (!strncasecmp(p, n, nl)) return p;
    return NULL;
}

/* an address with its escapes undone (\/ / & &amp;) */
static void unescape_url(const char *s, size_t n, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < cap; ) {
        if (s[i] == '\\' && i + 1 < n && s[i + 1] == '/') { out[o++] = '/'; i += 2; }
        else if (s[i] == '\\' && i + 5 < n && s[i + 1] == 'u') {
            unsigned v = 0;
            if (hex4(s + i + 2, s + n, &v) && v < 0x80) { out[o++] = (char)v; i += 6; }
            else out[o++] = s[i++];
        } else if (!strncmp(s + i, "&amp;", 5) && i + 5 <= n) { out[o++] = '&'; i += 5; }
        else out[o++] = s[i++];
    }
    out[o] = 0;
}

/* (1.5.1: WebM / Ogg are left out: VP8 / VP9 / Theora pictures, which the Vita cannot decode) */
static int video_kind(const char *url)
{
    size_t n = strcspn(url, "?#");
    static const struct { const char *e; int k; } EXT[] = { { ".m3u8", WV_HLS }, { ".mpd", WV_DASH }, { ".mp4", WV_FILE }, { ".m4v", WV_FILE },
                                                            { ".mkv", WV_FILE }, { ".mov", WV_FILE }, { ".ts", WV_FILE },
                                                            { ".webm", -1 }, { ".ogv", -1 }, { ".ogg", -1 } };
    for (size_t i = 0; i < sizeof EXT / sizeof EXT[0]; i++) {
        size_t l = strlen(EXT[i].e);
        if (n > l && !strncasecmp(url + n - l, EXT[i].e, l)) return EXT[i].k;
    }
    return 0;
}

static void add_video(WebScan *s, const char *base, const char *raw, size_t rl, int kind_hint, const char *title)
{
    char u[IPTV_URL_MAX * 2], abs[IPTV_URL_MAX * 2];
    unescape_url(raw, rl, u, sizeof u);
    trim(u);
    if (!u[0] || !strncasecmp(u, "data:", 5) || !strncasecmp(u, "blob:", 5) || !strncasecmp(u, "javascript:", 11)) return;
    web_resolve(base, u, abs, sizeof abs);
    if (strncasecmp(abs, "http://", 7) && strncasecmp(abs, "https://", 8)) return;
    if (strlen(abs) >= IPTV_URL_MAX) return;
    int k = video_kind(abs);
    size_t pl = strcspn(abs, "?#");
    if (pl > 4 && (!strncasecmp(abs + pl - 4, ".vtt", 4) || !strncasecmp(abs + pl - 4, ".srt", 4))) {   /* 1.2.10: subtitles (it was listed as a video) */
        if (s->nsubs >= WEB_MAX_SUBS || ci_str(abs, "thumb") || ci_str(abs, "sprite") || ci_str(abs, "storyboard") || ci_str(abs, "chapter")) return;
        for (int i = 0; i < s->nsubs; i++) if (!strcmp(s->subs[i], abs)) return;
        memcpy(s->subs[s->nsubs++], abs, strlen(abs) + 1);
        return;
    }
    if (k < 0) { s->skipped_formats++; return; }             /* (1.5.1: WebM / Ogg) */
    if (!k) k = kind_hint;
    if (!k) return;
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i].url, abs)) return;
    /* 1.2.1: archive.org keeps an H.264 copy beside a video it was given: "X.ia.mp4" beside "X.mp4" (or .mkv,
     * .avi...). One row for both: the copy (it plays on the Vita), with the first one's title */
    size_t al = strlen(abs);
    const char *dot = strrchr(abs, '.');
    if (al > 7 && !strcasecmp(abs + al - 7, ".ia.mp4")) {
        size_t stem = al - 6;                                /* "X." */
        for (int i = 0; i < s->n; i++)
            if (!strncmp(s->v[i].url, abs, stem) && !strchr(s->v[i].url + stem, '.') && !strchr(s->v[i].url + stem, '/')) {
                memcpy(s->v[i].url, abs, al + 1);
                return;
            }
    } else if (dot) {
        size_t stem = (size_t)(dot - abs) + 1;               /* "X." */
        for (int i = 0; i < s->n; i++) {
            size_t ul = strlen(s->v[i].url);
            if (ul == stem + 6 && !strncmp(s->v[i].url, abs, stem) && !strcasecmp(s->v[i].url + stem, "ia.mp4")) return;
        }
    }
    if (s->n >= WEB_MAX_VIDEOS) return;
    WebVideo *v = &s->v[s->n++];
    memcpy(v->url, abs, strlen(abs) + 1);                    /* (shorter than IPTV_URL_MAX: checked above) */
    v->kind = k;
    v->page = s->cur_page;
    snprintf(v->title, sizeof v->title, "%s", title ? title : "");
}

/* the value of attribute name in the tag [t, te) ("" when not there) */
static int tag_attr(const char *t, const char *te, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    out[0] = 0;
    for (const char *p = t; p + nl < te; p++) {
        if (strncasecmp(p, name, nl) || !(p == t || isspace((unsigned char)p[-1]))) continue;
        const char *q = p + nl;
        while (q < te && isspace((unsigned char)*q)) q++;
        if (q >= te || *q != '=') continue;
        q++;
        while (q < te && isspace((unsigned char)*q)) q++;
        char quote = (*q == '"' || *q == '\'') ? *q++ : 0;
        const char *e = q;
        while (e < te && (quote ? *e != quote : !isspace((unsigned char)*e) && *e != '>')) e++;
        size_t n = (size_t)(e - q);
        if (n >= cap) n = cap - 1;
        memcpy(out, q, n);
        out[n] = 0;
        return 1;
    }
    return 0;
}

static int url_char(char c)
{
    return c > ' ' && c != '"' && c != '\'' && c != '<' && c != '>' && c != '(' && c != ')' && c != ',' && c != '`' &&
           c != '{' && c != '}' && c != '[' && c != ']' && c != ';';
}

/* 1.2.4y: how deep a page is: 0 the page itself, 1 a frame in it, 2 a frame in that one */
static int host_in(const char *url, const char *site)         /* the address is of site, or of a host inside it */
{
    const char *h = strstr(url, "://");
    if (!h) return 0;
    h += 3;
    size_t n = strcspn(h, "/?#:"), m = strlen(site);
    return n >= m && !strncasecmp(h + n - m, site, m) && (n == m || h[n - m - 1] == '.');
}
static int frame_depth(const WebScan *s, int page)
{
    int d = 0;
    while (page > 0 && page <= s->nframes && d < WEB_MAX_FRAMES) { page = s->frame_from[page - 1]; d++; }
    return d;
}

/* 1.2.4y: an address given to a JavaScript player in the page: file: "...", "src": "...", sources: ["..."], "hls":
 * "...", videoUrl = "..." (JW Player, Video.js, Plyr, Clappr and the like set them up so). Only plainly written
 * whole addresses that look like a video or a playlist (an extension, or /hls/, manifest, playlist, .m3u8 in the
 * query): nothing hidden or put together by the script is worked out (encoded, packed or protected players are
 * left alone: their reason goes to webcheck.txt). */
void web_add_frame(WebScan *s, const char *full)
{
    /* 1.2.10: nothing to find in these: players the app does not play, comments, "like" buttons, statistics */
    static const char *const YT[] = { "youtube.com", "youtube-nocookie.com", "youtu.be" };
    static const char *const NO[] = { "facebook.com", "twitter.com", "x.com", "disqus.com", "instagram.com", "googletagmanager.com", "doubleclick.net", "google.com", "gstatic.com", "googlesyndication.com" };
    for (size_t i = 0; i < sizeof YT / sizeof YT[0]; i++) if (host_in(full, YT[i])) { s->youtube++; return; }
    for (size_t i = 0; i < sizeof NO / sizeof NO[0]; i++) if (host_in(full, NO[i])) return;
    for (int i = 0; i < s->nframes; i++) if (!strcmp(s->frames[i], full)) return;
    if (s->nframes >= WEB_MAX_FRAMES || strlen(full) >= IPTV_URL_MAX || frame_depth(s, s->cur_page) >= (s->max_depth > 0 ? s->max_depth : 1)) return;
    s->frame_from[s->nframes] = s->cur_page;
    memcpy(s->frames[s->nframes++], full, strlen(full) + 1);
}

void web_add_video(WebScan *s, const char *url, int kind) { add_video(s, url, url, strlen(url), kind, NULL); }

static void scan_player_keys(WebScan *s, const char *html, const char *end, const char *base)
{
    static const char *const KEYS[] = { "file", "src", "source", "sources", "hls", "hlsurl", "hls_url", "videourl", "video_url",
                                        "streamurl", "stream_url", "stream", "manifest", "manifesturl", "playlist", "contenturl", "mp4" };
    for (const char *p = html; p < end; p++) {
        if (!isalpha((unsigned char)*p) || (p > html && (isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '-'))) continue;
        size_t kl = 0;
        while (p + kl < end && (isalnum((unsigned char)p[kl]) || p[kl] == '_') && kl < 16) kl++;
        int key = -1;
        for (size_t i = 0; i < sizeof KEYS / sizeof KEYS[0] && key < 0; i++)
            if (strlen(KEYS[i]) == kl && !strncasecmp(p, KEYS[i], kl)) key = (int)i;
        if (key < 0) { p += kl ? kl - 1 : 0; continue; }
        const char *q = p + kl;
        if (q < end && (*q == '"' || *q == '\'')) q++;      /* "file": / 'file': */
        while (q < end && (*q == ' ' || *q == '\t')) q++;
        if (q >= end || (*q != ':' && *q != '=')) { p += kl - 1; continue; }
        q++;
        while (q < end && (*q == ' ' || *q == '\t' || *q == '[' || *q == '\n' || *q == '\r')) q++;
        if (q >= end || (*q != '"' && *q != '\'')) { p += kl - 1; continue; }
        char quote = *q++;
        const char *ve = q;
        while (ve < end && *ve != quote && *ve != '\n' && ve - q < IPTV_URL_MAX * 2 - 1) ve++;
        if (ve >= end || *ve != quote) { p += kl - 1; continue; }
        size_t vl = (size_t)(ve - q);
        if (vl >= 8 && (!strncasecmp(q, "http", 4) || (q[0] == '/' && q[1] == '/') || !strncasecmp(q, "https:\\/\\/", 10) ||
                        !strncasecmp(q, "http:\\/\\/", 9))) {
            char u[IPTV_URL_MAX * 2];
            memcpy(u, q, vl);
            u[vl] = 0;
            int hint = 0;
            if (ci_str(u, ".m3u8") || ci_str(u, "/hls/") || ci_str(u, "manifest") || ci_str(u, "playlist") || key == 4 || key == 5 || key == 6) hint = WV_HLS;
            else if (ci_str(u, ".mp4") || key == 16) hint = WV_FILE;
            if (ci_str(u, ".jpg") || ci_str(u, ".jpeg") || ci_str(u, ".png") || ci_str(u, ".gif") || ci_str(u, ".webp") || ci_str(u, ".vtt") ||
                ci_str(u, ".srt") || ci_str(u, ".js") || ci_str(u, ".css") || ci_str(u, ".html") || ci_str(u, ".php")) hint = 0;
            if (hint) add_video(s, base, u, vl, hint, NULL);
        }
        p = ve;
    }
}

void web_scan(const char *html, size_t len, const char *base, WebScan *s)
{
    const char *end = html + len;
    char a[IPTV_URL_MAX * 2], b[IPTV_URL_MAX];
    /* tags */
    for (const char *p = html; p < end; p++) {
        if (*p != '<') continue;
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te) break;
        const char *t = p + 1;
        size_t tl = 0;
        while (t + tl < te && (isalnum((unsigned char)t[tl]) || t[tl] == ':')) tl++;
        if (tl == 5 && !strncasecmp(t, "video", 5)) {
            if (tag_attr(t, te, "src", a, sizeof a)) add_video(s, base, a, strlen(a), WV_FILE, NULL);
            if (!s->poster[0] && tag_attr(t, te, "poster", a, sizeof a)) web_resolve(base, a, s->poster, sizeof s->poster);
        } else if (tl == 6 && !strncasecmp(t, "source", 6)) {
            tag_attr(t, te, "type", b, sizeof b);
            int hint = ci_str(b, "mpegurl") ? WV_HLS : ci_str(b, "dash") ? WV_DASH : ci_str(b, "video/") ? WV_FILE : 0;
            if (ci_str(b, "webm") || ci_str(b, "ogg")) { s->skipped_formats++; hint = -1; }   /* 1.5.1 */
            if (hint >= 0 && tag_attr(t, te, "src", a, sizeof a)) add_video(s, base, a, strlen(a), hint, NULL);
        } else if (tl == 1 && (t[0] == 'a' || t[0] == 'A')) {   /* 1.5.1: a link to a video file (a folder's list of files) */
            int vk = tag_attr(t, te, "href", a, sizeof a) ? video_kind(a) : 0;
            if (vk < 0) s->skipped_formats++;
            if (vk > 0) {
                char nm[IPTV_NAME_MAX];                      /* its name: the file's, %XX undone, without the extension */
                const char *f = a + strcspn(a, "?#");
                const char *slash = a;
                for (const char *q = a; q < f; q++) if (*q == '/') slash = q + 1;
                url_decode(slash, (size_t)(f - slash), nm, sizeof nm);
                char *dot = strrchr(nm, '.');
                if (dot && dot != nm) *dot = 0;
                size_t nl = strlen(nm);                      /* 1.2.1: archive.org's copy "X.ia.mp4": "X" */
                if (nl > 3 && !strcasecmp(nm + nl - 3, ".ia")) nm[nl - 3] = 0;
                add_video(s, base, a, strlen(a), 0, nm);
            }
        } else if ((tl == 6 && !strncasecmp(t, "iframe", 6)) || (tl == 5 && !strncasecmp(t, "embed", 5))) {
            if (tag_attr(t, te, "src", a, sizeof a) && a[0] && s->nframes < WEB_MAX_FRAMES && strncasecmp(a, "about:", 6)) {
                char full[IPTV_URL_MAX * 2];
                web_resolve(base, a, full, sizeof full);
                if (video_kind(full)) add_video(s, base, full, strlen(full), 0, NULL);
                else web_add_frame(s, full);
            }
        } else if (tl == 4 && !strncasecmp(t, "meta", 4)) {
            char key[48];
            if (!tag_attr(t, te, "property", key, sizeof key)) tag_attr(t, te, "name", key, sizeof key);
            if (key[0] && tag_attr(t, te, "content", a, sizeof a)) {
                if (!strcasecmp(key, "og:video") || !strcasecmp(key, "og:video:url") || !strcasecmp(key, "og:video:secure_url") ||
                    !strcasecmp(key, "twitter:player:stream") || !strcasecmp(key, "twitter:player")) {
                    char full[IPTV_URL_MAX * 2], u[IPTV_URL_MAX * 2];
                    unescape_url(a, strlen(a), u, sizeof u);
                    web_resolve(base, u, full, sizeof full);
                    if (video_kind(full)) add_video(s, base, a, strlen(a), 0, NULL);
                    else if (!strncasecmp(full, "http", 4)) web_add_frame(s, full);   /* 1.2.8: the site's player page (PeerTube and others) */
                }
                else if (!strcasecmp(key, "og:image") && !s->poster[0]) web_resolve(base, a, s->poster, sizeof s->poster);
                else if (!strcasecmp(key, "og:title")) { html_text(a); snprintf(s->title, sizeof s->title, "%.*s", (int)sizeof s->title - 1, a); }
                else if ((!strcasecmp(key, "og:description") || (!strcasecmp(key, "description") && !s->plot[0]))) {
                    html_text(a);
                    snprintf(s->plot, sizeof s->plot, "%.*s", (int)sizeof s->plot - 1, a);
                }
            }
        } else if (tl == 5 && !strncasecmp(t, "title", 5) && !s->title[0]) {
            const char *ce = ci_find(te, end, "</title");
            if (ce) {
                size_t n = (size_t)(ce - te - 1);
                if (n >= sizeof s->title) n = sizeof s->title - 1;
                memcpy(s->title, te + 1, n);
                s->title[n] = 0;
                html_text(s->title);
            }
        } else if (tl == 6 && !strncasecmp(t, "script", 6)) {
            s->scripts++;
            if (tag_attr(t, te, "src", a, sizeof a)) {
                static const char *const PLAYERS[] = { "jwplayer", "video.js", "videojs", "hls.js", "hls.min.js", "shaka", "dash.js", "dash.all",
                                                       "plyr", "flowplayer", "clappr", "bitmovin", "theoplayer", "player.js", "playerjs" };
                for (size_t i = 0; i < sizeof PLAYERS / sizeof PLAYERS[0]; i++) if (ci_str(a, PLAYERS[i])) s->js_player = 1;
            }
        }
        p = te;
    }
    /* the video data for search engines (JSON-LD) and other data in the page: "contentUrl": "..." */
    for (const char *p = html; (p = ci_find(p, end, "\"contentUrl\"")); ) {
        const char *v = js_ws(p + 12, end);
        if (v < end && *v == ':') {
            v = js_ws(v + 1, end);
            if (v < end && *v == '"') {
                char u[IPTV_URL_MAX * 2];
                const char *q = js_str(v, end, u, sizeof u);
                if (q) add_video(s, base, u, strlen(u), WV_FILE, NULL);
            }
        }
        p += 12;
    }
    /* any address of a video file / playlist written anywhere (scripts, data: __NEXT_DATA__ ...) */
    static const char *const EXTS[] = { ".m3u8", ".mpd", ".mp4", ".m4v", ".webm", ".mkv" };
    for (size_t e = 0; e < sizeof EXTS / sizeof EXTS[0]; e++) {
        size_t el = strlen(EXTS[e]);
        for (const char *p = html; (p = ci_find(p, end, EXTS[e])); p += el) {
            const char *after = p + el;
            if (after < end && (isalnum((unsigned char)*after) || *after == '_')) continue;   /* (".mp4box", ".mpdx") */
            const char *st = p;
            while (st > html && (url_char(st[-1]) || st[-1] == '\\')) st--;
            const char *en = after;
            for (;;) {
                if (en + 5 <= end && !strncmp(en, "&amp;", 5)) { en += 5; continue; }   /* (an & written for HTML) */
                if (en < end && url_char(*en) && !(*en == '\\' && en + 1 < end && en[1] != '/' && en[1] != 'u')) { en++; continue; }
                break;
            }
            size_t n = (size_t)(en - st);
            if (n < 8 || n >= IPTV_URL_MAX * 2) continue;
            /* only whole addresses ("http...", "//host...") or from the site's root ("/path..."): not names in text */
            const char *h = st;
            if (!strncasecmp(h, "http:", 5) || !strncasecmp(h, "https:", 6) || (h[0] == '/' && h[1] == '/') ||
                (h[0] == '\\' && h[1] == '/' && h[2] == '\\' && h[3] == '/'))
                add_video(s, base, st, n, 0, NULL);
            else if (h[0] == '/' || (h[0] == '\\' && h[1] == '/'))
                add_video(s, base, st, n, 0, NULL);
            else {                                           /* (key="...http..." without a quote before: find http in it) */
                const char *hh = NULL;
                for (const char *q = st; q + 6 < en; q++) if (!strncasecmp(q, "http:", 5) || !strncasecmp(q, "https:", 6)) { hh = q; break; }
                if (hh) add_video(s, base, hh, (size_t)(en - hh), 0, NULL);
            }
        }
    }
    scan_player_keys(s, html, end, base);                    /* 1.2.4y */
    static const char *const DRM[] = { "widevine", "playready", "fairplay", "licenseurl", "license_url", "drmconfig", "\"drm\"" };
    for (size_t i = 0; i < sizeof DRM / sizeof DRM[0]; i++) if (ci_find(html, end, DRM[i])) s->drm = 1;
    if (ci_find(html, end, "jwplayer(") || ci_find(html, end, "videojs(") || ci_find(html, end, "new Hls(") ||
        ci_find(html, end, "new Plyr") || ci_find(html, end, "shaka.Player") || ci_find(html, end, "new Clappr")) s->js_player = 1;
}

/* ---- 1.2.8: the pages a page leads to, and its search ---- */
static size_t host_part(const char *url, const char **h)     /* without "www." */
{
    const char *p = strstr(url, "://");
    if (!p) { *h = url; return 0; }
    p += 3;
    size_t n = strcspn(p, "/?#");
    for (size_t i = n; i > 0; i--) if (p[i - 1] == '@') { p += i; n -= i; break; }
    if (n > 4 && !strncasecmp(p, "www.", 4)) { p += 4; n -= 4; }
    *h = p;
    return n;
}
static int same_site(const char *a, const char *b)           /* the same host, or one inside the other */
{
    const char *x, *y;
    size_t n = host_part(a, &x), m = host_part(b, &y);
    if (!n || !m) return 0;
    if (n < m) { const char *t = x; size_t k = n; x = y; n = m; y = t; m = k; }
    return !strncasecmp(x + n - m, y, m) && (n == m || x[n - m - 1] == '.');
}
void web_home(const char *url, char *out, size_t cap)
{
    const char *p = strstr(url, "://");
    size_t n = p ? (size_t)(p + 3 - url) + strcspn(p + 3, "/?#") : strlen(url);
    snprintf(out, cap, "%.*s/", (int)n, url);
}

int web_same_page(const char *a, const char *b)
{
    size_t n = strcspn(a, "#"), m = strcspn(b, "#");
    if (n && a[n - 1] == '/') n--;
    if (m && b[m - 1] == '/') m--;
    return n == m && !strncmp(a, b, n);
}
int web_item_page(const char *html, size_t len)
{
    const char *end = html + len;
    char a[64];
    if (ci_find(html, end, "\"VideoObject\"")) return 1;
    for (const char *p = html; (p = ci_find(p, end, "og:type")); p += 7) {
        const char *s = p, *te = memchr(p, '>', (size_t)(end - p));
        while (s > html && *s != '<') s--;
        if (te && !strncasecmp(s, "<meta", 5) && tag_attr(s + 1, te, "content", a, sizeof a) && !strncasecmp(a, "video", 5)) return 1;
    }
    return 0;
}

/* 1.2.10: the link that says "search": its address ends with that word (/search, /tr/ara/), without a question */
int web_search_page(const char *html, size_t len, const char *base, char *out, size_t cap)
{
    static const char *const W[] = { "search", "ara", "arama", "recherche", "rechercher", "buscar", "busca", "busqueda", "suche", "cerca", "pesquisa", "zoeken", "szukaj" };
    const char *end = html + len;
    char a[IPTV_URL_MAX * 2], u[IPTV_URL_MAX * 2], full[IPTV_URL_MAX * 2];
    for (const char *p = html; (p = ci_find(p, end, "<a")); p += 2) {
        const char *te = p + 2 < end && isspace((unsigned char)p[2]) ? memchr(p, '>', (size_t)(end - p)) : NULL;
        if (!te || !tag_attr(p + 1, te, "href", a, sizeof a) || !a[0] || a[0] == '#') continue;
        unescape_url(a, strlen(a), u, sizeof u);
        web_resolve(base, u, full, sizeof full);
        if (strncasecmp(full, "http", 4) || strlen(full) >= cap || !same_site(full, base)) continue;
        size_t n = strcspn(full, "?#");
        if (full[n] == '?') continue;
        full[n] = 0;
        while (n && full[n - 1] == '/') n--;
        size_t s = n;
        while (s && full[s - 1] != '/') s--;
        if (n - s > 5 && !strncasecmp(full + n - 5, ".html", 5)) n -= 5;
        else if (n - s > 4 && !strncasecmp(full + n - 4, ".php", 4)) n -= 4;
        for (size_t i = 0; i < sizeof W / sizeof W[0]; i++)
            if (strlen(W[i]) == n - s && !strncasecmp(full + s, W[i], n - s)) { memcpy(out, full, strlen(full) + 1); return 1; }
    }
    return 0;
}
/* a page of the site's own business, or a file: not a card */
static int not_content(const char *url)
{
    static const char *const SEG[] = { "login", "signin", "sign-in", "log-in", "logout", "register", "signup", "sign-up", "account", "my-account", "cart",
        "privacy", "privacy-policy", "terms", "terms-of-service", "tos", "contact", "contact-us", "about", "about-us", "dmca", "cookies", "cookie-policy",
        "rss", "feed", "wp-login.php", "wp-admin", "help", "faq", "donate", "giris", "giris-yap", "kayit", "kayit-ol", "uye-ol", "uyelik", "iletisim",
        "hakkimizda", "gizlilik", "gizlilik-politikasi", "kullanim-kosullari", "settings", "preferences", "embed", "share", "sharer", "lost-password" };
    static const char *const EXT[] = { ".jpg", ".jpeg", ".png", ".gif", ".webp", ".svg", ".css", ".js", ".zip", ".rar", ".pdf", ".apk", ".xml", ".torrent", ".srt", ".vtt", ".exe" };
    const char *h;
    size_t n = host_part(url, &h);
    const char *p = h + n;
    size_t pl = strcspn(p, "?#");
    if (pl <= 1 && !strchr(p, '?')) return 1;                /* (the home page) */
    for (size_t i = 0; i < sizeof EXT / sizeof EXT[0]; i++) { size_t l = strlen(EXT[i]); if (pl > l && !strncasecmp(p + pl - l, EXT[i], l)) return 1; }
    for (const char *q = p; q < p + pl; ) {
        if (*q == '/') { q++; continue; }
        size_t l = 0;
        while (q + l < p + pl && q[l] != '/') l++;
        for (size_t i = 0; i < sizeof SEG / sizeof SEG[0]; i++) if (strlen(SEG[i]) == l && !strncasecmp(q, SEG[i], l)) return 1;
        q += l;
    }
    return 0;
}

int web_card_episode(const char *title)
{
    char f[IPTV_NAME_MAX * 2];
    iptv_fold(title, f, sizeof f);
    static const char *const W[] = { "bolum", "episode", "sezon", "season", "folge", "capitulo", "epizod" };
    int digit = 0;
    for (const char *q = f; *q; q++) {
        if (isdigit((unsigned char)*q)) digit = 1;
        if (*q == 's' && (q == f || !isalnum((unsigned char)q[-1])) && isdigit((unsigned char)q[1])) {   /* s01e02 */
            const char *r = q + 1;
            while (isdigit((unsigned char)*r)) r++;
            while (*r == ' ' || *r == '.') r++;
            if (*r == 'e' && isdigit((unsigned char)r[1])) return 1;
        }
    }
    for (size_t i = 0; digit && i < sizeof W / sizeof W[0]; i++) if (strstr(f, W[i])) return 1;
    return 0;
}

int web_card_match(const char *title, const char *words)
{
    char f[IPTV_NAME_MAX * 2], w[192];
    iptv_fold(title, f, sizeof f);
    iptv_fold(words, w, sizeof w);
    int n = 0;
    for (char *t = strtok(w, " "); t; t = strtok(NULL, " ")) if (strstr(f, t)) n++;
    return n;
}

/* the picture named in a tag: lazy ones first (their src is a stand-in) */
static int tag_image(const char *t, const char *te, const char *base, char *out, size_t cap)
{
    static const char *const A[] = { "data-src", "data-lazy-src", "data-original", "data-lazy", "data-srcset", "data-bg", "srcset", "src" };
    char a[IPTV_URL_MAX * 2], u[IPTV_URL_MAX * 2], full[IPTV_URL_MAX * 2];
    for (size_t i = 0; i < sizeof A / sizeof A[0]; i++) {
        if (!tag_attr(t, te, A[i], a, sizeof a)) continue;
        trim(a);
        if (strstr(A[i], "srcset")) a[strcspn(a, " ,")] = 0;
        if (!a[0] || !strncasecmp(a, "data:", 5) || !strncasecmp(a, "blob:", 5) || ci_str(a, ".svg") || ci_str(a, "placeholder") || ci_str(a, "spacer") || ci_str(a, "blank.gif")) continue;
        unescape_url(a, strlen(a), u, sizeof u);
        const char *nx = strstr(u, "/_next/image?url=");     /* (Next.js: the picture itself, not its converter) */
        if (nx) { nx += 17; url_decode(nx, strcspn(nx, "&"), a, sizeof a); snprintf(u, sizeof u, "%s", a); }
        web_resolve(base, u, full, sizeof full);
        if (strncasecmp(full, "http", 4) || strlen(full) >= cap) continue;
        memcpy(out, full, strlen(full) + 1);
        return 1;
    }
    if (tag_attr(t, te, "style", a, sizeof a)) {             /* style="background-image: url(...)" */
        const char *q = ci_str(a, "url(");
        if (q) {
            q += 4;
            while (*q == ' ' || *q == '"' || *q == '\'' || *q == '&') { if (*q == '&') { const char *z = strchr(q, ';'); if (!z) break; q = z + 1; } else q++; }
            size_t n = strcspn(q, ")\"'&");
            char v[IPTV_URL_MAX * 2];
            if (n >= sizeof v) n = sizeof v - 1;
            memcpy(v, q, n);
            v[n] = 0;
            web_resolve(base, v, full, sizeof full);
            if (n > 4 && !strncasecmp(full, "http", 4) && strlen(full) < cap && !ci_str(full, ".svg")) { memcpy(out, full, strlen(full) + 1); return 1; }
        }
    }
    return 0;
}

static void set_title(WebCard *c, const char *t, int q)      /* a surer title over a weaker one */
{
    char b[IPTV_NAME_MAX * 4];
    snprintf(b, sizeof b, "%s", t);
    html_text(b);
    trim(b);
    size_t n = strlen(b);
    int letters = 0;
    for (size_t i = 0; i < n; i++) letters += isalnum((unsigned char)b[i]) || (unsigned char)b[i] >= 0x80;
    if (!letters || q <= c->q) return;
    if (n >= sizeof c->title) { n = sizeof c->title - 1; while (n && ((unsigned char)b[n] & 0xC0) == 0x80) n--; b[n] = 0; }
    memcpy(c->title, b, n + 1);
    c->q = (unsigned char)q;
}

static const char *skip_element(const char *te, const char *end, const char *name)   /* behind </name> */
{
    char c[16];
    snprintf(c, sizeof c, "</%s", name);
    const char *e = ci_find(te, end, c);
    if (!e) return end;
    e = memchr(e, '>', (size_t)(end - e));
    return e ? e + 1 : end;
}

static int page_link(const char *t)                          /* "2", "Next", "»": the way to the other pages */
{
    static const char *const W[] = { "next", "previous", "prev", "older posts", "newer posts", "first", "last", "sonraki", "onceki", "ileri", "geri", "sonraki sayfa", "onceki sayfa",
                                     "read more", "more", "devami", "devamini oku", "next page", "previous page", "home", "anasayfa", "ana sayfa", "parent directory", "see all", "view all", "tumu" };
    char f[IPTV_NAME_MAX * 2];
    iptv_fold(t, f, sizeof f);
    size_t n = strlen(f), a = 0, digits = 1, words = 0;
    for (size_t i = 0; i < n; i++) if (isalnum((unsigned char)f[i])) { words++; if (!isdigit((unsigned char)f[i])) digits = 0; }
    if (!words) return 1;
    if (digits && n < 5) return 1;
    while (a < n && !isalnum((unsigned char)f[a])) a++;
    while (n > a && !isalnum((unsigned char)f[n - 1])) n--;
    for (size_t i = 0; i < sizeof W / sizeof W[0]; i++) if (strlen(W[i]) == n - a && !strncmp(W[i], f + a, n - a)) return 1;
    return 0;
}

int web_cards(const char *html, size_t len, const char *base, WebCard *out, int max)
{
    const char *end = html + len;
    int n = 0, cur = -1, in_a = 0, any_a = 0, menu = 0, head = 0, last = -1;
    int hq = 0;                                              /* inside a heading (or a "title" class) */
    char a[IPTV_URL_MAX * 2], u[IPTV_URL_MAX * 2], full[IPTV_URL_MAX * 2];
    char text[IPTV_NAME_MAX * 4], htext[IPTV_NAME_MAX * 4], pimg[IPTV_URL_MAX] = "";
    size_t tn = 0, hn = 0;
    const char *pimg_at = NULL;
    text[0] = htext[0] = 0;
    for (const char *p = html; p < end; ) {
        if (*p != '<') {                                     /* text */
            const char *e = memchr(p, '<', (size_t)(end - p));
            if (!e) e = end;
            if (in_a || hq) {
                for (const char *q = p; q < e; q++) {
                    char c = isspace((unsigned char)*q) ? ' ' : *q;
                    if (in_a && tn + 2 < sizeof text && !(c == ' ' && (!tn || text[tn - 1] == ' '))) { text[tn++] = c; text[tn] = 0; }
                    if (hq && hn + 2 < sizeof htext && !(c == ' ' && (!hn || htext[hn - 1] == ' '))) { htext[hn++] = c; htext[hn] = 0; }
                }
            }
            p = e;
            continue;
        }
        if (end - p > 4 && !strncmp(p, "<!--", 4)) { const char *e = ci_find(p + 4, end, "-->"); p = e ? e + 3 : end; continue; }
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te) break;
        int closing = p + 1 < te && p[1] == '/';
        const char *t = p + 1 + closing;
        size_t tl = 0;
        while (t + tl < te && (isalnum((unsigned char)t[tl]) || t[tl] == '-')) tl++;
        char tag[16];
        snprintf(tag, sizeof tag, "%.*s", (int)(tl < 15 ? tl : 15), t);
        for (char *q = tag; *q; q++) *q = (char)tolower((unsigned char)*q);
        p = te + 1;
        if (in_a && tn && text[tn - 1] != ' ' && tn + 2 < sizeof text && strcmp(tag, "b") && strcmp(tag, "em") && strcmp(tag, "strong") && strcmp(tag, "i")) { text[tn++] = ' '; text[tn] = 0; }
        if (!closing && (!strcmp(tag, "script") || !strcmp(tag, "style") || !strcmp(tag, "svg") || !strcmp(tag, "textarea") || !strcmp(tag, "noscript") || !strcmp(tag, "select"))) {
            if (te > t && te[-1] != '/') p = skip_element(te, end, tag);
            continue;
        }
        if (!strcmp(tag, "nav") || !strcmp(tag, "footer")) { menu += closing ? (menu > 0 ? -1 : 0) : 1; continue; }
        if (!strcmp(tag, "header")) { head = !closing; continue; }
        int heading = tl == 2 && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6';
        if (heading || !strcmp(tag, "figcaption")) {
            if (!closing) { hq = 1; hn = 0; htext[0] = 0; }
            else if (hq) {
                hq = 0;
                int k = cur >= 0 ? cur : last;
                /* (a heading behind a picture's link is its title) */
                if (k >= 0 && (cur >= 0 || (out[k].q < 3 && p - html - out[k].pos < 1500 && out[k].img[0]))) set_title(&out[k], htext, 3);
            }
            continue;
        }
        if (!strcmp(tag, "a")) {
            if (cur >= 0) { set_title(&out[cur], text, 1); out[cur].pos = (int)(p - html); last = cur; }
            in_a = 0;
            cur = -1;
            any_a = !closing;
            if (closing) continue;
            tn = 0;
            text[0] = 0;
            if (!tag_attr(t, te, "href", a, sizeof a)) continue;
            trim(a);
            unescape_url(a, strlen(a), u, sizeof u);
            if (!u[0] || u[0] == '#' || !strncasecmp(u, "javascript:", 11) || !strncasecmp(u, "mailto:", 7) || !strncasecmp(u, "tel:", 4) || !strncasecmp(u, "data:", 5)) continue;
            web_resolve(base, u, full, sizeof full);
            full[strcspn(full, "#")] = 0;
            if (strncasecmp(full, "http", 4) || strlen(full) >= IPTV_URL_MAX || !same_site(full, base) || !strcmp(full, base) || not_content(full) || video_kind(full)) continue;
            int k = 0;
            while (k < n && strcmp(out[k].url, full)) k++;
            if (k == n) {
                if (n >= max) continue;
                memset(&out[n], 0, sizeof out[n]);
                memcpy(out[n].url, full, strlen(full) + 1);
                out[n].menu = menu > 0 || head;
                n++;
            } else if (!(menu > 0 || head)) out[k].menu = 0;
            cur = k;
            in_a = 1;
            if (tag_attr(t, te, "title", a, sizeof a) && a[0]) set_title(&out[k], a, 3);
            else if (tag_attr(t, te, "aria-label", a, sizeof a) && a[0]) set_title(&out[k], a, 2);
            if (!out[k].img[0]) tag_image(t, te, base, out[k].img, sizeof out[k].img);
            if (!out[k].img[0] && pimg[0] && p - pimg_at < 1500 && !menu && !head) { memcpy(out[k].img, pimg, sizeof pimg); }   /* (its picture stands before the link) */
            pimg[0] = 0;
            continue;
        }
        if (closing) continue;
        int isimg = !strcmp(tag, "img") || !strcmp(tag, "amp-img");
        if (isimg || !strcmp(tag, "source") || ci_find(t, te, "background")) {
            char im[IPTV_URL_MAX];
            if (tag_image(t, te, base, im, sizeof im)) {
                if (cur >= 0) { if (!out[cur].img[0]) memcpy(out[cur].img, im, sizeof im); }
                else if (!any_a) { memcpy(pimg, im, sizeof im); pimg_at = p; }   /* (not another site's link's) */
            }
            if (isimg && cur >= 0 && tag_attr(t, te, "alt", a, sizeof a) && a[0]) set_title(&out[cur], a, 2);
        }
    }
    int pics = 0, o = 0;
    for (int i = 0; i < n; i++) pics += out[i].img[0] && !out[i].menu && out[i].q;
    for (int i = 0; i < n; i++) {
        if (!out[i].q || out[i].menu) continue;
        if (!out[i].img[0] && page_link(out[i].title)) continue;
        if (pics >= 3 && !out[i].img[0] && !web_card_episode(out[i].title)) continue;
        if (o != i) out[o] = out[i];
        o++;
    }
    return o;
}

int web_next_page(const char *html, size_t len, const char *base, char *out, size_t cap)
{
    const char *end = html + len;
    char a[IPTV_URL_MAX * 2], u[IPTV_URL_MAX * 2], full[IPTV_URL_MAX * 2], c[128];
    for (const char *p = html; p < end && (p = memchr(p, '<', (size_t)(end - p))); p++) {
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te) break;
        int link = te - p > 5 && !strncasecmp(p + 1, "link", 4) && isspace((unsigned char)p[5]);
        if (!link && !(te - p > 2 && (p[1] == 'a' || p[1] == 'A') && isspace((unsigned char)p[2]))) continue;
        int next = tag_attr(p + 1, te, "rel", c, sizeof c) && !strcasecmp(c, "next");
        if (!next && !link && tag_attr(p + 1, te, "class", c, sizeof c)) {
            const char *q = ci_str(c, "next");
            next = q && (q == c || q[-1] == ' ' || q[-1] == '-') && (!q[4] || q[4] == ' ' || q[4] == '-') && !ci_str(c, "slid") && !ci_str(c, "swiper") && !ci_str(c, "carousel");
        }
        if (!next || !tag_attr(p + 1, te, "href", a, sizeof a) || !a[0] || a[0] == '#' || !strncasecmp(a, "javascript:", 11)) continue;
        unescape_url(a, strlen(a), u, sizeof u);
        web_resolve(base, u, full, sizeof full);
        if (strncasecmp(full, "http", 4) || !same_site(full, base) || strlen(full) >= cap || !strcmp(full, base)) continue;
        memcpy(out, full, strlen(full) + 1);
        return 1;
    }
    return 0;
}

/* "...{search_term_string}..." -> "...%s..."; other {...} parts go */
static int braces(const char *in, const char *base, char *out, size_t cap)
{
    char u[IPTV_URL_MAX * 2], b[IPTV_URL_MAX * 2];
    unescape_url(in, strlen(in), u, sizeof u);
    size_t o = 0;
    int got = 0;
    for (const char *p = u; *p && o + 3 < sizeof b; ) {
        const char *e = *p == '{' ? strchr(p, '}') : NULL;
        if (!e) { b[o++] = *p++; continue; }
        int opt = e > p && e[-1] == '?';
        if (!got && !opt) { b[o++] = '%'; b[o++] = 's'; got = 1; }
        p = e + 1;
    }
    b[o] = 0;
    char full[IPTV_URL_MAX * 2];
    web_resolve(base, b, full, sizeof full);
    if (!got || strncasecmp(full, "http", 4) || strlen(full) >= cap) return 0;
    memcpy(out, full, strlen(full) + 1);
    return 1;
}

int web_search_template(const char *html, size_t len, const char *base, char *out, size_t cap)
{
    const char *end = html + len;
    char a[IPTV_URL_MAX * 2], b[256];
    /* the page's data for search engines */
    for (const char *p = html; (p = ci_find(p, end, "SearchAction")); p += 12) {
        const char *from = p - html > 700 ? p - 700 : html, *to = end - p > 1200 ? p + 1200 : end;
        for (const char *q = from; (q = memchr(q, '{', (size_t)(to - q))); q++) {
            const char *e = memchr(q, '}', (size_t)(to - q));
            if (!e || e - q > 40 || e - q < 2) continue;
            int word = 1;
            for (const char *z = q + 1; z < e; z++) if (!isalnum((unsigned char)*z) && *z != '_' && *z != '-') word = 0;
            if (!word) continue;
            const char *s = q, *f = e;
            while (s > from && s[-1] != '"') s--;
            while (f < to && *f != '"') f++;
            if (s == from || f >= to || f - s >= (int)sizeof a) continue;
            memcpy(a, s, (size_t)(f - s));
            a[f - s] = 0;
            if ((ci_str(a, "http") == a || a[0] == '/') && braces(a, base, out, cap) && same_site(out, base)) return 1;
        }
    }
    /* its search form */
    int best = 0;
    for (const char *p = html; (p = ci_find(p, end, "<form")); p += 5) {
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te) break;
        const char *fe = ci_find(te, end, "</form");
        if (!fe) fe = end - te > 6000 ? te + 6000 : end;
        if (tag_attr(p + 1, te, "method", b, sizeof b) && !strcasecmp(b, "post")) continue;
        int score = 0;
        if (tag_attr(p + 1, te, "role", b, sizeof b) && !strcasecmp(b, "search")) score += 2;
        if ((tag_attr(p + 1, te, "class", b, sizeof b) || tag_attr(p + 1, te, "id", b, sizeof b)) && ci_str(b, "search")) score++;
        char act[IPTV_URL_MAX * 2], field[96] = "", rest[IPTV_URL_MAX] = "";
        tag_attr(p + 1, te, "action", act, sizeof act);
        if (ci_str(act, "search") || ci_str(act, "/ara") || ci_str(act, "arama")) score++;
        int fs = 0;
        for (const char *q = te; q < fe && (q = ci_find(q, fe, "<input")); q += 6) {
            const char *ie = memchr(q, '>', (size_t)(fe - q));
            char type[24], name[96], val[256];
            if (!ie) break;
            if (!tag_attr(q + 1, ie, "name", name, sizeof name) || !name[0]) continue;
            if (!tag_attr(q + 1, ie, "type", type, sizeof type)) snprintf(type, sizeof type, "text");
            if (!strcasecmp(type, "hidden")) {
                char en[300], ev[800];
                tag_attr(q + 1, ie, "value", val, sizeof val);
                html_text(val);
                if (url_encode(en, sizeof en, name) == 0 && url_encode(ev, sizeof ev, val) == 0) {
                    size_t l = strlen(rest);
                    if (l + strlen(en) + strlen(ev) + 3 < sizeof rest) snprintf(rest + l, sizeof rest - l, "&%s=%s", en, ev);
                }
                continue;
            }
            if (strcasecmp(type, "text") && strcasecmp(type, "search")) continue;
            static const char *const N[] = { "q", "s", "search", "query", "keyword", "keywords", "ara", "arama", "kelime", "term", "k", "searchword", "search_query", "wd", "aranan" };
            int k = !strcasecmp(type, "search") ? 3 : 0;
            for (size_t i = 0; i < sizeof N / sizeof N[0]; i++) if (!strcasecmp(name, N[i])) k += 3;
            if (ci_str(name, "search") || ci_str(name, "email") || ci_str(name, "mail")) k += ci_str(name, "mail") ? -9 : 1;
            if (k > fs || (!field[0] && k >= 0)) { fs = k; snprintf(field, sizeof field, "%s", name); }
        }
        if (!field[0] || score + fs < 3 || score + fs <= best) continue;
        char enc[300], url[IPTV_URL_MAX * 4], au[IPTV_URL_MAX * 2];
        unescape_url(act, strlen(act), au, sizeof au);
        if (au[0]) web_resolve(base, au, a, sizeof a); else snprintf(a, sizeof a, "%s", base);
        a[strcspn(a, "?#")] = 0;
        if (strchr(a, '%') || url_encode(enc, sizeof enc, field) != 0 || !same_site(a, base)) continue;
        snprintf(url, sizeof url, "%s?%s=%%s%s", a, enc, rest);
        if (strlen(url) >= cap) continue;
        memcpy(out, url, strlen(url) + 1);
        best = score + fs;
    }
    if (best) return 1;
    for (const char *p = html; (p = ci_find(p, end, "opensearchdescription")); p += 10) {
        const char *s = p;
        while (s > html && *s != '<') s--;
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te || strncasecmp(s, "<link", 5) || !tag_attr(s + 1, te, "href", a, sizeof a) || !a[0]) continue;
        char u[IPTV_URL_MAX * 2], full[IPTV_URL_MAX * 2];
        unescape_url(a, strlen(a), u, sizeof u);
        web_resolve(base, u, full, sizeof full);
        if (strlen(full) >= cap) continue;
        memcpy(out, full, strlen(full) + 1);
        return 2;
    }
    return 0;
}

int web_opensearch(const char *xml, size_t len, const char *base, char *out, size_t cap)
{
    const char *end = xml + len;
    char a[IPTV_URL_MAX * 2], b[96];
    for (const char *p = xml; (p = ci_find(p, end, "<Url")); p += 4) {
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te) break;
        if (!tag_attr(p + 1, te, "type", b, sizeof b) || strcasecmp(b, "text/html")) continue;
        if (tag_attr(p + 1, te, "method", b, sizeof b) && !strcasecmp(b, "post")) continue;
        if (tag_attr(p + 1, te, "template", a, sizeof a) && braces(a, base, out, cap)) return 1;
    }
    return 0;
}

int web_search_fill(const char *tmpl, const char *words, char *out, size_t cap)
{
    char w[512];
    const char *p = strstr(tmpl, "%s");
    if (!p || url_encode(w, sizeof w, words) != 0) return -1;
    int n = snprintf(out, cap, "%.*s%s%s", (int)(p - tmpl), tmpl, w, p + 2);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

int web_hls_check(const char *m3u8, size_t len)
{
    const char *end = m3u8 + len;
    int bits = 0, avc = 0, hevc = 0;
    for (const char *p = m3u8; p < end; ) {
        const char *le = memchr(p, '\n', (size_t)(end - p));
        if (!le) le = end;
        size_t n = (size_t)(le - p);
        char line[1024];
        if (n >= sizeof line) n = sizeof line - 1;
        memcpy(line, p, n);
        line[n] = 0;
        if (!strncmp(line, "#EXT-X-KEY:", 11) || !strncmp(line, "#EXT-X-SESSION-KEY:", 19)) {
            if (ci_str(line, "METHOD=NONE")) {}
            else if (ci_str(line, "SAMPLE-AES") || ci_str(line, "widevine") || ci_str(line, "streamingkeydelivery") ||
                     ci_str(line, "playready")) bits |= WH_DRM;
            else if (ci_str(line, "AES-128")) bits |= WH_AES;
        } else if (!strncmp(line, "#EXT-X-MAP:", 11)) bits |= WH_FMP4;
        else if (!strncmp(line, "#EXT-X-STREAM-INF:", 18)) {
            bits |= WH_MASTER;
            if (ci_str(line, "avc1") || ci_str(line, "avc3")) avc = 1;
            if (ci_str(line, "hvc1") || ci_str(line, "hev1")) hevc = 1;
        } else if (!strncmp(line, "#EXT-X-ENDLIST", 14)) bits |= WH_VOD;
        p = le + 1;
    }
    if (hevc && !avc) bits |= WH_HEVC;
    return bits;
}

const char *web_reason(const WebScan *s, const char *http_err, int hls_bits)
{
    static char r[160];
    if (http_err && http_err[0]) {
        if (strstr(http_err, "403")) return "The site refuses the app (HTTP 403: closed to this region or to apps)";
        if (strstr(http_err, "404")) return "The page is not there (HTTP 404)";
        snprintf(r, sizeof r, "The page could not be opened (%s)", http_err);
        return r;
    }
    if (hls_bits & WH_DRM) return "The video is encrypted (DRM): the Vita cannot play it";
    if (hls_bits & WH_AES) return "The video is encrypted (AES HLS): the Vita player does not play it";
    if (hls_bits & WH_HEVC) return "The video is H.265 (HEVC): the Vita cannot play it";
    if (hls_bits & WH_FMP4) return "The video is HLS with fMP4 parts: the Vita player does not play it";
    int dash = 0;
    for (int i = 0; i < s->n; i++) if (s->v[i].kind == WV_DASH) dash = 1;
    if (s->drm) return "The video is encrypted (DRM): the Vita cannot play it";
    if (dash) return "The video is DASH (.mpd): the Vita player does not play it";
    if (s->skipped_formats) return "The video is WebM / Ogg (VP8, VP9, Theora pictures): the Vita cannot play it";   /* 1.5.1 */
    if (s->js_player || s->scripts > 3) return "The site makes its video with JavaScript: it is not in the page";
    return "No video found in this page";
}
