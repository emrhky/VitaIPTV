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
        size_t bs = i;
        while (bs < n && s[bs] == '\\') bs++;                /* (1.2.15: "\\\\/": JSON inside JSON) */
        if (bs > i && bs < n && s[bs] == '/') { out[o++] = '/'; i = bs + 1; }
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

/* 1.2.17: not an address but a place in a template that a script fills in: src="'+ item.video_url +'", {{url}}, ${url}, <%= url %> */
static int is_template(const char *u)
{
    if (strstr(u, "{{") || strstr(u, "${") || strstr(u, "<%") || strstr(u, "<?")) return 1;
    const char *q = strchr(u, '+');
    if (q && (*u == '\'' || *u == '"')) return 1;
    for (const char *p = q; p; p = strchr(p + 1, '+'))
        if ((p > u && (p[-1] == '\'' || p[-1] == '"')) || p[1] == '\'' || p[1] == '"') return 1;
    return 0;
}
static int same_page(const char *a, const char *b)          /* (without "#...") */
{
    size_t n = strcspn(a, "#"), m = strcspn(b, "#");
    while (n && a[n - 1] == '/') n--;
    while (m && b[m - 1] == '/') m--;
    return n == m && !strncasecmp(a, b, n);
}
static void add_video(WebScan *s, const char *base, const char *raw, size_t rl, int kind_hint, const char *title)
{
    char u[IPTV_URL_MAX * 2], abs[IPTV_URL_MAX * 2];
    unescape_url(raw, rl, u, sizeof u);
    trim(u);
    if (!u[0] || is_template(u) || !strncasecmp(u, "data:", 5) || !strncasecmp(u, "blob:", 5) || !strncasecmp(u, "javascript:", 11)) return;
    web_resolve(base, u, abs, sizeof abs);
    if (strncasecmp(abs, "http://", 7) && strncasecmp(abs, "https://", 8)) return;
    if (strlen(abs) >= IPTV_URL_MAX) return;
    int k = video_kind(abs);
    if (!k && kind_hint && raw != base && same_page(abs, base)) return;   /* 1.2.17: the page itself is no video (an empty src; NOW TV's contentUrl) */
    size_t pl = strcspn(abs, "?#");
    if (pl > 4 && (!strncasecmp(abs + pl - 4, ".vtt", 4) || !strncasecmp(abs + pl - 4, ".srt", 4))) {   /* 1.2.10: subtitles (it was listed as a video) */
        if (s->nsubs >= WEB_MAX_SUBS || ci_str(abs, "thumb") || ci_str(abs, "/strips/") || ci_str(abs, "sprite") || ci_str(abs, "storyboard") || ci_str(abs, "chapter")) return;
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
    return (unsigned char)c > ' ' && c != 127 && c != '"' && c != '\'' && c != '<' && c != '>' && c != '(' && c != ')' && c != ',' && c != '`' &&
           c != '{' && c != '}' && c != '[' && c != ']' && c != ';';
}

/* 1.2.16: an address in quotes that a script puts together: 1: something comes before it ("..." + "/a.m3u8", `${x}/a.m3u8`): what
 * stands here is no address; 2: something comes after it ("https://a/b.m3u8?t=" + key); 0: it is whole. [st, en): the address */
static int put_together(const char *html, const char *end, const char *st, const char *en)
{
    if (st > html && st[-1] == '}') return 1;
    const char *p = st;
    if (p > html && (p[-1] == '"' || p[-1] == '\'' || p[-1] == '`')) {
        p--;
        while (p > html && isspace((unsigned char)p[-1])) p--;
        if (p > html && p[-1] == '+' && !(p - 1 > html && p[-2] == '+')) return 1;
    }
    if (en < end && *en == '$' && en + 1 < end && en[1] == '{') return 2;
    if (en > html && en < end && *en == '{' && en[-1] == '$') return 2;
    if (en < end && (*en == '"' || *en == '\'')) {
        en++;
        while (en < end && isspace((unsigned char)*en)) en++;
        if (en < end && *en == '+') return 2;
    }
    return 0;
}
/* ... an address with blanks or brackets in it ("https://a/31. Bolum/x.m3u8"): from its quote to the same one. 1 = found */
static int quoted_whole(const char *html, const char *end, const char **st, const char **en)
{
    const char *q = *st;
    while (q > html && *st - q < 600 && q[-1] != '"' && q[-1] != '\'' && q[-1] != '`' && q[-1] != '\n' && q[-1] != '<' && q[-1] != '>') q--;
    if (q == html || (q[-1] != '"' && q[-1] != '\'' && q[-1] != '`') || q == *st) return 0;
    if (strncasecmp(q, "http://", 7) && strncasecmp(q, "https://", 8) && strncasecmp(q, "http:\\/\\/", 9) && strncasecmp(q, "https:\\/\\/", 10)) return 0;
    const char *e = *en;
    while (e < end && e - q < IPTV_URL_MAX && *e != q[-1] && *e != '\n' && *e != '<' && *e != '>') e++;
    if (e >= end || *e != q[-1]) return 0;
    for (const char *c = q + 1; c + 7 < *st; c++) if (!strncasecmp(c, "http", 4) && (c[4] == ':' || c[5] == ':')) return 0;   /* (more than one address in it: text) */
    for (const char *c = q; c + 1 < e; c++) if (c[0] == '$' && c[1] == '{') return 0;   /* (a script's template) */
    *st = q;
    *en = e;
    return 1;
}
static void add_part(WebScan *s, const char *raw, size_t n)
{
    char u[IPTV_URL_MAX];
    if (n >= sizeof u || strncasecmp(raw, "http", 4) || s->nparts >= 2) return;
    memcpy(u, raw, n);
    u[n] = 0;
    for (int i = 0; i < s->nparts; i++) if (!strcmp(s->part[i], u)) return;
    s->part_page[s->nparts] = s->cur_page;
    memcpy(s->part[s->nparts++], u, n + 1);
}
void web_parts(WebScan *s)
{
    int was = s->cur_page;
    for (int i = 0; i < s->nparts; i++) { s->cur_page = s->part_page[i]; add_video(s, s->part[i], s->part[i], strlen(s->part[i]), 0, NULL); }
    s->cur_page = was;
    s->nparts = 0;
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

static void provider_tag(WebScan *s, const char *t, const char *te, size_t tl);   /* 1.2.11 */
/* 1.2.4y: an address given to a JavaScript player in the page: file: "...", "src": "...", sources: ["..."], "hls":
 * "...", videoUrl = "..." (JW Player, Video.js, Plyr, Clappr and the like set them up so). Only plainly written
 * whole addresses that look like a video or a playlist (an extension, or /hls/, manifest, playlist, .m3u8 in the
 * query): nothing hidden or put together by the script is worked out (encoded, packed or protected players are
 * left alone: their reason goes to webcheck.txt). */
void web_add_frame(WebScan *s, const char *full)
{
    /* 1.2.10: nothing to find in these: players the app does not play, comments, "like" buttons, statistics */
    char prov[IPTV_URL_MAX];                                 /* 1.2.11: a video provider's player: its playlist at once */
    int pk = web_provider(full, prov, sizeof prov);
    if (pk == 1) { add_video(s, prov, prov, strlen(prov), WV_HLS, NULL); return; }
    if (pk == 3) { add_video(s, prov, prov, strlen(prov), WV_FILE, NULL); return; }
    if (pk == 2) full = prov;
    static const char *const YT[] = { "youtube.com", "youtube-nocookie.com", "youtu.be" };
    static const char *const NO[] = { "facebook.com", "twitter.com", "x.com", "disqus.com", "instagram.com", "googletagmanager.com", "doubleclick.net", "google.com", "gstatic.com", "googlesyndication.com" };
    for (size_t i = 0; i < sizeof YT / sizeof YT[0]; i++) if (host_in(full, YT[i])) { s->youtube++; return; }
    for (size_t i = 0; i < sizeof NO / sizeof NO[0]; i++) if (host_in(full, NO[i])) return;
    if (is_template(full)) return;                           /* 1.2.17 */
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
            if (key <= 1 && (ci_str(u, ".vtt") || ci_str(u, ".srt"))) add_video(s, base, u, vl, 0, NULL);   /* 1.2.11: the player's subtitles */
            int pt = hint ? put_together(html, end, q, ve) : 0;      /* 1.2.16 */
            if (pt == 2 && video_kind(u) > 0) add_part(s, q, vl);
            if (hint && !pt) add_video(s, base, u, vl, hint, NULL);
        }
        p = ve;
    }
}

void web_scan(const char *html, size_t len, const char *base, WebScan *s)
{
    const char *end = html + len;
    char a[IPTV_URL_MAX * 2], b[IPTV_URL_MAX], audio[IPTV_URL_MAX * 2] = "";
    int in_audio = 0, first = s->n;
    /* tags */
    for (const char *p = html; p < end; p++) {
        if (*p != '<') continue;
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te) break;
        const char *t = p + 1;
        size_t tl = 0;
        while (t + tl < te && (isalnum((unsigned char)t[tl]) || t[tl] == ':')) tl++;
        if (tl == 5 && !strncasecmp(t, "audio", 5)) {        /* 1.2.11: a sound player: when there is no video */
            if (tag_attr(t, te, "src", a, sizeof a) && !audio[0]) memcpy(audio, a, sizeof audio);
            in_audio = 1;
        } else if (tl == 5 && !strncasecmp(t, "video", 5)) {
            in_audio = 0;
            if (tag_attr(t, te, "src", a, sizeof a)) add_video(s, base, a, strlen(a), WV_FILE, NULL);
            if (!s->poster[0] && tag_attr(t, te, "poster", a, sizeof a)) web_resolve(base, a, s->poster, sizeof s->poster);
        } else if (tl == 6 && !strncasecmp(t, "source", 6)) {
            tag_attr(t, te, "type", b, sizeof b);
            int hint = ci_str(b, "mpegurl") ? WV_HLS : ci_str(b, "dash") ? WV_DASH : ci_str(b, "video/") ? WV_FILE : 0;
            if (in_audio && hint <= 0 && (ci_str(b, "audio/mp") || ci_str(b, "m4a"))) { if (!audio[0]) tag_attr(t, te, "src", audio, sizeof audio); }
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
        } else if ((tl == 6 && !strncasecmp(t, "iframe", 6)) || (tl == 5 && !strncasecmp(t, "embed", 5)) ||
                   ((tl == 3 || tl == 9) && !strncasecmp(t, "amp", 3) && t[3] == '-' && (!strncasecmp(t + 3, "-iframe", 7) || !strncasecmp(t + 3, "-video-iframe", 13)))) {
            /* 1.2.15: the ones loaded when they are scrolled to: their address waits in another attribute */
            if ((!tag_attr(t, te, "src", a, sizeof a) || !a[0] || !strncasecmp(a, "about:", 6) || !strncasecmp(a, "data:", 5) || !strncasecmp(a, "javascript:", 11)) &&
                !tag_attr(t, te, "data-src", a, sizeof a) && !tag_attr(t, te, "data-lazy-src", a, sizeof a) && !tag_attr(t, te, "data-litespeed-src", a, sizeof a)) a[0] = 0;
            if (a[0] && s->nframes < WEB_MAX_FRAMES && strncasecmp(a, "about:", 6)) {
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
            char pv[IPTV_URL_MAX];                           /* 1.2.11 */
            if (tag_attr(t, te, "src", a, sizeof a)) {
                char full[IPTV_URL_MAX * 2];
                web_resolve(base, a, full, sizeof full);
                if (web_provider(full, pv, sizeof pv)) web_add_frame(s, full);
                static const char *const PLAYERS[] = { "jwplayer", "video.js", "videojs", "hls.js", "hls.min.js", "shaka", "dash.js", "dash.all",
                                                       "plyr", "flowplayer", "clappr", "bitmovin", "theoplayer", "player.js", "playerjs" };
                for (size_t i = 0; i < sizeof PLAYERS / sizeof PLAYERS[0]; i++) if (ci_str(a, PLAYERS[i])) s->js_player = 1;
            }
        }
        provider_tag(s, t, te, tl);                          /* 1.2.11 */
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
    /* 1.2.15: a whole address written for a query: "https%3A%2F%2Fhost%2Fa.m3u8%3Ft%3D1" */
    for (const char *p = html; (p = ci_find(p, end, "%3A%2F%2F")); p += 9) {
        const char *st = p, *en = p;
        while (st > html && isalpha((unsigned char)st[-1]) && p - st < 6) st--;
        while (en < end && (isalnum((unsigned char)*en) || strchr("%-_.~+", *en)) && *en) en++;
        size_t n = (size_t)(en - st);
        char u[IPTV_URL_MAX * 2];
        if (strncasecmp(st, "http", 4) || n < 16 || n >= IPTV_URL_MAX * 2) continue;
        url_decode(st, n, u, sizeof u);
        if (video_kind(u) > 0) add_video(s, base, u, strlen(u), 0, NULL);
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
                if (en + 5 <= end && (!strncmp(en, "&quot", 5) || !strncmp(en, "&#34;", 5) || !strncmp(en, "&#39;", 5) || !strncmp(en, "&apos", 5))) break;   /* 1.2.15: a quote (data-setup="{&quot;...") */
                if (en < end && url_char(*en) && !(*en == '\\' && en + 1 < end && en[1] != '/' && en[1] != 'u')) { en++; continue; }
                break;
            }
            quoted_whole(html, end, &st, &en);               /* 1.2.16 */
            int pt = put_together(html, end, st, en);
            size_t n = (size_t)(en - st);
            if (n < 8 || n >= IPTV_URL_MAX * 2 || pt == 1) continue;
            if (pt == 2) { add_part(s, st, n); continue; }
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
    if (host_in(base, "cdn.jwplayer.com")) {                 /* 1.2.11: its data: the same film as HLS and in several sizes: the HLS */
        int h = -1;
        for (int i = first; i < s->n && h < 0; i++) if (s->v[i].kind == WV_HLS) h = i;
        if (h >= 0) { if (h != first) s->v[first] = s->v[h]; s->n = first + 1; }
    }
    if (audio[0] && !s->n) {                                 /* (MP3 / M4A: what the player knows) */
        size_t al = strcspn(audio, "?#");
        if (al < 5 || (strncasecmp(audio + al - 4, ".ogg", 4) && strncasecmp(audio + al - 4, ".wav", 4) && strncasecmp(audio + al - 5, ".opus", 5) && strncasecmp(audio + al - 5, ".flac", 5)))
            add_video(s, base, audio, strlen(audio), WV_FILE, NULL);
    }
    if (!s->n && !s->nframes) {                              /* 1.2.15: the player's page as said to search engines: embedUrl */
        for (const char *p = html; (p = ci_find(p, end, "embedurl")) && !s->nframes; p += 8) {
            const char *v = p + 8, *te;
            if (v < end && (*v == '"' || *v == '\'')) v++;
            v = js_ws(v, end);
            char e[IPTV_URL_MAX * 2] = "", full[IPTV_URL_MAX * 2];
            if (v < end && *v == ':') { v = js_ws(v + 1, end); if (v < end && *v == '"') js_str(v, end, e, sizeof e); }
            else {                                           /* <meta itemprop=embedURL content=...>, <link ... href=...> */
                const char *t = p;
                while (t > html && *t != '<' && *t != '>') t--;
                if (*t == '<' && (te = memchr(p, '>', (size_t)(end - p))) && !tag_attr(t + 1, te, "content", e, sizeof e)) tag_attr(t + 1, te, "href", e, sizeof e);
            }
            if (!e[0]) continue;
            web_resolve(base, e, full, sizeof full);
            if (strncasecmp(full, "http", 4) || !strcmp(full, base)) continue;
            if (video_kind(full) > 0) add_video(s, base, full, strlen(full), 0, NULL); else web_add_frame(s, full);
        }
    }
    static const char *const DRM[] = { "widevine", "playready", "fairplay", "licenseurl", "license_url", "drmconfig", "\"drm\"" };
    for (size_t i = 0; i < sizeof DRM / sizeof DRM[0]; i++) if (ci_find(html, end, DRM[i])) s->drm = 1;
    if (ci_find(html, end, "jwplayer(") || ci_find(html, end, "videojs(") || ci_find(html, end, "new Hls(") ||
        ci_find(html, end, "new Plyr") || ci_find(html, end, "shaka.Player") || ci_find(html, end, "new Clappr")) s->js_player = 1;
}

/* ---- 1.2.18: the page's own question for its video's address ---- */
static const char *ws(const char *p, const char *e) { while (p < e && isspace((unsigned char)*p)) p++; return p; }
static int idc(char c) { return isalnum((unsigned char)c) || c == '_' || c == '$'; }
/* one written value: 'text', "text", a number, true / false. NULL = it is something else */
static const char *js_lit(const char *p, const char *e, char *out, size_t cap)
{
    size_t o = 0;
    p = ws(p, e);
    if (p < e && (*p == '\'' || *p == '"')) {
        char q = *p++;
        for (; p < e && *p != q; p++) {
            if (*p == '\n' || o + 1 >= cap) return NULL;
            if (*p == '\\') {
                if (p + 1 >= e || (p[1] != '/' && p[1] != q && p[1] != '\\')) return NULL;
                p++;
            }
            out[o++] = *p;
        }
        if (p >= e) return NULL;
        p++;
    } else if (p < e && (isdigit((unsigned char)*p) || *p == '-')) {
        do { if (o + 1 >= cap) return NULL; out[o++] = *p++; } while (p < e && (isdigit((unsigned char)*p) || *p == '.'));
        if (p < e && idc(*p)) return NULL;
    } else if (e - p > 4 && !strncmp(p, "true", 4) && !idc(p[4])) { memcpy(out, p, o = 4); p += 4; }
    else if (e - p > 5 && !strncmp(p, "false", 5) && !idc(p[5])) { memcpy(out, p, o = 5); p += 5; }
    else return NULL;
    out[o] = 0;
    return p;
}
/* values and names of values added together: "'/api/' + id". A name: its first "name = value" in the page */
static const char *js_expr(const char *html, const char *end, const char *p, const char *e, char *out, size_t cap)
{
    size_t o = 0;
    out[0] = 0;
    for (;;) {
        char v[IPTV_URL_MAX];
        p = ws(p, e);
        const char *q = js_lit(p, e, v, sizeof v);
        if (!q && p < e && idc(*p)) {
            size_t n = 0;
            while (p + n < e && idc(p[n])) n++;
            const char *a = ws(p + n, e);
            if (a < e && (*a == '.' || *a == '(' || *a == '[')) return NULL;
            for (const char *s = html; !q && s + n + 2 < end; s++) {
                if (*s != *p || memcmp(s, p, n) || (s > html && (idc(s[-1]) || s[-1] == '.')) || idc(s[n])) continue;
                const char *t = ws(s + n, end);
                if (t + 1 >= end || *t != '=' || t[1] == '=') continue;
                q = js_lit(t + 1, end, v, sizeof v);
                if (q) { q = ws(q, end); if (q < end && *q == '+') return NULL; }
            }
            if (!q) return NULL;
            q = p + n;
        }
        if (!q) return NULL;
        size_t l = strlen(v);
        if (o + l >= cap) return NULL;
        memcpy(out + o, v, l + 1);
        o += l;
        p = ws(q, e);
        if (p < e && *p == '+') { p++; continue; }
        return p < e && (*p == ',' || *p == ')' || *p == '}' || *p == ';') ? p : NULL;
    }
}
/* the "}" of the "{" at p (texts in quotes are passed over) */
static const char *js_close(const char *p, const char *e)
{
    int d = 0;
    for (; p < e; p++) {
        if (*p == '\'' || *p == '"' || *p == '`') { char q = *p; for (p++; p < e && *p != q; p++) if (*p == '\\') p++; if (p >= e) return NULL; continue; }
        if (*p == '{') d++;
        else if (*p == '}' && !--d) return p;
    }
    return NULL;
}
static int form_add(char *out, size_t cap, const char *k, const char *v)
{
    size_t o = strlen(out);
    if (o) { if (o + 2 > cap) return -1; out[o++] = '&'; out[o] = 0; }
    for (int i = 0; i < 2; i++) {
        for (const unsigned char *c = (const unsigned char *)(i ? v : k); *c; c++) {
            int plain = isalnum(*c) || strchr("-_.~", *c);
            if (o + 4 > cap) return -1;
            o += (size_t)snprintf(out + o, cap - o, plain ? "%c" : "%%%02X", *c);
        }
        if (!i) { if (o + 2 > cap) return -1; out[o++] = '='; out[o] = 0; }
    }
    return 0;
}
static int ask_arrow(const char *p, const char *e) { while (p < e && idc(*p)) p++; p = ws(p, e); return e - p > 2 && p[0] == '=' && p[1] == '>'; }     /* "answer => ..." */
/* { a: 1, 'b': name } as a form's text. -1 = one of them is not known from the page */
static int js_form(const char *html, const char *end, const char *p, const char *e, char *out, size_t cap)
{
    out[0] = 0;
    for (p = ws(p + 1, e); p < e; p = ws(p, e)) {
        char k[64], v[256];
        size_t n = 0;
        const char *q = *p == '\'' || *p == '"' ? js_lit(p, e, k, sizeof k) : NULL;
        if (!q) { while (p + n < e && idc(p[n])) n++; if (!n || n >= sizeof k) return -1; memcpy(k, p, n); k[n] = 0; q = p + n; }
        q = ws(q, e);
        if (q >= e || *q != ':' || !(p = js_expr(html, end, q + 1, e + 1, v, sizeof v)) || form_add(out, cap, k, v) < 0) return -1;
        if (*p == ',') p++;
        else return p == e ? 0 : -1;
    }
    return 0;
}
static int has_any(const char *a, const char *b, const char *const *w)
{
    for (; *w; w++) if (ci_find(a, b, *w)) return 1;
    return 0;
}
/* the answer's name in the function that gets it, then which of its fields goes to a player. 1 = found */
static int ask_field(const char *p, const char *e, char *field, size_t cap)
{
    static const char *const MEDIA[] = { "video", "stream", "hls", "m3u8", "mp4", "playlist", "media", NULL }, *const ADDR[] = { "url", "src", "source", "file", "link", "path", "hls", "m3u8", NULL };
    static const char *const KEY[] = { "source", "src", "file", "player", NULL }, *const PLAYS[] = { "player", "videojs", "hls", ".src", "<video", "sources", NULL }, *const NOT[] = { "poster", "image", "img", "thumb", "cover", "logo", "subtitle", "track", "vmap", "vast", "ad_", "_ad", NULL };
    const char *f = ci_find(p, e, "function"), *w = NULL, *ar = ci_find(p, e, "=>");
    size_t n = 0;
    if (f && (!ar || f < ar)) {                              /* function(answer, ...) { */
        if (!(f = memchr(f, '(', (size_t)(e - f)))) return 0;
        w = ws(f + 1, e);
    } else if (ar) {                                         /* answer => / (answer) => */
        const char *q = ar;
        while (q > p && isspace((unsigned char)q[-1])) q--;
        if (q > p && q[-1] == ')') { while (q > p && *q != '(') q--; w = ws(q + 1, e); }
        else { while (q > p && idc(q[-1])) q--; w = q; }
    }
    if (!w || w - p > 600) return 0;
    while (w + n < e && idc(w[n])) n++;
    if (!n || n > 40) return 0;
    if (e - w > 8000) e = w + 8000;
    if (!has_any(w, e, PLAYS)) return 0;
    for (const char *s = w + n; s + n + 2 < e; s++) {
        if (*s != *w || memcmp(s, w, n) || idc(s[-1]) || s[-1] == '.' || s[n] != '.') continue;
        const char *b = s + n, *l = b;
        while (b < e && (*b == '.' || (*b == '?' && b + 1 < e && b[1] == '.'))) {      /* answer.data.url: the last name */
            b += *b == '?' ? 2 : 1;
            l = b;
            while (b < e && idc(*b)) b++;
        }
        if (b == l || (size_t)(b - l) >= cap) continue;
        const char *c = s - 24 > w ? s - 24 : w;
        if (has_any(l, b, ADDR) && !has_any(l, b, NOT) && (has_any(l, b, MEDIA) || has_any(c, s, KEY))) { memcpy(field, l, (size_t)(b - l)); field[b - l] = 0; return 1; }
    }
    return 0;
}
int web_asks(const char *html, size_t len, const char *base, WebAsk *out, int max)
{
    static const struct { const char *w; int post; } CALL[] = {
        { "$.post(", 1 }, { "jQuery.post(", 1 }, { "axios.post(", 1 }, { "$.get(", 0 }, { "jQuery.get(", 0 }, { "axios.get(", 0 }, { "$.getJSON(", 0 },
        { "jQuery.getJSON(", 0 }, { "$.ajax(", 2 }, { "jQuery.ajax(", 2 } };
    const char *end = html + len;
    char home[IPTV_URL_MAX], there[IPTV_URL_MAX];
    int n = 0;
    web_home(base, home, sizeof home);
    for (const char *p = html; n < max && (p = ci_find(p, end, "<script")); ) {
        const char *te = memchr(p, '>', (size_t)(end - p)), *se;
        if (!te) break;
        if (!(se = ci_find(te, end, "</script"))) se = end;
        for (const char *q = te + 1; q < se && n < max; q++) {
            if (*q != '$' && *q != 'j' && *q != 'a') continue;
            int post = -1;
            for (size_t k = 0; k < sizeof CALL / sizeof CALL[0]; k++) {
                size_t l = strlen(CALL[k].w);
                if ((size_t)(se - q) > l && !memcmp(q, CALL[k].w, l)) { post = CALL[k].post; q += l; break; }
            }
            if (post < 0) continue;
            WebAsk *a = &out[n];
            char u[IPTV_URL_MAX];
            const char *r = ws(q, se), *obj = NULL;
            memset(a, 0, sizeof *a);
            if (post == 2) {                                 /* $.ajax({ url: ..., type: 'POST', data: {...}, success: function(r) */
                const char *c = r < se && *r == '{' ? js_close(r, se) : NULL, *x;
                char m[16];
                if (!c || !(x = ci_find(r, c, "url")) || *(x = ws(x + 3, c)) != ':' || !js_expr(html, end, x + 1, c + 1, u, sizeof u)) continue;
                post = 0;
                for (int k = 0; k < 2; k++)
                    if ((x = ci_find(r, c, k ? "method" : "type:")) && (x = memchr(x, ':', (size_t)(c - x))) && js_lit(x + 1, c, m, sizeof m) && !strcasecmp(m, "POST")) post = 1;
                if ((x = ci_find(r, c, "data:"))) { obj = ws(x + 5, c); if (*obj != '{') continue; }
                x = ci_find(r, c, "success");
                r = x ? x : c;
            } else {
                if (!(r = js_expr(html, end, r, se, u, sizeof u))) continue;
                if (*r == ',') {
                    const char *o = ws(r + 1, se);
                    if (o < se && *o == '{') obj = o;
                    else if (o < se && strncmp(o, "function", se - o > 8 ? 8 : (size_t)(se - o)) && *o != '(' && !(idc(*o) && ask_arrow(o, se))) continue;   /* (a text, a form: not known) */
                }
            }
            if (obj) {
                const char *c = js_close(obj, se);
                if (!c || js_form(html, end, obj, c, a->body, sizeof a->body) < 0) continue;
                if (c > r) r = c;
            }
            web_resolve(base, u, a->url, sizeof a->url);
            web_home(a->url, there, sizeof there);
            if (!u[0] || is_template(u) || strcasecmp(home, there) || !ask_field(r, se, a->field, sizeof a->field)) continue;
            a->post = post;
            if (!post && a->body[0]) {
                size_t l = strlen(a->url), bl = strlen(a->body);
                if (l + bl + 2 >= sizeof a->url) continue;
                a->url[l] = strchr(a->url, '?') ? '&' : '?';
                memcpy(a->url + l + 1, a->body, bl + 1);
                a->body[0] = 0;
            }
            int twice = 0;
            for (int i = 0; i < n; i++) twice |= !strcmp(out[i].url, a->url) && !strcmp(out[i].body, a->body);
            if (!twice) n++;
        }
        p = se > p ? se : p + 7;
    }
    return n;
}
int web_ask_answer(WebScan *s, const char *json, size_t len, const char *base, const char *field)
{
    const char *end = json + len;
    size_t fl = strlen(field);
    int before = s->n;
    for (const char *p = json; p + fl + 3 < end; p++) {
        if (*p != '"' || memcmp(p + 1, field, fl) || p[fl + 1] != '"') continue;
        const char *q = ws(p + fl + 2, end);
        if (q >= end || *q != ':') continue;
        q = ws(q + 1, end);
        if (q >= end || *q != '"') continue;
        const char *e = ++q;
        while (e < end && *e != '"') e += *e == '\\' ? 2 : 1;
        if (e > q && e < end) add_video(s, base, q, (size_t)(e - q), WV_FILE, NULL);     /* (no ending: the player looks what comes) */
    }
    if (s->n == before) web_scan(json, len, base, s);
    return s->n > before;
}
int web_csrf(const char *html, size_t len, char *out, size_t cap)
{
    const char *end = html + len;
    for (const char *p = html; (p = ci_find(p, end, "<meta")); p += 5) {
        const char *te = memchr(p, '>', (size_t)(end - p));
        char nm[32];
        if (!te) break;
        if (tag_attr(p + 5, te, "name", nm, sizeof nm) && !strcasecmp(nm, "csrf-token") && tag_attr(p + 5, te, "content", out, cap) && out[0]) {
            for (const char *c = out; *c; c++) if ((unsigned char)*c <= ' ') return 0;
            return 1;
        }
    }
    return 0;
}

int web_hints(const char *html, size_t len, char *out, size_t cap)
{
    static const char *const KEYS[] = { "m3u8", "video_url", "videourl", "video_id", "videoid", "playlist", "player.", "player(", "/ajax", "fetch(", "$.post", "$.get", "$.ajax", "xmlhttprequest", "/api/", ".mp4", "embed" };
    const char *end = html + len;
    size_t o = 0;
    int n = 0;
    if (cap) out[0] = 0;
    for (const char *p = html; (p = ci_find(p, end, "<script")); ) {
        const char *te = memchr(p, '>', (size_t)(end - p)), *se;
        if (!te) break;
        if (!(se = ci_find(te, end, "</script"))) se = end;
        const char *done = te + 1;
        for (const char *q = te + 1; q < se && n < 60; q++) {
            size_t kl = 0;
            for (size_t k = 0; k < sizeof KEYS / sizeof KEYS[0] && !kl; k++) {
                size_t l = strlen(KEYS[k]);
                if ((size_t)(se - q) >= l && !strncasecmp(q, KEYS[k], l)) kl = l;
            }
            if (!kl) continue;
            const char *a = q - 90 > done ? q - 90 : done, *b = q + 130 < se ? q + 130 : se;
            if (o + (size_t)(b - a) + 8 >= cap) return n;
            memcpy(out + o, "  | ", 4);
            o += 4;
            int sp = 1;
            for (const char *c = a; c < b; c++) {
                int blank = (unsigned char)*c <= ' ';
                if (blank && sp) continue;
                out[o++] = blank ? ' ' : *c;
                sp = blank;
            }
            out[o++] = '\n';
            out[o] = 0;
            n++;
            done = b;
            q = b - 1;
        }
        p = se > p ? se : p + 7;
    }
    return n;
}

static size_t host_part(const char *url, const char **h);
int web_scripts(const char *html, size_t len, const char *base, char (*out)[IPTV_URL_MAX], int max)
{
    static const char *const NO[] = { "google", "gtag", "gtm.", "analytics", "doubleclick", "facebook", "imasdk", "youtube", "hotjar", "yandex", "captcha", "challenge",
                                      "turnstile", "criteo", "taboola", "onesignal", "sentry", "adservice", "amazon-adsystem", "cookie", "gemius", "scorecard" };
    const char *end = html + len, *bh, *h;
    char a[IPTV_URL_MAX * 2], u[IPTV_URL_MAX * 2], ty[48];
    int n = 0;
    size_t bl = host_part(base, &bh);
    for (const char *p = html; n < max && (p = memchr(p, '<', (size_t)(end - p))); p++) {
        const char *te = memchr(p, '>', (size_t)(end - p)), *t = p + 1;
        if (!te) break;
        int sc = te - t > 7 && !strncasecmp(t, "script", 6) && isspace((unsigned char)t[6]), ln = te - t > 5 && !strncasecmp(t, "link", 4) && isspace((unsigned char)t[4]);
        if (!sc && !ln) continue;
        if (!tag_attr(t, te, sc ? "type" : "rel", ty, sizeof ty)) ty[0] = 0;
        if (sc ? (ty[0] && !ci_str(ty, "javascript") && !ci_str(ty, "module")) : strcasecmp(ty, "modulepreload") != 0) continue;
        if (!tag_attr(t, te, sc ? "src" : "href", a, sizeof a) || !a[0]) continue;
        unescape_url(a, strlen(a), u, sizeof u);
        web_resolve(base, u, a, sizeof a);
        if (strncasecmp(a, "http", 4) || strlen(a) >= IPTV_URL_MAX) continue;
        int no = ci_find(t, te, "nomodule") != NULL;
        for (size_t i = 0; i < sizeof NO / sizeof NO[0] && !no; i++) no = ci_str(a, NO[i]) != 0;
        size_t hl = host_part(a, &h);
        int same = hl == bl && !strncasecmp(h, bh, bl);
        if (!same && sc && ci_find(t, te, " async")) no = 1;   /* (another site's, of no fixed time) */
        for (int i = 0; i < n && !no; i++) no = !strcmp(out[i], a);
        if (!no) memcpy(out[n++], a, strlen(a) + 1);
    }
    return n;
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

/* ================================================================ 1.2.11: known, documented ways in ================ */

/* ---- video providers: an embed address written in a page -> the playlist the provider's documents give for it ----
 * 0 = none of them, 1 = out is an HLS playlist, 2 = out is the provider's data (JSON) with the addresses.
 * Only open, documented addresses; a video its owner locked (a signed address) stays locked. */
static size_t id_len(const char *p) { size_t n = 0; while (isalnum((unsigned char)p[n]) || p[n] == '_' || p[n] == '-') n++; return n; }
static const char *after(const char *url, const char *mark) { const char *p = ci_str(url, mark); return p ? p + strlen(mark) : NULL; }
int web_provider(const char *url, char *out, size_t cap)
{
    const char *p, *path = strstr(url, "://");
    size_t n;
    if (!path) return 0;
    path += 3;
    path += strcspn(path, "/?#");
    char tok[IPTV_URL_MAX] = "";
    if ((p = after(path, "?token=")) || (p = after(path, "&token=")) || (p = after(path, "playback-token="))) snprintf(tok, sizeof tok, "?token=%.*s", (int)strcspn(p, "&#"), p);
    if (host_in(url, "cloudflarestream.com") || host_in(url, "videodelivery.net")) {      /* Cloudflare Stream */
        p = path + (*path == '/');
        n = id_len(p);
        if (n < 32 || (p[n] && !strchr("/?#", p[n])) || strstr(path, "/manifest/")) return 0;
        const char *h = strstr(url, "://") + 3;
        int own = !strncasecmp(h, "customer-", 9);
        snprintf(out, cap, "https://%.*s/%.*s/manifest/video.m3u8", own ? (int)strcspn(h, "/?#") : 17, own ? h : "videodelivery.net", (int)n, p);
        return 1;
    }
    if (host_in(url, "player.mux.com")) {                    /* Mux */
        p = path + (*path == '/');
        if (!strncmp(p, "watch/", 6)) p += 6;
        n = id_len(p);
        if (n < 20) return 0;
        snprintf(out, cap, "https://stream.mux.com/%.*s.m3u8%s", (int)n, p, tok);
        return 1;
    }
    if (host_in(url, "cdn.jwplayer.com") || host_in(url, "content.jwplatform.com")) {     /* JW Player: MEDIA-PLAYER.html / .js */
        if (!(p = after(path, "/players/")) && !(p = after(path, "/previews/"))) return 0;
        for (n = 0; isalnum((unsigned char)p[n]); n++) ;
        if (n != 8) return 0;
        snprintf(out, cap, "https://cdn.jwplayer.com/v2/media/%.8s", p);
        return 2;
    }
    if (host_in(url, "embed.api.video")) {                   /* api.video */
        if ((p = after(path, "/vod/")) && (n = id_len(p)) > 6) { snprintf(out, cap, "https://vod.api.video/vod/%.*s/hls/manifest.m3u8", (int)n, p); return 1; }
        if ((p = after(path, "/live/")) && (n = id_len(p)) > 6) { snprintf(out, cap, "https://live.api.video/%.*s.m3u8", (int)n, p); return 1; }
        return 0;
    }
    if (host_in(url, "wistia.net") || host_in(url, "wistia.com")) {                       /* Wistia */
        if (!(p = after(path, "/embed/iframe/")) && !(p = after(path, "/embed/medias/")) && !(p = after(path, "/embed/"))) return 0;
        for (n = 0; isalnum((unsigned char)p[n]); n++) ;
        if (n != 10) return 0;
        snprintf(out, cap, "https://fast.wistia.com/embed/medias/%.10s.m3u8", p);
        return 1;
    }
    /* 1.2.12 */
    if (host_in(url, "lvpr.tv")) {                           /* Livepeer */
        if ((!(p = after(path, "?v=")) && !(p = after(path, "&v="))) || (n = id_len(p)) < 8) return 0;
        snprintf(out, cap, "https://livepeercdn.studio/hls/%.*s/index.m3u8", (int)n, p);
        return 1;
    }
    if (host_in(url, "player.cloudinary.com")) {             /* Cloudinary: its delivery address, as MP4 */
        const char *cl = after(path, "cloud_name="), *id = after(path, "public_id=");
        if (!cl || !id || !(n = id_len(cl))) return 0;
        char pid[300];
        size_t o = 0;
        for (; *id && !strchr("&#", *id) && o + 1 < sizeof pid; id++) {
            if (!strncasecmp(id, "%2F", 3)) { pid[o++] = '/'; id += 2; } else pid[o++] = *id;
        }
        pid[o] = 0;
        if (!o) return 0;
        snprintf(out, cap, "https://res.cloudinary.com/%.*s/video/upload/%s.mp4", (int)n, cl, pid);
        return 3;
    }
    if (host_in(url, "archive.org") && (p = after(path, "/embed/"))) {                    /* the Internet Archive: the item's files */
        n = strcspn(p, "/?#&");
        if (n < 2) return 0;
        size_t f = p[n] == '/' ? strcspn(p + n + 1, "?#") : 0;
        if (f > 4 && !strncasecmp(p + n + 1 + f - 4, ".mp4", 4)) { snprintf(out, cap, "https://archive.org/download/%.*s", (int)(n + 1 + f), p); return 3; }
        snprintf(out, cap, "https://archive.org/download/%.*s/", (int)n, p);
        return 2;
    }
    if (host_in(url, "kaltura.com")) {                       /* Kaltura */
        const char *pa = after(path, "/p/"), *en = after(path, "entry_id=");
        if (!en) en = after(path, "entry_id/");
        if (!en) en = after(path, "entryId/");
        size_t pn = pa ? strspn(pa, "0123456789") : 0;
        if (!pn && (pa = after(path, "partner_id/"))) pn = strspn(pa, "0123456789");
        if (!pn || !en || (n = id_len(en)) < 6 || strstr(path, "/playManifest/")) return 0;
        snprintf(out, cap, "https://cdnapisec.kaltura.com/p/%.*s/sp/%.*s00/playManifest/entryId/%.*s/format/applehttp/protocol/https/a.m3u8", (int)pn, pa, (int)pn, pa, (int)n, en);
        return 1;
    }
    return 0;
}
/* the players some of them put into a page as a tag of their own / a class / a script */
static void provider_tag(WebScan *s, const char *t, const char *te, size_t tl)
{
    char a[IPTV_URL_MAX], u[IPTV_URL_MAX];
    if ((tl >= 3 && !strncasecmp(t, "mux", 3)) && tag_attr(t, te, "playback-id", a, sizeof a)) {
        char tok[300];
        snprintf(u, sizeof u, "https://player.mux.com/%.100s", a);
        if (tag_attr(t, te, "playback-token", tok, sizeof tok)) snprintf(u + strlen(u), sizeof u - strlen(u), "?playback-token=%s", tok);
        web_add_frame(s, u);
    } else if (tl == 6 && !strncasecmp(t, "stream", 6) && tag_attr(t, te, "src", a, sizeof a)) {
        snprintf(u, sizeof u, "https://videodelivery.net/%.100s", a);
        if (web_provider(u, a, sizeof a)) web_add_frame(s, u);
    } else if (tl == 6 && !strncasecmp(t, "wistia", 6) && tag_attr(t, te, "media-id", a, sizeof a)) {
        snprintf(u, sizeof u, "https://fast.wistia.net/embed/iframe/%.40s", a);
        if (web_provider(u, a, sizeof a)) web_add_frame(s, u);
    } else if (tag_attr(t, te, "class", a, sizeof a)) {
        const char *w = strstr(a, "wistia_async_");
        if (w) { snprintf(u, sizeof u, "https://fast.wistia.net/embed/iframe/%.10s", w + 13); if (web_provider(u, a, sizeof a)) web_add_frame(s, u); }
    }
}

/* ---- PeerTube: the sites' open interface (docs.joinpeertube.org/api-rest-reference) ---- */
int pt_site(const char *html, size_t len)
{
    const char *end = html + (len > 65536 ? 65536 : len);
    char a[64];
    for (const char *p = html; (p = ci_find(p, end, "og:platform")); p += 10) {
        const char *s = p, *te = memchr(p, '>', (size_t)(end - p));
        while (s > html && *s != '<') s--;
        if (te && tag_attr(s + 1, te, "content", a, sizeof a) && !strcasecmp(a, "PeerTube")) return 1;
    }
    return 0;
}
#define PT_COUNT 50
#ifndef PT_INDEX
#define PT_INDEX "sepiasearch.org"
#endif
int pt_index(const char *url) { return host_in(url, PT_INDEX); }
int pt_api(const char *url, char *out, size_t cap)           /* 0 = no such page, 1 = a list's address, 2 = one video's */
{
    char home[IPTV_URL_MAX];
    web_home(url, home, sizeof home);
    const char *p = strstr(url, "://");
    if (!p) return 0;
    p += 3;
    p += strcspn(p, "/?#");
    if (*p == '/') p++;
    size_t n = strcspn(p, "?#"), w;
    while (n && p[n - 1] == '/') n--;
    const char *q = p + strcspn(p, "?#"), *id = NULL, *kind = NULL;
#define PT_LIST "count=%d&sort=-publishedAt&nsfw=false"
#define PT_IS(x) (n > sizeof(x) - 1 && !strncmp(p, x, sizeof(x) - 1))
    if (PT_IS("api/v1/")) return 0;
    if (PT_IS("w/p/")) { id = p + 4; kind = "video-playlists"; }
    else if (PT_IS("videos/watch/playlist/")) { id = p + 22; kind = "video-playlists"; }
    else if (PT_IS("video-playlists/embed/")) { id = p + 22; kind = "video-playlists"; }
    else if (PT_IS("c/")) { id = p + 2; kind = "video-channels"; }
    else if (PT_IS("video-channels/")) { id = p + 15; kind = "video-channels"; }
    else if (PT_IS("a/")) { id = p + 2; kind = "accounts"; }
    else if (PT_IS("accounts/")) { id = p + 9; kind = "accounts"; }
    if (kind) {
        for (w = 0; id + w < p + n && id[w] != '/'; w++) ;
        if (!w || w > 200) return 0;
        if (kind[6] == 'p') snprintf(out, cap, "%sapi/v1/%s/%.*s/videos?start=0&count=%d", home, kind, (int)w, id, PT_COUNT);   /* (in its own order) */
        else snprintf(out, cap, "%sapi/v1/%s/%.*s/videos?start=0&" PT_LIST, home, kind, (int)w, id, PT_COUNT);
        return 1;
    }
    if (PT_IS("w/")) id = p + 2;
    else if (PT_IS("videos/watch/")) id = p + 13;
    else if (PT_IS("videos/embed/")) id = p + 13;
    if (id) {
        w = id_len(id);
        if (w < 1 || id + w != p + n) return 0;
        snprintf(out, cap, "%sapi/v1/videos/%.*s", home, (int)w, id);
        return 2;
    }
    if (n == 6 && !strncmp(p, "search", 6)) {
        const char *t = strstr(q, "search=");
        if (!t) return 0;
        t += 7;
        snprintf(out, cap, "%sapi/v1/search/videos?start=0&count=%d&sort=-match&nsfw=false&search=%.*s", home, PT_COUNT, (int)strcspn(t, "&#"), t);
        return 1;
    }
    int trend = n >= 15 && !strncmp(p, "videos/trending", 15), local = n >= 12 && !strncmp(p, "videos/local", 12);
    if (pt_index(url)) {                                     /* 1.2.12: (it has the search alone: the newest of all) */
        if (n) return 0;
        snprintf(out, cap, "%sapi/v1/search/videos?start=0&count=%d&sort=-publishedAt&nsfw=false", home, PT_COUNT);
        return 1;
    }
    if (!n || (n == 4 && !strncmp(p, "home", 4)) || (n == 6 && !strncmp(p, "videos", 6)) || trend || local || PT_IS("videos/browse") || (n == 13 && !strncmp(p, "videos/browse", 13)) ||
        PT_IS("videos/recently") || PT_IS("videos/overvie")) {
        const char *so = strstr(q, "sort=");
        char sort[40];
        snprintf(sort, sizeof sort, "%.*s", so ? (int)strcspn(so + 5, "&#") : 0, so ? so + 5 : "");
        for (char *c = sort; *c; c++) if (!isalnum((unsigned char)*c) && *c != '-') sort[0] = 0;
        snprintf(out, cap, "%sapi/v1/videos?start=0&count=%d&sort=%s&nsfw=false%s", home, PT_COUNT, trend ? "-trending" : sort[0] ? sort : "-publishedAt",
                 local || strstr(q, "scope=local") ? "&isLocal=true" : "");
        return 1;
    }
    return 0;
}
int pt_search(const char *url, char *out, size_t cap)        /* the site's search, with "%s" */
{
    char home[IPTV_URL_MAX];
    web_home(url, home, sizeof home);
    int n = snprintf(out, cap, "%sapi/v1/search/videos?start=0&count=%d&sort=-match&nsfw=false&search=%%s", home, PT_COUNT);
    return n > 0 && (size_t)n < cap;
}
typedef struct { char id[64], name[IPTV_NAME_MAX * 2], thumb[300], prev[300], desc[480], pl[IPTV_URL_MAX], url[IPTV_URL_MAX]; int dur, live, res, best; const char *video, *sp, *files; char file[IPTV_URL_MAX]; } PtVideo;
static void pt_file_member(void *ctx, const char *key, const char *v, const char *end)
{
    PtVideo *x = ctx;
    if (!strcmp(key, "fileUrl")) js_text(v, end, x->file, sizeof x->file);
    else if (!strcmp(key, "playlistUrl")) js_text(v, end, x->pl, sizeof x->pl);
    else if (!strcmp(key, "resolution")) { const char *i = v < end && *v == '{' ? js_find_key(v, end, "id") : NULL; if (i) x->res = atoi(i); }
}
static void pt_member(void *ctx, const char *key, const char *v, const char *end)
{
    PtVideo *x = ctx;
    char b[64];
    if (!strcmp(key, "shortUUID") || (!strcmp(key, "uuid") && !x->id[0])) js_text(v, end, x->id, sizeof x->id);
    else if (!strcmp(key, "name")) js_text(v, end, x->name, sizeof x->name);
    else if (!strcmp(key, "url")) js_text(v, end, x->url, sizeof x->url);
    else if (!strcmp(key, "description")) js_text(v, end, x->desc, sizeof x->desc);
    else if (!strcmp(key, "thumbnailPath") || (!strcmp(key, "thumbnailUrl") && !x->thumb[0])) js_text(v, end, x->thumb, sizeof x->thumb);
    else if (!strcmp(key, "previewPath")) js_text(v, end, x->prev, sizeof x->prev);
    else if (!strcmp(key, "duration")) { js_text(v, end, b, sizeof b); x->dur = atoi(b); }
    else if (!strcmp(key, "isLive")) { js_text(v, end, b, sizeof b); x->live = !strcmp(b, "true"); }
    else if (!strcmp(key, "video") && v < end && *v == '{') x->video = v;
    else if (!strcmp(key, "streamingPlaylists") && v < end && *v == '[') x->sp = v;
    else if (!strcmp(key, "files") && v < end && *v == '[') x->files = v;
}
typedef struct { const char *data; int total; } PtTop;
static void pt_top(void *ctx, const char *key, const char *v, const char *end)
{
    PtTop *t = ctx;
    if (!strcmp(key, "data") && v < end && *v == '[') t->data = v;
    else if (!strcmp(key, "total")) t->total = atoi(v);
}
int pt_is_list(const char *json, size_t len)
{
    PtTop t = { NULL, -1 };
    const char *end = json + len, *p = js_ws(json, end);
    return p < end && *p == '{' && js_object(p, end, pt_top, &t) && t.data && t.total >= 0;
}
/* a list's answer as cards; next: the address of the next part ("" = none). url: what was asked */
int pt_list(const char *json, size_t len, const char *url, WebCard *out, int max, char *next, size_t ncap)
{
    PtTop t = { NULL, 0 };
    const char *end = json + len;
    int n = 0, seen = 0;
    if (ncap) next[0] = 0;
    js_object(json, end, pt_top, &t);
    if (!t.data) return 0;
    char home[IPTV_URL_MAX];
    web_home(url, home, sizeof home);
    PtVideo *x = malloc(sizeof *x);
    for (const char *p = t.data + 1; x && p; ) {
        p = js_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p = js_skip(p, end); continue; }
        memset(x, 0, sizeof *x);
        p = js_object(p, end, pt_member, x);
        if (x->video) { const char *v = x->video; memset(x, 0, sizeof *x); js_object(v, end, pt_member, x); }   /* (a playlist's item) */
        seen++;
        if (n >= max || !x->id[0] || !x->name[0]) continue;
        WebCard *c = &out[n];
        memset(c, 0, sizeof *c);
        if (pt_index(url)) {                                 /* 1.2.12: the video is on its own site */
            if (strncasecmp(x->url, "http", 4)) continue;
            snprintf(c->url, sizeof c->url, "%s", x->url);
        } else if (snprintf(c->url, sizeof c->url, "%sw/%s", home, x->id) >= (int)sizeof c->url) continue;
        char d[24] = "";
        if (x->live) snprintf(d, sizeof d, " \xC2\xB7 LIVE");
        else if (x->dur >= 3600) snprintf(d, sizeof d, " \xC2\xB7 %d:%02d:%02d", x->dur / 3600 % 1000, x->dur / 60 % 60, x->dur % 60);
        else if (x->dur > 0) snprintf(d, sizeof d, " \xC2\xB7 %d:%02d", x->dur / 60, x->dur % 60);
        size_t room = sizeof c->title - 1 - strlen(d), k = strlen(x->name);
        if (k > room) { k = room; while (k && (x->name[k] & 0xC0) == 0x80) k--; }
        memcpy(c->title, x->name, k);
        snprintf(c->title + k, sizeof c->title - k, "%s", d);
        if (x->thumb[0] || x->prev[0]) web_resolve(home, x->thumb[0] ? x->thumb : x->prev, c->img, sizeof c->img);
        c->q = 3;
        n++;
    }
    free(x);
    const char *s = strstr(url, "start=");
    int at = s ? atoi(s + 6) : 0;
    if (s && seen && at + seen < t.total && at + seen < 5000) {
        const char *r = s + 6 + strspn(s + 6, "0123456789");
        if (snprintf(next, ncap, "%.*sstart=%d%s", (int)(s - url), url, at + seen, r) >= (int)ncap) next[0] = 0;
    }
    return n;
}
/* one video's data into the scan (its HLS playlist, else its best file up to 720p, else 1080p). 1 = it has one */
int pt_video(const char *json, size_t len, const char *url, WebScan *s)
{
    PtVideo *x = calloc(1, sizeof *x);
    const char *end = json + len;
    int before = s->n;
    if (!x || !js_object(json, end, pt_member, x)) { free(x); return 0; }
    char best[IPTV_URL_MAX] = "";
    for (int k = 0; k < 2 && !x->pl[0]; k++) {
        const char *p = k ? x->files : x->sp;
        for (p = p ? p + 1 : NULL; p && !x->pl[0]; ) {
            p = js_ws(p, end);
            if (p >= end || *p == ']') break;
            if (*p != '{') { p++; continue; }
            x->file[0] = 0;
            x->res = 0;
            p = js_object(p, end, pt_file_member, x);
            if (!k || !x->file[0] || x->res > 1080 || video_kind(x->file) != WV_FILE) continue;
            int sc = x->res <= 720 ? 2000 + x->res : 2000 - x->res;
            if (sc > x->best) { x->best = sc; memcpy(best, x->file, sizeof best); }
        }
    }
    if (!s->title[0]) snprintf(s->title, sizeof s->title, "%.*s", (int)sizeof s->title - 1, x->name);
    if (!s->plot[0]) { html_text(x->desc); snprintf(s->plot, sizeof s->plot, "%s", x->desc); }
    if (!s->poster[0] && (x->prev[0] || x->thumb[0])) web_resolve(url, x->prev[0] ? x->prev : x->thumb, s->poster, sizeof s->poster);
    const char *u = x->pl[0] ? x->pl : best;
    if (u[0]) add_video(s, url, u, strlen(u), x->pl[0] ? WV_HLS : WV_FILE, NULL);
    free(x);
    return s->n > before;
}
static void pt_cap_member(void *ctx, const char *key, const char *v, const char *end)
{
    PtVideo *x = ctx;
    if (!strcmp(key, "fileUrl") || (!strcmp(key, "captionPath") && !x->file[0])) js_text(v, end, x->file, sizeof x->file);
}
void pt_captions(const char *json, size_t len, const char *url, WebScan *s)
{
    PtTop t = { NULL, 0 };
    const char *end = json + len;
    PtVideo *x = calloc(1, sizeof *x);
    js_object(json, end, pt_top, &t);
    for (const char *p = t.data ? t.data + 1 : NULL; x && p; ) {
        p = js_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p != '{') { p++; continue; }
        x->file[0] = 0;
        p = js_object(p, end, pt_cap_member, x);
        if (x->file[0]) add_video(s, url, x->file, strlen(x->file), 0, NULL);
    }
    free(x);
}

/* ---- feeds: RSS / Atom, podcasts ---- */
int web_is_feed(const char *b, size_t len)
{
    const char *end = b + (len > 4096 ? 4096 : len);
    if (len > 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) b += 3;
    b = js_ws(b, end);
    if (b >= end || *b != '<' || ci_find(b, end, "<html")) return 0;
    return ci_find(b, end, "<rss") || ci_find(b, end, "<feed") || ci_find(b, end, "<rdf:RDF");
}
/* the feed a page names; not the one of its comments. 1 = found */
int web_feed_link(const char *html, size_t len, const char *base, char *out, size_t cap)
{
    const char *end = html + len;
    char a[IPTV_URL_MAX * 2], b[200];
    for (const char *p = html; (p = ci_find(p, end, "<link")); p += 5) {
        const char *te = memchr(p, '>', (size_t)(end - p));
        if (!te) break;
        if (!tag_attr(p + 1, te, "type", b, sizeof b) || (!ci_str(b, "rss+xml") && !ci_str(b, "atom+xml"))) continue;
        if (!tag_attr(p + 1, te, "rel", b, sizeof b) || !ci_str(b, "alternate")) continue;
        if (tag_attr(p + 1, te, "title", b, sizeof b) && (ci_str(b, "comment") || ci_str(b, "yorum"))) continue;
        if (!tag_attr(p + 1, te, "href", a, sizeof a) || !a[0] || ci_str(a, "comment")) continue;
        char u[IPTV_URL_MAX * 2], full[IPTV_URL_MAX * 2];
        unescape_url(a, strlen(a), u, sizeof u);
        web_resolve(base, u, full, sizeof full);
        if (strncasecmp(full, "http", 4) || strlen(full) >= cap) continue;
        memcpy(out, full, strlen(full) + 1);
        return 1;
    }
    return 0;
}
/* <name ...>: where it starts in [p, end) (a whole name), *te its '>' */
static const char *xml_tag(const char *p, const char *end, const char *name, const char **te)
{
    size_t n = strlen(name);
    for (; p < end && (p = memchr(p, '<', (size_t)(end - p))); p++) {
        if (end - p > 9 && !memcmp(p, "<![CDATA[", 9)) { const char *q = ci_find(p, end, "]]>"); if (!q) return NULL; p = q; continue; }
        if ((size_t)(end - p) <= n + 1 || strncasecmp(p + 1, name, n) || !(isspace((unsigned char)p[n + 1]) || p[n + 1] == '>' || p[n + 1] == '/')) continue;
        char q = 0;
        for (const char *e = p + n + 1; e < end; e++) {      /* (a '>' may stand in an attribute) */
            if (q) { if (*e == q) q = 0; }
            else if (*e == '"' || *e == '\'') q = *e;
            else if (*e == '>') { *te = e; return p; }
        }
        return NULL;
    }
    return NULL;
}
static int xml_text(const char *p, const char *end, const char *name, char *out, size_t cap)
{
    const char *te;
    out[0] = 0;
    char close[48];
    snprintf(close, sizeof close, "</%s", name);
    if (!(p = xml_tag(p, end, name, &te)) || te[-1] == '/') return 0;
    te++;
    const char *ce = NULL;
    for (const char *q = te; q < end; q++) {
        if (*q != '<') continue;
        if (end - q > 9 && !memcmp(q, "<![CDATA[", 9)) { q = ci_find(q, end, "]]>"); if (!q) return 0; continue; }
        if (!strncasecmp(q, close, strlen(close))) { ce = q; break; }
    }
    if (!ce) return 0;
    size_t room = (size_t)(ce - te) + 1;
    if (room > 6000) room = 6000;                            /* (a whole article: its beginning) */
    char *b = malloc(room);
    if (!b) return 0;
    size_t o = 0;
    for (const char *q = te; q < ce && o + 1 < room; ) {
        if (ce - q > 9 && !memcmp(q, "<![CDATA[", 9)) { q += 9; continue; }
        if (ce - q >= 3 && !memcmp(q, "]]>", 3)) { q += 3; continue; }
        b[o++] = *q++;
    }
    b[o] = 0;
    html_text(b);
    if (strchr(b, '<') || strchr(b, '&')) html_text(b);      /* (HTML written as text) */
    if (o >= cap) { o = strlen(b); if (o >= cap) { o = cap - 1; while (o && (b[o] & 0xC0) == 0x80) o--; b[o] = 0; } }
    snprintf(out, cap, "%s", b);
    free(b);
    return out[0] != 0;
}
static int media_kind(const char *url, const char *type)     /* a feed's file: WV_*, 0 = not one the Vita plays */
{
    size_t n = strcspn(url, "?#");
    if (ci_str(type, "torrent") || ci_str(type, "image") || ci_str(type, "webm") || ci_str(type, "ogg") || ci_str(type, "opus")) return 0;
    if (ci_str(type, "mpegurl")) return WV_HLS;
    int k = video_kind(url);
    if (k) return k == WV_FILE || k == WV_HLS ? k : 0;
    if (n > 4 && (!strncasecmp(url + n - 4, ".mp3", 4) || !strncasecmp(url + n - 4, ".m4a", 4))) return WV_FILE;
    if (ci_str(type, "video/") || ci_str(type, "audio/mpeg") || ci_str(type, "audio/mp") || ci_str(type, "m4a") || ci_str(type, "audio/aac")) return WV_FILE;
    return 0;
}
int web_feed(const char *xml, size_t len, const char *base, WebFeedItem *out, int max, char *title, size_t tcap)
{
    const char *end = xml + len, *te, *p = NULL;
    char a[IPTV_URL_MAX * 2], b[200], img[IPTV_URL_MAX] = "", full[IPTV_URL_MAX * 2];
    const char *item = "item";
    if (!(p = xml_tag(xml, end, item, &te))) { item = "entry"; p = xml_tag(xml, end, item, &te); }
    const char *head = p ? p : end, *t2;
    xml_text(xml, head, "title", title, tcap);
    const char *h = xml_tag(xml, head, "itunes:image", &t2);
    if (h && tag_attr(h + 1, t2, "href", a, sizeof a)) { unescape_url(a, strlen(a), full, sizeof full); web_resolve(base, full, img, sizeof img); }
    else if ((h = xml_tag(xml, head, "image", &t2)) && xml_text(t2, head, "url", a, sizeof a)) web_resolve(base, a, img, sizeof img);
    char close[12];
    snprintf(close, sizeof close, "</%s>", item);
    int n = 0;
    while (p && n < max) {
        const char *ie = te;
        for (;; ie++) {                                      /* its end, not one written in its text */
            ie = ie < end ? memchr(ie, '<', (size_t)(end - ie)) : NULL;
            if (!ie) { ie = end; break; }
            if (end - ie > 9 && !memcmp(ie, "<![CDATA[", 9)) { const char *q = ci_find(ie, end, "]]>"); if (!q) { ie = end; break; } ie = q; continue; }
            if ((size_t)(end - ie) >= strlen(close) && !strncasecmp(ie, close, strlen(close))) break;
        }
        WebFeedItem *it = &out[n];
        memset(it, 0, sizeof *it);
        int best = -1;
        static const char *const T3[] = { "enclosure", "media:content", "link" };
        for (int k = 0; k < 3; k++)
            for (const char *q = te; (q = xml_tag(q, ie, T3[k], &t2)); q = t2) {
                if (k == 2 && (!tag_attr(q + 1, t2, "rel", b, sizeof b) || strcasecmp(b, "enclosure"))) continue;
                if (!tag_attr(q + 1, t2, k == 2 ? "href" : "url", a, sizeof a)) continue;
                char type[64], hh[16];
                tag_attr(q + 1, t2, "type", type, sizeof type);
                tag_attr(q + 1, t2, "height", hh, sizeof hh);
                unescape_url(a, strlen(a), full, sizeof full);
                trim(full);
                web_resolve(base, full, a, sizeof a);
                int kind = strncasecmp(a, "http", 4) || strlen(a) >= sizeof it->url ? 0 : media_kind(a, type), y = atoi(hh);
                int sc = kind == WV_HLS ? 3000 : y > 1080 ? 1 : y > 720 ? 1000 - y / 2 : 1000 + y;   /* (several sizes: up to 720p) */
                if (!kind || sc <= best) continue;
                best = sc;
                it->kind = kind;
                memcpy(it->url, a, strlen(a) + 1);
            }
        if (!it->kind) {                                     /* no file: the page it is about */
            if (!xml_text(te, ie, "link", a, sizeof a)) {
                for (const char *q = te; (q = xml_tag(q, ie, "link", &t2)); q = t2)
                    if ((!tag_attr(q + 1, t2, "rel", b, sizeof b) || !strcasecmp(b, "alternate")) && tag_attr(q + 1, t2, "href", a, sizeof a)) break;
            }
            unescape_url(a, strlen(a), full, sizeof full);
            web_resolve(base, full, a, sizeof a);
            if (!strncasecmp(a, "http", 4) && strlen(a) < sizeof it->url && !host_in(a, "youtube.com") && !host_in(a, "youtu.be")) memcpy(it->url, a, strlen(a) + 1);
        }
        if (!xml_text(te, ie, "title", it->title, sizeof it->title)) xml_text(te, ie, "itunes:title", it->title, sizeof it->title);
        if (!it->title[0]) xml_text(te, ie, "description", it->title, sizeof it->title);
        if (xml_text(te, ie, "itunes:duration", b, sizeof b)) it->dur_s = secs_of(b);
        if (xml_text(te, ie, "pubDate", b, sizeof b)) {      /* "Tue, 23 Dec 2026 10:00:00 GMT" */
            const char *d = strchr(b, ',');
            d = d ? d + 1 : b;
            while (*d == ' ') d++;
            const char *e = d;
            for (int w = 0; *e && !(*e == ' ' && ++w == 3); e++) ;
            snprintf(it->date, sizeof it->date, "%.*s", (int)(e - d), d);
        } else if (xml_text(te, ie, "published", b, sizeof b) || xml_text(te, ie, "updated", b, sizeof b) || xml_text(te, ie, "dc:date", b, sizeof b)) snprintf(it->date, sizeof it->date, "%.10s", b);
        if (!xml_text(te, ie, "itunes:summary", it->plot, sizeof it->plot) && !xml_text(te, ie, "description", it->plot, sizeof it->plot) && !xml_text(te, ie, "summary", it->plot, sizeof it->plot))
            xml_text(te, ie, "media:description", it->plot, sizeof it->plot);
        if ((h = xml_tag(te, ie, "itunes:image", &t2)) && tag_attr(h + 1, t2, "href", a, sizeof a)) ;
        else if (!((h = xml_tag(te, ie, "media:thumbnail", &t2)) && tag_attr(h + 1, t2, "url", a, sizeof a))) a[0] = 0;
        if (a[0]) { unescape_url(a, strlen(a), full, sizeof full); web_resolve(base, full, it->img, sizeof it->img); }
        else memcpy(it->img, img, sizeof img);
        if (it->url[0] && it->title[0]) n++;
        p = ie < end ? xml_tag(ie, end, item, &te) : NULL;
    }
    return n;
}

/* ================================================================ 1.2.13 ================ */

/* ---- MediaCMS (docs.mediacms.io, its API as in files/serializers.py), a program many video sites run ---- */
int mc_site(const char *html, size_t len) { return ci_find(html, html + len, "window.MediaCMS") != NULL || ci_find(html, html + len, "MediaCMS[mediacms]") != NULL; }
static void q_value(const char *q, const char *name, char *out, size_t cap)   /* "?name=" / "&name=": as written */
{
    size_t n = strlen(name);
    out[0] = 0;
    for (const char *p = q; p && *p; p = strpbrk(p + 1, "?&"))
        if ((*p == '?' || *p == '&') && !strncmp(p + 1, name, n) && p[n + 1] == '=') { snprintf(out, cap, "%.*s", (int)strcspn(p + n + 2, "&#"), p + n + 2); return; }
}
int mc_api(const char *url, char *out, size_t cap)           /* as pt_api */
{
    char home[IPTV_URL_MAX], v[200], c[120];
    web_home(url, home, sizeof home);
    const char *p = strstr(url, "://");
    if (!p) return 0;
    p += 3;
    p += strcspn(p, "/?#");
    if (*p == '/') p++;
    size_t n = strcspn(p, "?#");
    const char *q = p + n;
    while (n && p[n - 1] == '/') n--;
#define MC_IS(x) (n == sizeof(x) - 1 && !strncmp(p, x, sizeof(x) - 1))
    if (MC_IS("view") || MC_IS("embed")) {
        q_value(q, "m", v, sizeof v);
        if (!v[0] || strlen(v) != id_len(v)) return 0;
        snprintf(out, cap, "%sapi/v1/media/%s", home, v);
        return 2;
    }
    if (MC_IS("search")) {
        q_value(q, "q", v, sizeof v);
        q_value(q, "c", c, sizeof c);
        if (v[0]) snprintf(out, cap, "%sapi/v1/search?q=%s", home, v);
        else if (c[0]) snprintf(out, cap, "%sapi/v1/search?c=%s", home, c);
        else { q_value(q, "t", c, sizeof c); if (!c[0]) return 0; snprintf(out, cap, "%sapi/v1/search?t=%s", home, c); }
        return 1;
    }
    if (!n || MC_IS("latest")) { snprintf(out, cap, "%sapi/v1/media?show=latest", home); return 1; }
    if (MC_IS("featured") || MC_IS("recommended")) { snprintf(out, cap, "%sapi/v1/media?show=%.*s", home, (int)n, p); return 1; }
    if (n > 5 && !strncmp(p, "user/", 5)) {
        const char *u = p + 5;
        size_t k = 0;
        while (u + k < p + n && u[k] != '/') k++;
        snprintf(out, cap, "%sapi/v1/media?author=%.*s", home, (int)k, u);
        return 1;
    }
    return 0;
}
int mc_search(const char *url, char *out, size_t cap)
{
    char home[IPTV_URL_MAX];
    web_home(url, home, sizeof home);
    int n = snprintf(out, cap, "%sapi/v1/search?q=%%s", home);
    return n > 0 && (size_t)n < cap;
}
typedef struct { const char *res; char next[IPTV_URL_MAX]; int count; } McTop;
static void mc_top(void *ctx, const char *key, const char *v, const char *end)
{
    McTop *t = ctx;
    if (!strcmp(key, "results") && v < end && *v == '[') t->res = v;
    else if (!strcmp(key, "next") && v < end && *v == '"') js_text(v, end, t->next, sizeof t->next);
    else if (!strcmp(key, "count")) t->count = 1;
}
int mc_is_list(const char *json, size_t len)
{
    McTop *t = calloc(1, sizeof *t);
    const char *end = json + len, *p = js_ws(json, end);
    int ok = t && p < end && *p == '{' && js_object(p, end, mc_top, t) && t->res && t->count;
    free(t);
    return ok;
}
typedef struct {
    char url[IPTV_URL_MAX], title[IPTV_NAME_MAX * 2], thumb[400], poster[400], desc[480], type[16], orig[600];
    int dur;
    const char *hls, *enc, *subs;
} McItem;
static void mc_member(void *ctx, const char *key, const char *v, const char *end)
{
    McItem *x = ctx;
    char b[32];
    if (!strcmp(key, "url")) js_text(v, end, x->url, sizeof x->url);
    else if (!strcmp(key, "title")) js_text(v, end, x->title, sizeof x->title);
    else if (!strcmp(key, "description")) js_text(v, end, x->desc, sizeof x->desc);
    else if (!strcmp(key, "thumbnail_url") && *v == '"') js_text(v, end, x->thumb, sizeof x->thumb);
    else if (!strcmp(key, "poster_url") && *v == '"') js_text(v, end, x->poster, sizeof x->poster);
    else if (!strcmp(key, "media_type")) js_text(v, end, x->type, sizeof x->type);
    else if (!strcmp(key, "original_media_url") && *v == '"') js_text(v, end, x->orig, sizeof x->orig);
    else if (!strcmp(key, "duration")) { js_text(v, end, b, sizeof b); x->dur = atoi(b); }
    else if (!strcmp(key, "hls_info") && *v == '{') x->hls = v;
    else if (!strcmp(key, "encodings_info") && *v == '{') x->enc = v;
    else if (!strcmp(key, "subtitles_info") && *v == '[') x->subs = v;
}
static void same_scheme(const char *home, char *u, size_t cap)   /* (behind a proxy the site writes http:// for itself) */
{
    if (!strncasecmp(home, "https://", 8) && !strncasecmp(u, "http://", 7) && !strncasecmp(home + 8, u + 7, strlen(home + 8)) && strlen(u) + 1 < cap) {
        memmove(u + 5, u + 4, strlen(u + 4) + 1);
        u[4] = 's';
    }
}
static void title_dur(char *out, size_t cap, const char *name, const char *d)
{
    size_t room = cap - 1 - strlen(d), k = strlen(name);
    if (k > room) { k = room; while (k && ((unsigned char)name[k] & 0xC0) == 0x80) k--; }
    memcpy(out, name, k);
    snprintf(out + k, cap - k, "%s", d);
}
static void dur_text(int s, char *d, size_t cap)
{
    if (s >= 3600) snprintf(d, cap, " \xC2\xB7 %d:%02d:%02d", s / 3600 % 1000, s / 60 % 60, s % 60);
    else if (s > 0) snprintf(d, cap, " \xC2\xB7 %d:%02d", s / 60, s % 60);
    else d[0] = 0;
}
int mc_list(const char *json, size_t len, const char *url, WebCard *out, int max, char *next, size_t ncap)
{
    McTop *t = calloc(1, sizeof *t);
    McItem *x = malloc(sizeof *x);
    const char *end = json + len;
    char home[IPTV_URL_MAX];
    int n = 0;
    if (ncap) next[0] = 0;
    web_home(url, home, sizeof home);
    if (t) js_object(json, end, mc_top, t);
    for (const char *p = t && x && t->res ? t->res + 1 : NULL; p && n < max; ) {
        p = js_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p = js_skip(p, end); continue; }
        memset(x, 0, sizeof *x);
        p = js_object(p, end, mc_member, x);
        if (!x->title[0] || !x->url[0] || (x->type[0] && strcmp(x->type, "video") && strcmp(x->type, "audio"))) continue;
        WebCard *c = &out[n++];
        memset(c, 0, sizeof *c);
        web_resolve(home, x->url, c->url, sizeof c->url);
        same_scheme(home, c->url, sizeof c->url);
        char d[24];
        dur_text(x->dur, d, sizeof d);
        title_dur(c->title, sizeof c->title, x->title, d);
        if (x->thumb[0]) { web_resolve(home, x->thumb, c->img, sizeof c->img); same_scheme(home, c->img, sizeof c->img); }
        c->q = 3;
    }
    if (t && t->next[0]) {
        web_resolve(home, t->next, next, ncap);
        same_scheme(home, next, ncap);
        if (strncmp(next, home, strlen(home)) || strlen(t->next) >= ncap) next[0] = 0;
    }
    free(t);
    free(x);
    return n;
}
typedef struct { char url[600], ok[16]; } McEnc;
static void mc_enc(void *ctx, const char *key, const char *v, const char *end)
{
    McEnc *e = ctx;
    if (!strcmp(key, "url") && *v == '"') js_text(v, end, e->url, sizeof e->url);
    else if (!strcmp(key, "status")) js_text(v, end, e->ok, sizeof e->ok);
}
typedef struct { char best[600]; int score; } McBest;
static void mc_res(void *ctx, const char *key, const char *v, const char *end)   /* {"720": {"h264": {"url": ...}}} */
{
    McBest *b = ctx;
    int y = atoi(key);
    const char *h = *v == '{' ? js_find_key(v, js_skip(v, end) ? js_skip(v, end) : end, "h264") : NULL;
    McEnc e = { "", "" };
    if (!h || *h != '{' || !js_object(h, end, mc_enc, &e) || !e.url[0] || (e.ok[0] && strcmp(e.ok, "success"))) return;
    int sc = y > 1080 ? 0 : y > 720 ? 1500 - y : y ? 1000 + y : 900;
    if (sc > b->score) { b->score = sc; memcpy(b->best, e.url, sizeof b->best); }
}
int mc_video(const char *json, size_t len, const char *url, WebScan *s)
{
    McItem *x = calloc(1, sizeof *x);
    const char *end = json + len;
    int before = s->n;
    if (!x || !js_object(json, end, mc_member, x)) { free(x); return 0; }
    McBest b = { "", 0 };
    char m[600] = "";
    if (x->hls) { const char *e2 = js_skip(x->hls, end), *f = js_find_key(x->hls, e2 ? e2 : end, "master_file"); if (f && *f == '"') js_text(f, end, m, sizeof m); }
    if (!m[0] && x->enc) js_object(x->enc, end, mc_res, &b);
    if (!s->title[0]) snprintf(s->title, sizeof s->title, "%.*s", (int)sizeof s->title - 1, x->title);
    if (!s->plot[0]) { html_text(x->desc); snprintf(s->plot, sizeof s->plot, "%s", x->desc); }
    if (!s->poster[0] && (x->poster[0] || x->thumb[0])) web_resolve(url, x->poster[0] ? x->poster : x->thumb, s->poster, sizeof s->poster);
    const char *u = m[0] ? m : b.best[0] ? b.best : x->orig;
    if (u[0]) add_video(s, url, u, strlen(u), m[0] ? WV_HLS : WV_FILE, NULL);
    for (const char *p = x->subs ? x->subs + 1 : NULL; p; ) {
        p = js_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p != '{') { p++; continue; }
        const char *e2 = js_skip(p, end), *f = js_find_key(p, e2 ? e2 : end, "src");
        if (f && *f == '"') { js_text(f, end, m, sizeof m); add_video(s, url, m, strlen(m), 0, NULL); }
        p = e2;
    }
    free(x);
    return s->n > before;
}

/* ---- Owncast: one live channel of its own; /api/status says whether it is on ---- */
int oc_site(const char *html, size_t len)
{
    const char *end = html + len;
    return ci_find(html, end, "/embed/video") && ci_find(html, end, "/hls/stream.m3u8");
}
int oc_status(const char *json, size_t len)                  /* 1 on, 0 off, -1 not Owncast's answer */
{
    const char *end = json + len, *p = js_ws(json, end), *o;
    if (p >= end || *p != '{' || !js_find_key(p, end, "versionNumber") || !(o = js_find_key(p, end, "online"))) return -1;
    return *o == 't';
}

/* ---- Jellyfin: the user's own media server (api.jellyfin.org) ---- */
void jf_base(const char *url, char *out, size_t cap)         /* ".../web/index.html#/home" -> without it, without a last "/" */
{
    snprintf(out, cap, "%s%s", strstr(url, "://") ? "" : "http://", url);
    char *w = strstr(out, "/web/");
    if (w) *w = 0;
    out[strcspn(out, "?#")] = 0;
    size_t n = strlen(out);
    if (n > 4 && !strcmp(out + n - 4, "/web")) out[n -= 4] = 0;
    while (n && out[n - 1] == '/') out[--n] = 0;
}
static size_t js_quote(char *o, size_t cap, const char *s)
{
    size_t n = 0;
    for (; *s && n + 7 < cap; s++) {
        if (*s == '"' || *s == '\\') { o[n++] = '\\'; o[n++] = *s; }
        else if ((unsigned char)*s < 32) n += (size_t)snprintf(o + n, cap - n, "\\u%04x", *s);
        else o[n++] = *s;
    }
    o[n] = 0;
    return n;
}
void jf_login_body(const char *user, const char *pass, char *out, size_t cap)
{
    char u[IPTV_CRED_MAX * 2], p[IPTV_CRED_MAX * 2];
    js_quote(u, sizeof u, user);
    js_quote(p, sizeof p, pass);
    snprintf(out, cap, "{\"Username\":\"%s\",\"Pw\":\"%s\"}", u, p);
}
typedef struct { char *tok, *uid; size_t tc, uc; } JfLog;
static void jf_uid(void *ctx, const char *key, const char *v, const char *end) { JfLog *l = ctx; if (!strcmp(key, "Id")) js_text(v, end, l->uid, l->uc); }
static void jf_log(void *ctx, const char *key, const char *v, const char *end)
{
    JfLog *l = ctx;
    if (!strcmp(key, "AccessToken") && *v == '"') js_text(v, end, l->tok, l->tc);
    else if (!strcmp(key, "User") && *v == '{') js_object(v, end, jf_uid, l);
}
int jf_login(const char *json, size_t len, char *tok, size_t tc, char *uid, size_t uc)   /* 1 = both are there */
{
    JfLog l = { tok, uid, tc, uc };
    tok[0] = uid[0] = 0;
    js_object(json, json + len, jf_log, &l);
    return tok[0] && uid[0] && strlen(tok) == id_len(tok) && strlen(uid) == id_len(uid);
}
typedef struct {
    char id[64], name[IPTV_NAME_MAX * 2], type[32], media[16], ctype[24], over[480], series[IPTV_NAME_MAX], cont[64];
    int folder, no, season, year, total;
    int64_t ticks;
    const char *items, *src, *img;
} JfItem;
static void jf_member(void *ctx, const char *key, const char *v, const char *end)
{
    JfItem *x = ctx;
    char b[40];
    if (!strcmp(key, "Id")) js_text(v, end, x->id, sizeof x->id);
    else if (!strcmp(key, "Name")) js_text(v, end, x->name, sizeof x->name);
    else if (!strcmp(key, "Type")) js_text(v, end, x->type, sizeof x->type);
    else if (!strcmp(key, "MediaType")) js_text(v, end, x->media, sizeof x->media);
    else if (!strcmp(key, "CollectionType")) js_text(v, end, x->ctype, sizeof x->ctype);
    else if (!strcmp(key, "Overview") && *v == '"') js_text(v, end, x->over, sizeof x->over);
    else if (!strcmp(key, "SeriesName") && *v == '"') js_text(v, end, x->series, sizeof x->series);
    else if (!strcmp(key, "Container") && *v == '"') js_text(v, end, x->cont, sizeof x->cont);
    else if (!strcmp(key, "IsFolder")) x->folder = *v == 't';
    else if (!strcmp(key, "IndexNumber")) x->no = atoi(v);
    else if (!strcmp(key, "ParentIndexNumber")) x->season = atoi(v);
    else if (!strcmp(key, "ProductionYear")) x->year = atoi(v);
    else if (!strcmp(key, "TotalRecordCount")) x->total = atoi(v);
    else if (!strcmp(key, "RunTimeTicks")) { js_text(v, end, b, sizeof b); x->ticks = strtoll(b, NULL, 10); }
    else if (!strcmp(key, "Items") && *v == '[') x->items = v;
    else if (!strcmp(key, "MediaSources") && *v == '[') x->src = v;
    else if (!strcmp(key, "ImageTags") && *v == '{') x->img = v;
}
/* the rows of a folder / the libraries / a search. url: what was asked (without the key). Returns how many */
int jf_items(const char *json, size_t len, const char *base, const char *uid, const char *url, WebCard *out, int max, char *next, size_t ncap)
{
    JfItem *t = calloc(1, sizeof *t), *x = malloc(sizeof *x);
    const char *end = json + len;
    int n = 0, seen = 0, flat = strstr(url, "earchTerm=") || strstr(url, "/Resume");
    if (ncap) next[0] = 0;
    if (t) js_object(json, end, jf_member, t);
    for (const char *p = t && x && t->items ? t->items + 1 : NULL; p; ) {
        p = js_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p = js_skip(p, end); continue; }
        memset(x, 0, sizeof *x);
        p = js_object(p, end, jf_member, x);
        seen++;
        if (n >= max || !x->id[0] || !x->name[0] || strlen(x->id) != id_len(x->id)) continue;
        if (!strcmp(x->ctype, "livetv") || !strcmp(x->ctype, "books") || !strcmp(x->ctype, "photos")) continue;
        if (!x->folder && strcmp(x->media, "Video") && strcmp(x->media, "Audio")) continue;
        WebCard *c = &out[n++];
        memset(c, 0, sizeof *c);
        if (x->folder) snprintf(c->url, sizeof c->url, "%s/Users/%s/Items?ParentId=%s&SortBy=IsFolder,ParentIndexNumber,IndexNumber,SortName&SortOrder=Ascending&StartIndex=0&Limit=%d", base, uid, x->id, JF_PAGE);
        else snprintf(c->url, sizeof c->url, "%s/Users/%s/Items/%s", base, uid, x->id);
        char d[40], nm[IPTV_NAME_MAX * 4] = "";
        dur_text(x->folder ? 0 : (int)(x->ticks / 10000000), d, sizeof d);
        if (!strcmp(x->type, "Episode")) {
            if (flat && x->series[0]) snprintf(nm, sizeof nm, "%s ", x->series);
            size_t o = strlen(nm);
            if (x->no && x->season) snprintf(nm + o, sizeof nm - o, "S%02dE%02d %s", x->season, x->no, x->name);
            else if (x->no) snprintf(nm + o, sizeof nm - o, "%d. %s", x->no, x->name);
            else snprintf(nm + o, sizeof nm - o, "%s", x->name);
        } else if (x->year && (!strcmp(x->type, "Movie") || !strcmp(x->type, "Series"))) snprintf(nm, sizeof nm, "%s (%d)", x->name, x->year);
        else snprintf(nm, sizeof nm, "%s", x->name);
        title_dur(c->title, sizeof c->title, nm, d);
        const char *ie = x->img ? js_skip(x->img, end) : NULL;
        if (ie && js_find_key(x->img, ie, "Primary")) snprintf(c->img, sizeof c->img, "%s/Items/%s/Images/Primary?maxHeight=360&quality=80&format=Jpg", base, x->id);
        c->q = 3;
    }
    const char *s = strstr(url, "StartIndex=");
    if (t && s && seen) {
        int at = atoi(s + 11) + seen;
        if (at < t->total && snprintf(next, ncap, "%.*sStartIndex=%d%s", (int)(s - url), url, at, s + 11 + strspn(s + 11, "0123456789")) >= (int)ncap) next[0] = 0;
    }
    free(t);
    free(x);
    return n;
}
typedef struct { char type[16], codec[24], lang[16], prof[48]; int w, h, bits, level, ext, idx, txt; } JfStream;
static void jf_stream(void *ctx, const char *key, const char *v, const char *end)
{
    JfStream *s = ctx;
    if (!strcmp(key, "Type")) js_text(v, end, s->type, sizeof s->type);
    else if (!strcmp(key, "Codec")) js_text(v, end, s->codec, sizeof s->codec);
    else if (!strcmp(key, "Language") && *v == '"') js_text(v, end, s->lang, sizeof s->lang);
    else if (!strcmp(key, "Profile") && *v == '"') js_text(v, end, s->prof, sizeof s->prof);
    else if (!strcmp(key, "Width")) s->w = atoi(v);
    else if (!strcmp(key, "Height")) s->h = atoi(v);
    else if (!strcmp(key, "BitDepth")) s->bits = atoi(v);
    else if (!strcmp(key, "Level")) s->level = atoi(v);
    else if (!strcmp(key, "Index")) s->idx = atoi(v);
    else if (!strcmp(key, "IsExternal")) s->ext = *v == 't';
    else if (!strcmp(key, "IsTextSubtitleStream")) s->txt = *v == 't';
}
typedef struct { char id[64], cont[64]; const char *st; } JfSrc;
static void jf_src(void *ctx, const char *key, const char *v, const char *end)
{
    JfSrc *s = ctx;
    if (!strcmp(key, "Id") && *v == '"') js_text(v, end, s->id, sizeof s->id);
    else if (!strcmp(key, "Container") && *v == '"') js_text(v, end, s->cont, sizeof s->cont);
    else if (!strcmp(key, "MediaStreams") && *v == '[') s->st = v;
}
static int in_list(const char *list, const char *w)          /* one of w's ("mov,mp4") is in "|a|b|" */
{
    char b[70];
    for (const char *p = w; *p; p += strspn(p, ",")) {
        size_t n = strcspn(p, ",");
        snprintf(b, sizeof b, "|%.*s|", (int)(n > 60 ? 60 : n), p);
        if (n && strstr(list, b)) return 1;
        p += n;
    }
    return 0;
}
/* one film / episode / song: its address into s: the file itself when the Vita plays it, else the server converts it (HLS,
 * H.264 720p). key: the access key. why (may be NULL): the reason it is converted, "" = it is not. 1 = ok */
int jf_item(const char *json, size_t len, const char *base, const char *key, WebScan *s, char *why, size_t wcap)
{
    JfItem *x = calloc(1, sizeof *x);
    const char *end = json + len;
    char w2[80] = "", u[IPTV_URL_MAX];
    int video = 0, vok = 1, na = 0, aok = 0, nsub = 0;
    JfSrc src = { "", "", NULL };
    struct { int idx, ext; char lang[16]; } sub[24];
    if (!x || !js_object(json, end, jf_member, x) || !x->id[0] || strlen(x->id) != id_len(x->id)) { free(x); return 0; }
    if (x->src) { const char *p = js_ws(x->src + 1, end); if (p < end && *p == '{') js_object(p, end, jf_src, &src); }
    if (!src.id[0] || strlen(src.id) != id_len(src.id)) snprintf(src.id, sizeof src.id, "%s", x->id);
    for (const char *p = src.st ? src.st + 1 : NULL; p; ) {
        p = js_ws(p, end);
        if (p >= end || *p == ']') break;
        if (*p != '{') { p++; continue; }
        JfStream t;
        memset(&t, 0, sizeof t);
        p = js_object(p, end, jf_stream, &t);
        for (char *c = t.codec; *c; c++) *c = (char)tolower((unsigned char)*c);
        if (!strcmp(t.type, "Video") && strcmp(t.codec, "mjpeg") && strcmp(t.codec, "png") && !video++) {
            if (!in_list("|h264|mpeg4|mpeg2video|mpeg1video|msmpeg4v3|", t.codec)) { vok = 0; snprintf(w2, sizeof w2, "%s", t.codec); }
            else if (t.bits > 8 || strstr(t.prof, "10") || strstr(t.prof, "4:")) { vok = 0; snprintf(w2, sizeof w2, "%s %s", t.codec, t.prof); }
            else if (t.w > 1920 || t.h > 1088) { vok = 0; snprintf(w2, sizeof w2, "%dx%d", t.w, t.h); }
        } else if (!strcmp(t.type, "Audio")) {
            na++;
            if (in_list("|aac|ac3|eac3|mp3|mp2|dts|dca|opus|vorbis|", t.codec)) aok = 1;
            else if (!w2[0]) snprintf(w2, sizeof w2, "%s", t.codec);
        } else if (!strcmp(t.type, "Subtitle") && t.txt && nsub < 24) {
            sub[nsub].idx = t.idx;
            sub[nsub].ext = t.ext;
            snprintf(sub[nsub++].lang, sizeof sub[0].lang, "%s", t.lang);
        }
    }
    const char *cont = src.cont[0] ? src.cont : x->cont;
    int song = !strcmp(x->media, "Audio") || (!video && na);
    int cok = song ? in_list("|mp3|m4a|mp4|aac|m4b|", cont) : in_list("|mkv|matroska|webm|mp4|mov|m4v|ts|mpegts|avi|flv|mpeg|mpg|vob|", cont);
    if (!cok && !w2[0]) snprintf(w2, sizeof w2, "%s", cont[0] ? cont : "?");
    int direct = cok && vok && (aok || !na);
    if (direct) { snprintf(u, sizeof u, "%s/%s/%s/stream?static=true&MediaSourceId=%s&ApiKey=%s", base, song ? "Audio" : "Videos", x->id, src.id, key); w2[0] = 0; }
    else if (song) snprintf(u, sizeof u, "%s/Audio/%s/main.m3u8?MediaSourceId=%s&AudioCodec=aac&AudioBitRate=192000&MaxAudioChannels=2&SegmentContainer=ts&DeviceId=vitaiptv&PlaySessionId=v%.30s&ApiKey=%s", base, x->id, src.id, x->id, key);
    else snprintf(u, sizeof u, "%s/Videos/%s/master.m3u8?MediaSourceId=%s&VideoCodec=h264&AudioCodec=aac&MaxHeight=720&VideoBitRate=3000000&AudioBitRate=160000&MaxAudioChannels=2"
                  "&SegmentContainer=ts&h264-profile=high&h264-level=41&h264-videobitdepth=8&DeviceId=vitaiptv&PlaySessionId=v%.15s&ApiKey=%s", base, x->id, src.id, x->id, key);
    if (strlen(u) + 1 >= sizeof u) { free(x); return 0; }
    if (why && wcap) snprintf(why, wcap, "%s", w2);
    if (s->n < WEB_MAX_VIDEOS) { WebVideo *v = &s->v[s->n++]; memset(v, 0, sizeof *v); snprintf(v->url, sizeof v->url, "%s", u); v->kind = direct ? WV_FILE : WV_HLS; }
    char nm[IPTV_NAME_MAX * 4];
    if (!strcmp(x->type, "Episode") && x->series[0]) {
        if (x->no && x->season) snprintf(nm, sizeof nm, "%s S%02dE%02d %s", x->series, x->season, x->no, x->name);
        else snprintf(nm, sizeof nm, "%s %s", x->series, x->name);
    } else snprintf(nm, sizeof nm, "%s", x->name);
    title_dur(s->title, sizeof s->title, nm, "");
    snprintf(s->plot, sizeof s->plot, "%s", x->over);
    snprintf(s->poster, sizeof s->poster, "%s/Items/%s/Images/Primary?maxHeight=360&quality=80&format=Jpg", base, x->id);
    for (int k = 0; k < nsub && s->nsubs < WEB_MAX_SUBS; k++)   /* (those inside a file that plays as it is come with it) */
        if (!direct || sub[k].ext)
            snprintf(s->subs[s->nsubs++], IPTV_URL_MAX, "%s/Videos/%s/%s/Subtitles/%d/0/Stream.srt?ApiKey=%s#lang=%s", base, x->id, src.id, sub[k].idx, key, sub[k].lang);
    free(x);
    return 1;
}

/* ================================================================ 1.2.14 ================ */

/* ---- open archives with an interface of their own: the NASA library (images-api.nasa.gov, no key; its documents), and
 * media.ccc.de (voctoweb's /public interface). Only when the user writes their address, as archive.org's ---- */
#define NASA_API "https://images-api.nasa.gov/"
#ifndef CCC_API
#define CCC_HOST "media.ccc.de"
#define CCC_WEB "https://media.ccc.de/"
#define CCC_API "https://api.media.ccc.de/public/"
#endif
#define CCC_PAGE 100
static int url_path(const char *url, const char **p, size_t *n, const char **q)   /* the path without its slashes, the query */
{
    const char *s = strstr(url, "://");
    if (!s) return 0;
    s += 3;
    s += strcspn(s, "/?#");
    while (*s == '/') s++;
    *n = strcspn(s, "?#");
    *q = s + *n;
    *p = s;
    while (*n && s[*n - 1] == '/') --*n;
    return 1;
}
int oa_site(const char *url)
{
    if (host_in(url, "images.nasa.gov") || host_in(url, "images-api.nasa.gov")) return OA_NASA;
    if (host_in(url, CCC_HOST)) return OA_CCC;
    return 0;
}
int oa_api(const char *url, char *out, size_t cap)           /* as pt_api */
{
    const char *p, *q;
    size_t n;
    char v[300];
    int site = oa_site(url);
    if (!site || !url_path(url, &p, &n, &q)) return 0;
    if (site == OA_CCC && oa_is_api(url)) {                  /* (a bookmark of such a list) */
        const char *e = url + sizeof CCC_API - 1;
        snprintf(out, cap, "%s", url);
        return strncmp(e, "events/", 7) || !strncmp(e + 7, "search?", 7) || !strncmp(e + 7, "recent?", 7) || !strncmp(e + 7, "popular?", 8) ? 1 : 2;
    }
#define OA_IS(x) (n == sizeof(x) - 1 && !strncmp(p, x, sizeof(x) - 1))
#define OA_IN(x) (n > sizeof(x) - 1 && !strncmp(p, x, sizeof(x) - 1) && !memchr(p + sizeof(x) - 1, '/', n - (sizeof(x) - 1)))
    if (site == OA_NASA) {
        if (host_in(url, "images-api.nasa.gov")) {
            snprintf(out, cap, "%s", url);
            return OA_IS("search") ? 1 : OA_IN("asset/") ? 2 : 0;
        }
        const char *id = OA_IN("details/") ? p + 8 : OA_IN("details-") ? p + 8 : OA_IN("video/") ? p + 6 : NULL;
        if (id) { snprintf(out, cap, NASA_API "asset/%.*s", (int)(p + n - id), id); return 2; }
        q_value(q, "q", v, sizeof v);
        if (!v[0]) q_value(q, "search", v, sizeof v);
        if (n && !v[0] && !OA_IS("search-results") && !OA_IS("search")) return 0;
        snprintf(out, cap, NASA_API "search?media_type=video%s%s", v[0] ? "&q=" : "", v);
        return 1;
    }
    if (OA_IN("v/")) { snprintf(out, cap, CCC_API "events/%.*s", (int)n - 2, p + 2); return 2; }
    if (OA_IN("c/")) { snprintf(out, cap, CCC_API "conferences/%.*s", (int)n - 2, p + 2); return 1; }
    q_value(q, "q", v, sizeof v);
    if (OA_IS("search") && v[0]) { snprintf(out, cap, CCC_API "events/search?per_page=%d&page=1&q=%s", CCC_PAGE, v); return 1; }
    if (!n || OA_IS("recent")) { snprintf(out, cap, CCC_API "events/recent?per_page=%d&page=1", CCC_PAGE); return 1; }
    if (OA_IS("popular")) { snprintf(out, cap, CCC_API "events/popular?per_page=%d&page=1", CCC_PAGE); return 1; }
    if (OA_IS("a") || OA_IS("b")) { snprintf(out, cap, CCC_API "conferences"); return 1; }
    return 0;
}
int oa_search(const char *url, char *out, size_t cap)
{
    int site = oa_site(url);
    if (!site) return 0;
    if (site == OA_NASA) snprintf(out, cap, "%s", NASA_API "search?media_type=video&q=%s");
    else snprintf(out, cap, CCC_API "events/search?per_page=%d&page=1&q=%%s", CCC_PAGE);
    return 1;
}
int oa_is_api(const char *url) { return !strncmp(url, NASA_API "search?", sizeof(NASA_API "search?") - 1) || !strncmp(url, CCC_API, sizeof CCC_API - 1); }
static void to_https(char *u, size_t cap)                    /* (the NASA library writes http:// and blanks in its addresses) */
{
    size_t n = strlen(u);
    if (!strncasecmp(u, "http://", 7) && n + 2 < cap) { memmove(u + 5, u + 4, n - 3); u[4] = 's'; n++; }
    for (char *p = u; *p; p++) if (*p == ' ' && n + 3 < cap) { memmove(p + 3, p + 1, strlen(p)); memcpy(p, "%20", 3); n += 2; }
}
typedef struct {
    char id[300], title[IPTV_NAME_MAX * 2], desc[480], date[16], img[IPTV_URL_MAX], url[IPTV_URL_MAX], type[16], conf[120], acr[80];
    int dur;
    const char *data, *links, *recs;
} OaItem;
static void oa_member(void *ctx, const char *key, const char *v, const char *end)
{
    OaItem *x = ctx;
    char b[32];
    if (!strcmp(key, "nasa_id") || !strcmp(key, "slug")) js_text(v, end, x->id, sizeof x->id);
    else if (!strcmp(key, "title")) js_text(v, end, x->title, sizeof x->title);
    else if (!strcmp(key, "description")) js_text(v, end, x->desc, sizeof x->desc);
    else if (!strcmp(key, "media_type")) js_text(v, end, x->type, sizeof x->type);
    else if (!strcmp(key, "date_created") || !strcmp(key, "release_date")) js_text(v, end, x->date, 11);
    else if ((!strcmp(key, "thumb_url") || !strcmp(key, "logo_url")) && *v == '"') js_text(v, end, x->img, sizeof x->img);
    else if (!strcmp(key, "poster_url") && *v == '"' && !x->img[0]) js_text(v, end, x->img, sizeof x->img);
    else if (!strcmp(key, "conference_title")) js_text(v, end, x->conf, sizeof x->conf);
    else if (!strcmp(key, "acronym")) js_text(v, end, x->acr, sizeof x->acr);
    else if (!strcmp(key, "duration")) { js_text(v, end, b, sizeof b); x->dur = atoi(b); }
    else if (!strcmp(key, "data") && *v == '[') x->data = v;
    else if (!strcmp(key, "links") && *v == '[') x->links = v;
    else if (!strcmp(key, "recordings") && *v == '[') x->recs = v;
}
typedef struct { char href[IPTV_URL_MAX], rel[24], render[16]; } OaLink;
static void oa_link(void *ctx, const char *key, const char *v, const char *end)
{
    OaLink *l = ctx;
    if (!strcmp(key, "href") && *v == '"') js_text(v, end, l->href, sizeof l->href);
    else if (!strcmp(key, "rel")) js_text(v, end, l->rel, sizeof l->rel);
    else if (!strcmp(key, "render")) js_text(v, end, l->render, sizeof l->render);
}
/* the objects of an array one by one: *p (after its '[') moves on; NULL = the end */
static const char *js_each(const char **p, const char *end)
{
    while (*p) {
        *p = js_ws(*p, end);
        if (*p >= end || **p == ']') return *p = NULL;
        if (**p == ',') { ++*p; continue; }
        const char *o = *p;
        *p = js_skip(o, end);
        if (*o == '{') return o;
    }
    return NULL;
}
typedef struct { const char *items, *links, *events, *confs, *col; } OaTop;
static void oa_top(void *ctx, const char *key, const char *v, const char *end)
{
    OaTop *t = ctx;
    (void)end;
    if (!strcmp(key, "collection") && *v == '{') t->col = v;
    else if (!strcmp(key, "items") && *v == '[') t->items = v;
    else if (!strcmp(key, "links") && *v == '[') t->links = v;
    else if (!strcmp(key, "events") && *v == '[') t->events = v;
    else if (!strcmp(key, "conferences") && *v == '[') t->confs = v;
}
int oa_list(const char *json, size_t len, const char *url, WebCard *out, int max, char *next, size_t ncap)
{
    const char *end = json + len, *o;
    OaTop t = { 0 };
    OaItem *x = malloc(sizeof *x);
    int n = 0, seen = 0;
    if (ncap) next[0] = 0;
    if (!x || !len || !js_object(json, end, oa_top, &t)) { free(x); return 0; }
    if (t.col) { t.items = t.links = NULL; js_object(t.col, end, oa_top, &t); }
    const char *arr = t.items ? t.items : t.events ? t.events : t.confs, *p = arr ? arr + 1 : NULL;
    while (n < max && p && (o = js_each(&p, end))) {
        char d[24], nm[IPTV_NAME_MAX * 2 + 24];
        memset(x, 0, sizeof *x);
        js_object(o, end, oa_member, x);
        seen++;
        if (x->data) {                                       /* the NASA library's: its words are one step deeper */
            const char *k = x->data + 1, *links = x->links, *q = js_each(&k, end);
            if (q) js_object(q, end, oa_member, x);
            if (x->type[0] && strcmp(x->type, "video") && strcmp(x->type, "audio")) continue;
            for (k = links ? links + 1 : NULL; k && (q = js_each(&k, end)); ) {
                OaLink l = { "", "", "" };
                js_object(q, end, oa_link, &l);
                if (l.href[0] && !strcmp(l.render, "image") && (!x->img[0] || strstr(l.href, "~thumb") || strstr(l.href, "~small"))) snprintf(x->img, sizeof x->img, "%s", l.href);
            }
            to_https(x->img, sizeof x->img);
        }
        const char *id = t.confs && arr == t.confs ? x->acr : x->id;
        if (!id[0] || !x->title[0]) continue;
        WebCard *c = &out[n];
        memset(c, 0, sizeof *c);
        char e[IPTV_URL_MAX];
        url_encode_q(id, e, sizeof e, 0);
        if ((size_t)snprintf(c->url, sizeof c->url, t.items ? "https://images.nasa.gov/details/%s" : arr == t.confs ? CCC_WEB "c/%s" : CCC_WEB "v/%s", e) >= sizeof c->url) continue;
        dur_text(x->dur, d, sizeof d);
        if (!d[0] && x->date[0] && arr != t.confs) snprintf(d, sizeof d, " \xC2\xB7 %.4s", x->date);
        snprintf(nm, sizeof nm, "%s", x->title);
        title_dur(c->title, sizeof c->title, nm, d);
        snprintf(c->img, sizeof c->img, "%s", x->img);
        c->q = 3;
        n++;
    }
    if (t.items) {
        for (p = t.links ? t.links + 1 : NULL; p && (o = js_each(&p, end)); ) {
            OaLink l = { "", "", "" };
            js_object(o, end, oa_link, &l);
            if (!strcmp(l.rel, "next") && strlen(l.href) + 1 < sizeof l.href) { to_https(l.href, sizeof l.href); if (oa_is_api(l.href)) snprintf(next, ncap, "%s", l.href); }
        }
    } else if (strstr(url, "per_page=") && seen >= CCC_PAGE) {   /* (the page's number goes on; a page that is not full is the last) */
        const char *g = strstr(url, "&page=");
        if (g && snprintf(next, ncap, "%.*s&page=%d%s", (int)(g - url), url, atoi(g + 6) + 1, g + 6 + strspn(g + 6, "0123456789")) >= (int)ncap) next[0] = 0;
    }
    free(x);
    return n;
}
typedef struct { char mime[40], url[IPTV_URL_MAX], lang[24]; int h, w; } OaRec;
static void oa_rec(void *ctx, const char *key, const char *v, const char *end)
{
    OaRec *r = ctx;
    char b[24];
    if (!strcmp(key, "mime_type")) js_text(v, end, r->mime, sizeof r->mime);
    else if (!strcmp(key, "recording_url") && *v == '"') js_text(v, end, r->url, sizeof r->url);
    else if (!strcmp(key, "language")) js_text(v, end, r->lang, sizeof r->lang);
    else if (!strcmp(key, "height")) { js_text(v, end, b, sizeof b); r->h = atoi(b); }
    else if (!strcmp(key, "width")) { js_text(v, end, b, sizeof b); r->w = atoi(b); }
}
static int size_score(int h) { return h > 1080 ? 1 : h > 720 ? 1500 - h : h ? 1000 + h : 900; }   /* up to 720p the bigger one first */
int oa_video(const char *json, size_t len, const char *url, WebScan *s)
{
    const char *end = json + len, *o, *p;
    int before = s->n, best = 0;
    char u[IPTV_URL_MAX] = "";
    if (oa_site(url) == OA_NASA) {                           /* the files of one: "ID~orig.mp4", "ID~medium.mp4", "ID.srt"... */
        static const struct { const char *t; int sc; } Z[] = { { "~medium.mp4", 9 }, { "~large.mp4", 8 }, { "~orig.mp4", 7 }, { "~mobile.mp4", 6 }, { "~small.mp4", 5 },
                                                               { "~preview.mp4", 1 }, { ".mp4", 4 }, { "~128k.mp3", 3 }, { ".mp3", 2 } };
        OaTop t = { 0 };
        if (!len || !js_object(json, end, oa_top, &t)) return 0;
        if (t.col) js_object(t.col, end, oa_top, &t);
        for (p = t.items ? t.items + 1 : NULL; p && (o = js_each(&p, end)); ) {
            OaLink l = { "", "", "" };
            js_object(o, end, oa_link, &l);
            to_https(l.href, sizeof l.href);
            size_t n = strlen(l.href);
            if (strncmp(l.href, "https://", 8)) continue;
            if (n > 4 && (!strcasecmp(l.href + n - 4, ".srt") || !strcasecmp(l.href + n - 4, ".vtt"))) add_video(s, url, l.href, n, 0, NULL);
            if (!s->poster[0] && n > 10 && !strcasecmp(l.href + n - 10, "~thumb.jpg")) snprintf(s->poster, sizeof s->poster, "%s", l.href);
            for (size_t k = 0; k < sizeof Z / sizeof Z[0]; k++)
                if (Z[k].sc > best && n > strlen(Z[k].t) && !strcasecmp(l.href + n - strlen(Z[k].t), Z[k].t)) { best = Z[k].sc; snprintf(u, sizeof u, "%s", l.href); break; }
        }
    } else {
        OaItem *x = calloc(1, sizeof *x);
        if (!x || !len || !js_object(json, end, oa_member, x)) { free(x); return 0; }
        if (!s->title[0]) snprintf(s->title, sizeof s->title, "%.*s", (int)sizeof s->title - 1, x->title);
        if (!s->plot[0]) { html_text(x->desc); snprintf(s->plot, sizeof s->plot, "%s", x->desc); }
        if (!s->poster[0]) snprintf(s->poster, sizeof s->poster, "%s", x->img);
        for (p = x->recs ? x->recs + 1 : NULL; p && (o = js_each(&p, end)); ) {
            OaRec r = { "", "", "", 0, 0 };
            js_object(o, end, oa_rec, &r);
            int sc = !strcmp(r.mime, "video/mp4") ? size_score(r.h) : !strcmp(r.mime, "audio/mpeg") ? 1 : 0;
            if (r.url[0] && sc > best) { best = sc; snprintf(u, sizeof u, "%s", r.url); }
            if (r.url[0] && (!strcmp(r.mime, "text/vtt") || !strcmp(r.mime, "application/x-subrip")) && strlen(r.url) + 12 < sizeof r.url && !strchr(r.url, '#')) {
                strcat(r.url, "#lang=");
                strncat(r.url, r.lang, 3);
                add_video(s, url, r.url, strlen(r.url), 0, NULL);
            }
        }
        free(x);
    }
    if (u[0]) add_video(s, url, u, strlen(u), WV_FILE, NULL);
    return s->n > before;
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
