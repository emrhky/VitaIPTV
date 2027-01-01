/* see repeat.h */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "repeat.h"
#if defined(__ARM_NEON__) || defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#define PIECE 32
/* Mean difference of the samples where two pictures differ most (1/32 of the pieces looked at). Measured on a broadcast in H.265, 750 pairs:
 * repeats 0.3 to 2, at most 6.3; the others 6.5 to 125. */
#define SAME 3.5f
#define VOTES 4
#define LOOK 150                /* one repeat in so many pictures is decoded, to see whether it still is one */
#define LOOK_KEY 90             /* after a key picture sooner: an error would live on until the next one */

void repeat_open(Repeat *r)
{
	memset(r, 0, offsetof(Repeat, row));
	r->last = r->last2 = -100;
	r->top = r->top2 = -1;
	r->wide = 14;
}

static int diff32(const uint8_t *a, const uint8_t *b)
{
#if defined(__ARM_NEON__) || defined(__ARM_NEON)
	uint16x8_t s = vabdl_u8(vld1_u8(a), vld1_u8(b));
	s = vabal_u8(s, vld1_u8(a + 8), vld1_u8(b + 8));
	s = vabal_u8(s, vld1_u8(a + 16), vld1_u8(b + 16));
	s = vabal_u8(s, vld1_u8(a + 24), vld1_u8(b + 24));
	const uint64x2_t t = vpaddlq_u32(vpaddlq_u16(s));
	return (int)(vgetq_lane_u64(t, 0) + vgetq_lane_u64(t, 1));
#else
	int s = 0;
	for (int i = 0; i < PIECE; i++) s += abs(a[i] - b[i]);
	return s;
#endif
}

/* compares some lines with those of the last picture and keeps them */
static float look(Repeat *r, const uint8_t *y, int stride, int w, int h, int compare)
{
	int best[64], n = 0;                                        /* the largest ones, the smallest of them first */
	const int pieces = w / PIECE, want = pieces * REPEAT_ROWS / 32 < 1 ? 1 : pieces * REPEAT_ROWS / 32;
	for (int k = 0; k < REPEAT_ROWS; k++) {
		const uint8_t *s = y + (long)((2 * k + 1) * h / (2 * REPEAT_ROWS)) * stride;
		for (int i = 0; compare && i < pieces; i++) {
			const int d = diff32(s + i * PIECE, r->row[k] + i * PIECE);
			if (n == want && d <= best[0]) continue;
			int j = 0;
			if (n < want) { for (j = n++; j > 0 && best[j - 1] > d; j--) best[j] = best[j - 1]; }
			else for (; j + 1 < n && best[j + 1] < d; j++) best[j] = best[j + 1];
			best[j] = d;
		}
		memcpy(r->row[k], s, (size_t)(pieces * PIECE));
	}
	if (!compare) return -1;
	long t = 0;
	for (int i = 0; i < n; i++) t += best[i];
	return n ? (float)t / (float)(n * PIECE) : 0;
}

static void back(Repeat *r)
{
	r->on = r->fails = r->votes[0] = r->votes[1] = 0;
	r->changes++;
}

void repeat_seen(Repeat *r, long at, const uint8_t *y, int stride, int w, int h)
{
	if (w > REPEAT_WIDE) w = REPEAT_WIDE;
	const int next = at == r->last + 1;
	const float top = look(r, y, stride, w, h, next), before = r->top;
	const int p = (int)(at & 1);
	r->top2 = before; r->top = top;
	r->last2 = r->last; r->last = at;
	if (!next) return;
	if (r->on) {
		if (p != r->par) return;
		if (top < SAME) {
			r->fails = 0;
			if (at == r->big_at && ++r->good_big >= 3) { r->good_big = 0; r->wide += r->wide / 2; }
		} else if (++r->fails >= 2) back(r);
		else r->look = 0;                                       /* once can be a new scene; look at the next one, too */
		return;
	}
	if (before < 0) return;
	if (top < SAME && before > 3 * top + 1) { r->votes[p]++; r->votes[!p] = 0; }
	else if (top >= SAME && before >= SAME) r->votes[0] = r->votes[1] = 0;     /* both new: real 50 */
	if (r->votes[p] < VOTES) return;
	/* the second of a pair goes; where it cannot and nothing refers to the first one, that one */
	if (r->can[p] >= 12) r->out = p;
	else if (r->can[!p] >= 12) r->out = !p;
	else return;
	r->on = 1; r->par = p; r->fails = 0; r->look = LOOK; r->wide = 14; r->good_big = 0;
	r->changes++;
}

int repeat_skip(Repeat *r, long at, int bytes, int key, int can, int leaf)
{
	const int p = (int)(at & 1);
	/* (while nothing is known yet a picture counts for its place if it could go as the second or as the first one of a pair) */
	if (!key) r->can[p] += (r->on && r->out != r->par ? leaf : can || leaf) ? r->can[p] < 16 : -(r->can[p] > 0);
	if (!key && (!r->on || p != r->out)) r->real += r->real ? bytes - r->real / 16 : bytes * 16;
	if (!r->on) return 0;
	if (r->look > 0) r->look--;
	if (key) { if (r->look <= LOOK - LOOK_KEY) r->look = 0; return 0; }
	if (p != r->out) return 0;
	if (!(r->out == r->par ? can || leaf : leaf)) return 0;
	if (r->look <= 0) { r->look = LOOK; r->looks++; return 0; }
	if (bytes > 400 && bytes > r->real / 16 * r->wide / 16) { r->big_at = r->par == r->out ? at : at + 1; r->looks++; return 0; }
	r->skipped++;
	return 1;
}
