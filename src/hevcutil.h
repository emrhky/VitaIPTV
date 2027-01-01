#ifndef HEVCUTIL_H
#define HEVCUTIL_H
/* H.265: what the demuxers and the player have to know before the decoder does. No FFmpeg needed. */
#include <stddef.h>
#include <stdint.h>

typedef struct {
    int width, height;                  /* as shown (cropped); 0: no sequence header in this unit */
    int bits;                           /* 8, 10 ...; 0: as above */
    int chroma;                         /* 1 = 4:2:0; -1: as above */
    int picture;                        /* a picture starts here */
    int key;                            /* ... and decoding can start with it (IDR, CRA, BLA) */
    int nonref;                         /* ... and no picture of its layer refers to it (what AVDISCARD_NONREF leaves out) */
    int type, layer;                    /* NAL unit type of its first slice; temporal layer, 0 = the lowest */
} HevcUnit;

/* One unit. nal_len 0: with start codes (TS); 1, 2 or 4: each NAL unit with its length before it (MKV, MP4, FLV). */
void hevc_scan(const uint8_t *b, size_t n, int nal_len, HevcUnit *u);

/* The container's header (hvcC: MKV CodecPrivate, MP4 "hvcC" box) without what the decoder does not need: x265 puts
 * its settings there as text, 2.4 KB in all, 0.1 KB without. Returns the bytes in out, 0: not a hvcC or no room.
 * nal_len: the size of the lengths; u: the picture from its sequence header (both may be NULL). */
size_t hevc_hvcc_trim(const uint8_t *in, size_t n, uint8_t *out, size_t cap, int *nal_len, HevcUnit *u);
#endif
