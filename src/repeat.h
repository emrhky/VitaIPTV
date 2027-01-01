/*
 * 25 pictures per second sent as 50: every second picture shows the same as the one before it. This finds out by itself whether a
 * stream is like that, says which pictures need not be decoded, and keeps looking whether it is still true.
 *
 * Needs nothing of FFmpeg or of the Vita. `at` is the place of a picture on the screen, counted without holes.
 *
 *   repeat_open(&r)
 *   if (repeat_skip(&r, at, bytes, key, can, leaf)) -> do not give this packet to the decoder
 *   repeat_seen(&r, at, luma, stride, w, h)         <- every picture that comes out of it
 *
 * can:  the decoder gets along without the picture, its twin stands in for it (FF_HEVC_OPT_REPEATS, and no motion vectors are taken from
 *       other pictures: ff_hevc_tmvp == 0). leaf: nothing refers to it at all.
 * One thread. MIT licence, like the rest of this folder's own code.
 */
#ifndef REPEAT_H
#define REPEAT_H
#include <stdint.h>

#define REPEAT_ROWS 20
#define REPEAT_WIDE 1920

typedef struct {
	int on;                     /* 1: repeats are being left out */
	int par;                    /* the places that repeat the one before: 0 even, 1 odd */
	int out;                    /* the places that are left out: the same, or the ones before where only those can be */
	int votes[2];               /* pairs that spoke for it */
	int can[2];                 /* how many of the last pictures at even and odd places could be left out, 0..16 */
	int fails, look;            /* looks that failed in a row; pictures until the next look */
	int wide, good_big;         /* size that makes one suspicious, in 1/16 of a real one; suspicious ones that were repeats after all */
	int real;                   /* bytes of the pictures that are kept, mean * 16 */
	long big_at;                /* the last suspicious one */
	long last, last2;           /* places of the last two pictures that came out */
	float top, top2;            /* difference between the last one and the one before, and the same one picture earlier */
	long skipped, looks, changes;
	uint8_t row[REPEAT_ROWS][REPEAT_WIDE];
} Repeat;

void repeat_open(Repeat *r);
int repeat_skip(Repeat *r, long at, int bytes, int key, int can, int leaf);
void repeat_seen(Repeat *r, long at, const uint8_t *y, int stride, int w, int h);
#endif
