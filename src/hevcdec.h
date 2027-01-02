#ifndef HEVCDEC_H
#define HEVCDEC_H
/* H.265 on the ARM: FFmpeg 7.1 with tools/ffmpeg-7.1-vita-hevc.patch, and the rules around it that were measured on the Vita with
 * real channels (1 January 2027: 1080p channels of 3 to 5 Mbit/s on the three ordinary cores, no plugin).
 *
 *  - 1080p is built in half size (960x540: the Vita's screen), up to 720p in its own size. 4:2:0 only, 8 or 10 bits.
 *  - 10 bits come out as 8 bit pictures, nearly as fast as an 8 bit stream (1.40 against 1.55 times what 1080p25 needs).
 *    HDR is not converted: such pictures look pale.
 *  - 50 pictures a second that are 25 sent twice: the repeats are recognised (repeat.c) and not decoded.
 *  - behind: what nothing refers to is left out; where there is no such picture, the last ones before a keyframe; far behind: on with a
 *    later keyframe.
 *
 * Pictures come out through the same callback as swvdec.h's. One decoder at a time (the decoder's switches are global). Without
 * FFmpeg, or with one that lacks the patch: see HAVE_HEVC in CMakeLists.txt. */
#include <stddef.h>
#include <stdint.h>
#include "hevcutil.h"
#include "swvdec.h"

#define HEVCD_SLOTS 20                  /* finished pictures that must be able to wait for the screen; */
#define HEVCD_FIRST 17                  /* ... so many before sound and picture start. A keyframe takes as long as a dozen others. */

typedef struct HevcDec HevcDec;
typedef struct {
    int threads, level;                 /* pictures at once; 3: half size, 0: as they are */
    int width, height;                  /* of the stream (pictures of level 3 are half as large) */
    int repeats;                        /* 1: every second picture is a repeat and is left out now */
    int layers;                         /* 1: there are pictures that nothing refers to */
    double fps;                         /* from the timestamps, 0: not known yet */
    uint32_t units, pictures, errors;
    uint32_t left_repeats, left_late;   /* left out: repeats; late, and nothing refers to them */
    uint32_t tails, tailed;             /* times the end of a group was given up, pictures in all */
    uint32_t jumps, jumped;             /* times it went on at a later keyframe, pictures in all */
    int hdr;                            /* 1: PQ, 2: HLG (known with the first picture) */
} HevcStat;

/* NULL: it can be played; else why not (English, for set_error_kind / T_msg). u: from hevc_scan / hevc_hvcc_trim */
const char *hevcd_refuse(const HevcUnit *u);
int      hevcd_available(void);

/* extra, nal_len: hvcC and the size of its lengths (MKV, MP4; nal_len 0: start codes, TS). parse 1: units need not be whole pictures (TS).
 * w, h, bits: the stream's (0: not known, room for 1080p is taken). free_kb: room in the app's heap (mem_free_kb()), decides how many
 * pictures are decoded at once. cores: 3, or 4 where a plugin has opened the fourth one. */
HevcDec *hevcd_create(const uint8_t *extra, size_t elen, int nal_len, int parse, int w, int h, int bits, unsigned free_kb, int cores, char *err, size_t errsz);
void     hevcd_destroy(HevcDec *d);
/* One unit, times in 90 kHz (-1: none). now_pts: what is heard now (-1: no sound yet: nothing counts as late). next_key: time of the next
 * keyframe that waits in the queue behind this unit (-1: none there). Returns the pictures given out. */
int      hevcd_decode(HevcDec *d, const uint8_t *data, size_t len, int64_t pts, int64_t dts, int64_t now_pts, int64_t next_key, SwvOut out, void *ctx);
void     hevcd_flush(HevcDec *d, SwvOut out, void *ctx);
void     hevcd_stat(const HevcDec *d, HevcStat *s);
#endif
