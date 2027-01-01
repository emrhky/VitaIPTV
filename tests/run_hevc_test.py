#!/usr/bin/env python3
"""1.2.16: H.265 on the ARM through the whole player (tests/play_hevc.c): TS, MKV, MP4, FLV, HLS with nothing else, what is refused and
   the setting off. Needs FFMPEG_PREFIX: an FFmpeg 7.1 built with tools/ffmpeg-7.1-vita-hevc.patch (else skipped), and libx265."""
import os, re, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FP = os.environ.get("FFMPEG_PREFIX", "")
lib = f"{FP}/lib/libavcodec.a"
if not os.path.exists(lib) or b"ff_hevc_tmvp" not in open(lib, "rb").read():
    print("SKIPPED: FFMPEG_PREFIX has no FFmpeg with the H.265 patch"); sys.exit(0)
T = tempfile.mkdtemp(prefix="hevc_")
fails = []
def sh(c, t=300):
    r = subprocess.run(c, shell=True, capture_output=True, text=True, errors="replace", timeout=t)
    if r.returncode: print(c, r.stdout[-1500:], r.stderr[-3000:]); sys.exit(1)
    return r.stdout
def check(ok, what):
    print("  ok  " if ok else "  FAIL", what)
    if not ok: fails.append(what)
SRC = "tsplayer hevcdec repeat spsfix tsdemux hevcutil mkvdemux flvdemux mpadec a52dec audiofx aac51 vsurr hls dash hlsaes swvdec avidemux psdemux pgs curlio vod srt"
sh(f"gcc -O2 -g -w -pthread -DHAVE_A52 -DHAVE_HEVC -I{FP}/include -I{ROOT}/src -I{ROOT}/tests/mock_rt {ROOT}/tests/play_hevc.c " +
   " ".join(f"{ROOT}/src/{s}.c" for s in SRC.split()) + f" {ROOT}/tests/mock_rt/mock_rt.c {lib} {FP}/lib/libswresample.a {FP}/lib/libavutil.a -lm -o {T}/play")
def enc(name, size, rate, secs, pix="yuv420p", vf=""):
    sh(f"ffmpeg -v error -y -f lavfi -i testsrc2=s={size}:r={rate} -f lavfi -i sine=440:r=48000 -t {secs} {vf} -pix_fmt {pix} -c:v libx265 -preset superfast "
       f"-x265-params log-level=error:keyint=50 -b:v 3M -c:a aac -ac 2 {T}/{name}.ts")
enc("a1080", "1920x1080", 25, 14); enc("a720", "1280x720", 25, 12); enc("a10", "1280x720", 25, 4, "yuv420p10le"); enc("a50", "1920x1080", 25, 14, vf="-vf fps=50")
for e, x in (("mkv", ""), ("mp4", "-tag:v hvc1"), ("flv", "")): sh(f"ffmpeg -v error -y -i {T}/a1080.ts -c copy -bsf:a aac_adtstoasc {x} {T}/a1080.{e}")
os.mkdir(f"{T}/h")
sh(f"ffmpeg -v error -y -i {T}/a1080.ts -c copy -f hls -hls_time 4 -hls_list_size 0 {T}/h/v.m3u8")
open(f"{T}/h/m.m3u8", "w").write('#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=4000000,RESOLUTION=1920x1080,CODECS="hvc1.1.6.L120.90,mp4a.40.2"\nv.m3u8\n')
def play(f, secs, what=""):
    r = subprocess.run(f"{T}/play {T}/{f} {secs} {what}", shell=True, capture_output=True, text=True, errors="replace", timeout=180)
    o = r.stdout + r.stderr
    g = lambda k, d="0": (re.findall(k, o) or [d])[-1]
    return r.returncode, int(g(r"shown=(\d+)")), int(g(r"late=(\d+)")), int(g(r"err=(\d+)")), g(r"(?<!a)msg='([^']*)'", ""), o
for f, n in (("a1080.ts", 240), ("a720.ts", 190), ("a1080.mkv", 240), ("a1080.mp4", 240), ("a1080.flv", 240), ("h", 200)):
    rc, s, l, e, m, o = play(f, 11, "hls" if f == "h" else "")
    check(rc == 0 and s >= n * 9 // 10 and l <= 3 and e == 0 and not m, f"{f}: {s} pictures shown, {l} late, {e} errors {m}")
    if s < n * 9 // 10: print(o[-1500:])
rc, s, l, e, m, o = play("a50.ts", 12)
check(rc == 0 and s >= 250 and e == 0 and "left out" in o, f"50 pictures a second that are 25: {s} shown")
rc, s, l, e, m, o = play("a10.ts", 4); check(s == 0 and "10 bits" in m, "10 bits: " + m)
rc, s, l, e, m, o = play("a1080.ts", 4, "off"); check(s == 0 and "Settings" in m, "switched off: " + m)
rc, s, l, e, m, o = play("a1080.ts", 1, "stops"); check(rc == 0 and "20 stops done" in o, "started and stopped 20 times")
print("FAILED: %d" % len(fails) if fails else "ALL H.265 TESTS PASSED")
sys.exit(1 if fails else 0)
