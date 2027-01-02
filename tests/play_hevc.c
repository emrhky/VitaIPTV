/* H.265 through the whole player on the PC. Built like test_tsplayer (see ornek-baglanti.diff, tests/run_player_tests.py), with this file in
 * place of test_tsplayer.c and -DHAVE_A52 -DHAVE_HEVC -I$FFMPEG_PREFIX/include; FFMPEG_PREFIX: an FFmpeg 7.1 with tools/ffmpeg-7.1-vita-hevc.patch.
 *   play_hevc file seconds            plays a .ts (live) or .mkv / .mp4 (film): shown, dropped, late, sound against picture
 *   play_hevc file seconds slow24     a decoder that makes 24 pictures a second (a keyframe counts five times)
 *   play_hevc file seconds still      drawn only when a new picture is on turn (tsp_frame_new); stillstops: that 20 times
 *   play_hevc file 1 stops            started and stopped 20 times, at other moments each
 *   play_hevc file 1 pause            4 s, a pause of 4 s, on again
 *   play_hevc folder 12 hls           an HLS list whose only picture is H.265
 *   play_hevc file 5 off              switched off: the message as before */
#define main other_main
#include "test_tsplayer.c"
#undef main
extern int hevcd_test_us;
extern void (*hevcd_test)(int);
static void slow(int us)
{
    static double next;
    double n = now_s();
    if (next < n) next = n;
    next += us / 1e6;
    if (next - n > .002) usleep((unsigned)((next - n) * 1e6));
}
int main(int c, char **v)
{
    if (c < 3) return 2;
    const char *what = c > 3 ? v[3] : "", *name = strrchr(v[1], '/') ? strrchr(v[1], '/') + 1 : v[1];
    tsp_set_hevc(strcmp(what, "off") != 0);
    if (!strncmp(what, "slow", 4)) { hevcd_test = slow; hevcd_test_us = 1000000 / atoi(what + 4); }
    if (!strcmp(what, "still") || !strcmp(what, "stillstops")) {   /* as main.c's screen_still: drawn only when a new picture is on turn */
        int runs = what[5] ? 20 : 1;
        for (int i = 0; i < runs; i++) {
            unsigned frames = 0, drawn = 0, twice = 0, last = ~0u;
            assert(tsp_start(v[1]) == 0);
            for (double t0 = now_s(), next = t0; now_s() - t0 < (runs > 1 ? 0.1 * (i % 15) : atof(v[2]));) {
                int w, h;
                frames++;
                if (tsp_frame_new()) {
                    vita2d_texture *x = tsp_frame(&w, &h);
                    drawn++;
                    if (x && tsp_status()->shown == last) twice++;
                    last = x ? tsp_status()->shown : ~0u;
                }
                next += 1 / 60.0;
                double d = next - now_s();
                if (d > 0) usleep((unsigned)(d * 1e6));
            }
            const TspStatus *s = tsp_status();
            if (runs == 1) printf("still: %u screen frames, %u drawn, %u pictures, %u the same twice\nshown=%u late=%u dropped=%u err=%u msg='%s'\n",
                                  frames, drawn, s->shown, twice, s->shown, s->late, s->dropped, s->errors, s->msg);
            tsp_stop();
        }
        if (runs > 1) puts("20 stops done");
        return 0;
    }
    if (!strcmp(what, "stops")) {
        for (int i = 0; i < 20; i++) {
            assert(tsp_start(v[1]) == 0);
            for (double t0 = now_s(); now_s() - t0 < 0.05 * (i % 12);) { int w, h; tsp_frame(&w, &h); usleep(8000); }
            tsp_stop();
        }
        puts("20 stops done");
        return 0;
    }
    if (!strcmp(what, "pause")) {
        assert(tsp_start(v[1]) == 0);
        int p = 0, ms = 0;
        uint32_t a = 0, b = 0;
        for (double t0 = now_s(); now_s() - t0 < 14;) {
            int w, h;
            tsp_frame(&w, &h);
            if (!p && now_s() - t0 > 4) { tsp_pause(1); p = 1; a = tsp_status()->shown; }
            if (p == 1 && now_s() - t0 > 8) { b = tsp_status()->shown; tsp_pause(0); p = 2; }
            usleep(8000);
        }
        const TspStatus *s = tsp_status();
        tsp_av_offset(&ms);
        printf("pause: shown %u when paused, %u after 4 s, %u at the end, late %u dropped %u, picture against sound %d ms\n", a, b, s->shown, s->late, s->dropped, ms);
        tsp_stop();
        return 0;
    }
    if (!strcmp(what, "hls")) {                              /* v[1]: a folder with m.m3u8, v.m3u8, v0.ts... */
        static char nm[10][32], pth[10][600];
        snprintf(nm[0], 32, "h/m.m3u8"); snprintf(pth[0], 600, "%s/m.m3u8", v[1]);
        snprintf(nm[1], 32, "h/v.m3u8"); snprintf(pth[1], 600, "%s/v.m3u8", v[1]);
        for (int i = 0; i < 8; i++) { snprintf(nm[2 + i], 32, "h/v%d.ts", i); snprintf(pth[2 + i], 600, "%s/v%d.ts", v[1], i); }
        for (int i = 0; i < 10; i++) { mock_http_map[i][0] = nm[i]; mock_http_map[i][1] = pth[i]; }
        Run r = play("http://example.invalid/h/m.m3u8", atof(v[2]));
        show("hls", &r);
        return 0;
    }
    if (strstr(v[1], ".mkv") || strstr(v[1], ".mp4")) { VRun q = play_vod_url(v[1], NULL, 0, atof(v[2]), 0, 0); vshow(name, &q); return 0; }
    Run r = play(v[1], atof(v[2]));
    show(name, &r);
    printf("  left out %u, size told %dx%d, %.2f pictures a second\n", r.st.skipped, r.st.width, r.st.height, r.changes / r.play_time);
    return 0;
}
