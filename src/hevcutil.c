/* H.265 units and headers for the demuxers and the player (see hevcutil.h) */
#include "hevcutil.h"
#include <string.h>

typedef struct { const uint8_t *p; size_t n, bit; int bad; } Bits;
static unsigned get(Bits *b, int c)
{
    unsigned v = 0;
    while (c-- > 0) {
        if (b->bit >= b->n * 8) { b->bad = 1; return 0; }
        v = v << 1 | (b->p[b->bit >> 3] >> (7 - (b->bit & 7)) & 1);
        b->bit++;
    }
    return v;
}
static unsigned ue(Bits *b)
{
    int z = 0;
    while (!get(b, 1)) if (b->bad || ++z > 31) { b->bad = 1; return 0; }
    return z ? (1u << z) - 1 + get(b, z) : 0;
}

static void parse_sps(const uint8_t *nal, size_t n, HevcUnit *u)
{
    uint8_t r[512];                                         /* (what is needed stands in the first bytes) */
    size_t k = 0;
    for (size_t i = 2, z = 0; i < n && k < sizeof r; i++) {
        if (z >= 2 && nal[i] == 3) { z = 0; continue; }     /* emulation prevention */
        z = nal[i] ? 0 : z + 1;
        r[k++] = nal[i];
    }
    Bits b = { r, k, 0, 0 };
    get(&b, 4);
    int sub = (int)get(&b, 3), has[8] = { 0 }, lev[8] = { 0 };
    get(&b, 1);
    for (int i = 0; i < 88 / 8; i++) get(&b, 8);            /* general profile */
    get(&b, 8);                                             /* general level */
    if (sub > 6) return;
    for (int i = 0; i < sub; i++) { has[i] = (int)get(&b, 1); lev[i] = (int)get(&b, 1); }
    if (sub) for (int i = sub; i < 8; i++) get(&b, 2);
    for (int i = 0; i < sub; i++) {
        if (has[i]) for (int j = 0; j < 88 / 8; j++) get(&b, 8);
        if (lev[i]) get(&b, 8);
    }
    ue(&b);
    unsigned chroma = ue(&b);
    int apart = chroma == 3 ? (int)get(&b, 1) : 0;
    unsigned w = ue(&b), h = ue(&b), c[4] = { 0 };
    if (get(&b, 1)) for (int i = 0; i < 4; i++) c[i] = ue(&b);
    unsigned bits = ue(&b) + 8;
    unsigned sx = chroma == 1 || chroma == 2 ? 2 : 1, sy = chroma == 1 ? 2 : 1;
    if (b.bad || chroma > 3 || bits > 16 || w < 8 || h < 8 || w > 8192 || h > 8192) return;
    if (c[0] > w || c[1] > w || c[2] > h || c[3] > h || (c[0] + c[1]) * sx >= w || (c[2] + c[3]) * sy >= h) return;
    u->width = (int)(w - (c[0] + c[1]) * sx);
    u->height = (int)(h - (c[2] + c[3]) * sy);
    u->bits = (int)bits;
    u->chroma = apart ? 0 : (int)chroma;
}

static void one_nal(const uint8_t *p, size_t n, HevcUnit *u)
{
    if (n < 3) return;
    int type = p[0] >> 1 & 63;
    if ((p[0] & 1) || p[1] >> 3) return;                    /* another layer (3D, scalable): not decoded */
    if (type == 33) parse_sps(p, n, u);
    else if (type < 32 && !u->picture) {
        if (!(p[2] & 0x80)) return;                         /* not the first slice of a picture */
        u->picture = 1;
        u->key = type >= 16 && type <= 23;
        u->nonref = type <= 14 && !(type & 1);
        u->type = type;
        u->layer = (p[1] & 7) - 1;
    }
}

void hevc_scan(const uint8_t *b, size_t n, int nal_len, HevcUnit *u)
{
    memset(u, 0, sizeof *u);
    u->chroma = -1;
    if (nal_len) {
        for (size_t i = 0; i + (size_t)nal_len <= n;) {
            size_t l = 0;
            for (int k = 0; k < nal_len; k++) l = l << 8 | b[i++];
            if (l > n - i) return;
            one_nal(b + i, l, u);
            i += l;
        }
        return;
    }
    size_t s = 0;
    int in = 0;
    for (size_t i = 0; i + 3 <= n; i++) {
        if (b[i + 2] > 1) { i += 2; continue; }
        if (b[i] || b[i + 1] || b[i + 2] != 1) continue;
        if (in) one_nal(b + s, i - s, u);
        if (u->picture) return;                             /* (the headers stand before the picture) */
        s = i + 3;
        in = 1;
        i += 2;
    }
    if (in) one_nal(b + s, n - s, u);
}

size_t hevc_hvcc_trim(const uint8_t *in, size_t n, uint8_t *out, size_t cap, int *nal_len, HevcUnit *u)
{
    HevcUnit t;
    memset(&t, 0, sizeof t);
    t.chroma = -1;
    if (n < 23 || cap < 23 || in[0] > 1) return 0;          /* (0: written by old programs) */
    memcpy(out, in, 23);
    size_t o = 23, i = 23;
    int kept = 0;
    for (int a = 0; a < in[22]; a++) {
        if (i + 3 > n) return 0;
        int type = in[i] & 63, cnt = in[i + 1] << 8 | in[i + 2], keep = type >= 32 && type <= 34;
        size_t s = i;
        i += 3;
        for (int k = 0; k < cnt; k++) {
            if (i + 2 > n) return 0;
            size_t l = (size_t)(in[i] << 8 | in[i + 1]);
            i += 2;
            if (l > n - i) return 0;
            if (keep) one_nal(in + i, l, &t);
            i += l;
        }
        if (!keep || !cnt) continue;
        if (i - s > cap - o) return 0;
        memcpy(out + o, in + s, i - s);
        o += i - s;
        kept++;
    }
    out[22] = (uint8_t)kept;
    if (nal_len) *nal_len = (in[21] & 3) + 1;
    if (u) *u = t;
    return o;
}
