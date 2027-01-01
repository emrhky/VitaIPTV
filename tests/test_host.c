/* Host-side test (PC): gcc -Wall -Isrc tests/test_host.c src/iptv.c -o test_host && ./test_host */
#include "iptv.h"
#include "urlhdr.h"
#include "lang.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

int main(void)
{
    /* BOM + CRLF + comma inside a quoted attribute + EXTGRP + plain link */
    const char *m3u =
        "\xEF\xBB\xBF#EXTM3U\r\n"
        "#EXTINF:-1 tvg-id=\"a\" tvg-name=\"Ignored\" group-title=\"News, World\",Kanal D HD\r\n"
        "http://h.example:8080/live/user/pass/1.ts\r\n"
        "#EXTGRP:Sports\r\n"
        "#EXTINF:-1,Spor Kanal\r\n"
        "http://h.example/live/2.m3u8\r\n"
        "#EXTINF:-1 tvg-name=\"Only Attr\" group-title=\"Misc\",\r\n"
        "https://h.example/3\r\n"
        "garbage line without url\r\n"
        "rtmp://h.example/live/plain\r\n";
    ChannelList l; channel_list_init(&l);
    int n = m3u_parse(m3u, strlen(m3u), &l);
    assert(n == 4 && l.count == 4);
    assert(!strcmp(l.items[0].name, "Kanal D HD"));
    assert(!strcmp(l.items[0].group, "News, World"));
    assert(!strcmp(l.items[1].name, "Spor Kanal") && !strcmp(l.items[1].group, "Sports"));
    assert(!strcmp(l.items[2].name, "Only Attr") && !strcmp(l.items[2].group, "Misc"));
    assert(!strcmp(l.items[3].name, "rtmp://h.example/live/plain"));
    channel_list_free(&l);

    /* plain list of links */
    const char *plain = "http://a/1.ts\nhttp://a/2.ts\n";
    channel_list_init(&l);
    assert(m3u_parse(plain, strlen(plain), &l) == 2);
    channel_list_free(&l);

    /* HLS detection */
    assert(m3u_is_hls("#EXTM3U\n#EXT-X-TARGETDURATION:10\n#EXTINF:10,\nseg.ts\n"));
    assert(!m3u_is_hls(m3u));

    /* Xtream URL with special characters in the password */
    Source s; memset(&s, 0, sizeof s);
    strcpy(s.url, "host.example:8080/"); strcpy(s.user, "ali"); strcpy(s.pass, "p@ss word&1");
    char url[IPTV_URL_MAX];
    assert(source_xtream_url(&s, url, sizeof url) == 0);
    assert(!strcmp(url, "http://host.example:8080/get.php?username=ali&password=p%40ss%20word%261&type=m3u_plus&output=ts"));

    /* sources.txt */
    const char *src =
        "# comment\n"
        "Liste 1 | m3u | http://h/list.m3u\n"
        "Liste 2 | m3u | http://h/auth.m3u | bob | secret\n"
        "Saglayici | xtream | http://h:80 | ali | veli\n"
        "Tek Kanal | stream | http://h/live/1.ts\n"
        "Yerel | file | ux0:data/VitaIPTV/my.m3u\n"
        "Bozuk | xtream | http://h:80\n"
        "Bilinmeyen | foo | x\n";
    Source ss[16];
    int k = sources_parse(src, ss, 16);
    assert(k == 5);
    assert(ss[0].type == SRC_M3U_URL && !ss[0].user[0]);
    assert(ss[1].type == SRC_M3U_URL && !strcmp(ss[1].user, "bob") && !strcmp(ss[1].pass, "secret"));
    assert(ss[2].type == SRC_XTREAM && !strcmp(ss[2].pass, "veli"));
    assert(ss[3].type == SRC_STREAM && ss[4].type == SRC_M3U_FILE);

    /* Xtream JSON API */
    const char *cj =
        "[{\"category_id\":\"1\",\"category_name\":\"T\\u00fcrkiye \\ud83d\\udcfa\",\"parent_id\":0},"
        " {\"category_id\":\"2\",\"category_name\":\"News\\/World\",\"parent_id\":0}]";
    XtCategory cats[8];
    int nc = xtream_parse_categories(cj, strlen(cj), cats, 8);
    assert(nc == 2);
    assert(!strcmp(cats[0].id, "1"));
    assert(!strcmp(cats[0].name, "T\xC3\xBCrkiye \xF0\x9F\x93\xBA"));
    assert(!strcmp(cats[1].name, "News/World"));

    const char *sj =
        "\xEF\xBB\xBF[{\"num\":1,\"name\":\"TR: \\u015eov \\\"HD\\\"\",\"stream_type\":\"live\",\"stream_id\":101,"
        "\"stream_icon\":\"http:\\/\\/x\\/i.png\",\"epg_channel_id\":null,\"category_id\":\"1\","
        "\"extra\":{\"a\":[1,2,{\"b\":\"}\"}]},\"tv_archive\":0},"
        "{\"name\":\"Haber\",\"stream_id\":\"202\",\"category_id\":2},"
        "{\"name\":\"No id\"},"
        "{\"name\":\"Bad/id\",\"stream_id\":\"../x\"}]";
    Source xs; memset(&xs, 0, sizeof xs);
    strcpy(xs.url, "host.example:8080/"); strcpy(xs.user, "ali"); strcpy(xs.pass, "p@ss");
    ChannelList xl; channel_list_init(&xl);
    int nx = xtream_parse_live(sj, strlen(sj), &xs, cats, nc, &xl);
    assert(nx == 2 && xl.count == 2);
    assert(!strcmp(xl.items[0].name, "TR: \xC5\x9Eov \"HD\""));
    assert(!strcmp(xl.items[0].group, "T\xC3\xBCrkiye \xF0\x9F\x93\xBA"));
    assert(!strcmp(xl.items[0].url, "http://host.example:8080/live/ali/p%40ss/101.ts"));
    assert(!strcmp(xl.items[1].group, "News/World"));   /* numeric category_id matched too */
    assert(!strcmp(xl.items[1].url, "http://host.example:8080/live/ali/p%40ss/202.ts"));
    channel_list_free(&xl);

    /* films, series and episodes */
    const char *vj = "[{\"num\":1,\"name\":\"Film A (2020)\",\"stream_type\":\"movie\",\"stream_id\":5001,\"rating\":\"7.1\","
                     "\"category_id\":\"1\",\"container_extension\":\"mkv\",\"direct_source\":\"\"},"
                     "{\"name\":\"Film B\",\"stream_id\":\"5002\",\"category_id\":\"2\"},"
                     "{\"name\":\"Bad ext\",\"stream_id\":\"5003\",\"container_extension\":\"m/kv\"}]";
    assert(xtream_parse_vod(vj, strlen(vj), &xs, cats, nc, &xl) == 3);
    assert(!strcmp(xl.items[0].url, "http://host.example:8080/movie/ali/p%40ss/5001.mkv") && xl.items[0].kind == CH_FILM);
    assert(!strcmp(xl.items[1].url, "http://host.example:8080/movie/ali/p%40ss/5002.mp4"));   /* no extension: mp4 */
    assert(!strcmp(xl.items[2].url, "http://host.example:8080/movie/ali/p%40ss/5003.mp4"));
    channel_list_free(&xl);
    channel_list_init(&xl);
    {   /* 1.4.1: the small copy for searching again finds the same, with the same details (no plot / cast) */
        const char *big = "[{\"num\":1,\"name\":\"Film \\\"A\\\" \\\\ (2020)\",\"stream_id\":5001,\"rating\":\"7.1\",\"category_id\":\"1\","
                          "\"container_extension\":\"mkv\",\"stream_icon\":\"http://img.example/a.jpg\",\"plot\":\"Uzun bir konu...\","
                          "\"cast\":\"A, B\",\"genre\":\"Dram\",\"releasedate\":\"2020-05-01\",\"is_adult\":\"0\",\"backdrop_path\":[\"x\",\"y\"]},"
                          "{\"name\":\"Film B\",\"stream_id\":\"5002\",\"category_id\":\"2\"},{\"name\":\"no id\"},"
                          "{\"name\":\"Film C\",\"stream_id\":\"5003\",\"is_adult\":\"1\",\"container_extension\":\"avi\"}]";
        char *small = NULL;
        size_t sn = xtream_compact(big, strlen(big), 0, &small);
        assert(sn > 0 && small && sn < strlen(big));
        ChannelList a1, a2;
        channel_list_init(&a1); channel_list_init(&a2);
        int n1 = xtream_parse_vod_match(big, strlen(big), &xs, cats, nc, &a1, 0, "film", 500);
        int n2 = xtream_parse_vod_match(small, sn, &xs, cats, nc, &a2, 0, "film", 500);
        assert(n1 == 3 && n2 == 3);
        for (int i = 0; i < 3; i++) {
            assert(!strcmp(a1.items[i].name, a2.items[i].name) && !strcmp(a1.items[i].url, a2.items[i].url) &&
                   !strcmp(a1.items[i].group, a2.items[i].group) && a1.items[i].adult == a2.items[i].adult);
            const char tags[] = { CX_RATING, CX_YEAR, CX_GENRE };   /* (1.5.1: films' pictures left out) */
            assert(!channel_extra(&a2, &a2.items[i], CX_POSTER));
            for (int t = 0; t < 3; t++) {
                const char *x = channel_extra(&a1, &a1.items[i], tags[t]), *y = channel_extra(&a2, &a2.items[i], tags[t]);
                assert((!x && !y) || (x && y && !strcmp(x, y)));
            }
        }
        assert(!strcmp(a2.items[0].name, "Film \"A\" \\ (2020)") && a2.items[2].adult);
        assert(!channel_extra(&a2, &a2.items[0], CX_PLOT));      /* (left out: the details screen reads it) */
        channel_list_free(&a1); channel_list_free(&a2);
        free(small);
        const char *sj = "[{\"name\":\"Dizi X\",\"series_id\":77,\"cover\":\"http://c/x.jpg\",\"category_id\":\"1\",\"plot\":\"p\"}]";
        sn = xtream_compact(sj, strlen(sj), 1, &small);
        channel_list_init(&a2);
        assert(sn && xtream_parse_vod_match(small, sn, &xs, cats, nc, &a2, 1, "dizi", 500) == 1 && !strcmp(a2.items[0].url, "77") &&
               a2.items[0].kind == CH_SERIES && !strcmp(channel_extra(&a2, &a2.items[0], CX_POSTER), "http://c/x.jpg"));
        channel_list_free(&a2);
        free(small);
        assert(xtream_compact("[]", 2, 0, &small) == 0 && !small);
    }
    const char *srj = "[{\"num\":1,\"name\":\"Dizi\",\"series_id\":77,\"cover\":\"x\",\"category_id\":\"1\"},{\"name\":\"no id\"}]";
    assert(xtream_parse_series(srj, strlen(srj), &xs, cats, nc, &xl) == 1);
    assert(xl.items[0].kind == CH_SERIES && !strcmp(xl.items[0].url, "77") && !strcmp(xl.items[0].name, "Dizi"));
    channel_list_free(&xl);
    channel_list_init(&xl);
    const char *ej = "{\"seasons\":[{\"episode_count\":2,\"season_number\":1}],\"info\":{\"name\":\"Dizi\"},"
                     "\"episodes\":{\"1\":[{\"id\":\"9001\",\"episode_num\":1,\"title\":\"Dizi - S01E01 - Pilot\","
                     "\"container_extension\":\"mp4\",\"info\":{\"duration\":\"00:45:00\",\"name\":\"x\"},\"season\":1},"
                     "{\"id\":\"9002\",\"episode_num\":\"2\",\"title\":\"\",\"container_extension\":\"mkv\",\"season\":1}],"
                     "\"2\":[{\"id\":9003,\"episode_num\":1,\"title\":\"Yeni sezon\",\"season\":2}]}}";
    assert(xtream_parse_episodes(ej, strlen(ej), &xs, &xl) == 3);
    assert(!strcmp(xl.items[0].name, "Dizi - S01E01 - Pilot") && !strcmp(xl.items[0].group, "Season 1"));
    assert(!strcmp(xl.items[0].url, "http://host.example:8080/series/ali/p%40ss/9001.mp4") && xl.items[0].kind == CH_FILM);
    assert(!strcmp(xl.items[1].name, "S01E02") && xl.items[1].episode == 2);
    assert(!strcmp(xl.items[2].group, "Season 2") && !strcmp(xl.items[2].url, "http://host.example:8080/series/ali/p%40ss/9003.mkv"));
    channel_list_free(&xl);
    channel_list_init(&xl);
    const char *ej2 = "{\"episodes\":[[{\"id\":\"1\",\"episode_num\":1,\"title\":\"a\",\"season\":1}],[{\"id\":\"2\",\"episode_num\":1,\"season\":2}]]}";
    assert(xtream_parse_episodes(ej2, strlen(ej2), &xs, &xl) == 2);
    assert(xtream_parse_episodes("{\"episodes\":[", 13, &xs, &xl) == 0 && xl.count == 2);   /* cut off: no crash */
    channel_list_free(&xl);
    channel_list_init(&xl);

    char api[IPTV_URL_MAX];
    assert(xtream_api_url(&xs, "get_live_streams", api, sizeof api) == 0);
    assert(!strcmp(api, "http://host.example:8080/player_api.php?username=ali&password=p%40ss&action=get_live_streams"));

    /* garbage / error replies must not crash and yield nothing */
    const char *e1 = "{\"user_info\":{\"auth\":0}}";
    assert(xtream_parse_categories(e1, strlen(e1), cats, 8) == 0);
    const char *e2 = "[{\"category_id\":\"1\",\"cat";
    assert(xtream_parse_categories(e2, strlen(e2), cats, 8) == 0);
    channel_list_init(&xl);
    assert(xtream_parse_live("[]", 2, &xs, cats, nc, &xl) == 0);
    assert(xtream_parse_live("", 0, &xs, cats, nc, &xl) == 0);
    channel_list_free(&xl);
    {   /* 1.2.4y: a stray '}' or ']' in an answer: no endless loop (it froze the whole app), the rest still read */
        const char *h1 = "[{\"category_id\":\"1\",\"category_name\":\"A\"}},{\"category_id\":\"2\",\"category_name\":\"B\"}]";
        assert(xtream_parse_categories(h1, strlen(h1), cats, 8) == 2);
        const char *h2 = "[{\"category_id\":\"1\"},}]";
        assert(xtream_parse_categories(h2, strlen(h2), cats, 8) == 1);
        const char *h3 = "{\"episodes\":{\"1\":[{\"id\":\"1\",\"episode_num\":1,\"season\":1}},{\"id\":\"2\",\"episode_num\":2,\"season\":1}]}}";
        channel_list_init(&xl);
        assert(xtream_parse_episodes(h3, strlen(h3), &xs, &xl) == 2);
        channel_list_free(&xl);
        char deep[4096] = "{\"episodes\":";                /* "[[[[...": not deeper than 4 levels (the stack) */
        for (int i = 0; i < 3000; i++) strcat(deep, "[");
        channel_list_init(&xl);
        assert(xtream_parse_episodes(deep, strlen(deep), &xs, &xl) == 0);
        channel_list_free(&xl);
        nc = xtream_parse_categories(cj, strlen(cj), cats, 8);   /* (as before for what follows) */
    }

    /* search: Turkish letters and case are folded */
    char f[128];
    iptv_fold("ÇOCUK Kanalı İZMİR ışık Şov ĞÜÖ é", f, sizeof f);
    assert(!strcmp(f, "cocuk kanali izmir isik sov guo e"));
    assert(iptv_match("TRT Çocuk HD", "cocuk"));
    assert(iptv_match("TRT Çocuk HD", "trt cocuk"));        /* every word must appear */
    assert(iptv_match("TRT Çocuk HD", "hd trt"));            /* in any order */
    assert(!iptv_match("TRT Çocuk HD", "trt haber"));
    assert(iptv_match("anything", ""));
    assert(iptv_match("Kanal D", "kanal d"));
    iptv_fold("İSTANBUL", f, sizeof f); assert(!strcmp(f, "istanbul"));
    char tiny[6]; iptv_fold("ÇÇÇÇÇÇÇÇ", tiny, sizeof tiny); assert(strlen(tiny) < sizeof tiny);

    /* UTF-8 <-> UTF-16 round trip, including a character outside the BMP */
    uint16_t w[64]; char back[128];
    const char *s8 = "Ağ Şıkça \xF0\x9F\x93\xBA";
    int nw = utf8_to_utf16(s8, w, 64);
    assert(nw == 11 && w[0] == 'A' && w[1] == 0x011F && w[9] == 0xD83D && w[10] == 0xDCFA);
    utf16_to_utf8(w, back, sizeof back);
    assert(!strcmp(back, s8));
    uint16_t sm[4]; assert(utf8_to_utf16("abcdef", sm, 4) == 3 && sm[3] == 0);
    char sb[4]; utf16_to_utf8(w, sb, sizeof sb); assert(strlen(sb) < 4);

    /* saving sources: round trip through sources_parse, auto entries skipped */
    Source sv[4]; memset(sv, 0, sizeof sv);
    strcpy(sv[0].name, "Ev Xtream"); sv[0].type = SRC_XTREAM; strcpy(sv[0].url, "http://h:8080"); strcpy(sv[0].user, "ali"); strcpy(sv[0].pass, "p@ss w");
    strcpy(sv[1].name, "Liste"); sv[1].type = SRC_M3U_URL; strcpy(sv[1].url, "http://h/l.m3u");
    strcpy(sv[2].name, "[Local] x.ts"); sv[2].type = SRC_STREAM; strcpy(sv[2].url, "ux0:data/VitaIPTV/x.ts"); sv[2].auto_added = 1;
    strcpy(sv[3].name, "Kilitli"); sv[3].type = SRC_M3U_URL; strcpy(sv[3].url, "http://h/k.m3u"); strcpy(sv[3].user, "u"); strcpy(sv[3].pass, "v");
    char txt[2048];
    assert(sources_format(sv, 4, txt, sizeof txt) > 0);
    assert(!strstr(txt, "[Local]"));
    Source back2[8];
    int nb = sources_parse(txt, back2, 8);
    assert(nb == 3);
    assert(back2[0].type == SRC_XTREAM && !strcmp(back2[0].pass, "p@ss w") && !strcmp(back2[0].name, "Ev Xtream"));
    assert(back2[1].type == SRC_M3U_URL && !back2[1].user[0]);
    assert(back2[2].type == SRC_M3U_URL && !strcmp(back2[2].user, "u") && !strcmp(back2[2].pass, "v"));
    char small[40]; assert(sources_format(sv, 4, small, sizeof small) == -1);
    char fld[64] = "  a|b\nc  "; source_clean_field(fld); assert(!strcmp(fld, "a b c"));

    /* settings and the transcoding-server address */
    {   /* Xtream account answer */
        XtAccount a;
        const char *ok = "{\"user_info\":{\"username\":\"u\",\"auth\":1,\"status\":\"Active\",\"exp_date\":\"1767225600\",\"active_cons\":\"1\",\"max_connections\":\"1\"},\"server_info\":{\"url\":\"x\"}}";
        assert(xtream_parse_account(ok, strlen(ok), &a) == 0 && a.auth && !strcmp(a.status, "Active") && a.exp == 1767225600L && a.active == 1 && a.max == 1);
        const char *bad = "{\"user_info\":{\"auth\":0}}";
        assert(xtream_parse_account(bad, strlen(bad), &a) == 0 && a.found && !a.auth);
        const char *exp = "{\"user_info\": {\"auth\": 1, \"status\": \"Expired\", \"exp_date\": null, \"active_cons\": 0, \"max_connections\": 2}}";
        assert(xtream_parse_account(exp, strlen(exp), &a) == 0 && a.auth && !strcmp(a.status, "Expired") && a.exp == 0 && a.max == 2);
        assert(xtream_parse_account("<html>", 6, &a) == -1);
        Source xs; memset(&xs, 0, sizeof xs); snprintf(xs.url, sizeof xs.url, "http://h:8080"); snprintf(xs.user, sizeof xs.user, "a b"); snprintf(xs.pass, sizeof xs.pass, "p&q");
        char xu[256]; assert(xtream_api_url(&xs, NULL, xu, sizeof xu) == 0 && !strcmp(xu, "http://h:8080/player_api.php?username=a%20b&password=p%26q"));
    }
    Settings st; settings_parse("# x\nproxy = 192.168.1.20:8090/ \nauto_proxy=0\n", &st);
    assert(!strcmp(st.proxy, "192.168.1.20:8090/") && st.auto_proxy == 0);
    char pu[1024];
    assert(proxy_url(&st, "http://iptv.example/live/u/p@/1.ts?x=1&y=2", pu, sizeof pu) == 0);
    assert(!strcmp(pu, "http://192.168.1.20:8090/play?url=http%3A%2F%2Fiptv.example%2Flive%2Fu%2Fp%40%2F1.ts%3Fx%3D1%26y%3D2"));
    Settings none; settings_defaults(&none); assert(none.auto_proxy == 1 && proxy_url(&none, "http://a", pu, sizeof pu) == -1);
    char sf[256]; assert(settings_format(&st, sf, sizeof sf) > 0);
    Settings st2; settings_parse(sf, &st2); assert(!strcmp(st2.proxy, st.proxy) && st2.auto_proxy == st.auto_proxy);
    {   /* 1.2.1: the sound delay; 1.2.2: speakers / headphones / Bluetooth, 0..1000 ms in steps of 50 (below 0: 0) */
        Settings a, b; char t[4096];
        settings_defaults(&a); a.adelay_sp = 150; a.adelay_hp = 250; a.adelay_bt = 300; a.snd_level = 2;
        assert(settings_format(&a, t, sizeof t) > 0);
        settings_parse(t, &b); assert(b.adelay_sp == 150 && b.adelay_hp == 250 && b.adelay_bt == 300 && b.snd_level == 2);
        assert(b.log_all == 0 && !strstr(t, "log="));               /* 1.2.4n: errors only by default, not written */
        a.log_all = 1; assert(settings_format(&a, t, sizeof t) > 0 && strstr(t, "log=1\n"));
        settings_parse(t, &b); assert(b.log_all == 1);
        settings_parse("adelay_hp=99999\nadelay_sp=-150\n", &b); assert(b.adelay_hp == 1000 && b.adelay_sp == 0);
        settings_parse("adelay_bt=233\nsnd_level=1\n", &b); assert(b.adelay_bt == 200 && b.adelay_sp == 0 && b.snd_level == 1);
    }

    /* pasted Xtream list links are split into server / user / password */
    char xh[256], xu[96], xp[96];
    assert(xtream_from_url("http://tv.example.com:8080/get.php?username=ali%40x&password=p+w%26&type=m3u_plus&output=ts", xh, sizeof xh, xu, sizeof xu, xp, sizeof xp));
    assert(!strcmp(xh, "http://tv.example.com:8080") && !strcmp(xu, "ali@x") && !strcmp(xp, "p w&"));
    assert(xtream_from_url("http://h/player_api.php?password=b&username=a", xh, sizeof xh, xu, sizeof xu, xp, sizeof xp) && !strcmp(xu, "a") && !strcmp(xp, "b"));
    assert(!xtream_from_url("http://h/list.m3u", xh, sizeof xh, xu, sizeof xu, xp, sizeof xp));
    assert(!xtream_from_url("http://h/get.php?type=m3u", xh, sizeof xh, xu, sizeof xu, xp, sizeof xp));

    /* language */
    lang_set(LANG_EN);
    assert(!strcmp(T("Back"), "Back") && !strcmp(T_msg("Server answered HTTP 407"), "Server answered HTTP 407"));
    lang_set(LANG_TR);
    assert(!strcmp(T("Back"), "Geri") && !strcmp(T("Something unknown"), "Something unknown"));
    assert(!strcmp(T_msg("Server answered HTTP 407"), "Sunucu HTTP 407 yanıtı verdi"));
    /* 0.5.0: a message with a number in it that stayed English */
    assert(!strcmp(T_msg("The Vita decoder gives no picture for this stream (37 errors). The transcoding server can play it"),
                   "Vita çözücüsü bu yayından görüntü vermiyor (37 hata). Dönüştürme sunucusuyla izlenebilir"));
    assert(!strcmp(T("Favorites"), "Favoriler") && !strcmp(T("Added to favorites"), "Favorilere eklendi"));
    assert(!strcmp(T_msg("3840x2160 is above the Vita decoder limit (1080p)"), "3840x2160, Vita çözücüsünün sınırının (1080p) üstünde"));
    assert(!strcmp(T_msg("1920x1080 is above 720p"), "1920x1080, 720p üstünde"));
    assert(!strcmp(T_msg("1080p decoder could not start (0x80620003), see log.txt"), "1080p çözücü başlatılamadı (0x80620003), log.txt'ye bakın"));
    assert(!strcmp(T_msg("Account in use: 1 of 1 connections (channels may not open)"), "Hesap kullanımda: 1 / 1 bağlantı (kanallar açılmayabilir)"));
    assert(!strcmp(T_msg("Account Expired"), "Hesap durumu: Süresi dolmuş"));   /* (1.2.4y: the state too) */
    assert(!strcmp(T_msg("Connection failed (Could not connect to the server (no answer))"), "Bağlantı kurulamadı (Sunucuya bağlanılamadı (yanıt yok))"));
    assert(!strcmp(T_msg("Failed: %s"), "Başarısız: %s"));
    assert(!strcmp(T_msg("Connection failed (0x80431068)"), "Bağlantı kurulamadı (0x80431068)"));
    assert(!strcmp(T_msg("Audio mpeg_audio: not supported"), "Ses mpeg_audio: desteklenmiyor"));
    assert(!strcmp(T_msg("Failed: Out of memory"), "Başarısız: Bellek yetersiz"));       /* the inner text is translated too */
    assert(!strcmp(T_msg("HEVC (H.265) video: the Vita cannot decode it"), "HEVC (H.265) görüntü: Vita bunu çözemiyor"));
    assert(!strcmp(T_msg("H.264 8-bit, colour 4:4:4 (the Vita decodes 8-bit 4:2:0 only)"), "H.264 8-bit, renk 4:4:4 (Vita yalnız 8-bit 4:2:0 çözer)"));
    assert(!strcmp(T_msg("Server answered HTTP"), "Server answered HTTP"));             /* no number: left alone */
    char fmt_out[64]; snprintf(fmt_out, sizeof fmt_out, T("%d channels"), 16); assert(!strcmp(fmt_out, "16 kanal"));
    lang_set(LANG_EN);

    /* settings keep the language */
    Settings sl; settings_parse("lang=2\n", &sl); assert(sl.lang == 2);
    {   /* 0.4.5: "use automatically" has three choices; plain_letters stays when set */
        Settings sa; settings_parse("auto_proxy=2\nplain_letters=1\n", &sa); assert(sa.auto_proxy == 2 && sa.plain_letters == 1);
        char saf[512]; assert(settings_format(&sa, saf, sizeof saf) > 0);
        Settings sb; settings_parse(saf, &sb); assert(sb.auto_proxy == 2 && sb.plain_letters == 1);
        settings_parse("auto_proxy=7\n", &sb); assert(sb.auto_proxy == 1 && sb.plain_letters == 0);
        Settings sc; settings_defaults(&sc); settings_format(&sc, saf, sizeof saf); assert(!strstr(saf, "plain_letters"));
    }
    {   /* 0.8.1: subtitle looks and the theme: kept, checked, written only when changed */
        Settings sd; settings_defaults(&sd);
        assert(sd.sub_size == 1 && sd.sub_color == 0 && sd.theme == 0);
        char sdf[512]; settings_format(&sd, sdf, sizeof sdf); assert(!strstr(sdf, "sub_") && !strstr(sdf, "theme"));
        settings_parse("sub_size=3\nsub_color=2\nsub_pos=1\nsub_bg=2\ntheme=3\npin=1234\n", &sd);
        assert(sd.sub_size == 3 && sd.sub_color == 2 && sd.sub_pos == 1 && sd.sub_bg == 2 && sd.theme == 3 && !strcmp(sd.pin, "1234"));
        assert(settings_format(&sd, sdf, sizeof sdf) > 0);
        Settings se; settings_parse(sdf, &se);
        assert(se.sub_size == 3 && se.sub_color == 2 && se.sub_pos == 1 && se.sub_bg == 2 && se.theme == 3 && !strcmp(se.pin, "1234"));
        settings_parse("sub_size=9\nsub_color=-1\nsub_pos=x\nsub_bg=3\ntheme=6\n", &se);   /* 1.4: 6 colours (0..5) */
        assert(se.sub_size == 1 && se.sub_color == 0 && se.sub_pos == 0 && se.sub_bg == 0 && se.theme == 0);
        /* 1.4: the background: kept, checked, written only when changed */
        Settings sg; settings_defaults(&sg); assert(sg.bg == 0);
        settings_format(&sg, sdf, sizeof sdf); assert(!strstr(sdf, "background"));
        settings_parse("theme=5\nbackground=1\n", &sg); assert(sg.theme == 5 && sg.bg == 1);
        settings_format(&sg, sdf, sizeof sdf); settings_parse(sdf, &se); assert(se.theme == 5 && se.bg == 1);
        settings_parse("background=4\n", &se); assert(se.bg == 0);
        char tiny[40]; assert(settings_format(&sd, tiny, sizeof tiny) == -1);
    }
    {   /* 1.1: sound settings: off by default and not written then; kept; out of range -> off */
        Settings sd; settings_defaults(&sd);
        assert(sd.snd_boost == 0 && sd.snd_speaker == 0 && sd.snd_dialog == 0);
        char sdf[512]; settings_format(&sd, sdf, sizeof sdf); assert(!strstr(sdf, "snd_"));
        settings_parse("snd_boost=2\nsnd_speaker=1\nsnd_dialog=1\nsub_size=3\ntheme=2\n", &sd);
        assert(sd.snd_boost == 2 && sd.snd_speaker == 1 && sd.snd_dialog == 1 && sd.sub_size == 3 && sd.theme == 2);
        assert(settings_format(&sd, sdf, sizeof sdf) > 0);
        Settings se; settings_parse(sdf, &se);
        assert(se.snd_boost == 2 && se.snd_speaker == 1 && se.snd_dialog == 1 && se.sub_size == 3 && se.theme == 2);
        settings_parse("snd_boost=7\nsnd_speaker=2\nsnd_dialog=-1\n", &se);
        assert(se.snd_boost == 0 && se.snd_speaker == 0 && se.snd_dialog == 0);
        {   /* 1.3: the sound field: auto (3) by default, kept (0, 1, 2), out of range -> auto */
            Settings sf; settings_defaults(&sf);
            assert(sf.snd_field == 3);
            char f0[512]; assert(settings_format(&sf, f0, sizeof f0) > 0 && !strstr(f0, "snd_field"));
            sf.snd_field = 0; assert(settings_format(&sf, f0, sizeof f0) > 0 && strstr(f0, "snd_field=0"));
            settings_parse("snd_field=2\nsnd_level=1\n", &sf);
            char ff[512]; assert(settings_format(&sf, ff, sizeof ff) > 0 && strstr(ff, "snd_field=2"));
            Settings sg; settings_parse(ff, &sg); assert(sg.snd_field == 2 && sg.snd_level == 1);
            settings_parse("snd_field=9\n", &sg); assert(sg.snd_field == 3);
        }
        {   /* 1.2.3: the next episodes downloaded (0-2), the touch screen (0/1): written only when on */
            Settings sa; settings_defaults(&sa);
            char fa[512]; assert(settings_format(&sa, fa, sizeof fa) > 0 && !strstr(fa, "auto_dl") && !strstr(fa, "touch"));
            sa.auto_dl = 2; sa.touch = 1; sa.web_js = 1;   /* (1.2.7: web_js) */
            assert(settings_format(&sa, fa, sizeof fa) > 0 && strstr(fa, "auto_dl=2") && strstr(fa, "touch=1") && strstr(fa, "web_js=1"));
            sa.hevc = 1; assert(settings_format(&sa, fa, sizeof fa) > 0 && strstr(fa, "hevc=1"));
            sa.all_folders = 1; assert(settings_format(&sa, fa, sizeof fa) > 0 && strstr(fa, "all_folders=1"));   /* 1.2.17 */   /* 1.2.16 */
            Settings sb; settings_parse(fa, &sb); assert(sb.auto_dl == 2 && sb.touch == 1 && sb.web_js == 1 && sb.hevc == 1 && sb.all_folders == 1);
            settings_parse("auto_dl=7\ntouch=5\nweb_js=3\n", &sb); assert(sb.auto_dl == 0 && sb.touch == 0 && sb.web_js == 0);
        }
        /* 1.1: the server turned off keeps its address; proxy_url refuses it */
        Settings so; settings_defaults(&so);
        snprintf(so.proxy, sizeof so.proxy, "http://192.168.1.20:8090");
        so.proxy_off = 1;
        char sof[512], pu[600];
        settings_format(&so, sof, sizeof sof); assert(strstr(sof, "proxy_off=1") && strstr(sof, "192.168.1.20"));
        Settings so2; settings_parse(sof, &so2); assert(so2.proxy_off == 1 && !strcmp(so2.proxy, so.proxy));
        assert(proxy_url(&so2, "http://x/1.ts", pu, sizeof pu) != 0);
        so2.proxy_off = 0; assert(proxy_url(&so2, "http://x/1.ts", pu, sizeof pu) == 0);
        settings_format(&so2, sof, sizeof sof); assert(!strstr(sof, "proxy_off"));
        /* (the 1.1 test's "fast_open=0" is read without harm: the fast list opening is always on) */
        Settings sg; settings_parse("fast_open=0\ntheme=1\n", &sg); assert(sg.theme == 1);
        settings_format(&sg, sdf, sizeof sdf); assert(!strstr(sdf, "fast_open"));
    }
    char slf[256]; settings_format(&sl, slf, sizeof slf); Settings sl2; settings_parse(slf, &sl2); assert(sl2.lang == 2);

    /* adult filter */
    {
        const char *js = "[{\"name\":\"Film 1\",\"stream_id\":1,\"category_id\":\"1\",\"is_adult\":\"0\"},"
                         "{\"name\":\"Night TV\",\"stream_id\":2,\"category_id\":\"1\",\"is_adult\":\"1\"},"
                         "{\"name\":\"Hot\",\"stream_id\":3,\"category_id\":\"2\",\"is_adult\":0}]";
        XtCategory cats[2] = { { "1", "Filmler" }, { "2", "XXX Kanallar" } };
        Source xs; memset(&xs, 0, sizeof xs); strcpy(xs.url, "http://h:80"); strcpy(xs.user, "u"); strcpy(xs.pass, "p");
        ChannelList al; channel_list_init(&al);
        assert(xtream_parse_live(js, strlen(js), &xs, cats, 2, &al) == 3);
        assert(!al.items[0].adult && al.items[1].adult && !al.items[2].adult);
        assert(!iptv_is_adult(&al.items[0]) && iptv_is_adult(&al.items[1]) && iptv_is_adult(&al.items[2]));
        assert(iptv_remove_adult(&al) == 2 && al.count == 1 && !strcmp(al.items[0].name, "Film 1"));
        channel_list_free(&al);
        Channel ch; memset(&ch, 0, sizeof ch);
        const char *yes[] = { "FOR ADULTS", "18+ Kanallar", "YETİŞKİN", "Erotik", "Brazzers TV", "Sexy Hot", "XXX" };
        const char *no[]  = { "Adult Swim", "Sussex News", "Essex Radio", "Spor", "TRT 1", "Sexta (PT)", "Box Office" };
        for (unsigned k = 0; k < sizeof yes / sizeof yes[0]; k++) { snprintf(ch.group, sizeof ch.group, "%s", yes[k]); assert(iptv_is_adult(&ch)); }
        ch.group[0] = 0;
        for (unsigned k = 0; k < sizeof no / sizeof no[0]; k++) { snprintf(ch.name, sizeof ch.name, "%s", no[k]); assert(!iptv_is_adult(&ch)); }
        Settings sa; settings_parse("hide_adult=1\n", &sa); assert(sa.hide_adult == 1);
        {   /* 0.4.0: 4K filter (the 1080p one is gone: its old setting does not turn this on) */
            Channel hc; memset(&hc, 0, sizeof hc);
            const char *yes[] = { "Movie UHD", "Sports 4K", "Doga 2160p", "TRT 4K HDR", "Demo 8K", "Kanal Ultra HD", "Spor [UHD]" };
            const char *no[] = { "TRT 1 FHD", "Sinema 1080p", "TRT 1 HD", "Discovery", "4Kids", "Kanal 2160 Plus" };
            for (unsigned k = 0; k < sizeof yes / sizeof yes[0]; k++) { snprintf(hc.name, sizeof hc.name, "%s", yes[k]); assert(iptv_is_4k(&hc)); }
            for (unsigned k = 0; k < sizeof no / sizeof no[0]; k++) { snprintf(hc.name, sizeof hc.name, "%s", no[k]); assert(!iptv_is_4k(&hc)); }
            Settings sh; settings_parse("hide_1080p=1\n", &sh); assert(sh.hide_4k == 0 && sh.res_pref == 0);
            settings_parse("hide_4k=1\n", &sh); assert(sh.hide_4k == 1);
            {
                char ob[512]; Settings so; memset(&so, 0, sizeof so); so.hide_4k = 1;
                assert(settings_format(&so, ob, sizeof ob) > 0 && strstr(ob, "hide_4k=1\n") && !strstr(ob, "1080p"));
            }
            {   /* 0.3.0: preferred picture size */
                Settings sr; settings_parse("resolution=540\n", &sr); assert(sr.res_pref == 540);
                char srf[256]; settings_format(&sr, srf, sizeof srf); Settings sr2; settings_parse(srf, &sr2); assert(sr2.res_pref == 540);
                settings_parse("resolution=-1\n", &sr); assert(sr.res_pref == -1);
                settings_parse("resolution=999\n", &sr); assert(sr.res_pref == 0);
            }
            char shf[256]; settings_format(&sh, shf, sizeof shf); Settings sj; settings_parse(shf, &sj); assert(sj.hide_4k == 1);
            Settings sx; settings_parse("hd_1080p=1\nhide_adult=1\n", &sx); assert(sx.hide_adult == 1);   /* an old line is ignored */
            char sxf[256]; settings_format(&sx, sxf, sizeof sxf); assert(!strstr(sxf, "hd_1080p"));
        }
        char saf[256]; settings_format(&sa, saf, sizeof saf); Settings sb; settings_parse(saf, &sb); assert(sb.hide_adult == 1);
    }

    {   /* resume positions */
        static ResumeEntry re[3];
        int n = 0;
        n = resume_update(re, n, 3, "http://h/movie/u/p/1.mkv", 600000, 5400000);
        n = resume_update(re, n, 3, "http://h/movie/u/p/2.mp4", 10000, 5400000);      /* too early: not kept */
        assert(n == 1);
        n = resume_update(re, n, 3, "http://h/movie/u/p/2.mp4", 120000, 0);
        n = resume_update(re, n, 3, "http://h/movie/u/p/3.mp4", 99000, 100000);      /* at the end: not kept */
        assert(n == 2 && !strcmp(re[0].url, "http://h/movie/u/p/2.mp4"));
        n = resume_update(re, n, 3, "http://h/movie/u/p/1.mkv", 700000, 5400000);     /* moves to the front */
        assert(n == 2 && re[0].pos_ms == 700000 && resume_find(re, n, "http://h/movie/u/p/2.mp4") == 1);
        n = resume_update(re, n, 3, "a", 40000, 0);
        n = resume_update(re, n, 3, "b", 40000, 0);                                   /* full: the oldest goes */
        assert(n == 3 && !strcmp(re[0].url, "b") && resume_find(re, n, "http://h/movie/u/p/2.mp4") < 0);
        char buf[4096];
        assert(resume_format(re, n, buf, sizeof buf) > 0);
        static ResumeEntry back[3];
        assert(resume_parse(buf, back, 3) == 3 && back[2].pos_ms == 700000 && !strcmp(back[2].url, "http://h/movie/u/p/1.mkv"));
        assert(resume_parse("junk\n12 x\n\n", back, 3) == 0);
        n = resume_update(re, n, 3, "b", 0, 0);                                       /* finished: removed */
        assert(n == 2 && resume_find(re, n, "b") < 0);
    }
    assert(iptv_is_film_url("https://example.org/films/Sintel.2010.720p.mkv"));
    assert(iptv_is_film_url("http://h:8080/movie/u/p/123.mp4") && iptv_is_film_url("http://h/series/u/p/9.ts"));
    assert(iptv_is_film_url("ux0:video/vcd/AVSEQ01.DAT") && iptv_is_film_url("http://h/a/film.mpg"));   /* 1.2.4l */
    assert(!iptv_is_film_url("http://h/a/data.dat"));                       /* (a .dat link: not taken for a film) */
    assert(iptv_is_film_url("http://h/a.MOV?token=1") && !iptv_is_film_url("http://h/live/u/p/1.ts"));
    assert(!iptv_is_film_url("http://h/index.m3u8"));
    /* 1.3: video files on the memory card are films (the VOD reader reads files too) */
    assert(iptv_is_film_url("ux0:data/VitaIPTV/a.mkv") && iptv_is_film_url("ux0:data/VitaIPTV/b.TS") && iptv_is_film_url("uma0:x/c.mp4"));
    assert(!iptv_is_film_url("ux0:data/VitaIPTV/list.m3u") && iptv_is_local_path("ux0:a") && iptv_is_local_path("uma0:b"));
    assert(!iptv_is_local_path("http://h/a.ts") && !iptv_is_local_path("a:b") && !iptv_is_local_path("ux:b"));
    {
        const char *m = "#EXTM3U\n#EXTINF:-1,Film\nhttp://h/f.mkv\n#EXTINF:-1,TV\nhttp://h/live/1.ts\n";
        ChannelList fl; channel_list_init(&fl);
        assert(m3u_parse(m, strlen(m), &fl) == 2 && fl.items[0].kind == CH_FILM && fl.items[1].kind == CH_LIVE);
        channel_list_free(&fl);
    }
    {   /* 1.2.4u: a list of files on the memory card (it was read as empty): films, played from the card */
        const char *m = "#EXTM3U\n#EXTINF:-1,Kesit 1\nux0:data/VitaIPTV/k1.ts\n#EXTINF:-1,Kesit 2\numa0:video/k2.mkv\nnot a link\n";
        ChannelList fl; channel_list_init(&fl);
        assert(m3u_parse(m, strlen(m), &fl) == 2 && fl.items[0].kind == CH_FILM && !strcmp(fl.items[0].url, "ux0:data/VitaIPTV/k1.ts"));
        assert(!strcmp(fl.items[1].name, "Kesit 2") && fl.items[1].kind == CH_FILM);
        channel_list_free(&fl);
    }
    {   /* HTTP headers for a channel: #EXTVLCOPT, #EXTHTTP and Kodi's link|Key=Value */
        const char *m = "#EXTM3U\n"
            "#EXTINF:-1 group-title=\"G\",Chan A\n"
            "#EXTVLCOPT:http-referrer=https://example.org/page_a\n"
            "#EXTVLCOPT:http-user-agent=Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/150.0 Safari/537.36\n"
            "https://cdn.example.org/play/live_a.flv\n"
            "#EXTINF:-1,Chan B\n"
            "http://h/live/b.ts\n"
            "#EXTHTTP:{\"User-Agent\":\"Agent/1.0\",\"Referer\":\"http://r.example/\"}\n"
            "#EXTINF:-1,Film C\n"
            "http://h/f.mkv\n"
            "#EXTINF:-1,Chan D\n"
            "http://h/d.ts|User-Agent=Kodi%2F20&Referer=http%3A%2F%2Fk.example%2F\n";
        ChannelList hl; channel_list_init(&hl);
        assert(m3u_parse(m, strlen(m), &hl) == 4);
        char u[IPTV_URL_MAX], ua[300], ref[300];
        assert(url_split_headers(hl.items[0].url, u, sizeof u, ua, sizeof ua, ref, sizeof ref) == 1);
        assert(!strcmp(u, "https://cdn.example.org/play/live_a.flv") && !strcmp(ref, "https://example.org/page_a"));
        assert(!strcmp(ua, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/150.0 Safari/537.36"));
        assert(!strcmp(hl.items[1].url, "http://h/live/b.ts"));                       /* not carried to the next link */
        assert(url_split_headers(hl.items[2].url, u, sizeof u, ua, sizeof ua, ref, sizeof ref) == 1);
        assert(!strcmp(u, "http://h/f.mkv") && !strcmp(ua, "Agent/1.0") && !strcmp(ref, "http://r.example/"));
        assert(hl.items[2].kind == CH_FILM);                                           /* still a film with headers */
        assert(url_split_headers(hl.items[3].url, u, sizeof u, ua, sizeof ua, ref, sizeof ref) == 1);
        assert(!strcmp(u, "http://h/d.ts") && !strcmp(ua, "Kodi/20") && !strcmp(ref, "http://k.example/"));
        assert(url_split_headers("http://plain/x.ts", u, sizeof u, ua, sizeof ua, ref, sizeof ref) == 0 && !strcmp(u, "http://plain/x.ts") && !ua[0]);
        char j[IPTV_URL_MAX];
        assert(url_join_headers("http://a/b", "http://r/?x=1&y=2", "UA 1", j, sizeof j) == 0);
        assert(url_split_headers(j, u, sizeof u, ua, sizeof ua, ref, sizeof ref) && !strcmp(ref, "http://r/?x=1&y=2") && !strcmp(ua, "UA 1") && !strcmp(u, "http://a/b"));
        channel_list_free(&hl);
    }
    {   /* sources.txt: a single stream with Referer and User-Agent; written back the same way */
        Source sv[2];
        const char *txt = "Flv | stream | https://cdn.example.org/play/live_a.flv | https://site.example/a | Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/150.0 Safari/537.36\n"
                          "Plain | stream | http://h/live/1.ts\n";
        assert(sources_parse(txt, sv, 2) == 2);
        assert(sv[0].type == SRC_STREAM && !strcmp(sv[0].user, "https://site.example/a"));
        assert(!strcmp(sv[0].pass, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) Chrome/150.0 Safari/537.36"));
        assert(!sv[1].user[0] && !sv[1].pass[0]);
        char outs[2048];
        {                                                    /* 1.2.8: a web page's search address is kept */
            Source w[2], r[2];
            char t[2048];
            memset(w, 0, sizeof w);
            snprintf(w[0].name, sizeof w[0].name, "Site"); w[0].type = SRC_WEB; snprintf(w[0].url, sizeof w[0].url, "https://a.test/"); snprintf(w[0].user, sizeof w[0].user, "https://a.test/s?q=%%s&t=1");
            snprintf(w[1].name, sizeof w[1].name, "Plain"); w[1].type = SRC_WEB; snprintf(w[1].url, sizeof w[1].url, "https://b.test/");
            assert(sources_format(w, 2, t, sizeof t) > 0 && strstr(t, "Plain | web | https://b.test/\n"));
            assert(sources_parse(t, r, 2) == 2 && r[0].type == SRC_WEB && !strcmp(r[0].user, w[0].user) && !r[1].user[0]);
            /* 1.2.13: Jellyfin: with a password and without one */
            for (int i = 0; i < 2; i++) { w[i].type = SRC_JELLYFIN; snprintf(w[i].user, sizeof w[i].user, "ali"); }
            snprintf(w[0].pass, sizeof w[0].pass, "p w");
            assert(sources_format(w, 2, t, sizeof t) > 0 && strstr(t, "Site | jellyfin | https://a.test/ | ali | p w\n"));
            assert(sources_parse(t, r, 2) == 2 && r[0].type == SRC_JELLYFIN && r[1].type == SRC_JELLYFIN && !strcmp(r[1].user, "ali") && !strcmp(r[0].pass, "p w") && !r[1].pass[0]);
        }
        assert(sources_format(sv, 2, outs, sizeof outs) > 0);
        Source sw[2];
        assert(sources_parse(outs, sw, 2) == 2 && !strcmp(sw[0].user, sv[0].user) && !strcmp(sw[0].pass, sv[0].pass) && !sw[1].user[0]);
    }
    {   /* 1.2.4z: the web pages' cookie mark in a link; split as before (the mark is not a header) */
        char u[IPTV_URL_MAX], ua[256], ref[256];
        const char *w = "https://v.site/a.m3u8|User-Agent=Moz&Referer=https%3A%2F%2Fsite%2Fp&Cookies=web";
        assert(url_wants_jar(w));
        assert(url_split_headers(w, u, sizeof u, ua, sizeof ua, ref, sizeof ref) == 1 && !strcmp(u, "https://v.site/a.m3u8") &&
               !strcmp(ua, "Moz") && !strcmp(ref, "https://site/p"));
        assert(url_wants_jar("https://v.site/a.mp4|Cookies=web"));
        assert(!url_wants_jar("https://v.site/a.mp4?Cookies=web"));
        assert(!url_wants_jar("https://v.site/a.mp4|Cookies=webx"));
        assert(!url_wants_jar("https://v.site/a.mp4|Referer=x"));
        /* a refreshed list checked before it is saved: whole Xtream arrays of objects, M3U with links */
        const char *ok = " [{\"name\":\"A\",\"x\":[1,{\"y\":\"]\"}]},\n{\"name\":\"B\"}]\r\n";
        assert(iptv_list_check(ok, strlen(ok), 1) == 2);
        assert(iptv_list_check("[]", 2, 1) == 0);
        const char *bad[] = { "[{\"a\":1},{\"b\":2}", "[{\"a\":1},]", "[{\"a\":1}]}", "{\"user_info\":{}}", "<html>", "[1,2]",
                              "[{\"a\":\"x}]", "", NULL };
        for (int k = 0; bad[k]; k++) assert(iptv_list_check(bad[k], strlen(bad[k]), 1) == -1);
        const char *m3u = "#EXTM3U\n#EXTINF:-1,One\nhttp://h/1.ts\n#EXTVLCOPT:http-referrer=x\n#EXTINF:-1,Two\n#EXTVLCOPT:x=y\nhttp://h/2.ts\r\n";
        assert(iptv_list_check(m3u, strlen(m3u), 0) == 2);
        assert(iptv_list_check("#EXTM3U\n#EXTINF:-1,Gone\n\0", 25, 0) == 0);   /* (a NUL after it: not a link) */
        assert(iptv_list_check("http://a/1.ts\nhttp://a/2.ts", 27, 0) == 2);
        puts("cookie mark and list check ok");
    }
    puts("all host tests passed");
    return 0;
}
