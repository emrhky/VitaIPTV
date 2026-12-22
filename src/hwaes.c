/* 1.2.5: AES on the Vita's crypto engine (see hwaes.h) */
#include "hwaes.h"

#include <stdio.h>
#include <string.h>

#if defined(HAVE_DMAC5) && defined(HAVE_TLS)
#include <mbedtls/aes.h>
#ifdef __vita__
#include <psp2/kernel/processmgr.h>
static uint64_t us(void) { return sceKernelGetProcessTimeWide(); }
#else
uint64_t us(void);                      /* (tests) */
#endif

/* (declared here: older SDKs have the stub without psp2/dmac5.h) */
typedef struct { const void *src; void *dst; uint32_t length; const void *key; uint32_t keysize; void *iv; } Dmac5Param;
int sceSblDmac5EncDec(void *param, uint32_t command);

#define CMD_DEC 2u
#define CMD_ENC 1u
#define CMD_CBC 0x08u
#define CMD_CTR 0x20u
#define CMD_BITS(b) ((((uint32_t)(b) << 2) - 0x100u) & 0x300u)

#define BLK 16384
/* the engine reads and writes these (whole cache lines of its own: the caller's buffers begin anywhere) */
static uint8_t g_in[BLK] __attribute__((aligned(64))), g_out[BLK] __attribute__((aligned(64)));
static volatile int g_on, g_busy, g_fails;
static int g_tested, g_err;
static uint64_t g_bytes;

static int run(uint32_t cmd, const uint8_t *key, int bits, uint8_t *iv, const uint8_t *in, uint8_t *out, size_t n)
{
    uint8_t v[16];
    int ok = 1;
    if (__sync_lock_test_and_set(&g_busy, 1)) return 0;      /* (another thread has it: software, no waiting) */
    memcpy(v, iv, 16);
    for (size_t at = 0; ok && at < n; ) {
        size_t k = n - at > BLK ? BLK : n - at;
        memcpy(g_in, in + at, k);
        Dmac5Param p = { g_in, g_out, (uint32_t)k, key, (uint32_t)bits, v };
        uint8_t next[16];
        if (cmd & CMD_CBC) memcpy(next, g_in + k - 16, 16);
        else {
            uint32_t c = (uint32_t)(k / 16);                 /* (the caller sees to it that 32 bits do not run over) */
            memcpy(next, v, 16);
            c += (uint32_t)v[12] << 24 | (uint32_t)v[13] << 16 | (uint32_t)v[14] << 8 | v[15];
            next[12] = (uint8_t)(c >> 24); next[13] = (uint8_t)(c >> 16); next[14] = (uint8_t)(c >> 8); next[15] = (uint8_t)c;
        }
        int r = sceSblDmac5EncDec(&p, cmd | CMD_BITS(bits));
        if (r < 0) {
            g_err = r;
            ok = 0;
            break;
        }
        memcpy(out + at, g_out, k);
        memcpy(v, next, 16);
        at += k;
        g_bytes += k;
    }
    if (ok) { memcpy(iv, v, 16); g_fails = 0; }
    else if (++g_fails >= 3) g_on = 0;
    __sync_lock_release(&g_busy);
    return ok;
}

static int usable(int bits, size_t n) { return g_on && n >= HWAES_MIN && n % 16 == 0 && (bits == 128 || bits == 256); }

int hwaes_cbc_dec(const uint8_t *key, int bits, uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n)
{
    if (!usable(bits, n) || (in == out && n > BLK)) return 0;    /* (in place: whole or not at all) */
    return run(CMD_DEC | CMD_CBC, key, bits, iv, in, out, n);
}

int hwaes_ctr(const uint8_t *key, int bits, const uint8_t ctr[16], const uint8_t *in, uint8_t *out, size_t n)
{
    uint8_t v[16];
    if (!usable(bits, n) || (in == out && n > BLK)) return 0;
    uint32_t c = (uint32_t)ctr[12] << 24 | (uint32_t)ctr[13] << 16 | (uint32_t)ctr[14] << 8 | ctr[15];
    if (c + (uint32_t)(n / 16) < c) return 0;                 /* GCM counts in 32 bits, the engine in 128 */
    memcpy(v, ctr, 16);
    return run(CMD_ENC | CMD_CTR, key, bits, v, in, out, n);
}

uint64_t hwaes_bytes(void) { return g_bytes; }

int hwaes_init(char *note, size_t cap)
{
    static uint8_t in[BLK], hw[BLK], sw[BLK];
    uint8_t key[32], iv[16], a[16], b[16], sb[16];
    uint64_t t_hw = 0, t_sw = 0;
    const char *bad = NULL;
    if (cap) note[0] = 0;
    if (g_tested) return g_on;
    g_tested = 1;
    for (int i = 0; i < BLK; i++) in[i] = (uint8_t)(i * 7 + (i >> 8) * 13 + 5);
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)(i * 29 + 3);
    for (int i = 0; i < 16; i++) iv[i] = (uint8_t)(0xF0 - i * 3);
    iv[14] = 0xFF; iv[15] = 0xF1;                            /* (the counter carries over a byte, then over the next) */
    mbedtls_aes_context c;
    g_on = 1;
    for (int bits = 128; bits <= 256 && !bad; bits += 128)
        for (int mode = 0; mode < 2 && !bad; mode++) {       /* 0 CBC decrypting, 1 CTR */
            mbedtls_aes_init(&c);
            memcpy(a, iv, 16);
            memcpy(b, iv, 16);
            uint64_t t0 = us();
            if (mode == 0) {
                mbedtls_aes_setkey_dec(&c, key, (unsigned)bits);
                mbedtls_aes_crypt_cbc(&c, MBEDTLS_AES_DECRYPT, BLK, a, in, sw);
            } else {
                size_t off = 0;
                mbedtls_aes_setkey_enc(&c, key, (unsigned)bits);
                mbedtls_aes_crypt_ctr(&c, BLK, &off, a, sb, in, sw);
            }
            uint64_t t1 = us(), best = (uint64_t)-1;
            mbedtls_aes_free(&c);
            t_sw += t1 - t0;
            for (int k = 0; k < 3 && !bad; k++) {            /* (the best of three: the others may have waited) */
                memcpy(b, iv, 16);
                memset(hw, 0, sizeof hw);
                uint64_t h0 = us();
                int ok = mode == 0 ? hwaes_cbc_dec(key, bits, b, in, hw, BLK) : hwaes_ctr(key, bits, b, in, hw, BLK);
                uint64_t h1 = us();
                if (!ok) bad = "refused";
                else if (memcmp(hw, sw, BLK) || (mode == 0 && memcmp(a, b, 16))) bad = "a wrong answer";
                if (h1 - h0 < best) best = h1 - h0;
            }
            t_hw += best;
        }
    g_bytes = 0;
    if (!bad && t_hw > t_sw) bad = "slower than software";
    if (bad) g_on = 0;
    unsigned sk = (unsigned)(t_sw ? (uint64_t)BLK * 4 * 1000 / 1024 * 1000 / t_sw : 0);
    unsigned hk = (unsigned)(t_hw && t_hw != (uint64_t)-1 ? (uint64_t)BLK * 4 * 1000 / 1024 * 1000 / t_hw : 0);
    if (!bad) snprintf(note, cap, "the Vita's engine: on (%u KB/s; software %u KB/s)", hk, sk);
    else if (g_err < 0) snprintf(note, cap, "the Vita's engine: %s (0x%08X); software (%u KB/s)", bad, (unsigned)g_err, sk);
    else snprintf(note, cap, "the Vita's engine: %s (%u KB/s); software (%u KB/s)", bad, hk, sk);
    return g_on;
}

#else

int hwaes_init(char *note, size_t cap) { if (cap) snprintf(note, cap, "software (this build has no DMAC5)"); return 0; }
int hwaes_cbc_dec(const uint8_t *key, int bits, uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n)
{ (void)key; (void)bits; (void)iv; (void)in; (void)out; (void)n; return 0; }
int hwaes_ctr(const uint8_t *key, int bits, const uint8_t ctr[16], const uint8_t *in, uint8_t *out, size_t n)
{ (void)key; (void)bits; (void)ctr; (void)in; (void)out; (void)n; return 0; }
uint64_t hwaes_bytes(void) { return 0; }

#endif
