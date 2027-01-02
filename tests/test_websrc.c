/* 1.5: src/websrc.c on the PC: Internet Archive (query, search answer, the file chosen, the saved choices) and web
 * pages (the videos found, iframes, addresses made whole, the HLS check, the reason given when there is none).
 * gcc -Wall -Wextra -fsanitize=address,undefined -Isrc tests/test_websrc.c src/websrc.c src/iptv.c -o t && ./t */
#include "websrc.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void resolve(void)
{
    char o[512];
    web_resolve("https://site.example/films/a/page.html?x=1", "video.mp4", o, sizeof o);
    assert(!strcmp(o, "https://site.example/films/a/video.mp4"));
    web_resolve("https://site.example/films/a/page.html", "/v/b.m3u8", o, sizeof o);
    assert(!strcmp(o, "https://site.example/v/b.m3u8"));
    web_resolve("https://site.example/films/a/", "../b/c.mp4", o, sizeof o);
    assert(!strcmp(o, "https://site.example/films/b/c.mp4"));
    web_resolve("https://site.example", "x.mp4", o, sizeof o);
    assert(!strcmp(o, "https://site.example/x.mp4"));
    web_resolve("http://site.example/a", "//cdn.example/y.mp4", o, sizeof o);
    assert(!strcmp(o, "http://cdn.example/y.mp4"));
    web_resolve("http://site.example/a", "https://other.example/z.mp4", o, sizeof o);
    assert(!strcmp(o, "https://other.example/z.mp4"));
    web_resolve("https://site.example/a/b/c.html", "../../../../d.mp4", o, sizeof o);   /* (not above the host) */
    assert(!strcmp(o, "https://site.example/d.mp4"));
}

static void archive(void)
{
    char q[512], id[96], u[1600];
    assert(ia_query("https://archive.org/details/feature_films", q, sizeof q, id, sizeof id) == 0);
    assert(!strcmp(id, "feature_films") && !strcmp(q, "(collection:(feature_films)) AND mediatype:(movies)"));
    assert(ia_query("https://archive.org/details/Nosferatu_1922/Nosferatu.mp4?x", q, sizeof q, id, sizeof id) == 0 && !strcmp(id, "Nosferatu_1922"));
    assert(ia_query("https://archive.org/search?query=yesil%C3%A7am+film&sin=", q, sizeof q, id, sizeof id) == 0);
    assert(!id[0] && !strcmp(q, "(yesil\xC3\xA7" "am film) AND mediatype:(movies)"));
    assert(ia_query("  charlie chaplin ", q, sizeof q, id, sizeof id) == 0 && !strcmp(q, "(charlie chaplin) AND mediatype:(movies)"));
    assert(ia_query("https://example.com/x", q, sizeof q, id, sizeof id) == -1);
    assert(ia_search_url("(a b) AND mediatype:(movies)", IA_SORT_POPULAR, 1, u, sizeof u) == 0);
    assert(strstr(u, "https://archive.org/advancedsearch.php?q=%28a%20b%29%20AND%20mediatype%3A%28movies%29&") && strstr(u, "rows=500") &&
           strstr(u, "output=json") && strstr(u, "fl%5B%5D=identifier") && strstr(u, "sort%5B%5D=downloads+desc") && strstr(u, "page=1&"));
    assert(ia_search_url("x", IA_SORT_NEW, 3, u, sizeof u) == 0 && strstr(u, "sort%5B%5D=addeddate+desc") && strstr(u, "page=3&"));
    assert(ia_search_url("x", IA_SORT_TITLE, 1, u, sizeof u) == 0 && strstr(u, "titleSorter+asc"));
    /* 1.5.1: words inside the list's collection, or in the whole archive; 1.5.2: in the titles first */
    assert(ia_query_words("https://archive.org/details/feature_films", "chaplin (1916)", 0, IA_IN_ALL, q, sizeof q, id, sizeof id) == 0);
    assert(!strcmp(q, "(collection:(feature_films)) AND (chaplin  1916) AND mediatype:(movies)") && !id[0]);
    assert(ia_query_words("https://archive.org/details/feature_films", "chaplin", 1, IA_IN_ALL, q, sizeof q, id, sizeof id) == 0);
    assert(!strcmp(q, "(chaplin) AND mediatype:(movies)"));
    assert(ia_query_words("klasik", "", 0, IA_IN_TITLE_START, q, sizeof q, id, sizeof id) == 0 && !strcmp(q, "(klasik) AND mediatype:(movies)"));
    assert(ia_query_words("klasik", NULL, 0, IA_IN_TITLE_START, q, sizeof q, id, sizeof id) == 0 && !strcmp(q, "(klasik) AND mediatype:(movies)"));
    assert(ia_query_words("klasik", "film", 0, IA_IN_ALL, q, sizeof q, id, sizeof id) == 0 && !strcmp(q, "(klasik) AND (film) AND mediatype:(movies)"));
    assert(ia_query_words("klasik", "Odys", 1, IA_IN_TITLE_START, q, sizeof q, id, sizeof id) == 0);
    assert(!strcmp(q, "title:(odys*) AND mediatype:(movies)"));
    assert(ia_query_words("https://archive.org/details/feature_films", " Charlie  CHAP a ", 0, IA_IN_TITLE_START, q, sizeof q, id, sizeof id) == 0);
    assert(!strcmp(q, "(collection:(feature_films)) AND (title:(charlie*) AND title:(chap*) AND title:(a)) AND mediatype:(movies)"));
    assert(ia_query_words("klasik", "the ugly*", 1, IA_IN_TITLE, q, sizeof q, id, sizeof id) == 0);
    assert(!strcmp(q, "(title:(the) AND title:(ugly)) AND mediatype:(movies)"));
    assert(ia_query_words("klasik", "spider-man: \"x\" AND", 1, IA_IN_TITLE_START, q, sizeof q, id, sizeof id) == 0);
    assert(!strcmp(q, "(title:(spider*) AND title:(man*) AND title:(x) AND title:(and*)) AND mediatype:(movies)"));
    assert(ia_query_words("klasik", " ** ", 0, IA_IN_TITLE_START, q, sizeof q, id, sizeof id) == 0 && !strcmp(q, "(klasik) AND mediatype:(movies)"));

    unlink("/tmp/ws_ia.txt");
    ia_cache_load("/tmp/ws_ia.txt");
    const char *js = "{\"responseHeader\":{\"status\":0},\"response\":{\"numFound\":1234,\"start\":0,\"docs\":["
                     "{\"identifier\":\"Nosferatu_1922\",\"title\":\"Nosferatu &amp; \\\"more\\\"\",\"year\":1922,"
                     "\"description\":[\"A <b>silent</b> film.<br />\", \"Murnau.\"]},"
                     "{\"title\":\"no id\"},"
                     "{\"identifier\":\"Sita\",\"title\":\"Sita (2008)\",\"year\":\"2008\",\"description\":\"\\u00c7ok g\\u00fczel\"},"
                     "{\"identifier\":\"bad/one\",\"title\":\"x\"}]}}";
    ia_cache_put("/tmp/ws_ia.txt", "Sita", "https://archive.org/download/Sita/Sita.mp4", 4800);
    ChannelList l;
    channel_list_init(&l);
    int found = 0;
    int n = ia_parse_search(js, strlen(js), "Archive", &l, &found);
    assert(n == 2 && found == 1234 && l.count == 2);
    assert(!strcmp(l.items[0].name, "Nosferatu & \"more\" (1922)") && !strcmp(l.items[0].url, "ia:Nosferatu_1922") && l.items[0].kind == CH_FILM);
    assert(!strcmp(l.items[0].group, "Archive"));
    assert(!strcmp(channel_extra(&l, &l.items[0], CX_POSTER), "https://archive.org/services/img/Nosferatu_1922"));
    assert(!strcmp(channel_extra(&l, &l.items[0], CX_YEAR), "1922"));
    assert(!strcmp(channel_extra(&l, &l.items[0], CX_PLOT), "A silent film. Murnau."));
    assert(!strcmp(l.items[1].name, "Sita (2008)"));                  /* (the year already in the title) */
    assert(!strcmp(l.items[1].url, "https://archive.org/download/Sita/Sita.mp4"));   /* chosen before: at once */
    assert(!strcmp(channel_extra(&l, &l.items[1], CX_DURATION), "4800"));
    assert(!strcmp(channel_extra(&l, &l.items[1], CX_PLOT), "\xC3\x87ok g\xC3\xBCzel"));
    channel_list_free(&l);

    /* the file: H.264 up to 1080p first; above 1080p and other kinds not */
    const char *md = "{\"created\":1,\"d1\":\"ia800\",\"files\":["
                     "{\"name\":\"Nosferatu.avi\",\"source\":\"original\",\"format\":\"Cinepack\",\"size\":\"700000000\"},"
                     "{\"name\":\"Nosferatu_512kb.mp4\",\"source\":\"derivative\",\"format\":\"512Kb MPEG4\",\"length\":\"5644.20\",\"height\":\"240\"},"
                     "{\"name\":\"Nosferatu 4K.mp4\",\"format\":\"MPEG4\",\"height\":\"2160\"},"
                     "{\"name\":\"Nosferatu \\u00e7.ia.mp4\",\"source\":\"derivative\",\"format\":\"h.264 IA\",\"length\":\"01:34:04\",\"height\":\"480\"},"
                     "{\"name\":\"Nosferatu.thumbs/x.jpg\",\"format\":\"Thumbnail\"}],"
                     "\"metadata\":{\"identifier\":\"Nosferatu_1922\",\"description\":\"Count <i>Orlok</i>.\"}}";
    char url[512], plot[300], why[160];
    int dur = 0;
    assert(ia_pick_file(md, strlen(md), "Nosferatu_1922", url, sizeof url, &dur, plot, sizeof plot, why, sizeof why) == 0);
    printf("ia file: %s (%d s) plot '%s'\n", url, dur, plot);
    assert(!strcmp(url, "https://archive.org/download/Nosferatu_1922/Nosferatu%20%C3%A7.ia.mp4") && dur == 5644 && !strcmp(plot, "Count Orlok."));
    char chosen[512];
    snprintf(chosen, sizeof chosen, "%s", url);
    const char *md2 = "{\"files\":[{\"name\":\"a.avi\",\"format\":\"Xvid\"},{\"name\":\"a.ogv\",\"format\":\"Ogg Video\"}]}";
    assert(ia_pick_file(md2, strlen(md2), "a", url, sizeof url, &dur, NULL, 0, why, sizeof why) == -1 && strstr(why, "MP4"));
    const char *md3 = "{\"files\":[{\"name\":\"a.jpg\",\"format\":\"JPEG\"}]}";
    assert(ia_pick_file(md3, strlen(md3), "a", url, sizeof url, &dur, NULL, 0, why, sizeof why) == -1 && strstr(why, "no video"));
    ia_cache_put("/tmp/ws_ia.txt", "Nosferatu_1922", chosen, 5644);
    int d2 = 0;
    assert(!strcmp(ia_cache_get("Nosferatu_1922", &d2), chosen) && d2 == 5644);
    assert(!ia_cache_get("nothing", NULL));
    FILE *f = fopen("/tmp/ws_ia.txt", "r");
    char line[600]; int lines = 0;
    while (fgets(line, sizeof line, f)) lines++;
    fclose(f);
    assert(lines == 2);
}

static WebScan *scan(const char *html, const char *base)
{
    static WebScan s;
    memset(&s, 0, sizeof s);
    web_scan(html, strlen(html), base, &s);
    return &s;
}

static int has(const WebScan *s, const char *url, int kind)
{
    for (int i = 0; i < s->n; i++) if (!strcmp(s->v[i].url, url) && s->v[i].kind == kind) return 1;
    return 0;
}

static void pages(void)
{
    /* a plain <video> with sources, a poster, og lines */
    WebScan *s = scan("<html><head><title>Bir &amp; Film</title><meta property=\"og:image\" content=\"/p.jpg\">"
                      "<meta property='og:description' content='Konu &quot;burada&quot;'></head><body>"
                      "<video poster=\"x.jpg\" controls><source src=\"/media/film.mp4\" type=\"video/mp4\">"
                      "<source src='media/film.webm' type='video/webm'></video></body></html>", "https://site.example/a/page");
    assert(s->n == 1 && !strcmp(s->v[0].url, "https://site.example/media/film.mp4") && s->v[0].kind == WV_FILE);
    assert(s->skipped_formats);                              /* 1.5.1: the WebM one left out (VP8 / VP9) */
    assert(!strcmp(s->title, "Bir & Film") && !strcmp(s->poster, "https://site.example/p.jpg") && !strcmp(s->plot, "Konu \"burada\""));
    /* og:video, JSON-LD, an address in a script, a source without an extension but with a type */
    s = scan("<meta property=\"og:video:secure_url\" content=\"https://cdn.example/v/1.mp4?token=a&amp;b=2\">"
             "<script type=\"application/ld+json\">{\"@type\":\"VideoObject\",\"contentUrl\": \"https://cdn.example/v/2.mp4\"}</script>"
             "<script>var cfg={file:'https://cdn.example/hls/master.m3u8?s=1', other: \"https://cdn.example/x.mp4box\"};</script>"
             "<video><source src=\"/stream?id=5\" type=\"application/x-mpegURL\"></video>", "https://site.example/");
    for (int i = 0; i < s->n; i++) printf("  found %d: %s\n", s->v[i].kind, s->v[i].url);
    assert(s->n == 4);
    assert(has(s, "https://site.example/stream?id=5", WV_HLS) && has(s, "https://cdn.example/v/1.mp4?token=a&b=2", WV_FILE) &&
           has(s, "https://cdn.example/v/2.mp4", WV_FILE) && has(s, "https://cdn.example/hls/master.m3u8?s=1", WV_HLS));
    /* Next.js data with escaped slashes, \u002F, and a relative one from the root */
    s = scan("<script id=\"__NEXT_DATA__\" type=\"application/json\">{\"props\":{\"video\":{\"hls\":\"https:\\/\\/vod.example\\/a\\/index.m3u8\","
             "\"mp4\":\"https:\\u002F\\u002Fvod.example\\u002Fb.mp4\",\"dash\":\"\\/c\\/manifest.mpd\"}}}</script>", "https://site.example/x");
    for (int i = 0; i < s->n; i++) printf("  next %d: %s\n", s->v[i].kind, s->v[i].url);
    assert(s->n == 3);
    int hls = 0, mp4 = 0, dash = 0;
    for (int i = 0; i < s->n; i++) {
        if (!strcmp(s->v[i].url, "https://vod.example/a/index.m3u8") && s->v[i].kind == WV_HLS) hls = 1;
        if (!strcmp(s->v[i].url, "https://vod.example/b.mp4")) mp4 = 1;
        if (!strcmp(s->v[i].url, "https://site.example/c/manifest.mpd") && s->v[i].kind == WV_DASH) dash = 1;
    }
    assert(hls && mp4 && dash);
    /* iframes: kept to look into (an iframe that is a video itself: a video) */
    s = scan("<iframe src=\"//player.example/embed/42\"></iframe><iframe src='/e/2'></iframe><iframe src=\"https://v.example/f.mp4\"></iframe>"
             "<iframe src=\"about:blank\"></iframe>", "https://site.example/p");
    assert(s->nframes == 2 && !strcmp(s->frames[0], "https://player.example/embed/42") && !strcmp(s->frames[1], "https://site.example/e/2"));
    assert(s->n == 1 && !strcmp(s->v[0].url, "https://v.example/f.mp4"));
    /* 1.2.4y: frames inside frames: looked into two steps deep when asked, each frame knows the page it came from */
    s = scan("<iframe src=\"https://embed.example/e/1\"></iframe>", "https://site.example/p");
    assert(s->nframes == 1 && s->frame_from[0] == 0);
    s->max_depth = 2;
    s->cur_page = 1;
    const char *f1 = "<iframe src=\"/player/9\"></iframe><video src=\"/v.mp4\"></video>", *f2 = "<iframe src=\"/x/3\"></iframe>";
    web_scan(f1, strlen(f1), "https://embed.example/e/1", s);
    assert(s->nframes == 2 && !strcmp(s->frames[1], "https://embed.example/player/9") && s->frame_from[1] == 1);
    assert(s->n == 1 && s->v[0].page == 1);
    s->cur_page = 2;                                         /* (two steps deep: no third) */
    web_scan(f2, strlen(f2), "https://embed.example/player/9", s);
    assert(s->nframes == 2);
    /* 1.2.4y: addresses given to a JavaScript player plainly (no extension, escaped JSON, an HLS type); pictures,
     * scripts and subtitles named the same way are not videos */
    s = scan("<script>jwplayer('p').setup({ file: \"https://cdn.example/hls/abc/index?token=1\", image: \"https://cdn.example/p.jpg\" });"
             "var cfg = {\"sources\":[{\"src\":\"https:\\/\\/cdn2.example\\/v\\/master.m3u8?x=1\",\"type\":\"application/x-mpegURL\"}],"
             "\"tracks\":[{\"file\":\"https://cdn.example/sub.vtt\"}], \"poster\": \"https://cdn.example/thumb.jpg\"};"
             "player.src = 'https://cdn3.example/stream/playlist?id=7'; var mp4 = \"https://cdn4.example/files/42\";</script>",
             "https://site.example/watch");
    for (int i = 0; i < s->n; i++) printf("  player %d: %s (%d)\n", i, s->v[i].url, s->v[i].kind);
    assert(has(s, "https://cdn.example/hls/abc/index?token=1", WV_HLS) && has(s, "https://cdn2.example/v/master.m3u8?x=1", WV_HLS) &&
           has(s, "https://cdn3.example/stream/playlist?id=7", WV_HLS) && has(s, "https://cdn4.example/files/42", WV_FILE) && s->n == 4);
    /* 1.5.1: a folder's list of files (links), the W3Schools page (MP4 + Ogg: the Ogg one left out) */
    s = scan("<pre><a href=\"../\">../</a>\n<a href=\"Big%20Buck%20Bunny.mp4\">Big Buck Bunny.mp4</a>\n"
             "<a href=\"trailer_480p.mov?x=1\">t</a>\n<a href=\"old.webm\">old</a>\n<a href=\"notes.txt\">notes</a></pre>",
             "https://download.example/films/");
    assert(s->n == 2 && has(s, "https://download.example/films/Big%20Buck%20Bunny.mp4", WV_FILE) &&
           has(s, "https://download.example/films/trailer_480p.mov?x=1", WV_FILE));
    for (int i = 0; i < s->n; i++) printf("  link %d: %s [%s]\n", i, s->v[i].url, s->v[i].title);
    fflush(stdout);
    assert(!strcmp(s->v[0].title, "Big Buck Bunny") && !strcmp(s->v[1].title, "trailer_480p") && s->skipped_formats);
    /* 1.2.1: archive.org/download/ID/: 45 videos, 33 with an ".ia.mp4" copy (one row each, the copy plays), past 24 */
    {
        static char big[200000];
        size_t o = 0;
        o += (size_t)snprintf(big + o, sizeof big - o, "<html><title>Index of /aaa-archive</title><pre>");
        for (int i = 0; i < 45; i++) {
            if (i < 33 && i % 2) o += (size_t)snprintf(big + o, sizeof big - o, "<a href=\"Lucha%%20%02d.ia.mp4\">Lucha %02d.ia.mp4</a>\n", i, i);
            o += (size_t)snprintf(big + o, sizeof big - o, "<a href=\"Lucha%%20%02d.mp4\">Lucha %02d.mp4</a>\n", i, i);
            if (i < 33 && !(i % 2)) o += (size_t)snprintf(big + o, sizeof big - o, "<a href=\"Lucha%%20%02d.ia.mp4\">Lucha %02d.ia.mp4</a>\n", i, i);
            o += (size_t)snprintf(big + o, sizeof big - o, "<a href=\"Lucha%%20%02d_thumb.jpg\">t</a>\n", i);
        }
        snprintf(big + o, sizeof big - o, "</pre>");
        s = scan(big, "https://ia800100.us.archive.org/5/items/aaa-archive/");
        assert(s->n == 45);
        int ia = 0;
        for (int i = 0; i < s->n; i++) {
            char t[16];
            int k = -1;
            assert(sscanf(s->v[i].title, "Lucha %d", &k) == 1 && k >= 0 && k < 45);
            snprintf(t, sizeof t, "Lucha %02d", k);
            assert(!strcmp(s->v[i].title, t));                /* (".ia" taken off) */
            if (strstr(s->v[i].url, ".ia.mp4")) { ia++; assert(k < 33); }
            else assert(k >= 33);
            assert(!strncmp(s->v[i].url, "https://ia800100.us.archive.org/5/items/aaa-archive/Lucha%20", 60));
        }
        assert(ia == 33);
        o = 0;                                               /* at most WEB_MAX_VIDEOS */
        for (int i = 0; i < 400; i++) o += (size_t)snprintf(big + o, sizeof big - o, "<a href=\"v%03d.mp4\">v</a>", i);
        s = scan(big, "https://x.example/d/");
        assert(s->n == WEB_MAX_VIDEOS && WEB_MAX_VIDEOS >= 300);
    }
    s = scan("<video width=\"320\" height=\"240\" controls>\n  <source src=\"movie.mp4\" type=\"video/mp4\">\n"
             "  <source src=\"movie.ogg\" type=\"video/ogg\">\n</video>", "https://www.w3schools.com/html/html5_video.asp");
    assert(s->n == 1 && !strcmp(s->v[0].url, "https://www.w3schools.com/html/movie.mp4"));
    s = scan("<video><source src=\"a.webm\" type=\"video/webm\"></video>", "https://site.example/");
    assert(s->n == 0 && strstr(web_reason(s, "", 0), "WebM"));
    /* nothing: JavaScript, DRM, DASH, words that are not addresses */
    s = scan("<script src=\"/js/jwplayer.js\"></script><div>video.mp4 is a name, not an address</div>", "https://site.example/");
    assert(s->n == 0 && s->js_player && !strcmp(web_reason(s, "", 0), "The site makes its video with JavaScript: it is not in the page"));
    s = scan("<script>var p = {drm: {widevine: {url: 'x'}}};</script>", "https://site.example/");
    assert(s->n == 0 && s->drm && strstr(web_reason(s, "", 0), "DRM"));
    s = scan("<video src=\"/a.mpd\"></video>", "https://site.example/");
    assert(s->n == 1 && s->v[0].kind == WV_DASH && strstr(web_reason(s, "", 0), "DASH"));
    s = scan("<p>hello</p>", "https://site.example/");
    assert(!strcmp(web_reason(s, "", 0), "No video found in this page"));
    assert(strstr(web_reason(s, "HTTP 403", 0), "403") && strstr(web_reason(s, "HTTP 404", 0), "not there"));
    assert(strstr(web_reason(s, "Timed out", 0), "Timed out"));
}

static void hls(void)
{
    const char *m = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1,CODECS=\"avc1.64001f,mp4a.40.2\"\na.m3u8\n"
                    "#EXT-X-STREAM-INF:BANDWIDTH=2,CODECS=\"hvc1.1.6.L120,mp4a.40.2\"\nb.m3u8\n";
    assert(web_hls_check(m, strlen(m)) == WH_MASTER);                /* (an H.264 one is there) */
    m = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2,CODECS=\"hev1.1.6.L120\"\nb.m3u8\n";
    assert(web_hls_check(m, strlen(m)) == (WH_MASTER | WH_HEVC));
    m = "#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:6,\n1.ts\n#EXT-X-ENDLIST\n";
    assert(web_hls_check(m, strlen(m)) == (WH_AES | WH_VOD));
    m = "#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES,KEYFORMAT=\"com.apple.streamingkeydelivery\"\n#EXT-X-MAP:URI=\"i.mp4\"\n#EXTINF:6,\n1.m4s\n";
    assert(web_hls_check(m, strlen(m)) == (WH_DRM | WH_FMP4));
    m = "#EXTM3U\r\n#EXT-X-KEY:METHOD=NONE\r\n#EXTINF:6,\r\n1.ts\r\n";
    assert(web_hls_check(m, strlen(m)) == 0);
    WebScan s;
    memset(&s, 0, sizeof s);
    assert(strstr(web_reason(&s, "", WH_AES), "AES") && strstr(web_reason(&s, "", WH_HEVC), "H.265") &&
           strstr(web_reason(&s, "", WH_FMP4), "fMP4") && strstr(web_reason(&s, "", WH_DRM | WH_AES), "DRM"));
}

/* 1.2.1: an item with many videos (aaa-archive: uploads, the archive's H.264 copies, thumbnails, an MKV with no copy) */
static void multi(void)
{
    static char js[100000];
    size_t o = 0;
    o += (size_t)snprintf(js + o, sizeof js - o, "{\"files\":[{\"name\":\"__ia_thumb.jpg\",\"source\":\"original\",\"format\":\"Item Tile\"}");
    for (int i = 1; i <= 12; i++) {
        o += (size_t)snprintf(js + o, sizeof js - o, ",{\"name\":\"Lucha Libre AAA - %d.mp4\",\"source\":\"original\",\"format\":\"MPEG4\",\"length\":\"%d.5\",\"height\":\"720\"}", i, 3600 + i);
        if (i % 3)
            o += (size_t)snprintf(js + o, sizeof js - o, ",{\"name\":\"Lucha Libre AAA - %d.ia.mp4\",\"source\":\"derivative\",\"format\":\"h.264 IA\",\"original\":\"Lucha Libre AAA - %d.mp4\",\"length\":\"%d.5\",\"height\":\"480\"}", i, i, 3600 + i);
        o += (size_t)snprintf(js + o, sizeof js - o, ",{\"name\":\"aaa.thumbs/Lucha Libre AAA - %d_000001.jpg\",\"source\":\"derivative\",\"format\":\"Thumbnail\",\"original\":\"Lucha Libre AAA - %d.mp4\"}", i, i);
    }
    o += (size_t)snprintf(js + o, sizeof js - o, ",{\"name\":\"extra_show.mkv\",\"source\":\"original\",\"format\":\"Matroska\"}"
                                              ",{\"name\":\"aaa_meta.xml\",\"source\":\"original\",\"format\":\"Metadata\"}]}");
    static IaVideo v[64];
    int left = -1, n = ia_list_videos(js, o, "aaa-archive", v, 64, &left);
    for (int i = 0; i < n; i++) printf("  ia video %d: %s | %s | %d s\n", i, v[i].title, v[i].url, v[i].dur_s);
    assert(n == 12 && left == 1);                            /* (the MKV: no H.264 MP4 of it) */
    for (int i = 0; i < 12; i++) {
        char t[64];
        snprintf(t, sizeof t, "Lucha Libre AAA - %d", i + 1);  /* natural order: 2 before 10 */
        assert(!strcmp(v[i].title, t) && v[i].dur_s == 3601 + i);
        int ia = !!strstr(v[i].url, ".ia.mp4");
        assert(ia == !!((i + 1) % 3));                       /* the archive's copy when there is one */
        assert(!strncmp(v[i].url, "https://archive.org/download/aaa-archive/Lucha%20Libre%20AAA%20-%20", 66));
    }
    assert(ia_list_videos("{\"files\":[]}", 12, "x", v, 64, &left) == 0 && left == 0);
    n = ia_list_videos(js, o, "aaa-archive", v, 5, &left);   /* (at most max) */
    assert(n == 5);
}

/* 1.2.8: the cards of a page, its search and its next page (the usual ways sites are built) */
static WebCard cards[WEB_MAX_CARDS];
static int cards_of(const char *h, const char *base)
{
    int n = web_cards(h, strlen(h), base, cards, WEB_MAX_CARDS);
    printf("  %s: %d cards\n", base, n);
    for (int i = 0; i < n; i++) printf("    %s | %s | %s\n", cards[i].title, cards[i].url, cards[i].img);
    return n;
}
static void site_lists(void)
{
    /* WordPress-like: menu, footer, two links a card, lazy pictures, numbered entities */
    static const char WP[] = "<html><head><title>Site</title><link rel=\"search\" type=\"application/opensearchdescription+xml\" href=\"/os.xml\"></head><body>"
        "<header><a href=\"/\"><img src=\"/logo.png\" alt=\"Logo\"></a><nav><a href=\"/genre/drama\">Drama</a><a href=\"/login\">Login</a></nav></header>"
        "<form role=\"search\" method=\"get\" class=\"search-form\" action=\"https://films.test/\"><input type=\"search\" name=\"s\"><input type=\"hidden\" name=\"lang\" value=\"tr TR\"></form>"
        "<article><a href=\"https://films.test/film-one/\"><img src=\"data:image/gif;base64,R0\" data-src=\"/p/one.jpg\" alt=\"one\"></a><h2><a href=\"https://films.test/film-one/\">Film &#8211; Bir&#8217;in</a></h2><p>Text <a href=\"/film-one/#more\">more</a></p></article>"
        "<article><a href=\"/film-two/\" title=\"Film Two\"><img srcset=\"/p/two-300.jpg 300w, /p/two.jpg 600w\"></a></article>"
        "<article><a href=\"/film-three/\"><div style=\"background-image: url('/p/three.jpg')\"></div><span>Film Three</span></a></article>"
        "<article><a href=\"/film-two/\">Film Two again</a> <a href=\"/tag/old/\">old</a></article>"
        "<script>var x = '<a href=\"/not-this\">no</a>';</script><!-- <a href=\"/nor-this\">no</a> -->"
        "<a href=\"https://ads.example/x\"><img src=\"https://ads.example/x.jpg\" alt=\"Win\"></a>"
        "<a class=\"next page-numbers\" href=\"/page/2/\">Next</a><footer><a href=\"/privacy-policy/\">Privacy</a><a href=\"/partner\"><img src=\"/z.jpg\" alt=\"Z\"></a></footer></body></html>";
    char u[IPTV_URL_MAX], v[IPTV_URL_MAX];
    int n = cards_of(WP, "https://films.test/");
    assert(n == 3);
    assert(!strcmp(cards[0].title, "Film \xE2\x80\x93 Bir\xE2\x80\x99in") && !strcmp(cards[0].img, "https://films.test/p/one.jpg") && !strcmp(cards[0].url, "https://films.test/film-one/"));
    assert(!strcmp(cards[1].title, "Film Two") && !strcmp(cards[1].img, "https://films.test/p/two-300.jpg"));
    assert(!strcmp(cards[2].title, "Film Three") && !strcmp(cards[2].img, "https://films.test/p/three.jpg"));
    assert(web_search_template(WP, strlen(WP), "https://films.test/", u, sizeof u) == 1 && !strcmp(u, "https://films.test/?s=%s&lang=tr%20TR"));
    assert(web_search_fill(u, "kara deniz", v, sizeof v) == 0 && !strcmp(v, "https://films.test/?s=kara%20deniz&lang=tr%20TR"));
    assert(web_next_page(WP, strlen(WP), "https://films.test/", u, sizeof u) == 1 && !strcmp(u, "https://films.test/page/2/"));
    /* a series: the episodes have no pictures, the "similar" ones have */
    static const char SER[] = "<h1>Dizi</h1><ul><li><a href=\"/dizi/1-sezon-1-bolum\">1. Sezon 1. B\xC3\xB6l\xC3\xBCm</a></li><li><a href=\"/dizi/1-sezon-2-bolum\"><b>S01E02</b> Pilot</a></li><li><a href=\"/yazi\">Yaz\xC4\xB1</a></li></ul>"
        "<a href=\"/a\"><img src=\"/a.jpg\"><h3>A</h3></a><a href=\"/b\"><img src=\"/b.jpg\"><h3>B</h3></a><a href=\"/c\"><img src=\"/c.jpg\"><h3>C</h3></a>";
    n = cards_of(SER, "https://www.films.test/dizi/");
    assert(n == 5 && web_card_episode(cards[0].title) && web_card_episode(cards[1].title) && !strcmp(cards[1].title, "S01E02 Pilot") && !web_card_episode(cards[2].title));
    /* a page of plain links (a folder of an open server) */
    n = cards_of("<h1>Index</h1><a href=\"/x/a%20b/\">a b/</a><br><a href=\"c/\">c/</a><a href=\"mailto:x@y\">m</a><a href=\"#t\">t</a><a href=\"/f.zip\">f</a>", "https://films.test/x/");
    assert(n == 2);
    /* PeerTube: the player page is named in the head; its search is described for search engines */
    static const char PT[] = "<meta property=\"og:title\" content=\"Clip\"><meta property=\"og:video:url\" content=\"https://pt.test/videos/embed/ab12\"><meta name=\"twitter:player\" content=\"/videos/embed/ab12\">"
        "<script type=\"application/ld+json\">{\"@type\":\"WebSite\",\"url\":\"https:\\/\\/pt.test\",\"potentialAction\":{\"@type\":\"SearchAction\",\"target\":{\"@type\":\"EntryPoint\",\"urlTemplate\":\"https:\\/\\/pt.test\\/search?q={search_term_string}\"},\"query-input\":\"required name=search_term_string\"}}</script>";
    static WebScan sc;
    web_scan(PT, strlen(PT), "https://pt.test/w/x", &sc);
    assert(sc.nframes == 1 && !strcmp(sc.frames[0], "https://pt.test/videos/embed/ab12"));
    assert(web_search_template(PT, strlen(PT), "https://pt.test/", u, sizeof u) == 1 && !strcmp(u, "https://pt.test/search?q=%s"));
    /* OpenSearch */
    static const char LK[] = "<link rel=\"search\" type=\"application/opensearchdescription+xml\" href=\"/os.xml\">";
    assert(web_search_template(LK, strlen(LK), "https://os.test/a", u, sizeof u) == 2 && !strcmp(u, "https://os.test/os.xml"));
    static const char OS[] = "<OpenSearchDescription><Url type=\"application/json\" template=\"https://os.test/j?q={searchTerms}\"/><Url type=\"text/html\" template=\"https://os.test/s?q={searchTerms}&amp;p={startPage?}\"/></OpenSearchDescription>";
    assert(web_opensearch(OS, strlen(OS), "https://os.test/", u, sizeof u) == 1 && !strcmp(u, "https://os.test/s?q=%s&p="));
    /* not a search: a newsletter's form, a login */
    static const char NO[] = "<form action=\"/subscribe\"><input type=\"text\" name=\"email\"></form><form method=\"post\" action=\"/search\"><input name=\"q\"></form>";
    assert(web_search_template(NO, strlen(NO), "https://no.test/", u, sizeof u) == 0);
    assert(web_search_fill("https://no.test/", "x", u, sizeof u) == -1);
    assert(web_card_match("KARA Deniz (2020)", "kara deniz") == 2 && web_card_match("Mavi", "kara deniz") == 0);
    /* 1.2.10: subtitles are not videos; players not looked into; the "search" link */
    static WebScan s10;
    static const char VT[] = "<title>F</title><video><source src=/v/a.mp4><track kind=captions src='/c/a-fr.vtt'></video><video src=/c/a-fr.vtt></video><video src=/c/b.srt?x=1></video><video src=/t/thumbs.vtt></video>"
        "<iframe src=https://www.youtube.com/embed/abc></iframe><iframe src='//www.facebook.com/plugins/x'></iframe><iframe src=https://notyoutube.com/e/1></iframe>";
    web_scan(VT, strlen(VT), "https://films.test/f", &s10);
    assert(s10.n == 1 && s10.nsubs == 2 && !strcmp(s10.subs[0], "https://films.test/c/a-fr.vtt") && s10.youtube == 1 && s10.nframes == 1);
    static const char SL[] = "<a href=/research>R</a><abbr href=/search>x</abbr><a class=i href='/tr/search?q=x'>q</a><a href=https://other.test/search>o</a><a href=/tr/ara/>Ara</a>";
    assert(web_search_page(SL, strlen(SL), "https://films.test/tr/", u, sizeof u) == 1 && !strcmp(u, "https://films.test/tr/ara/"));
    assert(web_search_page("<a href=/x>", 11, "https://films.test/", u, sizeof u) == 0);
    /* 1.2.9 */
    assert(web_same_page("https://a.test", "https://a.test/") && web_same_page("https://a.test/x/#y", "https://a.test/x") && !web_same_page("https://a.test/x", "https://a.test/"));
    assert(web_item_page("<meta property=\"og:type\" content=\"video.movie\">", 48) && !web_item_page("<meta property=\"og:type\" content=\"website\">", 45) && !web_item_page("og:type", 7));
    /* cut in the middle anywhere: no reading past the end */
    for (size_t k = 0; k < sizeof WP; k++) {
        char *z = malloc(k + 1);
        memcpy(z, WP, k); z[k] = 0;
        web_cards(z, k, "https://films.test/", cards, WEB_MAX_CARDS);
        web_search_template(z, k, "https://films.test/", u, sizeof u);
        web_next_page(z, k, "https://films.test/", u, sizeof u);
        free(z);
    }
    assert(web_cards(WP, strlen(WP), "https://films.test/", cards, 1) <= 1);
}

/* 1.2.11 */
static int prov(const char *u, const char *want)
{
    char o[512] = "";
    int k = web_provider(u, o, sizeof o);
    if (want ? strcmp(o, want) : k) { printf("%s -> %d %s\n", u, k, o); return 0; }
    return want ? k > 0 : 1;
}
static void apis(void)
{
#define CF "0123456789abcdef0123456789abcdef"
    assert(prov("https://customer-ab12.cloudflarestream.com/" CF "/iframe?poster=x", "https://customer-ab12.cloudflarestream.com/" CF "/manifest/video.m3u8"));
    assert(prov("https://iframe.videodelivery.net/" CF, "https://videodelivery.net/" CF "/manifest/video.m3u8"));
    assert(prov("https://player.mux.com/abcdefghijklmnopqrstuvwxyz?a=1&token=t.k#x", "https://stream.mux.com/abcdefghijklmnopqrstuvwxyz.m3u8?token=t.k"));
    assert(prov("https://cdn.jwplayer.com/players/AbCd1234-xYz98765.html", "https://cdn.jwplayer.com/v2/media/AbCd1234"));
    assert(prov("https://cdn.jwplayer.com/libraries/AbCd1234.js", NULL));
    assert(prov("https://embed.api.video/vod/vi5abc12", "https://vod.api.video/vod/vi5abc12/hls/manifest.m3u8"));
    assert(prov("https://fast.wistia.net/embed/iframe/abcde12345?x", "https://fast.wistia.com/embed/medias/abcde12345.m3u8") && prov("https://fast.wistia.com/assets/external/E-v1.js", NULL));
    assert(prov("https://cdnapisec.kaltura.com/p/123/sp/12300/embedIframeJs/uiconf_id/5/partner_id/123?iframeembed=true&entry_id=1_abc2def3",
                "https://cdnapisec.kaltura.com/p/123/sp/12300/playManifest/entryId/1_abc2def3/format/applehttp/protocol/https/a.m3u8"));
    assert(prov("https://lvpr.tv?v=f5eese9wwl88k4g8&lowLatency=true", "https://livepeercdn.studio/hls/f5eese9wwl88k4g8/index.m3u8"));
    assert(prov("https://player.cloudinary.com/embed/?cloud_name=demo&public_id=a%2Fguitar&x=1", "https://res.cloudinary.com/demo/video/upload/a/guitar.mp4"));
    assert(prov("https://archive.org/embed/Nosferatu_1922?a=1", "https://archive.org/download/Nosferatu_1922/") && prov("https://archive.org/embed/Xy/y.mp4", "https://archive.org/download/Xy/y.mp4") && prov("https://archive.org/details/X1", NULL));
    assert(prov("https://films.test/players/AbCd1234-x.html", NULL) && prov("https://notkaltura.com/p/1/x?entry_id=1_abc2def3", NULL));
    static const char TAGS[] = "<mux-player stream-type=x playback-id='abcdefghijklmnopqrstuvwxyz'></mux-player><div class='a wistia_async_abcde12345 b'></div><script src=//cdn.jwplayer.com/players/AbCd1234-xYz98765.js></script>";
    static WebScan s;
    web_scan(TAGS, strlen(TAGS), "https://films.test/x", &s);
    assert(s.n == 2 && s.v[0].kind == WV_HLS && s.nframes == 1 && !strcmp(s.frames[0], "https://cdn.jwplayer.com/v2/media/AbCd1234"));
    static const char JW[] = "{\"title\":\"T\",\"playlist\":[{\"sources\":[{\"file\":\"https://cdn.jwplayer.com/videos/A-1.mp4\"},{\"file\":\"https://cdn.jwplayer.com/manifests/A.m3u8\"},{\"file\":\"https://cdn.jwplayer.com/videos/A-2.mp4\"}],"
                             "\"tracks\":[{\"file\":\"https://cdn.jwplayer.com/strips/A-120.vtt\"},{\"file\":\"https://cdn.jwplayer.com/tracks/B.vtt\"}]}]}";
    memset(&s, 0, sizeof s);
    web_scan(JW, strlen(JW), "https://cdn.jwplayer.com/v2/media/A", &s);
    assert(s.n == 1 && s.v[0].kind == WV_HLS && s.nsubs == 1);
    static const char AU[] = "<audio controls><source src=/a.ogg type=audio/ogg><source src=/a.mp3 type=audio/mpeg></audio>";
    memset(&s, 0, sizeof s);
    web_scan(AU, strlen(AU), "https://films.test/x", &s);
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://films.test/a.mp3") && s.v[0].kind == WV_FILE);

    char o[512];
    assert(pt_api("https://t.org/", o, sizeof o) == 1 && !strcmp(o, "https://t.org/api/v1/videos?start=0&count=50&sort=-publishedAt&nsfw=false"));
    assert(pt_api("https://t.org/videos/browse?scope=local&sort=-trending", o, sizeof o) == 1 && strstr(o, "sort=-trending&") && strstr(o, "isLocal=true"));
    assert(pt_api("https://t.org/a/ali/video-channels", o, sizeof o) == 1 && strstr(o, "/api/v1/accounts/ali/videos?"));
    assert(pt_api("https://t.org/w/p/xY1?playlistPosition=1", o, sizeof o) == 1 && strstr(o, "/api/v1/video-playlists/xY1/videos?"));
    assert(pt_api("https://t.org/videos/embed/abc-1?api=1", o, sizeof o) == 2 && !strcmp(o, "https://t.org/api/v1/videos/abc-1"));
    assert(pt_api("https://t.org/search?search=a%20b&x=1", o, sizeof o) == 1 && strstr(o, "&search=a%20b") && !strstr(o, "x=1"));
    assert(pt_api("https://t.org/about/instance", o, sizeof o) == 0 && pt_api("https://t.org/w/", o, sizeof o) == 0);

    static const char ATOM[] = "\xEF\xBB\xBF<?xml version='1.0'?><feed xmlns='a'><title>F</title><entry><title type='html'>A &amp;lt;b&amp;gt; c</title><link rel='alternate' href='/p/1'/><published>2026-12-24T10:00:00Z</published></entry>"
        "<entry><title>V</title><link href='/p/2' /><link rel='enclosure' type='video/mp4' href='/v/2.mp4' /><summary>S</summary></entry>"
        "<entry><title>Y</title><link rel='alternate' href='https://www.youtube.com/watch?v=x'/></entry></feed>";
    static const char MED[] = "<rss><channel><title>P</title><image><url>/c.png</url><title>no</title></image><item><title>M</title><media:group><media:content url='/1080.mp4' type='video/mp4' height='1080'/>"
        "<media:content url='/720.mp4' type='video/mp4' height='720'/><media:content url='/360.mp4' type='video/mp4' height='360'/></media:group><enclosure type='application/x-bittorrent' url='/x.torrent'/></item></channel></rss>";
    static WebFeedItem f[8];
    char t[96];
    assert(web_is_feed(ATOM, strlen(ATOM)) && web_is_feed(MED, strlen(MED)) && !web_is_feed("<!doctype html><html><rss>", 26) && !web_is_feed("", 0));
    assert(web_feed(ATOM, strlen(ATOM), "https://b.test/f", f, 8, t, sizeof t) == 2 && !strcmp(t, "F"));
    assert(!f[0].kind && !strcmp(f[0].url, "https://b.test/p/1") && !strcmp(f[0].date, "2026-12-24"));
    assert(f[1].kind == WV_FILE && !strcmp(f[1].url, "https://b.test/v/2.mp4") && !strcmp(f[1].plot, "S"));
    assert(web_feed(MED, strlen(MED), "https://b.test/f", f, 8, t, sizeof t) == 1 && !strcmp(f[0].url, "https://b.test/720.mp4") && !strcmp(f[0].img, "https://b.test/c.png"));
    static const char PL[] = "{\"total\":2,\"data\":[{\"shortUUID\":\"a\",\"name\":\"\\u0130\",\"duration\":3700,\"thumbnailPath\":\"/t\"},{\"uuid\":\"b\",\"name\":\"L\",\"isLive\":true}]}";
    static WebCard c[4];
    assert(pt_is_list(PL, strlen(PL)) && pt_list(PL, strlen(PL), "https://t.org/api/v1/videos?start=0&count=2", c, 4, o, sizeof o) == 2 && !o[0] && strstr(c[0].title, "1:01:40") && strstr(c[1].title, "LIVE"));
    /* 1.2.13 */
    assert(mc_api("https://v.org/view?a=1&m=Ab_1", o, sizeof o) == 2 && !strcmp(o, "https://v.org/api/v1/media/Ab_1") && mc_api("https://v.org/view?mm=1", o, sizeof o) == 0);
    assert(mc_api("https://v.org/user/ali/playlists", o, sizeof o) == 1 && !strcmp(o, "https://v.org/api/v1/media?author=ali") && mc_api("https://v.org/about", o, sizeof o) == 0);
    jf_base("192.168.1.10:8096/web/index.html#!/home", o, sizeof o); assert(!strcmp(o, "http://192.168.1.10:8096"));
    jf_base("https://h.test/jelly/web", o, sizeof o); assert(!strcmp(o, "https://h.test/jelly"));
    static const char JI[] = "{\"Id\":\"a1\",\"Name\":\"S\",\"Type\":\"Audio\",\"MediaType\":\"Audio\",\"MediaSources\":[{\"Id\":\"a1\",\"Container\":\"flac\",\"MediaStreams\":[{\"Type\":\"Audio\",\"Codec\":\"flac\"},{\"Type\":\"Video\",\"Codec\":\"mjpeg\"}]}]}";
    static const char MI[] = "{\"count\":1,\"next\":\"http://v.org/api/v1/media?page=2\",\"results\":[{\"title\":\"T\",\"url\":\"http://v.org/view?m=1\",\"media_type\":\"video\"}]}";
    memset(&s, 0, sizeof s);
    assert(jf_item(JI, strlen(JI), "http://h", "K", &s, t, sizeof t) && strstr(s.v[0].url, "/Audio/a1/main.m3u8?") && !strcmp(t, "flac"));
    assert(mc_list(MI, strlen(MI), "https://v.org/api/v1/media", c, 4, o, sizeof o) == 1 && !strcmp(o, "https://v.org/api/v1/media?page=2") && !strcmp(c[0].url, "https://v.org/view?m=1"));
    /* 1.2.15: written in other ways */
    s = *scan("<video-js data-setup='{&quot;sources&quot;:[{&quot;src&quot;:&quot;https://c.t/a/x.m3u8?t=1&amp;b=2&quot;,&quot;x&quot;:1}]}'>", "https://site.t/p/");
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://c.t/a/x.m3u8?t=1&b=2"));
    s = *scan("<script>p('https%3A%2F%2Fc.t%2Fa%2Fx.m3u8%3Ft%3D1');share('https%3A%2F%2Fsite.t%2Fp%2F')</script>", "https://site.t/p/");
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://c.t/a/x.m3u8?t=1") && !s.nframes);
    s = *scan("<script>j(\"{\\\"url\\\":\\\"https:\\\\/\\\\/c.t\\\\/x.m3u8\\\"}\")</script>", "https://site.t/p/");
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://c.t/x.m3u8"));
    s = *scan("<iframe src='about:blank' data-src='https://p.t/e/1'></iframe><amp-video-iframe src='https://p.t/e/2'></amp-video-iframe>", "https://site.t/p/");
    assert(s.nframes == 2 && !strcmp(s.frames[0], "https://p.t/e/1") && !strcmp(s.frames[1], "https://p.t/e/2"));
    s = *scan("<script type='application/ld+json'>{\"embedUrl\" : \"https:\\/\\/p.t\\/e\\/1\"}</script>", "https://site.t/p/");
    assert(s.nframes == 1 && !strcmp(s.frames[0], "https://p.t/e/1"));
    s = *scan("<link itemprop=\"embedUrl\" href=\"https://site.t/p/\"><meta itemprop='embedURL' content='/e/3'>", "https://site.t/p/");
    assert(s.nframes == 1 && !strcmp(s.frames[0], "https://site.t/e/3"));
    s = *scan("<iframe src='https://p.t/e/1'></iframe><script>{\"embedUrl\":\"https://p.t/e/9\"}</script>", "https://site.t/p/");
    assert(s.nframes == 1);
    {
        static const char SC[] = "<link rel=modulepreload href=/m.js><script src=/a.js></script><script src=/a.js></script><script async src='https://www.googletagmanager.com/gtag/js'></script><script nomodule src=/old.js></script>"
            "<script type=module src='//www.site.t/b.mjs'></script><script async src='https://other.t/x.js'></script><script defer src='https://cdn.t/p.js?a=1&amp;b=2'></script><script type='text/template' src=/t.js></script><script src=";
        static char sc[4][IPTV_URL_MAX];
        assert(web_scripts(SC, strlen(SC), "https://site.t/p/", sc, 4) == 4 && !strcmp(sc[0], "https://site.t/m.js") && !strcmp(sc[1], "https://site.t/a.js") && !strcmp(sc[2], "https://www.site.t/b.mjs") && !strcmp(sc[3], "https://cdn.t/p.js?a=1&b=2"));
        for (size_t k = 0; k < sizeof SC; k++) { char *z = malloc(k + 1); memcpy(z, SC, k); z[k] = 0; web_scripts(z, k, "https://site.t/p/", sc, 4); free(z); }
        assert(web_scripts(SC, strlen(SC), "https://site.t/p/", sc, 1) == 1);
    }
    /* 1.2.17: a template's places and the page itself are no videos; what its scripts say */
    {
        static const char NW[] = "<script>function row(item){ return '<video src=\"'+ item.video_url +'\"></video><iframe src=\"'+ item.embed +'\"></iframe>'; }\n  $.post('/ajax/get-episode', {id: 70});</script><video src=\"\"></video>"
            "<video data-x=1 src='{{url}}'></video><script type='application/ld+json'>{\"@type\":\"VideoObject\",\"contentUrl\":\"https://site.t/a/bolum/70\"}</script>";
        static char hb[4096];
        s = *scan(NW, "https://site.t/a/bolum/70/");
        assert(s.n == 0 && s.nframes == 0);
        assert(web_hints(NW, strlen(NW), hb, sizeof hb) >= 1 && strstr(hb, "/ajax/get-episode"));
        for (size_t k = 0; k < sizeof NW; k++) { char *z = malloc(k + 1); memcpy(z, NW, k); web_hints(z, k, hb, sizeof hb); free(z); }
        assert(web_hints(NW, strlen(NW), hb, 64) == 0);
        s = *scan("<video src=\"/a/C++ 'Son' Bolum.mp4\"></video>", "https://site.t/a/");
        assert(s.n == 1);
    }
    {   /* 1.2.18: the page's own question for its video's address */
        static WebAsk q[3];
#define ASKS(h) web_asks(h, strlen(h), "https://site.t/a/b", q, 3)
        const char *A = "<script>$.post('/ajax/stream', { video_id: 134589, 't x': \"a&b\" }, function(r) { if (r.code !== 200) return; player.init({ source: r.video_url }); });</script>";
        assert(ASKS(A) == 1 && q[0].post && !strcmp(q[0].url, "https://site.t/ajax/stream") && !strcmp(q[0].body, "video_id=134589&t%20x=a%26b") && !strcmp(q[0].field, "video_url"));
        assert(ASKS("<script>var id = 7; $.get('/api/' + id + '/x', {a: id}, (d) => { videojs('v').src({src: d.data.hlsUrl}) })</script>") == 1 && !q[0].post && !strcmp(q[0].url, "https://site.t/api/7/x?a=7") && !strcmp(q[0].field, "hlsUrl"));
        assert(ASKS("<script>$.ajax({ type: 'POST', url: '/s', data: {i: 1}, success: function(z) { jwplayer('x').setup({file: z.url}) } });</script>") == 1 && q[0].post && !strcmp(q[0].body, "i=1") && !strcmp(q[0].field, "url"));
        assert(ASKS("<script>$.getJSON('/v.json').done(function(z) { jwplayer('x').setup({file: z.link}) });</script>") == 1 && !strcmp(q[0].url, "https://site.t/v.json"));
        /* not: another site, a value that is not in the page, an answer no player gets, things done for other ends, a picture */
        assert(ASKS("<script>$.post('https://other.t/s', {}, function(r) { player.src(r.video_url) })</script>") == 0);
        assert(ASKS("<script>$.post('/s', {a: key()}, function(r) { player.src(r.video_url) })</script>") == 0);
        assert(ASKS("<script>$.post('/s', {a: b}, function(r) { player.src(r.video_url) })</script>") == 0);
        assert(ASKS("<script>$.post('/like', {a: 1}, function(r) { player.pause(); alert(r.message) })</script>") == 0);
        assert(ASKS("<script>$.post('/s', {a: 1}, function(r) { player.poster({src: r.image_url}) })</script>") == 0);
        assert(ASKS("<script>$.post('/s', $('#f').serialize(), function(r) { player.src(r.video_url) })</script>") == 0);
        for (size_t k = 0; k <= strlen(A); k++) { char *z = malloc(k + 1); memcpy(z, A, k); web_asks(z, k, "https://site.t/", q, 3); free(z); }
        s = *scan("", "https://site.t/");
        const char *J = "{\"code\":200,\"video_url\":\"https:\\/\\/v.t\\/x\\/list.m3u8?st=1\\u0026e=2\"}";
        assert(web_ask_answer(&s, J, strlen(J), "https://site.t/", "video_url") && s.n == 1 && s.v[0].kind == WV_HLS && !strcmp(s.v[0].url, "https://v.t/x/list.m3u8?st=1&e=2"));
        for (size_t k = 0; k <= strlen(J); k++) { char *z = malloc(k + 1); memcpy(z, J, k); s.n = 0; web_ask_answer(&s, z, k, "https://site.t/", "video_url"); free(z); }
        s = *scan("", "https://site.t/");
        assert(!web_ask_answer(&s, "{\"code\":403,\"video_url\":null}", 29, "https://site.t/", "video_url") && s.n == 0);
        char tk[40];
        const char *C = "<meta charset=x><meta name=\"csrf-token\" content=\"abc\">";
        assert(web_csrf(C, strlen(C), tk, sizeof tk) && !strcmp(tk, "abc") && !web_csrf("<meta name=x>", 13, tk, sizeof tk));
    }
    /* 1.2.16: blanks and other letters in a quoted address: the whole one, and no second one made of its end */
    s = *scan("<script>var p={source:'https://v.t/a/31. Bolum (son)/x.m3u8?t=1'};</script>", "https://site.t/p/");
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://v.t/a/31. Bolum (son)/x.m3u8?t=1"));
    s = *scan("<script>var p={x:\"https:\\/\\/v.t\\/K\xC4\xB1 skan\\/x.mp4\"};</script>", "https://site.t/p/");
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://v.t/K\xC4\xB1 skan/x.mp4"));
    /* ... put together by a script: its end is no address, its beginning only when nothing else is found */
    s = *scan("<script>x.src('https://v.t/a/' + id + '/x.m3u8?s=1'); y=`https://v.t/${id}/y.m3u8`; f='/zz/film.mp4'</script>", "https://site.t/p/");
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://site.t/zz/film.mp4") && !s.nparts);
    s = *scan("<script>var p={file: 'https://v.t/live.m3u8?t=' + Date.now()}; q = \"https://v.t/b.mp4\";</script>", "https://site.t/p/");
    assert(s.n == 1 && !strcmp(s.v[0].url, "https://v.t/b.mp4") && s.nparts == 1);
    web_parts(&s);
    assert(s.n == 2 && !strcmp(s.v[1].url, "https://v.t/live.m3u8?t=") && s.v[1].kind == WV_HLS && !s.nparts);
    /* 1.2.14 */
    static const char NA[] = "{\"collection\":{\"version\":\"1.1\",\"href\":\"http://images-api.nasa.gov/search?q=a\",\"items\":[{\"href\":\"https://images-assets.nasa.gov/video/A b/collection.json\",\"data\":[{\"center\":\"HQ\",\"date_created\":\"2022-07-25T00:00:00Z\",\"description\":\"D\",\"media_type\":\"video\",\"nasa_id\":\"A b\",\"title\":\"Space\"}],"
        "\"links\":[{\"href\":\"https://images-assets.nasa.gov/video/A b/A b~large.jpg\",\"rel\":\"alternate\",\"render\":\"image\"},{\"href\":\"http://images-assets.nasa.gov/video/A b/A b~thumb.jpg\",\"rel\":\"preview\",\"render\":\"image\"},{\"href\":\"https://x/A b.srt\",\"rel\":\"captions\"}]},{\"data\":[{\"media_type\":\"image\",\"nasa_id\":\"q\",\"title\":\"I\"}]}],"
        "\"links\":[{\"rel\":\"prev\",\"href\":\"http://images-api.nasa.gov/search?q=a&page=1\"},{\"rel\":\"next\",\"prompt\":\"Next\",\"href\":\"http://images-api.nasa.gov/search?q=a&media_type=video&page=3\"}],\"metadata\":{\"total_hits\":336}}}";
    static const char NV[] = "{\"collection\":{\"items\":[{\"href\":\"http://images-assets.nasa.gov/video/A b/A b~orig.mp4\"},{\"href\":\"http://images-assets.nasa.gov/video/A b/A b~mobile.mp4\"},{\"href\":\"http://images-assets.nasa.gov/video/A b/A b~medium.mp4\"},{\"href\":\"http://images-assets.nasa.gov/video/A b/A b~thumb.jpg\"},{\"href\":\"http://images-assets.nasa.gov/video/A b/A b.srt\"}]}}";
    assert(oa_api("https://images.nasa.gov/", o, sizeof o) == 1 && !strcmp(o, "https://images-api.nasa.gov/search?media_type=video") && oa_api("https://images.nasa.gov/search?q=moon%20walk&page=1", o, sizeof o) == 1 && strstr(o, "&q=moon%20walk"));
    assert(oa_api("https://images.nasa.gov/details/A%20b", o, sizeof o) == 2 && !strcmp(o, "https://images-api.nasa.gov/asset/A%20b") && !oa_api("https://www.nasa.gov/", o, sizeof o) && !oa_api("https://images.nasa.gov/album/x", o, sizeof o));
    assert(oa_api("https://media.ccc.de/v/38c3-a-b", o, sizeof o) == 2 && !strcmp(o, "https://api.media.ccc.de/public/events/38c3-a-b") && oa_api("https://media.ccc.de", o, sizeof o) == 1 && !oa_api("https://media.ccc.de/v/a/related", o, sizeof o));
    assert(oa_api("https://api.media.ccc.de/public/events/search?per_page=100&page=1&q=x", o, sizeof o) == 1 && oa_api("https://api.media.ccc.de/public/events/x", o, sizeof o) == 2 && oa_search("https://media.ccc.de/", o, sizeof o) && strstr(o, "&q=%s"));
    assert(oa_list(NA, strlen(NA), "x", c, 4, o, sizeof o) == 1 && !strcmp(o, "https://images-api.nasa.gov/search?q=a&media_type=video&page=3") && !strcmp(c[0].url, "https://images.nasa.gov/details/A%20b"));
    assert(!strcmp(c[0].title, "Space \xC2\xB7 2022") && !strcmp(c[0].img, "https://images-assets.nasa.gov/video/A%20b/A%20b~thumb.jpg"));
    memset(&s, 0, sizeof s);
    assert(oa_video(NV, strlen(NV), "https://images-api.nasa.gov/asset/A%20b", &s) && s.n == 1 && !strcmp(s.v[0].url, "https://images-assets.nasa.gov/video/A%20b/A%20b~medium.mp4") && s.nsubs == 1 && strstr(s.poster, "~thumb.jpg"));
    static const char CV[] = "{\"slug\":\"a\",\"title\":\"T\",\"recordings\":[{\"mime_type\":\"video/mp4\",\"height\":1080,\"recording_url\":\"https://c/hd.mp4\"},{\"mime_type\":\"text/vtt\",\"language\":\"eng\",\"recording_url\":\"https://c/a.vtt\"}],\"events\":[{\"slug\":\"b\",\"title\":\"B\"}]}";
    memset(&s, 0, sizeof s);
    assert(oa_video(CV, strlen(CV), "https://api.media.ccc.de/public/events/a", &s) && !strcmp(s.v[0].url, "https://c/hd.mp4") && !strcmp(s.subs[0], "https://c/a.vtt#lang=eng"));
    const char *ALL[] = { ATOM, MED, PL, JW, TAGS, JI, MI, NA, NV, CV };
    for (int i = 0; i < 10; i++) for (size_t k = 0; k <= strlen(ALL[i]); k++) {   /* cut anywhere */
        char *z = malloc(k + 1);
        memcpy(z, ALL[i], k); z[k] = 0;
        web_is_feed(z, k); web_feed(z, k, "https://b.test/", f, 8, t, sizeof t); web_feed_link(z, k, "https://b.test/", o, sizeof o);
        pt_is_list(z, k); pt_list(z, k, "https://t.org/x?start=0", c, 4, o, sizeof o); pt_site(z, k);
        memset(&s, 0, sizeof s); pt_video(z, k, "https://t.org/", &s); pt_captions(z, k, "https://t.org/", &s);
        memset(&s, 0, sizeof s); web_scan(z, k, "https://b.test/", &s);
        memset(&s, 0, sizeof s); web_scan(z, k, "https://b.test/", &s);
        oa_list(z, k, "https://api.media.ccc.de/public/events/recent?per_page=1&page=1", c, 4, o, sizeof o); memset(&s, 0, sizeof s); oa_video(z, k, i % 2 ? "https://images-api.nasa.gov/asset/x" : "https://media.ccc.de/v/x", &s);
        mc_is_list(z, k); mc_list(z, k, "https://v.org/", c, 4, o, sizeof o); jf_items(z, k, "http://h", "u", "x", c, 4, o, sizeof o); jf_login(z, k, o, 64, t, 64); oc_status(z, k);
        memset(&s, 0, sizeof s); jf_item(z, k, "http://h", "K", &s, t, sizeof t); mc_video(z, k, "https://v.org/", &s);
        free(z);
    }
}

int main(void)
{
    apis();
    site_lists();
    multi();
    resolve();
    archive();
    pages();
    hls();
    printf("all websrc tests passed\n");
    return 0;
}
