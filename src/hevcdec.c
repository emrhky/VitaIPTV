/* H.265 on the ARM (see hevcdec.h). Rules and numbers: VNZBench, h265yari 1.1 to 1.5. */
#include "hevcdec.h"
#include "repeat.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *hevcd_refuse(const HevcUnit *u)
{
    if (!u || !u->width) return NULL;                       /* not known yet */
    if (u->bits != 8 && u->bits != 10) return "H.265 with this many bits: not supported";
    if (u->chroma != 1) return "H.265 with this colour format: not supported";
    if (u->width > 1920 || u->height > 1088) return "H.265 above 1080p: not supported";
    return NULL;
}

#if defined(HAVE_A52) && defined(HAVE_HEVC)
#include <stdatomic.h>
#include <libavcodec/avcodec.h>
#if defined(__arm__) && !defined(__linux__)
#include <psp2/kernel/threadmgr.h>
#define ON_VITA 1
#endif

/* the patched decoder's switches */
extern int ff_hevc_opt, ff_hevc_half;
extern void (*ff_hevc_rank)(int rank);
extern atomic_int ff_hevc_tmvp;             /* 1: pictures take motion vectors from others: no reference may be left out */
#define OPT 255                             /* all of it: also a second thread per picture, twins for references left out, 10 bits built with 8 */

struct HevcDec {
    const AVCodec *codec;
    AVCodecContext *ctx;
    AVCodecParserContext *parser;
    AVPacket *pkt;
    AVFrame *frame;
    HevcStat st;
    Repeat rep;
    int nal_len;
    int top_layer;                          /* highest temporal layer seen */
    /* places on the screen, counted from the timestamps */
    int64_t seen[12];                       /* the last timestamps */
    int nseen;
    int64_t period;                         /* 90 kHz between two pictures, 0: not known */
    int64_t last_pts;
    long last_at;
    /* late */
    int skip;                               /* 0 no, 1 the end of a group, 2 far behind: nothing until a keyframe */
    int leading;                            /* after that: pictures that need others from before the gap are left out, too */
    int alt;
};

int hevcd_test_us;                          /* (PC tests: a slow ARM) */
void (*hevcd_test)(int us);
static int g_cores = 3;
/* each thread of the decoder says what it is about to do: 0 a keyframe, 1 a picture others refer to, 2 the rest. All of them
 * behind the player's threads (reader, sound, screen; the one that copies has to go on at once when its copy is done). */
static void rank(int r)
{
#ifdef ON_VITA
    SceUID me = sceKernelGetThreadId();
    sceKernelChangeThreadPriority(me, 0x10000100 + 3 + r);
    sceKernelChangeThreadCpuAffinityMask(me, g_cores == 4 ? 0xF0000 : 0x70000);
#else
    (void)r;
#endif
}

int hevcd_available(void) { return avcodec_find_decoder(AV_CODEC_ID_HEVC) != NULL; }

HevcDec *hevcd_create(const uint8_t *extra, size_t elen, int nal_len, int parse, int w, int h, int bits, unsigned free_kb, int cores, char *err, size_t errsz)
{
    /* pictures at once, and the heap they need at most (measured on the Vita: 1080p 50 MB, 720p 28 MB,
     * 480p 17 MB; 10 bits at 1080p 58 MB) */
    static const struct { int size, threads, mb; } plan[] = {
        { 2, 9, 54 }, { 2, 6, 40 }, { 2, 4, 30 }, { 1, 6, 32 }, { 1, 4, 25 }, { 1, 3, 21 }, { 0, 4, 16 }, { 0, 2, 12 } };
    HevcDec *d = calloc(1, sizeof *d);
    if (!d) { snprintf(err, errsz, "out of memory"); return NULL; }
    const int pixels = w > 0 && h > 0 ? w * h : 1920 * 1080;
    const int size = pixels > 1280 * 736 ? 2 : pixels > 1024 * 576 ? 1 : 0;
    const int more = bits > 8 ? size == 2 ? 8 : 4 : 0;
    int threads = 0;
    for (size_t i = 0; i < sizeof plan / sizeof plan[0] && !threads; i++)
        if (plan[i].size == size && free_kb / 1024 >= (unsigned)(plan[i].mb + more)) threads = plan[i].threads;
    if (!threads) { snprintf(err, errsz, "not enough memory (%u MB free)", free_kb / 1024); free(d); return NULL; }
    if (threads == 6 && size == 1 && cores != 4) threads = 4;  /* (six gain nothing on three cores) */
    d->codec = avcodec_find_decoder(AV_CODEC_ID_HEVC);
    d->ctx = d->codec ? avcodec_alloc_context3(d->codec) : NULL;
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    if (parse && !nal_len) d->parser = av_parser_init(AV_CODEC_ID_HEVC);
    if (!d->ctx || !d->pkt || !d->frame || (parse && !nal_len && !d->parser)) { snprintf(err, errsz, "out of memory"); hevcd_destroy(d); return NULL; }
    if (extra && elen && elen < 4096) {
        d->ctx->extradata = av_mallocz(elen + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!d->ctx->extradata) { snprintf(err, errsz, "out of memory"); hevcd_destroy(d); return NULL; }
        memcpy(d->ctx->extradata, extra, elen);
        d->ctx->extradata_size = (int)elen;
    }
    d->nal_len = nal_len;
    d->st.level = size == 2 ? 3 : 0;
    d->st.width = w; d->st.height = h;
    d->last_pts = -1;
    repeat_open(&d->rep);
    g_cores = cores == 4 ? 4 : 3;
    ff_hevc_opt = OPT;
    ff_hevc_half = d->st.level;
    ff_hevc_rank = rank;
    d->ctx->thread_count = threads;
    d->ctx->thread_type = FF_THREAD_FRAME;
    d->ctx->pkt_timebase = (AVRational){ 1, 90000 };
    d->ctx->flags |= AV_CODEC_FLAG_COPY_OPAQUE;             /* a picture comes out with the place its packet had */
    d->ctx->err_recognition = 0;
    if (avcodec_open2(d->ctx, d->codec, NULL) < 0) { snprintf(err, errsz, "the H.265 decoder did not open"); hevcd_destroy(d); return NULL; }
    d->st.threads = d->ctx->active_thread_type ? d->ctx->thread_count : 1;
    return d;
}

void hevcd_destroy(HevcDec *d)
{
    if (!d) return;
    if (d->parser) av_parser_close(d->parser);
    avcodec_free_context(&d->ctx);
    av_packet_free(&d->pkt);
    av_frame_free(&d->frame);
    free(d);
}

void hevcd_stat(const HevcDec *d, HevcStat *s)
{
    if (!d) { memset(s, 0, sizeof *s); return; }
    *s = d->st;
    s->repeats = d->rep.on;
    s->left_repeats = (uint32_t)d->rep.skipped;
    s->fps = d->period ? 90000.0 / (double)d->period : 0;
}

/* ---- time */
#define WRAP (1LL << 33)
static int64_t diff(int64_t a, int64_t b)
{
    int64_t x = (a - b) & (WRAP - 1);
    return x >= WRAP / 2 ? x - WRAP : x;
}
/* the place of this picture: one per picture time, as the timestamps say (a lost picture leaves its place empty) */
static long place(HevcDec *d, int64_t pts)
{
    if (pts < 0 || d->last_pts < 0) { if (pts >= 0) d->last_pts = pts; return ++d->last_at; }
    d->seen[d->nseen++ % 12] = pts;
    if (d->nseen >= 12 && (d->nseen % 12 == 0 || !d->period)) {      /* the smallest gap between any two of the last 12 */
        int64_t best = 0;
        for (int i = 0; i < 12; i++) for (int k = i + 1; k < 12; k++) {
            int64_t g = diff(d->seen[i], d->seen[k]);
            if (g < 0) g = -g;
            if (g >= 1200 && (!best || g < best)) best = g;          /* (more than 75 a second: no) */
        }
        if (best && best <= 18000 && (!d->period || best > d->period * 5 / 4 || best < d->period * 4 / 5)) {
            d->period = best;
            repeat_open(&d->rep);
            d->last_at += 1000;
        }
    }
    const int64_t g = diff(pts, d->last_pts);
    d->last_pts = pts;
    if (!d->period || g > 450000 || g < -450000) {                   /* another time (an advert break): nothing is known about it */
        if (d->period) repeat_open(&d->rep);
        d->last_at += d->period ? 1000 : 1;
        return d->last_at;
    }
    d->last_at += (long)((g >= 0 ? g + d->period / 2 : g - d->period / 2) / d->period);
    return d->last_at;
}

/* ---- pictures out */
static int receive(HevcDec *d, SwvOut out, void *ctx)
{
    int n = 0;
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        AVFrame *f = d->frame;
        const int k = f->data[4] ? 4 : 0;                            /* planes of half size */
        if (!k && f->format != AV_PIX_FMT_YUV420P && f->format != AV_PIX_FMT_YUVJ420P) { d->st.errors++; av_frame_unref(f); continue; }
        if (f->decode_error_flags) d->st.errors++;
        SwvFrame o;
        o.y = f->data[k]; o.u = f->data[k + 1]; o.v = f->data[k + 2];
        o.ys = f->linesize[k]; o.us = f->linesize[k + 1]; o.vs = f->linesize[k + 2];
        o.w = k ? f->width / 2 & ~1 : f->width; o.h = k ? f->height / 2 & ~1 : f->height;
        const int64_t ts = f->best_effort_timestamp;
        o.pts = ts == AV_NOPTS_VALUE ? -1 : ts & (WRAP - 1);
        o.interlaced = !k && (f->flags & AV_FRAME_FLAG_INTERLACED) != 0;     /* (half size: the two fields are one picture already) */
        o.top_first = (f->flags & AV_FRAME_FLAG_TOP_FIELD_FIRST) != 0;
        o.key = (f->flags & AV_FRAME_FLAG_KEY) != 0;
        d->st.width = f->width; d->st.height = f->height;
        d->st.hdr = f->color_trc == AVCOL_TRC_SMPTE2084 ? 1 : f->color_trc == AVCOL_TRC_ARIB_STD_B67 ? 2 : 0;
        if (d->period && d->period < 2900) repeat_seen(&d->rep, (long)(intptr_t)f->opaque, o.y, o.ys, o.w, o.h);      /* above 31 a second */
        out(ctx, &o);
        d->st.pictures++;
        n++;
        av_frame_unref(f);
    }
    return n;
}

/* ---- one picture in, or not */
static int picture(HevcDec *d, const uint8_t *data, int len, int64_t pts, int64_t dts, int64_t now_pts, int64_t next_key, SwvOut out, void *ctx)
{
    HevcUnit u;
    hevc_scan(data, (size_t)len, d->nal_len, &u);
    const int64_t t = pts >= 0 ? pts : dts;
    const long at = place(d, t);
    d->st.units++;
    if (u.layer > d->top_layer) d->top_layer = u.layer;
    const int leaf = u.picture && u.nonref && u.layer == d->top_layer;
    if (leaf) d->st.layers = 1;
    if (u.picture && t >= 0 && now_pts >= 0 && d->period) {
        const long ahead = (long)(diff(t, now_pts) / d->period), second = (long)(90000 / d->period);
        /* what should be in hand before a keyframe: the pictures being decoded and ten finished ones (it takes as long as a dozen) */
        const int want = (d->st.threads + 10) * (d->rep.on ? 2 : 1);
        const long rest = next_key >= 0 ? (long)(diff(next_key, t) / d->period) : -1;    /* up to the next keyframe */
        if (d->skip && u.key && (d->skip == 1 || ahead >= 0 || rest < 0)) { d->skip = 0; d->leading = 1; }
        else if (d->skip) { if (d->skip == 1) d->st.tailed++; else d->st.jumped++; return 0; }
        else if (!u.key && (ahead < -second * 3 / 2 || (ahead < -second / 2 && rest > 0))) {
            d->skip = 2; d->st.jumps++; d->st.jumped++;              /* far behind */
            return 0;
        } else if (!u.key && !d->st.layers && rest > 0 && ahead < want && rest <= want - ahead) {
            d->skip = 1; d->st.tails++; d->st.tailed++;              /* each picture refers to the one before: only the last ones can go */
            return 0;
        } else if (leaf && ahead < d->st.threads + 2 && (ahead < 4 || !d->alt) && !(d->rep.on && (at & 1) == d->rep.out)) {
            d->alt = 1; d->st.left_late++;
            return 0;
        }
        d->alt = 0;
    } else if (d->skip) {
        if (!u.key) return 0;
        d->skip = 0; d->leading = 1;
    }
    if (d->leading && (u.type == 8 || u.type == 9)) { d->st.jumped++; return 0; }
    if (u.picture && !u.key) d->leading = 0;
    /* (left out pictures never go into the decoder: one that it only throws away still takes the turn of a thread) */
    if (u.picture && repeat_skip(&d->rep, at, len, u.key, ff_hevc_tmvp == 0, leaf)) return 0;
    AVPacket *p = d->pkt;
    p->data = (uint8_t *)data;
    p->size = len;
    p->pts = pts >= 0 ? pts : AV_NOPTS_VALUE;
    p->dts = dts >= 0 ? dts : AV_NOPTS_VALUE;
    p->opaque = (void *)(intptr_t)at;
    if (hevcd_test_us) hevcd_test(hevcd_test_us * (u.key ? 5 : 1));
    int n = 0;
    for (int k = 0; k < 4; k++) {
        const int r = avcodec_send_packet(d->ctx, p);
        if (r == AVERROR(EAGAIN)) { n += receive(d, out, ctx); continue; }
        if (r < 0) d->st.errors++;
        break;
    }
    return n + receive(d, out, ctx);
}

int hevcd_decode(HevcDec *d, const uint8_t *data, size_t len, int64_t pts, int64_t dts, int64_t now_pts, int64_t next_key, SwvOut out, void *ctx)
{
    if (!d || !len) return 0;
    if (!d->parser) return picture(d, data, (int)len, pts, dts, now_pts, next_key, out, ctx);
    int n = 0;
    while (len > 0) {
        uint8_t *o = NULL;
        int on = 0;
        const int used = av_parser_parse2(d->parser, d->ctx, &o, &on, data, (int)len, pts >= 0 ? pts : AV_NOPTS_VALUE, dts >= 0 ? dts : AV_NOPTS_VALUE, 0);
        if (used < 0) { d->st.errors++; break; }
        data += used;
        len -= (size_t)used;
        pts = dts = -1;
        if (on > 0) n += picture(d, o, on, d->parser->pts == AV_NOPTS_VALUE ? -1 : d->parser->pts, d->parser->dts == AV_NOPTS_VALUE ? -1 : d->parser->dts, now_pts, next_key, out, ctx);
        if (!used && !on) break;
    }
    return n;
}

void hevcd_flush(HevcDec *d, SwvOut out, void *ctx)
{
    if (!d) return;
    if (d->parser) {
        uint8_t *o = NULL;
        int on = 0;
        av_parser_parse2(d->parser, d->ctx, &o, &on, NULL, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (on > 0) picture(d, o, on, d->parser->pts == AV_NOPTS_VALUE ? -1 : d->parser->pts, -1, -1, -1, out, ctx);
    }
    avcodec_send_packet(d->ctx, NULL);
    receive(d, out, ctx);
}

#else   /* built without the patched decoder */
int      hevcd_available(void) { return 0; }
HevcDec *hevcd_create(const uint8_t *extra, size_t elen, int nal_len, int parse, int w, int h, int bits, unsigned free_kb, int cores, char *err, size_t errsz)
{
    (void)extra; (void)elen; (void)nal_len; (void)parse; (void)w; (void)h; (void)bits; (void)free_kb; (void)cores;
    snprintf(err, errsz, "built without the H.265 decoder");
    return NULL;
}
void     hevcd_destroy(HevcDec *d) { (void)d; }
int      hevcd_decode(HevcDec *d, const uint8_t *data, size_t len, int64_t pts, int64_t dts, int64_t now_pts, int64_t next_key, SwvOut out, void *ctx)
{ (void)d; (void)data; (void)len; (void)pts; (void)dts; (void)now_pts; (void)next_key; (void)out; (void)ctx; return 0; }
void     hevcd_flush(HevcDec *d, SwvOut out, void *ctx) { (void)d; (void)out; (void)ctx; }
void     hevcd_stat(const HevcDec *d, HevcStat *s) { (void)d; memset(s, 0, sizeof *s); }
#endif
