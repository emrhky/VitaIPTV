/* 1.1: volume boost with a limiter, and a speaker mode (see audiofx.h). */
#include "audiofx.h"
#include <math.h>
#include <string.h>
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define AFX_NEON 1
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define CHUNK 256                       /* samples per channel the limiter looks at together (5 ms at 48 kHz) */
#define CEIL 0.93f                      /* the limiter keeps peaks below this (about -0.6 dB) */

/* 1.2 level: where the sound is brought, and how far and how fast */
#define LV_TARGET 0.1f                  /* -20 dBFS average (RMS) */
#define LV_MIN    0.5f                  /* -6 dB */
#define LV_MAX    4.0f                  /* +12 dB */
#define LV_SILENT 0.003f                /* -50 dBFS: a pause, not measured */
#define LV_TAU    3.0f                  /* seconds the average looks back */
#define LV_DBS    3.0f                  /* dB a second the gain moves at most (6 in the first 3 s) */

/* 1.2.2 night (level 2): loud scenes down at once, a compressor over the levelled sound */
#define NC_THR    -20.0f                /* dBFS (RMS of 5 ms) above which it turns the sound down */
#define NC_RATIO  4.0f
#define NC_ATTACK 0.005f                /* s */
#define NC_RELEASE 0.12f                /* s */
#define NC_REL_DBS 40.0f                /* dB a second the gain may come back up (6 otherwise) */

#define FD_WIDE   0.8f                  /* 1.3 speakers: the sides' difference above 300 Hz, +0.8 (about +5 dB) */
#define FD_FEED   0.45f                 /* 1.3 headphones: the other side's low / middle sounds at about -7 dB */

static volatile int g_boost, g_speaker, g_level, g_field;

void afx_set_field(int field) { g_field = field < 0 || field > 2 ? 0 : field; }
int  afx_get_field(void) { return g_field; }

void afx_field(AudioFx *fx, int field)
{
    if (field != fx->field) { fx->f_z[0] = fx->f_z[1] = 0.0f; fx->rate = 0; }   /* (the filter made again) */
    fx->field = field;
}

void afx_set_global(int boost, int speaker, int level)
{
    g_boost = boost < 0 ? 0 : boost > 3 ? 3 : boost;
    g_speaker = speaker ? 1 : 0;
    g_level = level < 0 ? 0 : level > 2 ? 2 : level;      /* (1.2.2: 2 night) */
}

void afx_get_global(int *boost, int *speaker, int *level)
{
    *boost = g_boost;
    *speaker = g_speaker;
    *level = g_level;
}

void afx_init(AudioFx *fx)
{
    memset(fx, 0, sizeof *fx);
    fx->gain = 1.0f;
    fx->lv_gain = 1.0f;
    fx->nc_env = -100.0f;
}

void afx_set(AudioFx *fx, int boost, int speaker, int level)
{
    if (speaker != fx->speaker) memset(fx->z, 0, sizeof fx->z);
    if (level != fx->level) { fx->lv_pow = 0; fx->lv_gain = 1.0f; fx->lv_n = 0; fx->nc_env = -100.0f; }
    fx->boost = boost;
    fx->speaker = speaker;
    fx->level = level;
}

int afx_active(const AudioFx *fx) { return fx->boost > 0 || fx->speaker || fx->level || fx->field; }

/* RBJ audio EQ cookbook biquads, normalised (a0 = 1) */
static void design(AudioFx *fx, int rate)
{
    double w = 2.0 * M_PI * 150.0 / rate, c = cos(w), s = sin(w), al = s / (2.0 * 0.7071);
    double a0 = 1.0 + al;
    fx->b[0][0] = (float)((1.0 + c) / 2.0 / a0);            /* high-pass, 150 Hz, Butterworth */
    fx->b[0][1] = (float)(-(1.0 + c) / a0);
    fx->b[0][2] = fx->b[0][0];
    fx->b[0][3] = (float)(-2.0 * c / a0);
    fx->b[0][4] = (float)((1.0 - al) / a0);
    double A = pow(10.0, 3.0 / 40.0);                       /* peaking, +3 dB at 3 kHz, Q 1 */
    w = 2.0 * M_PI * 3000.0 / rate;
    c = cos(w);
    s = sin(w);
    al = s / 2.0;
    a0 = 1.0 + al / A;
    fx->b[1][0] = (float)((1.0 + al * A) / a0);
    fx->b[1][1] = (float)(-2.0 * c / a0);
    fx->b[1][2] = (float)((1.0 - al * A) / a0);
    fx->b[1][3] = (float)(-2.0 * c / a0);
    fx->b[1][4] = (float)((1.0 - al / A) / a0);
    memset(fx->z, 0, sizeof fx->z);
    fx->f_a = (float)(1.0 - exp(-2.0 * M_PI * (fx->field == 1 ? 300.0 : 700.0) / rate));   /* 1.3: one-pole */
    fx->f_z[0] = fx->f_z[1] = 0.0f;
    fx->rate = rate;
}

static inline float biquad(const float *b, float *z, float x)
{
    float y = b[0] * x + z[0];                              /* transposed direct form II */
    z[0] = b[1] * x - b[3] * y + z[1];
    z[1] = b[2] * x - b[4] * y;
    return y;
}

static inline float soft_clip(float x)
{
    float a = x < 0 ? -x : x;
    if (a <= 0.9f) return x;
    float y = 0.9f + 0.1f * tanhf((a - 0.9f) / 0.1f);       /* never above 1.0 */
    return x < 0 ? -y : y;
}

/* ---- the work on one chunk (n samples a channel), in C and, for stereo, with NEON: the sound goes through it on every channel, and the
 * C code took as much of the ARM as the whole AC-3 decoder. Both give the same samples but for the last bit. */
static void chunk_filter_c(AudioFx *fx, const int16_t *p, float *buf, int n, int ch)
{
    for (int c = 0; c < ch; c++)
        for (int i = c; i < n * ch; i += ch) {
            float x = (float)p[i] * (1.0f / 32768.0f);
            if (fx->speaker) {
                x = biquad(fx->b[0], fx->z[0][c], x);
                x = biquad(fx->b[1], fx->z[1][c], x);
            }
            buf[i] = x;
        }
    if (fx->field && ch == 2) {                              /* 1.3: the sound field (stereo) */
        float a = fx->f_a;
        for (int i = 0; i < n; i++) {
            float l = buf[2 * i], r = buf[2 * i + 1];
            if (fx->field == 1) {                            /* speakers: M + S', S' = S + w * high-pass(S) */
                float m = 0.5f * (l + r), s = 0.5f * (l - r);
                fx->f_z[0] += a * (s - fx->f_z[0]);         /* (low-pass of S; S minus it: the high-pass) */
                s += FD_WIDE * (s - fx->f_z[0]);
                l = m + s;
                r = m - s;
            } else {                                         /* headphones: each side gets feed * (lp(other) - lp(own)) */
                fx->f_z[0] += a * (l - fx->f_z[0]);
                fx->f_z[1] += a * (r - fx->f_z[1]);
                float d = FD_FEED * (fx->f_z[1] - fx->f_z[0]);   /* (equal sides: 0, mono stays as it is) */
                l += d;
                r -= d;
            }
            buf[2 * i] = l;
            buf[2 * i + 1] = r;
        }
    }
}

/* the highest sample and the sum of the squares */
static void chunk_measure_c(const float *buf, int cnt, float *peak, float *sum)
{
    for (int i = 0; i < cnt; i++) {
        float a = buf[i] < 0 ? -buf[i] : buf[i];
        if (a > *peak) *peak = a;
        *sum += buf[i] * buf[i];
    }
}

/* gain g0 + step * (i + 1), the peaks rounded off, 16 bits again */
static void chunk_gain_c(const float *buf, int16_t *p, int from, int n, int ch, float g0, float step)
{
    for (int i = from; i < n; i++) {
        float g = g0 + step * (float)(i + 1);
        for (int c = 0; c < ch; c++) {
            float y = soft_clip(buf[i * ch + c] * g) * 32767.0f;
            p[i * ch + c] = (int16_t)(y >= 0 ? y + 0.5f : y - 0.5f);
        }
    }
}

#ifdef AFX_NEON
/* left and right beside each other in one register: every filter runs once for both */
static inline __attribute__((always_inline)) void filter_neon(AudioFx *fx, const int16_t *p, float *buf, int n, const int speaker, const int field)
{
    const float (*b)[5] = (const float (*)[5])fx->b;
    const float32x2_t scale = vdup_n_f32(1.0f / 32768.0f), half = vdup_n_f32(0.5f);
    const uint32x2_t neg = vcreate_u32(0x8000000000000000ULL);             /* the sign of the right one */
    float32x2_t z[2][2], fz, fa, fw;
    for (int f = 0; f < 2; f++) for (int k = 0; k < 2; k++) z[f][k] = vset_lane_f32(fx->z[f][1][k], vdup_n_f32(fx->z[f][0][k]), 1);
    if (field == 1) {                                        /* middle and side; only the side is filtered */
        fz = vset_lane_f32(0.0f, vdup_n_f32(fx->f_z[0]), 0);
        fa = vset_lane_f32(0.0f, vdup_n_f32(fx->f_a), 0);
        fw = vset_lane_f32(0.0f, vdup_n_f32(FD_WIDE), 0);
    } else { fz = vld1_f32(fx->f_z); fa = vdup_n_f32(fx->f_a); fw = vdup_n_f32(FD_FEED); }
    for (int i = 0; i < n; i++, p += 2, buf += 2) {
        int16x4_t s = vreinterpret_s16_s32(vld1_dup_s32((const int32_t *)(const void *)p));
        float32x2_t x = vmul_f32(vcvt_f32_s32(vget_low_s32(vmovl_s16(s))), scale);
        if (speaker)
            for (int f = 0; f < 2; f++) {
                float32x2_t y = vmla_n_f32(z[f][0], x, b[f][0]);
                z[f][0] = vadd_f32(vmls_n_f32(vmul_n_f32(x, b[f][1]), y, b[f][3]), z[f][1]);
                z[f][1] = vmls_n_f32(vmul_n_f32(x, b[f][2]), y, b[f][4]);
                x = y;
            }
        if (field == 1) {
            #define OTHER_SIGN(v) vreinterpret_f32_u32(veor_u32(vreinterpret_u32_f32(v), neg))
            float32x2_t ms = vmul_f32(vpadd_f32(x, OTHER_SIGN(x)), half);     /* (l + r, l - r) / 2 */
            fz = vmla_f32(fz, vsub_f32(ms, fz), fa);
            ms = vmla_f32(ms, vsub_f32(ms, fz), fw);
            x = vpadd_f32(ms, OTHER_SIGN(ms));
        } else if (field == 2) {
            fz = vmla_f32(fz, vsub_f32(x, fz), fa);
            x = vmla_f32(x, vsub_f32(vrev64_f32(fz), fz), fw);
        }
        vst1_f32(buf, x);
    }
    for (int f = 0; f < 2; f++) for (int k = 0; k < 2; k++) { fx->z[f][0][k] = vget_lane_f32(z[f][k], 0); fx->z[f][1][k] = vget_lane_f32(z[f][k], 1); }
    if (field == 1) fx->f_z[0] = vget_lane_f32(fz, 1);
    else if (field == 2) vst1_f32(fx->f_z, fz);
}

static void chunk_filter(AudioFx *fx, const int16_t *p, float *buf, int n, int ch)
{
    if (ch != 2) chunk_filter_c(fx, p, buf, n, ch);
    else if (fx->speaker) {
        if (fx->field == 1) filter_neon(fx, p, buf, n, 1, 1);
        else if (fx->field) filter_neon(fx, p, buf, n, 1, 2);
        else filter_neon(fx, p, buf, n, 1, 0);
    } else if (fx->field == 1) filter_neon(fx, p, buf, n, 0, 1);
    else if (fx->field) filter_neon(fx, p, buf, n, 0, 2);
    else filter_neon(fx, p, buf, n, 0, 0);
}

static void chunk_measure(const float *buf, int cnt, float *peak, float *sum)
{
    float32x4_t m0 = vdupq_n_f32(0), m1 = m0, s0 = m0, s1 = m0;
    int i = 0;
    for (; i + 8 <= cnt; i += 8) {
        float32x4_t a = vld1q_f32(buf + i), b = vld1q_f32(buf + i + 4);
        m0 = vmaxq_f32(m0, vabsq_f32(a)); m1 = vmaxq_f32(m1, vabsq_f32(b));
        s0 = vmlaq_f32(s0, a, a); s1 = vmlaq_f32(s1, b, b);
    }
    m0 = vmaxq_f32(m0, m1); s0 = vaddq_f32(s0, s1);
    float32x2_t m = vpmax_f32(vget_low_f32(m0), vget_high_f32(m0)), s = vpadd_f32(vget_low_f32(s0), vget_high_f32(s0));
    *peak = vget_lane_f32(vpmax_f32(m, m), 0);
    *sum = vget_lane_f32(vpadd_f32(s, s), 0);
    chunk_measure_c(buf + i, cnt - i, peak, sum);
}

static void chunk_gain(const float *buf, int16_t *p, int n, int ch, float g0, float step, float peak)
{
    const float top = peak * (step > 0 ? g0 + step * (float)n : g0);       /* (the limiter keeps it below CEIL) */
    if (ch != 2 || top > 0.95f) { chunk_gain_c(buf, p, 0, n, ch, g0, step); return; }
    const uint32x4_t sign = vdupq_n_u32(0x80000000u);
    const float32x4_t lim = vdupq_n_f32(0.9f), zero = vdupq_n_f32(0), vg = vdupq_n_f32(g0), half = vdupq_n_f32(0.5f);
    float32x4_t k = vcombine_f32(vdup_n_f32(1.0f), vdup_n_f32(2.0f));
    const int soft = top > 0.9f;
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        int16x4_t o[2];
        for (int j = 0; j < 2; j++) {
            float32x4_t y = vmulq_f32(vld1q_f32(buf + 2 * i + 4 * j), vmlaq_n_f32(vg, k, step));
            uint32x4_t sg = vandq_u32(vreinterpretq_u32_f32(y), sign);
            if (soft) {                                      /* above 0.9: 0.9 + 0.1 * tanh(u), u up to 0.5 here: its series */
                float32x4_t a = vabsq_f32(y), u = vmulq_n_f32(vmaxq_f32(vsubq_f32(a, lim), zero), 10.0f), u2 = vmulq_f32(u, u);
                float32x4_t t = vmlaq_n_f32(vdupq_n_f32(-17.0f / 315.0f), u2, 62.0f / 2835.0f);
                t = vmlaq_f32(vdupq_n_f32(2.0f / 15.0f), u2, t);
                t = vmlaq_f32(vdupq_n_f32(-1.0f / 3.0f), u2, t);
                t = vmlaq_f32(vdupq_n_f32(1.0f), u2, t);
                a = vmlaq_n_f32(vminq_f32(a, lim), vmulq_f32(u, t), 0.1f);
                y = vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(a), sg));
            }
            y = vmulq_n_f32(y, 32767.0f);
            y = vaddq_f32(y, vreinterpretq_f32_u32(vorrq_u32(vreinterpretq_u32_f32(half), sg)));
            o[j] = vqmovn_s32(vcvtq_s32_f32(y));
            k = vaddq_f32(k, vdupq_n_f32(2.0f));
        }
        vst1q_s16(p + 2 * i, vcombine_s16(o[0], o[1]));
    }
    chunk_gain_c(buf, p, i, n, ch, g0, step);
}
#else
#define chunk_filter chunk_filter_c
#define chunk_measure chunk_measure_c
#define chunk_gain(buf, p, n, ch, g0, step, peak) chunk_gain_c(buf, p, 0, n, ch, g0, step)
#endif

void afx_process(AudioFx *fx, int16_t *pcm, int samples, int ch, int rate)
{
    if (!afx_active(fx) || samples <= 0 || ch < 1 || ch > 2 || rate <= 0) {
        fx->gain = 1.0f;
        return;
    }
    if (rate != fx->rate || ch != fx->ch) { design(fx, rate); fx->ch = ch; }
    float target = fx->boost ? powf(10.0f, 3.0f * (float)fx->boost / 20.0f) : 1.0f;
    float rel = powf(10.0f, (fx->level == 2 ? NC_REL_DBS : 6.0f) * (float)CHUNK / (float)rate / 20.0f);   /* gain back up: about 6 dB a second (night: 40) */
    float buf[CHUNK * 2];
    float csec = (float)CHUNK / (float)rate;                 /* (a chunk's length in seconds) */
    for (int off = 0; off < samples; off += CHUNK) {
        int n = samples - off < CHUNK ? samples - off : CHUNK;
        int16_t *p = pcm + (size_t)off * (size_t)ch;
        float peak = 0.0f, ms = 0.0f;
        chunk_filter(fx, p, buf, n, ch);
        chunk_measure(buf, n * ch, &peak, &ms);
        float want = target;
        if (fx->level) {                                     /* 1.2: the channel's loudness towards one level */
            ms /= (float)(n * ch);
            float cg = 1.0f;                                 /* 1.2.2 night: the compressor's gain for this chunk */
            if (fx->level == 2 && ms > 0.0f) {               /* (on the levelled sound; it is measured first, so a loud
                                                              * scene does not turn the levelling down for seconds) */
                float db = 10.0f * log10f(ms * fx->lv_gain * fx->lv_gain + 1e-12f);
                float a = 1.0f - expf(-csec / (db > fx->nc_env ? NC_ATTACK : NC_RELEASE));
                fx->nc_env += a * (db - fx->nc_env);
                if (fx->nc_env > NC_THR) cg = powf(10.0f, -(fx->nc_env - NC_THR) * (1.0f - 1.0f / NC_RATIO) / 20.0f);
            }
            if (ms > LV_SILENT * LV_SILENT) {                /* (pauses do not count) */
                float mse = ms * cg * cg;
                int early = fx->lv_n * csec < 3.0f;
                float a = csec / (early ? 0.5f : LV_TAU);
                if (a > 1.0f) a = 1.0f;
                fx->lv_pow = fx->lv_n ? fx->lv_pow + a * (mse - fx->lv_pow) : mse;
                fx->lv_n++;
                float g = sqrtf(LV_TARGET * LV_TARGET / fx->lv_pow);
                if (g < LV_MIN) g = LV_MIN;
                if (g > LV_MAX) g = LV_MAX;
                float stepmax = powf(10.0f, (early ? 2.0f : 1.0f) * LV_DBS * csec / 20.0f);
                if (g > fx->lv_gain * stepmax) g = fx->lv_gain * stepmax;
                if (g < fx->lv_gain / stepmax) g = fx->lv_gain / stepmax;
                fx->lv_gain = g;
            }
            want *= fx->lv_gain * cg;
        }
        if (peak * want > CEIL) want = CEIL / peak;
        float g0 = fx->gain, g1;
        if (want < g0) g0 = g1 = want;                      /* down at once: this chunk's peak is known before */
        else { g1 = g0 * rel; if (g1 > want) g1 = want; }   /* up slowly */
        float step = (g1 - g0) / (float)n;
        chunk_gain(buf, p, n, ch, g0, step, peak);
        fx->gain = g1;
    }
}
