/* 1.2.13: MPEG-DASH, see dash.h (ISO/IEC 23009-1: SegmentTemplate with numbers / a time line, SegmentList, SegmentBase) */
#include "dash.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---- XML: elements by their place ---- */
typedef struct { const char *a, *ae, *c, *ce; } El;          /* its attributes, its content (NULL a: no such element) */

static const char *find(const char *p, const char *e, const char *s)
{
    size_t n = strlen(s);
    for (; (size_t)(e - p) >= n && (p = memchr(p, s[0], (size_t)(e - p))) && (size_t)(e - p) >= n; p++) if (!memcmp(p, s, n)) return p;
    return NULL;
}
/* the next tag from p: *n its name, *ne the name's end, *te its '>'; kind 1 opens, 2 opens and closes, 3 closes */
static int tag(const char **pp, const char *e, const char **n, const char **ne, const char **te)
{
    const char *p = *pp;
    while (p < e && (p = memchr(p, '<', (size_t)(e - p)))) {
        if (e - p >= 4 && !memcmp(p, "<!--", 4)) { p = find(p + 4, e, "-->"); if (!p) return 0; p += 3; continue; }
        if (e - p >= 9 && !memcmp(p, "<![CDATA[", 9)) { p = find(p + 9, e, "]]>"); if (!p) return 0; p += 3; continue; }
        if (e - p >= 2 && (p[1] == '?' || p[1] == '!')) { p = memchr(p, '>', (size_t)(e - p)); if (!p) return 0; continue; }
        int close = e - p >= 2 && p[1] == '/';
        const char *q = p + 1 + close;
        *n = q;
        while (q < e && !isspace((unsigned char)*q) && *q != '>' && *q != '/') q++;
        *ne = q;
        for (char s = 0; q < e; q++) {
            if (s) { if (*q == s) s = 0; }
            else if (*q == '"' || *q == '\'') s = *q;
            else if (*q == '>') break;
        }
        if (q >= e) return 0;
        *te = q;
        *pp = q + 1;
        return close ? 3 : q[-1] == '/' ? 2 : 1;
    }
    return 0;
}
/* the k-th child called name in [c, ce) */
static El child(const El *in, const char *name, int k)
{
    El r = { 0 };
    const char *p = in->c, *n, *ne, *te;
    size_t nl = strlen(name);
    int depth = 0, kind;
    while (p && in->c && (kind = tag(&p, in->ce, &n, &ne, &te))) {
        if (kind == 3) { depth--; if (r.a && !depth) { r.ce = n - 2; return r; } if (depth < 0) break; continue; }
        if (!depth && !r.a && (size_t)(ne - n) == nl && !memcmp(n, name, nl) && k-- == 0) {
            r.a = ne;
            r.ae = te;
            r.c = r.ce = te + 1;
            if (kind == 2) return r;
        }
        if (kind == 1) depth++;
    }
    if (r.a) r.ce = in->ce;                                  /* (cut off) */
    return r;
}
static int attr(const El *x, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    out[0] = 0;
    for (const char *p = x->a; p && p < x->ae; ) {
        while (p < x->ae && (isspace((unsigned char)*p) || *p == '/')) p++;
        const char *n = p;
        while (p < x->ae && *p != '=' && !isspace((unsigned char)*p)) p++;
        const char *ne = p;
        while (p < x->ae && isspace((unsigned char)*p)) p++;
        if (p >= x->ae || *p != '=') { if (p == n) p++; continue; }
        p++;
        while (p < x->ae && isspace((unsigned char)*p)) p++;
        if (p >= x->ae || (*p != '"' && *p != '\'')) return 0;
        char q = *p++;
        const char *v = p;
        while (p < x->ae && *p != q) p++;
        if ((size_t)(ne - n) == nl && !memcmp(n, name, nl)) {
            size_t o = 0;
            for (; v < p && o + 1 < cap; ) {
                if (!strncmp(v, "&amp;", 5) && p - v >= 5) { out[o++] = '&'; v += 5; } else out[o++] = *v++;
            }
            out[o] = 0;
            return 1;
        }
        p++;
    }
    return 0;
}
static int64_t anum(const El *x, const char *name, int64_t dflt)
{
    char b[40];
    return x->a && attr(x, name, b, sizeof b) && b[0] ? strtoll(b, NULL, 10) : dflt;
}
static int text(const El *x, char *out, size_t cap)
{
    const char *a = x->c, *b = x->ce;
    size_t o = 0;
    while (a < b && isspace((unsigned char)*a)) a++;
    while (b > a && isspace((unsigned char)b[-1])) b--;
    while (a < b && o + 1 < cap) {
        if (b - a >= 5 && !memcmp(a, "&amp;", 5)) { out[o++] = '&'; a += 5; } else out[o++] = *a++;
    }
    out[o] = 0;
    return o > 0;
}
static int64_t dur_ms(const char *s)                         /* "PT1H2M3.5S", -1 = none */
{
    double t = 0;
    int tm = 0;
    if (*s != 'P') return -1;
    for (s++; *s; ) {
        if (*s == 'T') { tm = 1; s++; continue; }
        char *e;
        double v = strtod(s, &e);
        if (e == s || !*e) break;
        t += v * (*e == 'S' ? 1 : *e == 'H' ? 3600 : *e == 'D' ? 86400 : *e == 'M' ? (tm ? 60 : 2592000) : *e == 'Y' ? 31536000 : 0);
        s = e + 1;
    }
    return t < 9e12 ? (int64_t)(t * 1000 + 0.5) : -1;
}
static int64_t adur(const El *x, const char *name) { char b[64]; return attr(x, name, b, sizeof b) ? dur_ms(b) : -1; }
static int64_t date_ms(const char *s)                        /* "2026-12-25T10:00:00.5Z" / +03:00: UTC, ms since 1970 */
{
    int y, mo, d, h = 0, mi = 0, k = 0;
    double sec = 0;
    if (sscanf(s, "%d-%d-%dT%d:%d:%n", &y, &mo, &d, &h, &mi, &k) < 5 || !k) return -1;
    char *e;
    sec = strtod(s + k, &e);
    int yy = y - (mo <= 2), era = (yy >= 0 ? yy : yy - 399) / 400, yoe = yy - era * 400;
    int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t t = ((int64_t)era * 146097 + doe - 719468) * 86400 + h * 3600 + mi * 60;
    int zh = 0, zm = 0;
    if ((*e == '+' || *e == '-') && sscanf(e + 1, "%d:%d", &zh, &zm) >= 1) t -= (*e == '-' ? -1 : 1) * (zh * 3600 + zm * 60);
    return t * 1000 + (int64_t)(sec * 1000);
}

/* ---- the MPD ---- */
int dash_is_mpd(const char *b, size_t n)
{
    if (n > 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) { b += 3; n -= 3; }
    while (n && isspace((unsigned char)*b)) { b++; n--; }
    if (n < 5 || *b != '<') return 0;
    const char *e = b + (n > 4096 ? 4096 : n);
    for (const char *p = b; (p = find(p, e, "<MPD")); p++) if (p + 4 < e && (isspace((unsigned char)p[4]) || p[4] == '>')) return 1;
    return 0;
}
static El root(const char *mpd)
{
    El all = { mpd, mpd, mpd, mpd + strlen(mpd) };
    return child(&all, "MPD", 0);
}
int dash_is_live(const char *mpd)
{
    El m = root(mpd);
    char b[16];
    return m.a && attr(&m, "type", b, sizeof b) && !strcmp(b, "dynamic");
}
/* the period played: the longest of a film (advertisements are short ones), the last begun of a live one */
static El period(const El *m, int live, int64_t now_ms, int64_t *start, int64_t *dur)
{
    El best = { 0 };
    char b[64];
    int64_t total = adur(m, "mediaPresentationDuration"), ast = attr(m, "availabilityStartTime", b, sizeof b) ? date_ms(b) : 0;
    int64_t s = 0, bd = -2;
    for (int k = 0; k < 400; k++) {
        El p = child(m, "Period", k);
        if (!p.a) break;
        El nx = child(m, "Period", k + 1);
        int64_t ps = adur(&p, "start"), d = adur(&p, "duration");
        if (ps >= 0) s = ps;
        if (d < 0 && nx.a && adur(&nx, "start") >= 0) d = adur(&nx, "start") - s;
        if (d < 0 && !nx.a && total >= 0) d = total - s;
        El as = child(&p, "AdaptationSet", 0);
        if (as.a && (live ? !best.a || now_ms <= 0 || ast + s <= now_ms : d > bd || !best.a)) { best = p; bd = d; *start = s; *dur = d; }
        if (d > 0) s += d;
    }
    return best;
}

typedef struct { El as, rep; int audio, codec, drm, w, h; int64_t bw; char cod[64], lang[24], name[64]; int set, main; } Rep;
enum { C_NONE, C_AVC, C_HEVC, C_AAC, C_AC3, C_EAC3 };

/* the k-th representation of the period with a picture (audio 0) / sound (1) that the player knows */
static int inherit(const El *r, const El *a, const char *n, char *o, size_t c) { return attr(r, n, o, c) || attr(a, n, o, c); }
static int trick(const El *as)
{
    static const char *const P[] = { "EssentialProperty", "SupplementalProperty" };
    char b[120];
    for (int j = 0; j < 2; j++)
        for (int k = 0; k < 16; k++) {
            El x = child(as, P[j], k);
            if (!x.a) break;
            if (attr(&x, "schemeIdUri", b, sizeof b) && strstr(b, "trickmode")) return 1;
        }
    return 0;
}
typedef struct { int video, audio, drm; char other[64]; } Seen;
static int reps(const El *per, Rep *out, int max, Seen *seen)
{
    int n = 0, na = 0, nv = 0;
    memset(seen, 0, sizeof *seen);
    for (int s = 0; s < 64; s++) {
        El as = child(per, "AdaptationSet", s);
        if (!as.a) break;
        if (trick(&as)) continue;
        for (int k = 0; k < 32; k++) {
            El rp = child(&as, "Representation", k);
            if (!rp.a) break;
            Rep r = { 0 };
            char mt[64], ct[32], b[96];
            r.as = as;
            r.rep = rp;
            r.set = s;
            inherit(&rp, &as, "mimeType", mt, sizeof mt);
            attr(&as, "contentType", ct, sizeof ct);
            inherit(&rp, &as, "codecs", r.cod, sizeof r.cod);
            for (char *c = r.cod; *c; c++) if (*c == '"' || (unsigned char)*c < 32) *c = 0;
            int vid = !strncmp(mt, "video/", 6) || (!mt[0] && !strcmp(ct, "video")), aud = !strncmp(mt, "audio/", 6) || (!mt[0] && !strcmp(ct, "audio"));
            if (!vid && !aud) continue;
            r.audio = aud;
            if (vid) seen->video++; else seen->audio++;
            const char *c = r.cod;
            if (vid) r.codec = strstr(c, "avc1") || strstr(c, "avc3") || !c[0] ? C_AVC : strstr(c, "hvc1") || strstr(c, "hev1") ? C_HEVC : C_NONE;
            else r.codec = strstr(c, "mp4a") || !c[0] ? C_AAC : strstr(c, "ec-3") ? C_EAC3 : strstr(c, "ac-3") ? C_AC3 : C_NONE;
            if (strstr(mt, "webm")) r.codec = C_NONE;
            if (r.codec == C_NONE) { if (vid || !seen->other[0]) snprintf(seen->other, sizeof seen->other, "%s", c[0] ? c : mt); continue; }
            if (child(&as, "ContentProtection", 0).a || child(&rp, "ContentProtection", 0).a) { r.drm = 1; if (vid || !seen->video) seen->drm++; continue; }
            r.bw = anum(&rp, "bandwidth", 0);
            if (inherit(&rp, &as, "width", b, sizeof b)) r.w = atoi(b);
            if (inherit(&rp, &as, "height", b, sizeof b)) r.h = atoi(b);
            attr(&as, "lang", r.lang, sizeof r.lang);
            for (char *q = r.lang; *q; q++) if (!isalnum((unsigned char)*q) && *q != '-') *q = 0;
            El lb = child(&as, "Label", 0), ro = child(&as, "Role", 0);
            if (lb.a) text(&lb, r.name, sizeof r.name);
            for (char *q = r.name; *q; q++) if (*q == '"' || (unsigned char)*q < 32) *q = ' ';
            r.main = ro.a && attr(&ro, "value", b, sizeof b) && !strcmp(b, "main");
            r.name[63] = 0;
            if (n < max) { out[n++] = r; if (vid) nv++; else na++; }
        }
    }
    (void)nv; (void)na;
    return n;
}
#define MAXREP 96

typedef struct { char *p; size_t n, cap; int over; } Out;
static void put(Out *o, const char *fmt, ...)
{
    va_list ap;
    if (o->over) return;
    va_start(ap, fmt);
    int w = vsnprintf(o->p + o->n, o->cap - o->n, fmt, ap);
    va_end(ap);
    if (w < 0 || (size_t)w >= o->cap - o->n) { o->p[o->n] = 0; o->over = 1; } else o->n += (size_t)w;
}

int dash_master(const char *mpd, char *outb, size_t cap, char *err, size_t errsz)
{
    El m = root(mpd);
    int64_t ps = 0, pd = -1;
    El per = m.a ? period(&m, dash_is_live(mpd), 0, &ps, &pd) : m;
    Rep *r = malloc(sizeof *r * MAXREP);
    Seen seen;
    if (!per.a || !r) { free(r); snprintf(err, errsz, "DASH: nothing to play in the list (MPD)"); return -1; }
    int n = reps(&per, r, MAXREP, &seen), nv = 0, na = 0, k = 0;
    for (int i = 0; i < n; i++) if (r[i].audio) na++; else nv++;
    if (!nv && (seen.video || !na)) {
        if (seen.drm) snprintf(err, errsz, "The video is protected (DRM): the Vita cannot play it");
        else if (seen.other[0]) snprintf(err, errsz, "DASH video %s: the Vita cannot decode it", seen.other);
        else snprintf(err, errsz, "DASH: nothing to play in the list (MPD)");
        free(r);
        return -1;
    }
    Out o = { outb, 0, cap, 0 };
    put(&o, "#EXTM3U\n");
    /* the sound: of each set the best up to 260 kbit/s; a Dolby set only when its language has no AAC */
    int ai = 0, first = 1, acod = 0, any_main = 0;
    for (int i = 0; i < n; i++) if (r[i].audio && r[i].main) any_main = 1;
    for (int i = 0; i < n && nv; i++) {
        if (!r[i].audio) continue;
        int me = ai++, best = 1, skip = 0;
        for (int j = 0, aj = 0; j < n; j++) {
            if (!r[j].audio) continue;
            int id = aj++;
            if (r[j].set == r[i].set && id != me) {
                int lo_i = r[i].bw <= 260000, lo_j = r[j].bw <= 260000;
                if (lo_j != lo_i ? lo_j : r[j].bw == r[i].bw ? id < me : lo_i ? r[j].bw > r[i].bw : r[j].bw < r[i].bw) best = 0;
            }
            if (r[i].codec != C_AAC && r[j].codec == C_AAC && !strcmp(r[i].lang, r[j].lang)) skip = 1;
        }
        if (!best || skip) continue;
        if (!acod) acod = r[i].codec;
        put(&o, "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"%s\",%s%s%sDEFAULT=%s,AUTOSELECT=YES,URI=\"dash://x/a%d\"\n",
            r[i].name[0] ? r[i].name : r[i].lang[0] ? r[i].lang : "audio", r[i].lang[0] ? "LANGUAGE=\"" : "", r[i].lang, r[i].lang[0] ? "\"," : "",
            (any_main ? r[i].main : first) ? "YES" : "NO", me);
        first = 0;
    }
    static const char *const AC[] = { "", "", "", "mp4a.40.2", "ac-3", "ec-3" };
    for (int i = 0; i < n; i++) {
        if (nv ? r[i].audio : 0) continue;
        put(&o, "#EXT-X-STREAM-INF:BANDWIDTH=%lld", (long long)r[i].bw);
        if (r[i].w > 0 && r[i].h > 0) put(&o, ",RESOLUTION=%dx%d", r[i].w, r[i].h);
        put(&o, ",CODECS=\"%s%s%s\"%s\n", r[i].cod[0] ? r[i].cod : nv ? "avc1" : "mp4a.40.2", nv && acod ? "," : "", nv ? AC[acod] : "", nv && acod ? ",AUDIO=\"a\"" : "");
        put(&o, "dash://x/%c%d\n", nv ? 'v' : 'a', k++);
    }
    free(r);
    if (o.over) { snprintf(err, errsz, "DASH: the list (MPD) is too long"); return -1; }
    return 0;
}

/* $RepresentationID$ $Number%05d$ $Time$ $Bandwidth$ $$ */
static void fill(const char *t, const char *id, int64_t num, int64_t tm, int64_t bw, char *out, size_t cap)
{
    size_t o = 0;
    while (*t && o + 1 < cap) {
        const char *e = *t == '$' ? strchr(t + 1, '$') : NULL;
        if (!e) { out[o++] = *t++; continue; }
        size_t n = (size_t)(e - t - 1);
        int w = 0;
        const char *pc = memchr(t + 1, '%', n);
        if (pc) { w = atoi(pc + 1); if (w > 20 || w < 0) w = 0; n = (size_t)(pc - t - 1); }
        char b[256];
        b[0] = 0;
        if (!n) snprintf(b, sizeof b, "$");
        else if (n == 16 && !strncmp(t + 1, "RepresentationID", 16)) snprintf(b, sizeof b, "%s", id);
        else if (n == 6 && !strncmp(t + 1, "Number", 6)) snprintf(b, sizeof b, "%0*lld", w, (long long)num);
        else if (n == 4 && !strncmp(t + 1, "Time", 4)) snprintf(b, sizeof b, "%0*lld", w, (long long)tm);
        else if (n == 9 && !strncmp(t + 1, "Bandwidth", 9)) snprintf(b, sizeof b, "%0*lld", w, (long long)bw);
        for (char *c = b; *c && o + 1 < cap; c++) out[o++] = *c;
        t = e + 1;
    }
    out[o] = 0;
}

static uint32_t b32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint64_t b64(const uint8_t *p) { return (uint64_t)b32(p) << 32 | b32(p + 4); }
static int range(const char *s, uint64_t *from, uint64_t *len)
{
    char *e;
    *from = strtoull(s, &e, 10);
    if (e == s || *e != '-') return 0;
    uint64_t to = strtoull(e + 1, NULL, 10);
    if (to < *from) return 0;
    *len = to - *from + 1;
    return 1;
}
static void put_map(Out *o, const char *uri, uint64_t from, uint64_t len)
{
    put(o, "#EXT-X-MAP:URI=\"%s\"", uri);
    if (len) put(o, ",BYTERANGE=\"%llu@%llu\"", (unsigned long long)len, (unsigned long long)from);
    put(o, "\n");
}
#define SECS(ms) (int)((ms) / 1000), (int)((ms) % 1000)
#define LIVE_WINDOW_MS 60000

typedef struct { int64_t t, d; } Seg;                        /* in the timescale */

int dash_media(const char *mpd, const char *url, const char *name, int64_t now_ms, DashSeq *sq, const uint8_t *sidx, size_t sn,
               char *outb, size_t cap, char *base, size_t bcap, DashIndex *ix, char *err, size_t errsz)
{
    El m = root(mpd);
    int live = dash_is_live(mpd), audio = name[0] == 'a', want = atoi(name + 1), rc = -1;
    int64_t ps = 0, pd = -1;
    El per = m.a ? period(&m, live, now_ms, &ps, &pd) : m;
    Rep *all = malloc(sizeof *all * MAXREP), *r = NULL;
    Seg *seg = NULL;
    int nseg = 0, cseg = 0;
    Seen seen;
    snprintf(err, errsz, "DASH: its list (MPD) cannot be read");
    if (!per.a || !all) goto out;
    int n = reps(&per, all, MAXREP, &seen);
    for (int i = 0, k = 0; i < n && !r; i++) if (all[i].audio == audio && k++ == want) r = &all[i];
    if (!r) goto out;

    /* where its names are relative to */
    const El *lv[4] = { &m, &per, &r->as, &r->rep };
    char cur[HLS_URL_MAX], b[HLS_URL_MAX], id[200];
    snprintf(cur, sizeof cur, "%s", url);
    for (int i = 0; i < 4; i++) {
        El bu = child(lv[i], "BaseURL", 0);
        if (bu.a && text(&bu, b, sizeof b)) { char nx[HLS_URL_MAX]; hls_resolve(cur, b, -1, nx, sizeof nx); snprintf(cur, sizeof cur, "%s", nx); }
    }
    snprintf(base, bcap, "%s", cur);
    attr(&r->rep, "id", id, sizeof id);

    Out o = { outb, 0, cap, 0 };
    static const char *const KIND[] = { "SegmentTemplate", "SegmentList", "SegmentBase" };
    El st[3] = { { 0 } };                                    /* of the representation, the set, the period */
    int kind = -1;
    for (int k = 0; k < 3 && kind < 0; k++)
        for (int i = 0; i < 3; i++) { st[i] = child(lv[3 - i], KIND[k], 0); if (st[i].a) kind = k; }
    char tmpl[HLS_URL_MAX] = "", init[HLS_URL_MAX] = "";
    int64_t scale = 1, sdur = 0, snum = 1;
    El tl = { 0 };
    for (int i = 2; i >= 0 && kind >= 0; i--) {              /* (the nearest one's word counts) */
        if (kind >= 0 && !st[i].a) st[i] = child(lv[3 - i], KIND[kind], 0);
        if (!st[i].a) continue;
        if (attr(&st[i], "media", b, sizeof b)) snprintf(tmpl, sizeof tmpl, "%s", b);
        if (attr(&st[i], "initialization", b, sizeof b)) snprintf(init, sizeof init, "%s", b);
        scale = anum(&st[i], "timescale", scale);
        sdur = anum(&st[i], "duration", sdur);
        snum = anum(&st[i], "startNumber", snum);
        El x = child(&st[i], "SegmentTimeline", 0);
        if (x.a) tl = x;
    }
    if (scale <= 0) scale = 1;
    char ibuf[300] = "";
    uint64_t ifrom = 0, ilen = 0;
    for (int i = 0; i < 3; i++) {                            /* <Initialization sourceURL= range=> */
        El x = child(&st[i], "Initialization", 0);
        if (!st[i].a || !x.a) continue;
        attr(&x, "sourceURL", ibuf, sizeof ibuf);
        if (attr(&x, "range", b, sizeof b)) range(b, &ifrom, &ilen);
        break;
    }

    if (kind == 2 || kind < 0) {                             /* one file with an index of its own */
        uint64_t xf = 0, xl = 0;
        int have = 0;
        for (int i = 0; i < 3 && !have; i++) if (st[i].a && attr(&st[i], "indexRange", b, sizeof b)) have = range(b, &xf, &xl);
        if (!have || xl > 4u * 1024 * 1024) { snprintf(err, errsz, "DASH: this kind of list (without an index) is not played"); goto out; }
        if (!sidx) { snprintf(ix->url, sizeof ix->url, "%s", cur); ix->from = xf; ix->len = xl; rc = 1; goto out; }
        size_t at = 0;
        while (at + 8 <= sn && memcmp(sidx + at + 4, "sidx", 4)) { uint32_t z = b32(sidx + at); if (z < 8) break; at += z; }
        if (at + 32 > sn || memcmp(sidx + at + 4, "sidx", 4)) goto out;
        uint64_t end = at + b32(sidx + at), v = sidx[at + 8], foff;
        size_t q = at + 20;                                  /* size, type, version + flags, reference_ID, timescale */
        int64_t sc = b32(sidx + at + 16);
        if (v) { if (at + 40 > sn) goto out; foff = b64(sidx + q + 8); q += 16; } else { foff = b32(sidx + q + 4); q += 8; }
        if (q + 4 > sn) goto out;
        int cnt = sidx[q + 2] << 8 | sidx[q + 3];
        q += 4;
        uint64_t pos = xf + end + foff;
        int64_t mx = 1;
        if (sc <= 0) sc = 1;
        for (int i = 0; i < cnt && q + (size_t)(i + 1) * 12 <= sn; i++) { int64_t d = (int64_t)b32(sidx + q + (size_t)i * 12 + 4) * 1000 / sc; if (d > mx) mx = d; }
        const char *file = strrchr(cur, '/');                /* (its own name, relative to itself) */
        file = file ? file + 1 : cur;
        put(&o, "#EXTM3U\n#EXT-X-TARGETDURATION:%d\n#EXT-X-MEDIA-SEQUENCE:0\n", (int)((mx + 999) / 1000));
        if (!ilen) { ifrom = 0; ilen = xf; }
        put_map(&o, ibuf[0] ? ibuf : file, ifrom, ilen);
        for (int i = 0; i < cnt && q + 12 <= sn; i++, q += 12) {
            uint32_t sz = b32(sidx + q);
            int64_t d = (int64_t)b32(sidx + q + 4) * 1000 / sc;
            if (sz >> 31) { snprintf(err, errsz, "DASH: this kind of list (an index of indexes) is not played"); goto out; }
            put(&o, "#EXTINF:%d.%03d,\n#EXT-X-BYTERANGE:%u@%llu\n%s\n", SECS(d), sz, (unsigned long long)pos, file);
            pos += sz;
        }
        put(&o, "#EXT-X-ENDLIST\n");
        rc = cnt > 0 && !o.over ? 0 : -1;
        goto out;
    }

    /* the segments' times */
    int64_t ast = attr(&m, "availabilityStartTime", b, sizeof b) ? date_ms(b) : 0;
    int64_t at_ms = live && now_ms > 0 ? now_ms - ast - ps : -1;   /* (how far the live one is) */
    int64_t num0 = snum;
    int nurl = 0;
    if (kind == 1) for (int i = 0; i < 3 && !nurl; i++) if (st[i].a) {
        const char *p = st[i].c, *tn, *tne, *te;
        int k2;
        while ((k2 = tag(&p, st[i].ce, &tn, &tne, &te))) if (k2 != 3 && tne - tn == 10 && !memcmp(tn, "SegmentURL", 10)) nurl++;
        if (nurl) st[0] = st[i];
    }
#define ADD(tt, dd) do { if (nseg == cseg) { int c2 = cseg ? cseg * 2 : 1024; Seg *s2 = c2 <= 262144 ? realloc(seg, sizeof *seg * (size_t)c2) : NULL; if (!s2) goto out; seg = s2; cseg = c2; } \
                         seg[nseg].t = (tt); seg[nseg].d = (dd); nseg++; } while (0)
    if (tl.a) {
        int64_t t = 0, pto = 0;
        for (int i = 2; i >= 0; i--) pto = anum(&st[i], "presentationTimeOffset", pto);
        const char *p = tl.c, *tn, *tne, *te;
        int k2;
        while ((k2 = tag(&p, tl.ce, &tn, &tne, &te))) {
            if (k2 == 3 || tne - tn != 1 || *tn != 'S') continue;
            El s = { tne, te, te, te };
            int64_t d = anum(&s, "d", 0), rep = anum(&s, "r", 0);
            t = anum(&s, "t", t);
            if (d <= 0) continue;
            if (rep < 0) {                                   /* until the next <S>, or the period's end */
                const char *p2 = p, *n2, *ne2, *te2;
                int64_t to = -1;
                if (tag(&p2, tl.ce, &n2, &ne2, &te2) && ne2 - n2 == 1 && *n2 == 'S') { El s2 = { ne2, te2, te2, te2 }; to = anum(&s2, "t", -1); }
                if (to < 0 && pd > 0 && !live) to = pto + pd * scale / 1000;
                if (to < 0 && at_ms > 0) to = pto + at_ms / 1000 * scale - d;
                rep = to > t ? (to - t + d - 1) / d - 1 : 0;
            }
            for (int64_t i = 0; i <= rep; i++, t += d) ADD(t, d);
        }
    } else if (sdur > 0) {
        int64_t cnt;
        if (live) {
            if (at_ms <= 0) { snprintf(err, errsz, "DASH: the live stream has not begun (is the Vita's clock right?)"); goto out; }
            int64_t last = (int64_t)((double)at_ms / 1000 * (double)scale / (double)sdur) - 1;   /* the newest whole one */
            int64_t back = LIVE_WINDOW_MS * scale / 1000 / sdur + 1, tsb = adur(&m, "timeShiftBufferDepth");
            if (tsb > 0 && tsb * scale / 1000 / sdur < back) back = tsb * scale / 1000 / sdur;
            if (back < 3) back = 3;
            int64_t from = last - back + 1;
            if (from < 0) from = 0;
            if (last < 0) { snprintf(err, errsz, "DASH: the live stream has not begun (is the Vita's clock right?)"); goto out; }
            for (int64_t i = from; i <= last; i++) ADD(i * sdur, sdur);
            num0 = snum + from;
        } else {
            cnt = kind == 1 ? nurl : pd > 0 ? (int64_t)(((double)pd / 1000 * (double)scale + (double)sdur - 1) / (double)sdur) : 0;
            if (cnt > 200000) cnt = 200000;
            for (int64_t i = 0; i < cnt; i++) ADD(i * sdur, sdur);
        }
    } else if (kind == 1) for (int i = 0; i < nurl; i++) ADD((int64_t)i * 10, 10);
    if (!nseg || (kind == 0 && !tmpl[0]) || (kind == 1 && !nurl)) { snprintf(err, errsz, "DASH: nothing to play in the list (MPD)"); goto out; }

    int from = 0;
    int64_t seq = num0;
    if (live && tl.a) {
        int64_t w = 0;
        for (from = nseg; from > 0 && (w < LIVE_WINDOW_MS || nseg - from < 3); from--) w += seg[from - 1].d * 1000 / scale;
        seq = num0 + from;
        if (sq && sq->have) {                                /* numbered on from the last time */
            int j = -1;
            for (int i = nseg - 1; i >= 0; i--) if (seg[i].t <= sq->t) { j = i; break; }
            seq = j >= 0 ? sq->seq - j + from : sq->seq + 1 + from;
            if (seq < 0) seq = 0;
        }
        if (sq) { sq->have = 1; sq->t = seg[nseg - 1].t; sq->seq = seq + nseg - 1 - from; }
    }
    int64_t mx = 1;
    for (int i = from; i < nseg; i++) if (seg[i].d * 1000 / scale > mx) mx = seg[i].d * 1000 / scale;
    put(&o, "#EXTM3U\n#EXT-X-TARGETDURATION:%d\n#EXT-X-MEDIA-SEQUENCE:%lld\n", (int)((mx + 999) / 1000), (long long)seq);
    if (init[0]) { fill(init, id, 0, 0, r->bw, b, sizeof b); put_map(&o, b, 0, 0); }
    else if (ibuf[0] || ilen) { const char *f = strrchr(cur, '/'); put_map(&o, ibuf[0] ? ibuf : f ? f + 1 : cur, ifrom, ilen); }
    const char *lp = kind == 1 ? st[0].c : NULL;
    for (int i = 0; i < nseg && !o.over; i++) {
        int64_t d = seg[i].d * 1000 / scale;
        uint64_t f = 0, l = 0;
        if (kind == 1) {
            const char *tn, *tne, *te;
            int k2;
            while ((k2 = tag(&lp, st[0].ce, &tn, &tne, &te)) && (k2 == 3 || tne - tn != 10 || memcmp(tn, "SegmentURL", 10))) ;
            if (!k2) break;
            El s = { tne, te, te, te };
            char rg[64];
            if (attr(&s, "mediaRange", rg, sizeof rg)) range(rg, &f, &l);
            if (!attr(&s, "media", b, sizeof b)) { const char *fn = strrchr(cur, '/'); snprintf(b, sizeof b, "%s", fn ? fn + 1 : cur); }
        } else fill(tmpl, id, num0 + i, seg[i].t, r->bw, b, sizeof b);
        if (i < from) continue;
        put(&o, "#EXTINF:%d.%03d,\n", SECS(d));
        if (l) put(&o, "#EXT-X-BYTERANGE:%llu@%llu\n", (unsigned long long)l, (unsigned long long)f);
        put(&o, "%s\n", b);
    }
    if (!live) put(&o, "#EXT-X-ENDLIST\n");
    if (o.over) { snprintf(err, errsz, "DASH: the list (MPD) is too long"); goto out; }
    rc = 0;
out:
    free(seg);
    free(all);
    return rc;
}
