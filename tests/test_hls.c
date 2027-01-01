/* HLS playlist parsing tests (PC). */
#include "hls.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void res(const char *base, const char *ref, const char *want)
{
    char out[HLS_URL_MAX];
    hls_resolve(base, ref, -1, out, sizeof out);
    if (strcmp(out, want)) { printf("resolve %s + %s = %s (want %s)\n", base, ref, out, want); fflush(stdout); assert(0); }
}

int main(void)
{
    res("http://a.tv/live/x/master.m3u8?app=web", "chunk_720.m3u8", "http://a.tv/live/x/chunk_720.m3u8");
    res("http://a.tv/live/x/master.m3u8?app=web", "chunk.m3u8?t=1", "http://a.tv/live/x/chunk.m3u8?t=1");
    res("http://a.tv:8080/live/x/master.m3u8", "/other/seg1.ts", "http://a.tv:8080/other/seg1.ts");
    res("https://a.tv/live/x/master.m3u8", "//cdn.tv/s.ts", "https://cdn.tv/s.ts");
    res("http://a.tv/live/x/master.m3u8", "http://b.tv/s.ts", "http://b.tv/s.ts");
    res("http://a.tv/live/hls/startv4puhu?m3u8", "startv4puhu-720p.m3u8", "http://a.tv/live/hls/startv4puhu-720p.m3u8");
    res("http://a.tv", "s.ts", "http://a.tv/s.ts");
    res("http://a.tv/live/x/master.m3u8?old=1", "?q=720", "http://a.tv/live/x/master.m3u8?q=720");   /* 0.4.0 */
    res("http://b.tv/dyg_star/live.m3u8?st=T&e=1", "live_720p/index.m3u8?st=U", "http://b.tv/dyg_star/live_720p/index.m3u8?st=U");
    /* 1.2.3b: dot segments (RFC 3986 5.2.4) */
    res("http://a.tv/v1/a/b/c/master.m3u8", "../../../../manifest/x.m3u8?k=1", "http://a.tv/manifest/x.m3u8?k=1");
    res("http://a.tv/v1/a/b/master.m3u8", "../c/x.m3u8", "http://a.tv/v1/a/c/x.m3u8");
    res("http://a.tv/v1/a/b/master.m3u8", "./x.m3u8", "http://a.tv/v1/a/b/x.m3u8");
    res("http://a.tv/v1/master.m3u8", "../../../../x.ts", "http://a.tv/x.ts");            /* never above the root */
    res("http://a.tv/v1/a/master.m3u8", "..", "http://a.tv/v1/");
    res("http://a.tv/v1/a/master.m3u8", ".", "http://a.tv/v1/a/");
    res("http://a.tv/v1/a/master.m3u8", "b/./c/../d.ts", "http://a.tv/v1/a/b/d.ts");
    res("http://a.tv/v1/a/master.m3u8", "/x/../y/z.ts", "http://a.tv/y/z.ts");
    res("http://a.tv/v1/a/master.m3u8", "x.ts?p=../../q", "http://a.tv/v1/a/x.ts?p=../../q");   /* the query is not touched */
    res("http://a.tv/v1/a/master.m3u8", "http://b.tv/a/../b.ts", "http://b.tv/b.ts");
    res("http://a.tv/v1/a/master.m3u8", "x..y/.hidden/s.ts", "http://a.tv/v1/a/x..y/.hidden/s.ts");
    res("http://a.tv/v1//a/master.m3u8", "s.ts", "http://a.tv/v1//a/s.ts");                 /* double slashes stay */

    const char *master =
        "\xEF\xBB\xBF#EXTM3U\r\n#EXT-X-VERSION:3\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=1920x1080,CODECS=\"avc1.640028,mp4a.40.2\"\r\nhd/index.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=2800000,RESOLUTION=1280x720,CODECS=\"avc1.4d401f,mp4a.40.2\"\r\nmid/index.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=1400000,RESOLUTION=1280x720\r\nlow720/index.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=900000,RESOLUTION=854x480\r\nsd/index.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=6000000,RESOLUTION=1280x720,CODECS=\"hvc1.1.6.L93,mp4a.40.2\"\r\nhevc/index.m3u8\r\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=64000,CODECS=\"mp4a.40.2\"\r\naudio/index.m3u8\r\n";
    assert(hls_is_playlist(master, strlen(master)) && hls_is_master(master));
    HlsVariant v[8];
    int n = hls_parse_master(master, "http://a.tv/ch/master.m3u8", v, 8);
    assert(n == 6 && v[0].height == 1080 && v[4].hevc && v[5].audio_only);
    assert(v[0].avc_level == 40 && v[1].avc_level == 31 && v[2].avc_level == 0);
    int k = hls_pick_variant(v, n, 720);
    assert(k == 1 && !strcmp(v[k].uri, "http://a.tv/ch/mid/index.m3u8"));      /* best 720p, H.264 */
    assert(hls_pick_variant(v, n, 1080) == 0);                                   /* 1080p mode: the 1080p one */
    assert(hls_has_variant_above(v, n, 720, 1080) && !hls_has_variant_above(v, n, 1080, 1080));
    /* 0.3.0: what the player wants */
    assert(hls_pick_wanted(v, n, 0, 0) == 1);                                    /* automatic, no 540p: the 720p one */
    assert(hls_pick_wanted(v, n, -1, 0) == 3);                                   /* the smallest: 480p */
    assert(hls_pick_wanted(v, n, 540, 0) == 3 && hls_pick_wanted(v, n, 1080, 0) == 0);   /* up to 540: 480p */
    assert(hls_pick_wanted(v, n, 720, 1400000) == 2);                            /* from the list: that bit rate */
    assert(hls_pick_wanted(v, n, 720, 6000000) == 1);                            /* HEVC one: not playable, the best 720p */
    assert(hls_pick_wanted(v, n, 0, 123) == 1);                                  /* gone from the list: automatic */
    /* 0.4.0: the numbers changed a little (new list): the nearest within a quarter, not above the size */
    assert(hls_pick_wanted(v, n, 720, 1500000) == 2 && hls_pick_wanted(v, n, 720, 2500000) == 1);
    assert(hls_pick_wanted(v, n, 720, 1900000) == 1);                            /* none within 25 %: the best 720p */
    assert(hls_pick_wanted(v, n, 480, 1300000) == 3);                            /* 720p is near but above 480 */
    {   /* 1.2.16: H.265 decoded: only where there is nothing else */
        HlsVariant h[8];
        memcpy(h, v, sizeof h);
        hls_allow_hevc(h, n);
        assert(h[4].hevc && !h[4].h265 && hls_pick_wanted(h, n, 720, 0) == 1);
        const char *only = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=900000,RESOLUTION=640x360,CODECS=\"hvc1.1.6.L90,mp4a.40.2\"\na.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=4000000,RESOLUTION=1920x1080,CODECS=\"hev1.1.6.L120,mp4a.40.2\"\nb.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=64000,CODECS=\"mp4a.40.2\"\nc.m3u8\n";
        int no = hls_parse_master(only, "http://x/y.m3u8", h, 8);
        assert(no == 3 && h[0].hevc && h[2].audio_only);
        hls_allow_hevc(h, no);
        assert(!h[0].hevc && h[0].h265 && h[1].h265 && !h[2].h265 && hls_pick_wanted(h, no, 1080, 0) == 1 && hls_pick_wanted(h, no, 720, 0) == 0 && hls_has_variant_above(h, no, 720, 1080));
    }
    {   /* wider than 1920: never picked from the list */
        const char *w4k = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=9000000,RESOLUTION=3840x1080\na.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\nb.m3u8\n";
        HlsVariant w[4];
        int nw = hls_parse_master(w4k, "http://x/y.m3u8", w, 4);
        assert(nw == 2 && hls_pick_wanted(w, nw, 1080, 9000000) == 1);
    }
    const char *m540 = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=5000000,RESOLUTION=1920x1080\na.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\nb.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=1600000,RESOLUTION=960x540\nc.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=640x360\nd.m3u8\n";
    {
        HlsVariant w[8];
        int nw = hls_parse_master(m540, "http://x/y.m3u8", w, 8);
        assert(nw == 4 && hls_pick_wanted(w, nw, 0, 0) == 2 && hls_pick_wanted(w, nw, 720, 0) == 1 && hls_pick_wanted(w, nw, -1, 0) == 3);
    }
    HlsVariant only1080[1] = { v[0] };
    assert(hls_pick_variant(only1080, 1, 720) == 0);                             /* nothing smaller: still try */
    const char *nosize = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=3000000\na.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=1200000\nb.m3u8\n";
    n = hls_parse_master(nosize, "http://x/y.m3u8", v, 8);
    assert(n == 2 && hls_pick_variant(v, n, 720) == 1);                          /* no sizes: highest under 2.6 Mbit/s */
    assert(hls_pick_variant(v, n, 1080) == 0);                                   /* 1080p mode: under 6 Mbit/s */
    /* seen on a real channel: five variants without sizes; the smallest (240p) used to be chosen */
    const char *ladder = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=331000\na.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=492000\nb.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=775000\nc.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=1013000\nd.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=1577000\ne.m3u8\n";
    n = hls_parse_master(ladder, "http://x/y.m3u8", v, 8);
    assert(n == 5 && hls_pick_variant(v, n, 720) == 4);
    /* no sizes but levels in CODECS: level 4.0 is 1080p, 3.1 fits 720p */
    const char *lv = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2400000,CODECS=\"avc1.640028,mp4a.40.2\"\nhd.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=2000000,CODECS=\"avc1.64001F,mp4a.40.2\"\nmid.m3u8\n";
    n = hls_parse_master(lv, "http://x/y.m3u8", v, 8);
    assert(n == 2 && hls_pick_variant(v, n, 720) == 1 && hls_pick_variant(v, n, 1080) == 0);

    const char *media =
        "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:1520\n"
        "#EXTINF:6.000,\nseg1520.ts\n#EXTINF:6.000,\nseg1521.ts?tok=a\n#EXT-X-DISCONTINUITY\n#EXTINF:5.96,\nhttp://cdn/x/seg1522.ts\n";
    HlsMedia m;
    assert(hls_parse_media(media, &m) == 0);
    assert(m.target_ms == 6000 && m.first_seq == 1520 && !m.endlist && !m.encrypted && !m.fmp4 && m.nseg == 3);
    assert(m.seg[2].seq == 1522 && m.seg[2].discontinuity && !m.seg[1].discontinuity && m.seg[2].duration_ms == 5960);
    assert(m.seg[1].uri_len == 16 && !strncmp(m.seg[1].uri, "seg1521.ts?tok=a", 16));
    hls_media_free(&m);
    const char *enc = "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:4,\na.ts\n#EXT-X-ENDLIST\n";
    /* 1.2.2: AES-128 is played (its key and the segment are known), SAMPLE-AES is not */
    assert(hls_parse_media(enc, &m) == 0 && !m.encrypted && m.aes && m.seg[0].aes && m.endlist && m.first_seq == 0 && m.seg[0].seq == 0);
    hls_media_free(&m);
    const char *sae = "#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"k\"\n#EXTINF:4,\na.ts\n#EXT-X-ENDLIST\n";
    assert(hls_parse_media(sae, &m) == 0 && m.encrypted && !m.aes && !m.seg[0].aes);
    hls_media_free(&m);
    const char *fm = "#EXTM3U\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:4,\na.m4s\n";
    assert(hls_parse_media(fm, &m) == 0 && m.fmp4);
    hls_media_free(&m);
    /* 1.2.10: parts of one file */
    const char *br = "#EXTM3U\n#EXT-X-MAP:URI=\"v.mp4\",BYTERANGE=\"800@0\"\n#EXTINF:4,\n#EXT-X-BYTERANGE:1000@800\nv.mp4\n#EXT-X-BYTERANGE:500\n#EXTINF:4,\nv.mp4\n#EXTINF:4,\nw.mp4\n#EXT-X-ENDLIST\n";
    assert(hls_parse_media(br, &m) == 0 && m.fmp4 && m.byterange && m.map_from == 0 && m.map_len == 800 && m.nseg == 3);
    assert(m.seg[0].from == 800 && m.seg[0].len == 1000 && m.seg[1].from == 1800 && m.seg[1].len == 500 && m.seg[2].len == 0 && m.seg[2].from == 0);
    hls_media_free(&m);
    const char *none = "#EXTM3U\n#EXT-X-KEY:METHOD=NONE\n#EXTINF:4,\na.ts\n";
    assert(hls_parse_media(none, &m) == 0 && !m.encrypted);
    hls_media_free(&m);
    {   /* 0.6.0: audio playlists of their own */
        const char *ma = "#EXTM3U\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",LANGUAGE=\"tr\",NAME=\"Turkce\",DEFAULT=YES,AUTOSELECT=YES,URI=\"a/tr.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",LANGUAGE=\"en-US\",NAME=\"English\",URI=\"a/en.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"ac3\",LANGUAGE=\"ger\",NAME=\"Deutsch\",URI=\"b/de.m3u8\"\n"
            "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"mux\",LANGUAGE=\"tr\",NAME=\"In\",DEFAULT=YES\n"
            "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"s\",LANGUAGE=\"tr\",URI=\"s.m3u8\"\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=2000000,RESOLUTION=1280x720,CODECS=\"avc1.64001f,mp4a.40.2\",AUDIO=\"aac\"\nv720.m3u8\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=3000000,RESOLUTION=1280x720,CODECS=\"avc1.64001f,ec-3\",AUDIO=\"ac3\"\nv720e.m3u8\n";
        HlsVariant vv[4];
        HlsRendition rr[HLS_MAX_RENDITIONS];
        assert(hls_parse_master(ma, "http://h/x/master.m3u8", vv, 4) == 2);
        assert(!strcmp(vv[0].audio_group, "aac") && vv[0].audio_codec == 1 && !strcmp(vv[1].audio_group, "ac3") && vv[1].audio_codec == 3);
        int nr = hls_parse_audio(ma, "http://h/x/master.m3u8", rr, HLS_MAX_RENDITIONS);
        assert(nr == 3);                                     /* (the one without a URI and the subtitles: not listed) */
        assert(!strcmp(rr[0].uri, "http://h/x/a/tr.m3u8") && rr[0].is_default && !strcmp(rr[1].lang, "en-US") && !strcmp(rr[2].group, "ac3"));
        assert(hls_pick_audio(rr, nr, "aac", -1, "") == 0);           /* DEFAULT */
        assert(hls_pick_audio(rr, nr, "aac", -1, "eng") == 1);        /* en-US = eng */
        assert(hls_pick_audio(rr, nr, "aac", -1, "deu") == 0);        /* not in this group: the default */
        assert(hls_pick_audio(rr, nr, "ac3", -1, "deu") == 2);        /* ger = deu */
        assert(hls_pick_audio(rr, nr, "aac", 1, "tur") == 1);         /* the one asked for wins */
        assert(hls_pick_audio(rr, nr, "aac", 2, "") == 0);            /* ... unless it is in another group */
        assert(hls_pick_audio(rr, nr, "none", -1, "") == -1);
        char l[16], nm[64];
        assert(hls_audio_muxed(ma, "mux", l, sizeof l, nm, sizeof nm) == 1 && !strcmp(l, "tr") && !strcmp(nm, "In"));
        assert(hls_audio_muxed(ma, "aac", l, sizeof l, nm, sizeof nm) == 0);
    }
    /* a live playlist longer than the buffer (a day of 6 s segments, ~900 KB, read into 512 KB): read in pieces
     * like the player, dropping the oldest segments, the newest ones are kept with their numbers */
    {
        enum { CAP = 512 * 1024, SEGS = 14400 };
        static char big[1100 * 1024], buf[CAP];
        for (int crlf = 0; crlf < 3; crlf++) {
            const char *nl = crlf == 1 ? "\r\n" : "\n";
            size_t bl = (size_t)sprintf(big, "#EXTM3U%s#EXT-X-VERSION:3%s#EXT-X-TARGETDURATION:7%s", nl, nl, nl);
            if (crlf != 2) bl += (size_t)sprintf(big + bl, "#EXT-X-MEDIA-SEQUENCE:43277%s", nl);
            long long s0 = crlf == 2 ? 0 : 43277;
            for (int i = 0; i < SEGS; i++)
                bl += (size_t)sprintf(big + bl, "#EXTINF:6.00000,%smaster_1080_primary_20261013_%lld.ts%s", nl, s0 + i, nl);
            size_t len = 0;
            int dropped_all = 0;
            for (size_t at = 0; at < bl;) {
                size_t n = bl - at < 16384 ? bl - at : 16384;
                if (n > CAP - 1 - len) {
                    buf[len] = 0;
                    int d;
                    len = hls_media_drop_oldest(buf, len, CAP / 2, &d);
                    assert(d > 0);
                    dropped_all += d;
                }
                assert(n <= CAP - 1 - len);
                memcpy(buf + len, big + at, n);
                len += n;
                at += n;
            }
            buf[len] = 0;
            HlsMedia lm;
            assert(hls_parse_media(buf, &lm) == 0 && lm.target_ms == 7000);
            assert(lm.first_seq == s0 + dropped_all && lm.nseg == SEGS - dropped_all && lm.nseg > 4000);
            char want[64];
            for (int i = 0; i < lm.nseg; i += lm.nseg - 1) {
                snprintf(want, sizeof want, "master_1080_primary_20261013_%lld.ts", (long long)lm.seg[i].seq);
                assert(lm.seg[i].uri_len == (int)strlen(want) && !strncmp(lm.seg[i].uri, want, strlen(want)));
            }
            assert(lm.seg[lm.nseg - 1].seq == s0 + SEGS - 1);
            hls_media_free(&lm);
        }
        /* nothing to drop, or a key among the oldest: unchanged */
        char small[256];
        strcpy(small, "#EXTM3U\n#EXTINF:4,\na.ts\n#EXTINF:4,\nb.ts\n");
        int d;
        assert(hls_media_drop_oldest(small, strlen(small), 8, &d) == strlen(small) && d == 0);
        char keyed[4096];
        size_t kl = (size_t)sprintf(keyed, "#EXTM3U\n#EXTINF:4,\na.ts\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n");
        while (kl < 4000) kl += (size_t)sprintf(keyed + kl, "#EXTINF:4,\nx.ts\n");
        assert(hls_media_drop_oldest(keyed, kl, 1000, &d) == kl && d == 0);
    }
    puts("all hls tests passed");
    return 0;
}
