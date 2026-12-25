#ifndef DASH_H
#define DASH_H
/* 1.2.13: MPEG-DASH (.mpd) without DRM: the MPD is turned into the HLS playlists that tsplayer.c already plays
 * (fMP4 segments; the sound in playlists of its own). Parsing only, no network. */
#include <stddef.h>
#include <stdint.h>
#include "hls.h"

int dash_is_mpd(const char *b, size_t n);           /* its beginning is an MPD's */
int dash_is_live(const char *mpd);                  /* type="dynamic" */

/* The master playlist: a variant for each H.264 / H.265 picture, an audio playlist for each language. Their addresses are
 * "dash://x/v3" and "dash://x/a1": for dash_media. 0 = ok, -1: err says why (DRM, no codec the Vita knows, ...) */
int dash_master(const char *mpd, char *out, size_t cap, char *err, size_t errsz);

/* live lists without numbers of their own: the numbers go on from the last time asked (zeroed before the first) */
typedef struct { int64_t t, seq; int have; } DashSeq;
/* a file with its own index (sidx): what to fetch before asking again */
typedef struct { char url[HLS_URL_MAX]; uint64_t from, len; } DashIndex;

/* The media playlist of name ("v3" / "a1"). url: the MPD's address; now_ms: UTC, for live ones; base: what the names
 * in it are relative to. sidx: the index asked for (NULL the first time).
 * 0 = ok, 1 = fetch *ix and call again with it, -1: err says why */
int dash_media(const char *mpd, const char *url, const char *name, int64_t now_ms, DashSeq *sq, const uint8_t *sidx, size_t sn,
               char *out, size_t cap, char *base, size_t bcap, DashIndex *ix, char *err, size_t errsz);
#endif
