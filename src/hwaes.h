/* 1.2.5: AES on the Vita's own crypto engine (DMAC5, SceSblDmac5Mgr), for AES-128 HLS segments (CBC) and the
 * AES-GCM of https (its CTR part). The system may refuse it to an app, and nobody promises it is faster: the first
 * use tests it against mbedTLS (the same answer, and not slower) and logs what came out. Refused, wrong or slower:
 * everything stays in software, as before. Without the SDK's stub (HAVE_DMAC5 not set) it is always "no". */
#ifndef HWAES_H
#define HWAES_H

#include <stddef.h>
#include <stdint.h>

#define HWAES_MIN 4096                  /* shorter pieces: software (a system call costs more than it saves) */

/* the test, once (about 20 ms); 1 = the engine is used. note: one line for the log */
int hwaes_init(char *note, size_t cap);
/* 1 = done; 0 = not (off, too short, busy with another thread, or it failed): do it in software. n: a multiple of
 * 16. CBC: iv is moved on, as mbedtls_aes_crypt_cbc does. CTR: ctr is the first counter block (not changed). */
int hwaes_cbc_dec(const uint8_t *key, int bits, uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n);
int hwaes_ctr(const uint8_t *key, int bits, const uint8_t ctr[16], const uint8_t *in, uint8_t *out, size_t n);
/* bytes that went through the engine so far (for the log) */
uint64_t hwaes_bytes(void);

#endif
