/* 1.2.13: DASH lists as HLS playlists (PC). */
#include "dash.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char O[1 << 20], B[HLS_URL_MAX], E[160];
static DashIndex ix;
#define AV "<AdaptationSet contentType='video' mimeType='video/mp4'>"
static const char VOD[] =
    "<?xml version='1.0'?>\n<!-- made <MPDx> by hand -->\n<MPD xmlns='x' type='static' mediaPresentationDuration='PT0H0M21.5S'>"
    "<Period duration='PT5S'><AdaptationSet mimeType='video/mp4'><Representation id='ad' codecs='avc1.42c01e' bandwidth='1'/></AdaptationSet></Period>"
    "<Period><BaseURL>v/</BaseURL>"
    "<AdaptationSet mimeType='video/mp4' segmentAlignment='true'><SegmentTemplate timescale='1000' duration='4000' startNumber='1' media='$RepresentationID$/$Number%04d$.m4s?a=1&amp;b=2' initialization='$RepresentationID$/i.mp4'/>"
    "<Representation id='lo' codecs='avc1.42c01e' width='640' height='360' bandwidth='600000'/><Representation id='hi' codecs='avc1.640028' width='1920' height='1080' bandwidth='4000000'/>"
    "<Representation id='h' codecs='hvc1.1.6.L93' width='1280' height='720' bandwidth='900000'/></AdaptationSet>"
    "<AdaptationSet mimeType='video/webm'><Representation id='w' codecs='vp9' bandwidth='5'/></AdaptationSet>"
    "<AdaptationSet mimeType='video/mp4'><EssentialProperty schemeIdUri='http://dashif.org/guidelines/trickmode' value='1'/><Representation id='tr' codecs='avc1.42c01e' width='320' height='180' bandwidth='9'/></AdaptationSet>"
    "<AdaptationSet mimeType='audio/mp4' lang='tr'><Label>T&amp;\"x</Label><SegmentTemplate timescale='48000' media='a$Bandwidth$-$Time$.m4s' initialization='a.mp4'><SegmentTimeline><S t='96' d='96000' r='1'/><S d='48000'/></SegmentTimeline></SegmentTemplate>"
    "<Representation id='a1' codecs='mp4a.40.2' bandwidth='64000'/><Representation id='a2' codecs='mp4a.40.2' bandwidth='128000'/><Representation id='a3' codecs='mp4a.40.2' bandwidth='320000'/></AdaptationSet>"
    "<AdaptationSet mimeType='audio/mp4' lang='tr'><Representation id='d' codecs='ec-3' bandwidth='384000'/></AdaptationSet>"
    "<AdaptationSet mimeType='audio/mp4' lang='en'><Role schemeIdUri='r' value='main'/><BaseURL>http://cdn.test/e/</BaseURL><SegmentList timescale='1' duration='10'><Initialization sourceURL='i.mp4' range='0-99'/><SegmentURL media='1.m4s'/><SegmentURL media='2.m4s' mediaRange='100-299'/></SegmentList>"
    "<Representation id='e' codecs='mp4a.40.2' bandwidth='96000'/></AdaptationSet></Period></MPD>";

static int media(const char *m, const char *n, int64_t now, DashSeq *q) { return dash_media(m, "https://s.test/x/m.mpd?k=1", n, now, q, NULL, 0, O, sizeof O, B, sizeof B, &ix, E, sizeof E); }

int main(void)
{
    assert(dash_is_mpd(VOD, strlen(VOD)) && !dash_is_mpd("<html><MPD_x", 12) && !dash_is_mpd("#EXTM3U <MPD ", 13) && !dash_is_mpd("", 0) && !dash_is_live(VOD));
    assert(dash_master(VOD, O, sizeof O, E, sizeof E) == 0);
    HlsVariant v[8];
    HlsRendition r[8];
    int n = hls_parse_master(O, "https://s.test/x/m.mpd", v, 8), a = hls_parse_audio(O, "https://s.test/x/m.mpd", r, 8);
    assert(n == 3 && v[0].height == 360 && v[1].height == 1080 && v[1].avc_level == 40 && v[2].hevc && !strcmp(v[1].uri, "dash://x/v1") && v[0].audio_codec == 1 && !strcmp(v[0].audio_group, "a"));
    assert(a == 2 && !strcmp(r[0].uri, "dash://x/a1") && !strcmp(r[0].lang, "tr") && !r[0].is_default && !strcmp(r[1].lang, "en") && r[1].is_default);
    HlsMedia m;
    assert(media(VOD, "v1", 0, NULL) == 0 && !strcmp(B, "https://s.test/x/v/"));
    assert(strstr(O, "MAP:URI=\"hi/i.mp4\"") && strstr(O, "\nhi/0001.m4s?a=1&b=2\n"));
    assert(hls_parse_media(O, &m) == 0 && m.nseg == 5 && m.endlist && m.fmp4 && m.seg[0].duration_ms == 4000);   /* 16.5 s */
    hls_media_free(&m);
    assert(media(VOD, "a1", 0, NULL) == 0 && strstr(O, "\na128000-96.m4s\n") && strstr(O, "\na128000-192096.m4s\n") && strstr(O, "#EXTINF:1.000"));
    int en = atoi(strrchr(r[1].uri, 'a') + 1);
    char nm[16];
    snprintf(nm, sizeof nm, "a%d", en);
    assert(media(VOD, nm, 0, NULL) == 0 && !strcmp(B, "http://cdn.test/e/") && hls_parse_media(O, &m) == 0 && m.nseg == 2 && m.map_len == 100 && m.seg[1].from == 100 && m.seg[1].len == 200);
    hls_media_free(&m);
    assert(media(VOD, "v9", 0, NULL) == -1);

    /* live by numbers: 2026-12-25T10:00:00Z = 1798192800 */
    static const char LN[] = "<MPD type=\"dynamic\" availabilityStartTime=\"2026-12-25T13:00:00+03:00\" timeShiftBufferDepth=\"PT30S\"><Period start=\"PT0S\">" AV
        "<SegmentTemplate duration=\"2\" startNumber=\"10\" media=\"$Number$.m4s\" initialization=\"i\"/><Representation id=\"1\" codecs=\"avc1.64001f\" bandwidth=\"1\"/></AdaptationSet></Period></MPD>";
    assert(dash_is_live(LN) && media(LN, "v0", 1798192800000LL + 101000, NULL) == 0);
    assert(hls_parse_media(O, &m) == 0 && !m.endlist && m.nseg == 15 && m.first_seq == 10 + 49 - 14 && strstr(O, "\n59.m4s\n") && !strstr(O, "\n60.m4s"));
    hls_media_free(&m);
    assert(media(LN, "v0", 1798192800000LL - 5000, NULL) == -1 && strstr(E, "clock"));

    /* live by a time line without numbers: they go on from one list to the next */
    static const char LT[] = "<MPD type='dynamic'><Period>" AV "<SegmentTemplate timescale='10' media='$Time$.m4s' initialization='i'><SegmentTimeline><S t='%d' d='40' r='29'/></SegmentTimeline></SegmentTemplate>"
        "<Representation id='1' codecs='avc1.64001f' bandwidth='1'/></AdaptationSet></Period></MPD>";
    char l[1000];
    DashSeq q = { 0, 0, 0 };
    snprintf(l, sizeof l, LT, 4000);
    assert(media(l, "v0", 0, &q) == 0 && hls_parse_media(O, &m) == 0 && m.nseg == 15);
    int64_t last = m.seg[14].seq;
    hls_media_free(&m);
    snprintf(l, sizeof l, LT, 4080);
    assert(media(l, "v0", 0, &q) == 0 && hls_parse_media(O, &m) == 0 && m.nseg == 15 && m.seg[14].seq == last + 2 && m.seg[12].seq == last);
    hls_media_free(&m);

    /* one file with an index */
    static const char SB[] = "<MPD><Period duration='PT8S'>" AV "<Representation id='1' codecs='avc1.64001f' bandwidth='1'><BaseURL>film.mp4</BaseURL><SegmentBase indexRange='800-851'><Initialization range='0-799'/></SegmentBase></Representation></AdaptationSet></Period></MPD>";
    assert(media(SB, "v0", 0, NULL) == 1 && !strcmp(ix.url, "https://s.test/x/film.mp4") && ix.from == 800 && ix.len == 52);
    uint8_t sx[56] = { 0, 0, 0, 56, 's', 'i', 'd', 'x', 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 3, 232, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2,
                       0, 0, 16, 0, 0, 0, 15, 160, 0, 0, 0, 0, 0, 0, 8, 0, 0, 0, 7, 208, 0, 0, 0, 0 };
    assert(dash_media(SB, "https://s.test/x/m.mpd", "v0", 0, NULL, sx, sizeof sx, O, sizeof O, B, sizeof B, &ix, E, sizeof E) == 0);
    assert(hls_parse_media(O, &m) == 0 && m.nseg == 2 && m.map_len == 800 && m.seg[0].from == 856 && m.seg[0].len == 4096 && m.seg[1].from == 856 + 4096 && m.seg[1].duration_ms == 2000 && !strncmp(m.seg[0].uri, "film.mp4", 8));
    hls_media_free(&m);

    static const char DRM[] = "<MPD><Period duration='PT8S'>" AV "<ContentProtection schemeIdUri='urn:mpeg:dash:mp4protection:2011'/><Representation id='1' codecs='avc1.64001f' bandwidth='1'/></AdaptationSet></Period></MPD>";
    assert(dash_master(DRM, O, sizeof O, E, sizeof E) == -1 && strstr(E, "DRM"));
    static const char VP9[] = "<MPD><Period><AdaptationSet mimeType='video/webm' codecs='vp9'><Representation id='1'/></AdaptationSet><AdaptationSet mimeType='audio/mp4'><Representation codecs='mp4a.40.2' id='2'/></AdaptationSet></Period></MPD>";
    assert(dash_master(VP9, O, sizeof O, E, sizeof E) == -1 && strstr(E, "vp9"));
    assert(dash_master(VOD, O, 300, E, sizeof E) == -1 && strstr(E, "too long"));

    const char *all[] = { VOD, LN, l, SB, DRM };             /* cut anywhere */
    for (int i = 0; i < 5; i++) for (size_t k = 0; k <= strlen(all[i]); k++) {
        char *z = malloc(k + 1);
        memcpy(z, all[i], k);
        z[k] = 0;
        dash_is_mpd(z, k);
        dash_master(z, O, sizeof O, E, sizeof E);
        media(z, "v0", 1798192900000LL, NULL); media(z, "a1", 0, NULL);
        dash_media(z, "https://s.test/m", "v0", 0, NULL, sx, k % 57, O, sizeof O, B, sizeof B, &ix, E, sizeof E);
        free(z);
    }
    puts("all dash tests passed");
    return 0;
}
