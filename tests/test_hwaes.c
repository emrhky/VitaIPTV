/* 1.2.5: src/hwaes.c with a stand-in for the Vita's crypto engine (mbedTLS behind sceSblDmac5EncDec's interface), and
 * mbedTLS' GCM with its CTR part through it. argv[1]: ok, refuse, wrong, slow, le (a counter in the wrong order), late
 * (the engine fails after its test) */
#include "hwaes.h"
#include <assert.h>
#include <mbedtls/aes.h>
#include <mbedtls/gcm.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint64_t us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000; }
static const char *mode;
static int calls, fail_now, g_cheat;
typedef struct { const void *src; void *dst; uint32_t length; const void *key; uint32_t keysize; void *iv; } P;
int sceSblDmac5EncDec(void *param, uint32_t cmd)
{
    P *p = param;
    calls++;
    if (!strcmp(mode, "refuse") || fail_now) return (int)0x80010058;
    if (!strcmp(mode, "slow")) usleep(20000);
    assert(p->length % 16 == 0 && p->length && !((uintptr_t)p->src & 63) && !((uintptr_t)p->dst & 63));
    assert((cmd & 0x300) == (p->keysize == 128 ? 0x100u : 0x300u));
    mbedtls_aes_context c;
    mbedtls_aes_init(&c);
    if ((cmd & 0xFF) == 0x0A) {
        mbedtls_aes_setkey_dec(&c, p->key, p->keysize);
        mbedtls_aes_crypt_cbc(&c, MBEDTLS_AES_DECRYPT, p->length, p->iv, p->src, p->dst);
    } else {
        assert((cmd & 0xFF) == 0x21);
        size_t off = 0; unsigned char sb[16];
        mbedtls_aes_setkey_enc(&c, p->key, p->keysize);
        if (!strcmp(mode, "le")) ((uint8_t *)p->iv)[0] ^= 1;
        mbedtls_aes_crypt_ctr(&c, p->length, &off, p->iv, sb, p->src, p->dst);
    }
    if (!strcmp(mode, "wrong")) ((uint8_t *)p->dst)[p->length - 1] ^= 1;
    mbedtls_aes_free(&c);
    return 0;
}

int main(int argc, char **argv)
{
    char note[128];
    mode = argc > 1 ? argv[1] : "ok";
    int want = !strcmp(mode, "ok") || !strcmp(mode, "late");
    int on = 0;
    /* (the stand-in is the same software: a tie decided by chance; what "faster" is, is not tested here) */
    on = hwaes_init(note, sizeof note);
    printf("%s: %s\n", mode, note);
    if (want && !on) { assert(strstr(note, "slower")); puts("hwaes: a tie: tried again"); return 77; }
    assert(on == want);
    assert(hwaes_init(note, sizeof note) == want);           /* (tested once) */
    int c0 = calls;
    (void)g_cheat;
    /* GCM: all sizes around the borders, in place and not, against tags made with small pieces (software: < 4096) */
    static uint8_t in[70000], enc[70000], dec[70000], ref[70000];
    for (size_t i = 0; i < sizeof in; i++) in[i] = (uint8_t)(rand() >> 7);
    static const size_t N[] = { 0, 1, 15, 16, 4095, 4096, 4097, 16383, 16384, 16385, 16400, 20480, 33333, 69999 };
    for (int bits = 128; bits <= 256; bits += 64)
        for (size_t k = 0; k < sizeof N / sizeof N[0]; k++) {
            uint8_t key[32], iv[12], aad[13] = { 1, 2, 3 }, t1[16], t2[16];
            size_t n = N[k];
            for (int i = 0; i < 32; i++) key[i] = (uint8_t)rand();
            for (int i = 0; i < 12; i++) iv[i] = (uint8_t)rand();
            if (!strcmp(mode, "late") && bits == 256) fail_now = 1;
            mbedtls_gcm_context g;
            mbedtls_gcm_init(&g);
            assert(!mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, key, (unsigned)bits));
            assert(!mbedtls_gcm_starts(&g, MBEDTLS_GCM_ENCRYPT, iv, 12));
            assert(!mbedtls_gcm_update_ad(&g, aad, 13));
            size_t o, at = 0;
            while (at < n) { size_t q = n - at > 1000 ? 1000 : n - at; assert(!mbedtls_gcm_update(&g, in + at, q, ref + at, q, &o)); at += q; }
            assert(!mbedtls_gcm_finish(&g, NULL, 0, &o, t1, 16));
            assert(!mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, iv, 12, aad, 13, in, enc, 16, t2));
            assert(!memcmp(ref, enc, n) && !memcmp(t1, t2, 16));
            assert(!mbedtls_gcm_auth_decrypt(&g, n, iv, 12, aad, 13, t1, 16, enc, dec) && !memcmp(dec, in, n));
            assert(!mbedtls_gcm_auth_decrypt(&g, n, iv, 12, aad, 13, t1, 16, enc, enc) && !memcmp(enc, in, n));   /* in place */
            if (n) { ref[n / 2] ^= 4; assert(mbedtls_gcm_auth_decrypt(&g, n, iv, 12, aad, 13, t1, 16, ref, dec) == MBEDTLS_ERR_GCM_AUTH_FAILED); }
            mbedtls_gcm_free(&g);
        }
    printf("gcm ok, %d engine calls\n", calls - c0);
    assert(want ? calls > c0 : calls == c0);
    {   /* the 32-bit counter near its end: left to software */
        uint8_t key[16] = { 0 }, ctr[16] = { 0 };
        memset(ctr + 12, 0xFF, 4);
        assert(!hwaes_ctr(key, 128, ctr, in, dec, 16384));
        assert(!hwaes_ctr(key, 128, ctr, in, dec, 2048) && !hwaes_cbc_dec(key, 192, ctr, in, dec, 16384));
    }
    puts("hwaes ok");
    return 0;
}
