#include "a52dec.h"
#include "vsurr.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define PCM_NEON 1
#endif

#ifdef HAVE_A52
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>

struct A52Dec {
    AVCodecContext *ctx;
    AVCodecParserContext *parser;
    AVPacket *pkt;
    AVFrame *frame;
    int16_t pcm[XIPH_MAX_FRAME * 2];    /* (1.4.2: room for an Opus / Vorbis packet) */
    int64_t next_pts;                   /* 90 kHz, -1 = unknown */
    int64_t last_pp;                    /* the parser's last time stamp (it repeats it for every frame of a packet) */
    int aac;                            /* 0.6.0: FFmpeg's AAC decoder (whole ADTS frames, no parser) */
    int dts;                            /* 1.2.2: FFmpeg's DTS decoder (its core: float, 512 samples a frame) */
    int dialog;                         /* 1.1: "clear dialogue" mix (set when created) */
    uint32_t frames, errors;
    VSurr vs;                           /* 1.3: virtual surround on headphones (followed at once) */
    /* 1.4.2: Opus / Vorbis: the sound gathered and given out in pieces of XIPH_CHUNK samples */
    int xiph;                           /* 1 Opus, 2 Vorbis */
    int16_t *fifo;                      /* interleaved, fifo_n samples (fifo_ch channels) */
    int fifo_n, fifo_ch, fifo_rate, fifo_src;
    int64_t fifo_pts;                   /* 90 kHz time of its first sample, -1 = unknown */
};

int a52_available(void) { return 1; }

static volatile int g_dialog, g_vsurr;
void a52_set_dialog(int on) { g_dialog = on ? 1 : 0; }
int  a52_get_dialog(void) { return g_dialog; }
void a52_set_vsurr(int on) { g_vsurr = on ? 1 : 0; }
int  a52_get_vsurr(void) { return g_vsurr; }

A52Dec *a52_create(void)
{
    A52Dec *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_EAC3);      /* (the E-AC-3 decoder takes AC-3 too) */
    if (!c) c = avcodec_find_decoder(AV_CODEC_ID_AC3);
    d->ctx = c ? avcodec_alloc_context3(c) : NULL;
    d->parser = av_parser_init(AV_CODEC_ID_AC3);                    /* (splits AC-3 and E-AC-3 frames) */
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    if (!d->ctx || !d->parser || !d->pkt || !d->frame) { a52_destroy(d); return NULL; }
    d->ctx->thread_count = 1;
    d->dialog = g_dialog;
    /* 1.2: all channels, mixed below as AAC is (before: the decoder's own mix down, which follows the stream's
     * mix levels: some films leave the surrounds out of the stereo mix, and it sounded narrow on the Vita) */
    if (avcodec_open2(d->ctx, c, NULL) < 0) { a52_destroy(d); return NULL; }
    d->next_pts = -1;
    d->last_pp = AV_NOPTS_VALUE;
    return d;
}

/* 1.2.2: DTS (films whose only sound is DTS were silent): FFmpeg's decoder with its parser, the core only (DTS-HD's
 * lossless part is left out: the same sound for stereo, float samples, less work); mixed down like AC-3 */
int a52_dts_available(void) { return avcodec_find_decoder(AV_CODEC_ID_DTS) != NULL; }
A52Dec *a52_create_dts(void)
{
    A52Dec *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_DTS);
    d->ctx = c ? avcodec_alloc_context3(c) : NULL;
    d->parser = av_parser_init(AV_CODEC_ID_DTS);
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    if (!d->ctx || !d->parser || !d->pkt || !d->frame) { a52_destroy(d); return NULL; }
    d->ctx->thread_count = 1;
    d->dialog = g_dialog;
    d->dts = 1;
    AVDictionary *o = NULL;
    av_dict_set(&o, "core_only", "1", 0);
    int r = avcodec_open2(d->ctx, c, &o);
    av_dict_free(&o);
    if (r < 0) { a52_destroy(d); return NULL; }
    d->next_pts = -1;
    d->last_pp = AV_NOPTS_VALUE;
    return d;
}

int a52_aac_available(void) { return avcodec_find_decoder(AV_CODEC_ID_AAC) != NULL; }

A52Dec *a52_create_aac(void)
{
    const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_AAC);
    if (!c) return NULL;
    A52Dec *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->aac = 1;
    d->dialog = g_dialog;
    d->ctx = avcodec_alloc_context3(c);
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    if (!d->ctx || !d->pkt || !d->frame) { a52_destroy(d); return NULL; }
    d->ctx->thread_count = 1;
    if (avcodec_open2(d->ctx, c, NULL) < 0) { a52_destroy(d); return NULL; }   /* (ADTS headers: read by the decoder) */
    d->next_pts = -1;
    d->last_pp = AV_NOPTS_VALUE;
    return d;
}

int a52_xiph_available(int opus) { return avcodec_find_decoder(opus ? AV_CODEC_ID_OPUS : AV_CODEC_ID_VORBIS) != NULL; }

A52Dec *a52_create_xiph(int opus, const uint8_t *cfg, size_t cfg_len, int rate, int ch)
{
    const AVCodec *c = avcodec_find_decoder(opus ? AV_CODEC_ID_OPUS : AV_CODEC_ID_VORBIS);
    if (!c || (!opus && cfg_len < 3)) return NULL;          /* (Vorbis cannot start without its headers) */
    A52Dec *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->xiph = opus ? 1 : 2;
    d->dialog = g_dialog;
    d->ctx = avcodec_alloc_context3(c);
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    d->fifo = malloc((size_t)(XIPH_CHUNK + XIPH_MAX_FRAME) * 2 * sizeof(int16_t));
    if (!d->ctx || !d->pkt || !d->frame || !d->fifo) { a52_destroy(d); return NULL; }
    d->ctx->thread_count = 1;
    if (cfg_len) {
        d->ctx->extradata = av_mallocz(cfg_len + AV_INPUT_BUFFER_PADDING_SIZE);
        if (!d->ctx->extradata) { a52_destroy(d); return NULL; }
        memcpy(d->ctx->extradata, cfg, cfg_len);
        d->ctx->extradata_size = (int)cfg_len;
    }
    d->ctx->sample_rate = opus ? 48000 : rate;
    if (ch > 0) av_channel_layout_default(&d->ctx->ch_layout, ch);
    if (avcodec_open2(d->ctx, c, NULL) < 0) { a52_destroy(d); return NULL; }
    d->next_pts = -1;
    d->last_pp = AV_NOPTS_VALUE;
    d->fifo_pts = -1;
    return d;
}

void a52_destroy(A52Dec *d)
{
    if (!d) return;
    if (d->parser) av_parser_close(d->parser);
    avcodec_free_context(&d->ctx);
    av_packet_free(&d->pkt);
    av_frame_free(&d->frame);
    free(d->fifo);
    free(d);
}

static inline int16_t clip16(float v)
{
    int x = (int)(v * 32767.0f + (v >= 0 ? 0.5f : -0.5f));
    return (int16_t)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
}

/* peaks above 0.9 rounded off towards 1.0 (never above) */
static inline float soft16(float v)
{
    float a = v < 0 ? -v : v;
    if (a <= 0.9f) return v;
    float y = 0.9f + 0.1f * tanhf((a - 0.9f) / 0.1f);
    return v < 0 ? -y : y;
}

#ifdef PCM_NEON
/* clip16 of four */
static inline int16x4_t clip16x4(float32x4_t v)
{
    uint32x4_t sg = vandq_u32(vreinterpretq_u32_f32(v), vdupq_n_u32(0x80000000u));
    return vqmovn_s32(vcvtq_s32_f32(vaddq_f32(vmulq_n_f32(v, 32767.0f), vreinterpretq_f32_u32(vorrq_u32(sg, vreinterpretq_u32_f32(vdupq_n_f32(0.5f)))))));
}
#endif

/* the decoded frame as interleaved 16-bit stereo (or mono); more channels than two (the decoder did not mix
 * them down): left / right with the centre and the surrounds added at -3 dB */
static int to_pcm(A52Dec *d, int *out_ch)
{
    AVFrame *f = d->frame;
    int n = f->nb_samples, ch = f->ch_layout.nb_channels;
    if (n <= 0 || n > (d->xiph ? XIPH_MAX_FRAME : A52_MAX_SAMPLES) || ch <= 0) return 0;
    int s32 = f->format == AV_SAMPLE_FMT_S32P;               /* 1.2.2: DTS's exact (fixed point) output */
    int planar = f->format == AV_SAMPLE_FMT_FLTP, flt = planar || f->format == AV_SAMPLE_FMT_FLT;
    if (!flt && !s32) return 0;
    #define SAMPLE(c, i) (s32 ? (float)((const int32_t *)f->extended_data[c])[i] * (1.0f / 2147483648.0f) : \
                          planar ? ((const float *)f->extended_data[c])[i] : ((const float *)f->data[0])[(i) * ch + (c)])
    if (ch == 1) {
        for (int i = 0; i < n; i++) d->pcm[i] = clip16(SAMPLE(0, i));
        *out_ch = 1;
        return n;
    }
    if (ch == 2) {
        int i = 0;
#ifdef PCM_NEON
        for (; planar && i + 4 <= n; i += 4) {
            int16x4x2_t o = { { clip16x4(vld1q_f32((const float *)f->extended_data[0] + i)), clip16x4(vld1q_f32((const float *)f->extended_data[1] + i)) } };
            vst2_s16(d->pcm + 2 * i, o);
        }
#endif
        for (; i < n; i++) { d->pcm[2 * i] = clip16(SAMPLE(0, i)); d->pcm[2 * i + 1] = clip16(SAMPLE(1, i)); }
        *out_ch = 2;
        return n;
    }
    int fl = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_FRONT_LEFT);
    int fr = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_FRONT_RIGHT);
    int fc = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_FRONT_CENTER);
    int sl = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_SIDE_LEFT);
    int sr = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_SIDE_RIGHT);
    if (sl < 0) sl = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_BACK_LEFT);
    if (sr < 0) sr = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_BACK_RIGHT);
    if (fl < 0) fl = 0;
    if (fr < 0) fr = 1;
    /* 1.1 "clear dialogue": the centre (where the voices are) at full level, the surrounds at half, and the
     * whole about 3 dB louder than the usual mix (which divides by the sum of the levels, 2.4 for 5.1: the
     * quiet films); peaks that would clip are rounded off instead */
    const float k = 0.7071f, kc = d->dialog ? 1.0f : k, ks = d->dialog ? 0.5f : k;
    const float norm = d->dialog ? 0.6f : 1.0f / (1.0f + k + k);
    int vs = g_vsurr && sl >= 0 && sr >= 0;                   /* 1.3: headphones: virtual surround */
    if (vs) vsurr_prepare(&d->vs, f->sample_rate);
    int i = 0;
#ifdef PCM_NEON
    if (planar && !vs && !d->dialog && fc >= 0 && sl >= 0 && sr >= 0) {
        const float *pl = (const float *)f->extended_data[fl], *pr = (const float *)f->extended_data[fr], *pc = (const float *)f->extended_data[fc];
        const float *ql = (const float *)f->extended_data[sl], *qr = (const float *)f->extended_data[sr];
        for (; i + 4 <= n; i += 4) {
            float32x4_t c = vmulq_n_f32(vld1q_f32(pc + i), kc);
            float32x4_t l = vmulq_n_f32(vmlaq_n_f32(vaddq_f32(vld1q_f32(pl + i), c), vld1q_f32(ql + i), ks), norm);
            float32x4_t r = vmulq_n_f32(vmlaq_n_f32(vaddq_f32(vld1q_f32(pr + i), c), vld1q_f32(qr + i), ks), norm);
            int16x4x2_t o = { { clip16x4(l), clip16x4(r) } };
            vst2_s16(d->pcm + 2 * i, o);
        }
    }
#endif
    for (; i < n; i++) {
        float c = fc >= 0 ? SAMPLE(fc, i) * kc : 0.0f;
        float ls = sl >= 0 ? SAMPLE(sl, i) : 0.0f, rs = sr >= 0 ? SAMPLE(sr, i) : 0.0f;
        if (vs) vsurr_rear(&d->vs, ls, rs, &ls, &rs);
        float l = (SAMPLE(fl, i) + c + ls * ks) * norm;
        float r = (SAMPLE(fr, i) + c + rs * ks) * norm;
        if (d->dialog) { l = soft16(l); r = soft16(r); }
        d->pcm[2 * i] = clip16(l);
        d->pcm[2 * i + 1] = clip16(r);
    }
    #undef SAMPLE
    *out_ch = 2;
    return n;
}

/* 1.4.2: n samples of d->pcm into the fifo; every XIPH_CHUNK samples go out, timed from the packets' times */
static void xiph_push(A52Dec *d, int n, int rate, int ch, int src, int64_t pts, A52Out out, void *ctx)
{
    if (d->fifo_n && (rate != d->fifo_rate || ch != d->fifo_ch)) d->fifo_n = 0;   /* (a new format: the rest is left out) */
    if (!d->fifo_n) d->fifo_pts = pts >= 0 ? pts : d->fifo_pts;
    else if (pts >= 0) d->fifo_pts = pts - (int64_t)d->fifo_n * 90000 / rate;   /* followed: the packet's own time */
    d->fifo_rate = rate;
    d->fifo_ch = ch;
    d->fifo_src = src;
    memcpy(d->fifo + (size_t)d->fifo_n * (size_t)ch, d->pcm, (size_t)n * (size_t)ch * sizeof(int16_t));
    d->fifo_n += n;
    while (d->fifo_n >= XIPH_CHUNK) {
        out(ctx, d->fifo, XIPH_CHUNK, rate, ch, src, 0, d->fifo_pts);
        d->fifo_n -= XIPH_CHUNK;
        memmove(d->fifo, d->fifo + (size_t)XIPH_CHUNK * (size_t)ch, (size_t)d->fifo_n * (size_t)ch * sizeof(int16_t));
        if (d->fifo_pts >= 0) d->fifo_pts += (int64_t)XIPH_CHUNK * 90000 / rate;
    }
}

static void decode(A52Dec *d, const uint8_t *frame, int size, int64_t pts, A52Out out, void *ctx)
{
    int eac3 = d->dts ? 2 : !d->aac && !d->xiph && size > 5 && (frame[5] >> 3) > 10;  /* bsid above 10: E-AC-3 (1.2.2: 2 = DTS) */
    d->pkt->data = (uint8_t *)frame;
    d->pkt->size = size;
    if (avcodec_send_packet(d->ctx, d->pkt) < 0) { d->errors++; return; }
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        int ch = 0, n = to_pcm(d, &ch), rate = d->frame->sample_rate;
        if (d->xiph && n > 0 && rate > 0) {                   /* 1.4.2: gathered, given out in equal pieces */
            int src = d->ctx->ch_layout.nb_channels;
            d->frames++;
            xiph_push(d, n, rate, ch, src > 0 ? src : ch, pts, out, ctx);
            pts = -1;
            av_frame_unref(d->frame);
            continue;
        }
        if (n > 0 && rate > 0) {
            if (pts < 0) pts = d->next_pts;
            d->frames++;
            int src = d->ctx->ch_layout.nb_channels;
            out(ctx, d->pcm, n, rate, ch, src > 0 ? src : ch, eac3, pts);
            d->next_pts = pts >= 0 ? pts + (int64_t)n * 90000 / rate : -1;
            pts = -1;
        } else d->errors++;
        av_frame_unref(d->frame);
    }
}

void a52_feed(A52Dec *d, const uint8_t *data, size_t len, int64_t pts, A52Out out, void *ctx)
{
    int64_t in_pts = pts >= 0 ? pts : AV_NOPTS_VALUE;        /* the parser gives each frame the time of the packet it began in */
    while (len > 0) {
        uint8_t *fr = NULL;
        int fs = 0;
        int used = av_parser_parse2(d->parser, d->ctx, &fr, &fs, data, (int)len, in_pts, in_pts, 0);
        in_pts = AV_NOPTS_VALUE;
        if (used < 0) { d->errors++; return; }
        if ((size_t)used > len) used = (int)len;            /* (never more than was given) */
        data += used;
        len -= (size_t)used;
        if (fs > 0) {
            /* 0.5.0: the parser gives the packet's time to EVERY frame that came in that packet. Matroska puts
             * several AC-3 frames in one block (8 frames, 256 ms, in the films on the device): all 8 got the same
             * time, so the sound clock stood still for 224 ms and then jumped 256 ms, and the picture, which
             * follows that clock, was dropped as late again and again. Only a new time counts; the frames after
             * it continue from the previous one. */
            int64_t pp = d->parser->pts;
            if (pp == d->last_pp) pp = AV_NOPTS_VALUE;
            else if (pp != AV_NOPTS_VALUE) d->last_pp = pp;
            decode(d, fr, fs, pp != AV_NOPTS_VALUE ? pp : -1, out, ctx);
        }
        if (used == 0 && fs == 0) { d->errors++; break; }   /* the parser took nothing: the rest of this packet is lost (counted) */
    }
}

void a52_feed_frame(A52Dec *d, const uint8_t *data, size_t len, int64_t pts, A52Out out, void *ctx)
{
    if (!d || !len) return;
    decode(d, data, (int)len, pts, out, ctx);
}

/* 1.2: one 5.1 AAC frame as six labelled planes (L R C LFE Ls Rs), for learning the Vita decoder's order */
int a52_aac_raw6(A52Dec *d, const uint8_t *frame, size_t len, float *planes, int maxn)
{
    if (!d || !d->aac || !len) return 0;
    d->pkt->data = (uint8_t *)frame;
    d->pkt->size = (int)len;
    if (avcodec_send_packet(d->ctx, d->pkt) < 0) return 0;
    int got = 0;
    while (avcodec_receive_frame(d->ctx, d->frame) == 0) {
        AVFrame *f = d->frame;
        int n = f->nb_samples, ch = f->ch_layout.nb_channels;
        int planar = f->format == AV_SAMPLE_FMT_FLTP, flt = planar || f->format == AV_SAMPLE_FMT_FLT;
        if (!got && ch == 6 && flt && n > 0 && n <= maxn) {
            static const enum AVChannel L[6] = { AV_CHAN_FRONT_LEFT, AV_CHAN_FRONT_RIGHT, AV_CHAN_FRONT_CENTER,
                                                 AV_CHAN_LOW_FREQUENCY, AV_CHAN_SIDE_LEFT, AV_CHAN_SIDE_RIGHT };
            for (int k = 0; k < 6; k++) {
                int c = av_channel_layout_index_from_channel(&f->ch_layout, L[k]);
                if (c < 0 && k == 4) c = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_BACK_LEFT);
                if (c < 0 && k == 5) c = av_channel_layout_index_from_channel(&f->ch_layout, AV_CHAN_BACK_RIGHT);
                float *o = planes + (size_t)k * (size_t)n;
                for (int i = 0; i < n; i++)
                    o[i] = c < 0 ? 0.0f : planar ? ((const float *)f->extended_data[c])[i] : ((const float *)f->data[0])[i * ch + c];
            }
            got = n;
        }
        av_frame_unref(f);
    }
    return got;
}

void a52_stats(const A52Dec *d, uint32_t *frames, uint32_t *errors)
{
    *frames = d ? d->frames : 0;
    *errors = d ? d->errors : 0;
}

#else   /* built without FFmpeg */

int     a52_available(void) { return 0; }
void    a52_set_dialog(int on) { (void)on; }
int     a52_get_dialog(void) { return 0; }
void    a52_set_vsurr(int on) { (void)on; }
int     a52_get_vsurr(void) { return 0; }
A52Dec *a52_create(void) { return NULL; }
void    a52_destroy(A52Dec *d) { (void)d; }
void    a52_feed(A52Dec *d, const uint8_t *data, size_t len, int64_t pts, A52Out out, void *ctx)
{
    (void)d; (void)data; (void)len; (void)pts; (void)out; (void)ctx;
}
void    a52_stats(const A52Dec *d, uint32_t *frames, uint32_t *errors) { (void)d; *frames = *errors = 0; }
int     a52_aac_available(void) { return 0; }
int     a52_aac_raw6(A52Dec *d, const uint8_t *frame, size_t len, float *planes, int maxn)
{ (void)d; (void)frame; (void)len; (void)planes; (void)maxn; return 0; }
A52Dec *a52_create_aac(void) { return NULL; }
int     a52_xiph_available(int opus) { (void)opus; return 0; }
A52Dec *a52_create_xiph(int opus, const uint8_t *cfg, size_t cfg_len, int rate, int ch)
{ (void)opus; (void)cfg; (void)cfg_len; (void)rate; (void)ch; return NULL; }
int     a52_dts_available(void) { return 0; }
A52Dec *a52_create_dts(void) { return NULL; }
void    a52_feed_frame(A52Dec *d, const uint8_t *data, size_t len, int64_t pts, A52Out out, void *ctx)
{
    (void)d; (void)data; (void)len; (void)pts; (void)out; (void)ctx;
}

#endif
