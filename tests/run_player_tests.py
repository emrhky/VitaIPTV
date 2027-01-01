#!/usr/bin/env python3
"""Integration test for src/tsplayer.c with a fake decoder (needs gcc, ffmpeg)."""
import os, random, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
T = os.environ.get("TSP_DIR") or tempfile.mkdtemp(prefix="tsp_")   # TSP_DIR: reuse the test files of an earlier run
os.makedirs(T, exist_ok=True)
def sh(c):
    if os.environ.get("TSP_DIR") and c.startswith("ffmpeg") and os.path.exists(c.split()[-1]): return None
    r = subprocess.run(c, shell=True, capture_output=True, text=True)
    if r.returncode: print(r.stdout, "\n".join(l for l in r.stderr.splitlines() if "error" in l or "undefined" in l)[-3000:] or r.stderr[-3000:]); sys.exit(1)
    return r
import aac_main                                            # 1.2.4l: FFmpeg 8 has no AAC Main encoder
def sh_main(c):
    if os.environ.get("TSP_DIR") and os.path.exists(c.split()[-1]): return None
    r = aac_main.make(c)
    if r: print(r.stdout, r.stderr[-3000:]); sys.exit(1)

SRC = "-f lavfi -i testsrc2=size={s}:rate={r} -f lavfi -i sine=frequency=440:sample_rate=48000 -t 5"
sh(f"ffmpeg -loglevel error -y {SRC.format(s='1280x720', r=30)} -c:v libx264 -profile:v high -bf 3 -g 60 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/s720.ts")
sh(f"ffmpeg -loglevel error -y {SRC.format(s='1920x1080', r=25)} -c:v libx264 -profile:v main -g 50 -pix_fmt yuv420p -c:a aac -f mpegts {T}/s1080.ts")
sh(f"ffmpeg -loglevel error -y {SRC.format(s='640x360', r=25)} -c:v libx265 -x265-params log-level=error -pix_fmt yuv420p -c:a aac -f mpegts {T}/hevc.ts")
raw = open(f"{T}/s720.ts", "rb").read()
pk = [raw[o:o + 188] for o in range(0, len(raw) - 187, 188)]
open(f"{T}/midgop.ts", "wb").write(b"".join(pk[len(pk) // 3:]))        # starts in the middle of a GOP
vid = [k for k, x in enumerate(pk) if ((x[1] & 0x1F) << 8 | x[2]) == 256 and not (x[1] & 0x40)]
drop = set(random.Random(5).sample(vid, 8))
open(f"{T}/dropped.ts", "wb").write(b"".join(x for k, x in enumerate(pk) if k not in drop))
# I-pictures that are not IDR and carry no recovery SEI: every IDR after the first is
# relabelled as a plain slice (NAL type 5 -> 1), SEI removed, then cut mid-GOP.
# (The relabelled stream is only for the demuxer/player logic; a real decoder would object.)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -t 8 -c:v libx264 -bf 0 "
   f"-x264-params keyint=50:min-keyint=50:scenecut=0 -pix_fmt yuv420p -f h264 {T}/og.h264")
es = open(f"{T}/og.h264", "rb").read()
starts = [i for i in range(len(es) - 3) if es[i:i + 3] == b"\0\0\1"]
bounds = starts + [len(es)]
keep, seen_idr = bytearray(), 0
for a, b in zip(bounds, bounds[1:]):
    t = es[a + 3] & 0x1F if a + 3 < len(es) else 0
    if t == 6: continue
    nal = bytearray(es[a:b])
    if t == 5:
        seen_idr += 1
        if seen_idr > 1: nal[3] = (nal[3] & 0xE0) | 1
    keep += nal
open(f"{T}/og_nosei.h264", "wb").write(bytes(keep))
sh(f"ffmpeg -loglevel error -y -fflags +genpts -r 25 -f h264 -i {T}/og_nosei.h264 -c copy -f mpegts {T}/og.ts")
info = sh(f"ffprobe -v error -select_streams v:0 -show_entries packet=flags -of csv=p=0 {T}/og.ts").stdout.split()
print("open-GOP test stream:", len(info), "pictures")
ograw = open(f"{T}/og.ts", "rb").read()
ogpk = [ograw[o:o + 188] for o in range(0, len(ograw) - 187, 188)]
open(f"{T}/opengop_mid.ts", "wb").write(b"".join(ogpk[len(ogpk) // 3:]))
sh(f"ffmpeg -loglevel error -y -f lavfi -i sine=frequency=440:sample_rate=48000 -t 3 -c:a aac -f mpegts {T}/audio.ts")
sc = bytearray(raw)
for o in range(0, len(sc) - 187, 188):
    if sc[o] == 0x47 and ((sc[o + 1] & 0x1F) << 8 | sc[o + 2]) == 256: sc[o + 3] |= 0xC0
open(f"{T}/scrambled.ts", "wb").write(bytes(sc))
# audio packets moved later / earlier in the file than their timestamps
def shift_audio(src, dst, seconds):
    d = open(src, "rb").read()
    p = [d[o:o + 188] for o in range(0, len(d) - 187, 188)]
    per_s = len(p) / 5.0
    keyed = []
    for k, x in enumerate(p):
        pid = (x[1] & 0x1F) << 8 | x[2]
        # never in front of the PAT/PMT at the start, or the demuxer cannot know the stream yet
        keyed.append((max(3, k + seconds * per_s) if pid == 257 else k, k, x))
    keyed.sort(key=lambda e: (e[0], e[1]))
    open(dst, "wb").write(b"".join(x for _, _, x in keyed))
shift_audio(f"{T}/s720.ts", f"{T}/alate.ts", 1.5)
shift_audio(f"{T}/s720.ts", f"{T}/aearly.ts", -1.5)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=44100 -t 5 "
   f"-c:v libx264 -g 50 -pix_fmt yuv420p -c:a aac -ac 1 -f mpegts {T}/mono441.ts")
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 5 "
   f"-c:v libx264 -g 50 -pix_fmt yuv420p -c:a ac3 -ac 6 -f mpegts {T}/ac3.ts")
# 1.2.2: DTS sound (5.1) in TS and in Matroska
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 6 "
   f"-c:v libx264 -g 50 -pix_fmt yuv420p -c:a dca -strict -2 -ac 6 -b:a 768k -f mpegts {T}/dts.ts")
sh(f"ffmpeg -loglevel error -y -i {T}/dts.ts -c copy {T}/dts.mkv")
sh(f"ffmpeg -loglevel error -y -i {T}/dts.ts -c copy -strict -2 {T}/dts.mp4")
# 1.2.2b: picture subtitles (PGS) in MKV: a white bar 200x20 at (100, 300) from 1 s to 3 s, a second one (2 objects) at 4 s
def pgs_sup(path):
    import struct
    def seg(pts, t, payload): return b"PG" + struct.pack(">II", pts, pts) + bytes([t]) + struct.pack(">H", len(payload)) + payload
    def rle(w, h, c):
        row = bytes([0, 0xC0 | (w >> 8), w & 255, c, 0, 0])
        return row * h
    def ds(pts, objs, num):
        o = b""
        pcs = struct.pack(">HHBHBBBB", 640, 360, 0x10, num, 0x80, 0, 0, len(objs))
        for k, (x, y, w, h) in enumerate(objs): pcs += struct.pack(">HBBHH", k, 0, 0, x, y)
        o += seg(pts, 0x16, pcs)
        if objs:
            o += seg(pts, 0x17, bytes([len(objs)]) + b"".join(struct.pack(">BHHHH", k, x, y, w, h) for k, (x, y, w, h) in enumerate(objs)))
            o += seg(pts, 0x14, bytes([0, 0]) + bytes([1, 235, 128, 128, 255]) + bytes([2, 81, 240, 90, 255]))
            for k, (x, y, w, h) in enumerate(objs):
                data = rle(w, h, 1 + k)
                o += seg(pts, 0x15, struct.pack(">HBB", k, 0, 0xC0) + struct.pack(">I", len(data) + 4)[1:] + struct.pack(">HH", w, h) + data)
        o += seg(pts, 0x80, b"")
        return o
    open(path, "wb").write(ds(90000, [(100, 300, 200, 20)], 0) + ds(270000, [], 1) + ds(360000, [(50, 20, 100, 10), (300, 320, 120, 16)], 2) + ds(450000, [], 3))
pgs_sup(f"{T}/pgs.sup")
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 6 "
   f"-c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -ac 2 {T}/pgsv.mkv")
sh(f"ffmpeg -loglevel error -y -i {T}/pgsv.mkv -i {T}/pgs.sup -map 0 -map 1 -c copy -metadata:s:s:0 language=tur {T}/pgs.mkv")
# 1.2.2b: HLS with fMP4 (CMAF) segments: H.264 with B-pictures, AAC
os.makedirs(f"{T}/fmp4", exist_ok=True)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 6 "
   f"-c:v libx264 -bf 2 -g 25 -pix_fmt yuv420p -c:a aac -ac 2 -f hls -hls_segment_type fmp4 -hls_time 2 -hls_playlist_type vod "
   f"-hls_fmp4_init_filename init.mp4 -hls_segment_filename {T}/fmp4/s%03d.m4s {T}/fmp4/index.m3u8")
# 1.2.11: podcasts: MP3 (one bit rate after a tag with a picture; VBR with its table) and M4A
SND = "-f lavfi -i sine=frequency=440:sample_rate=44100 -t 12"
os.makedirs(f"{T}/pod", exist_ok=True)
sh(f"ffmpeg -loglevel error -y {SND} -ac 2 -c:a libmp3lame -b:a 64k -write_xing 0 -id3v2_version 0 {T}/pod/raw.mp3")
if not os.path.exists(f"{T}/pod/cbr.mp3"):
    n = 700001
    open(f"{T}/pod/cbr.mp3", "wb").write(b"ID3\x04\0\0" + bytes([n >> 21 & 127, n >> 14 & 127, n >> 7 & 127, n & 127]) + (b"APIC\xff\xfb\x90\x00" * 90000)[:n] + open(f"{T}/pod/raw.mp3", "rb").read())
sh(f"ffmpeg -loglevel error -y -f lavfi -i 'aevalsrc=if(lt(t\\,6)\\,0\\,0.5*random(0)):s=22050:d=12' -ac 1 -c:a libmp3lame -q:a 4 {T}/pod/vbr.mp3")
sh(f"ffmpeg -loglevel error -y {SND} -ac 2 -c:a aac -movflags +faststart {T}/pod/a.m4a")
# 1.2.13: DASH: numbers, a time line, one file with an index; two sizes and two sounds; HLS with the sound in fMP4 of its own
os.makedirs(f"{T}/dash", exist_ok=True)
DV = (f"-f lavfi -i testsrc2=size=1280x720:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 12 -map 0:v -map 0:v -map 1:a -c:v libx264 -preset ultrafast -bf 2 -g 50 -keyint_min 50 -sc_threshold 0 "
      f"-pix_fmt yuv420p -b:v:0 800k -s:v:0 640x360 -b:v:1 2000k -c:a aac -metadata:s:a:0 language=tur")
for d, o in (("num", "-seg_duration 2 -use_template 1 -use_timeline 0"), ("tl", "-seg_duration 2 -use_template 1 -use_timeline 1"), ("one", "-seg_duration 2 -single_file 1 -global_sidx 1")):
    os.makedirs(f"{T}/dash/{d}", exist_ok=True)
    sh(f"cd {T}/dash/{d} && ffmpeg -loglevel error -y {DV} -adaptation_sets 'id=0,streams=v id=1,streams=a' {o} -f dash m.mpd")
os.makedirs(f"{T}/dash/cmaf", exist_ok=True)
sh(f"cd {T}/dash/cmaf && ffmpeg -loglevel error -y {DV} -adaptation_sets 'id=0,streams=v id=1,streams=a' -seg_duration 2 -hls_playlist 1 -f dash m.mpd")
# 1.2.10: the same as parts of one file (#EXT-X-BYTERANGE, as PeerTube gives its films)
os.makedirs(f"{T}/fmp4one", exist_ok=True)
sh(f"ffmpeg -loglevel error -y -i {T}/fmp4/index.m3u8 -c copy -f hls -hls_segment_type fmp4 -hls_flags single_file -hls_time 2 -hls_playlist_type vod "
   f"-hls_segment_filename {T}/fmp4one/one.mp4 {T}/fmp4one/index.m3u8")
# 1.2.2b: software video: MPEG-2 (SD TV: interlaced, MP2 sound), MPEG-4 Part 2 / DivX 3 in AVI (MP3), MKV, MP4
SW = "-f lavfi -i testsrc2=size={s}:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t {d}"
sh(f"ffmpeg -loglevel error -y {SW.format(s='720x576', d=6)} -c:v mpeg2video -b:v 4M -flags +ilme+ildct -top 1 -g 12 -bf 2 -c:a mp2 -b:a 192k -f mpegts {T}/mpeg2.ts")
sh(f"ffmpeg -loglevel error -y {SW.format(s='640x352', d=12)} -c:v mpeg4 -vtag XVID -q:v 4 -g 50 -bf 2 -c:a libmp3lame -b:a 128k {T}/xvid.avi")
sh(f"ffmpeg -loglevel error -y {SW.format(s='640x352', d=6)} -c:v msmpeg4 -q:v 4 -g 50 -c:a libmp3lame -b:a 128k {T}/divx3.avi")
sh(f"ffmpeg -loglevel error -y {SW.format(s='640x352', d=6)} -c:v mpeg4 -q:v 4 -g 50 -bf 2 -c:a ac3 {T}/mpeg4.mkv")
sh(f"ffmpeg -loglevel error -y {SW.format(s='640x352', d=6)} -c:v mpeg4 -q:v 4 -g 50 -bf 2 -c:a aac {T}/mpeg4.mp4")
# 1.2.4j: a 320x240 MPEG-4 flagged interlaced (one field's height: its rows are not mixed)
sh(f"ffmpeg -loglevel error -y {SW.format(s='320x240', d=6)} -c:v mpeg4 -flags +ildct+ilme -q:v 4 -g 50 -c:a libmp3lame -b:a 128k {T}/ilsmall.avi")
# 1.2.3: above SD: on three threads (MPEG-2 by slices, MPEG-4 by pictures)
sh(f"ffmpeg -loglevel error -y {SW.format(s='1280x720', d=6)} -c:v mpeg2video -b:v 8M -g 12 -bf 2 -c:a mp2 -b:a 192k -f mpegts {T}/mpeg2hd.ts")
sh(f"ffmpeg -loglevel error -y {SW.format(s='1280x720', d=6)} -c:v mpeg4 -vtag XVID -q:v 4 -g 50 -bf 2 -c:a libmp3lame -b:a 128k {T}/xvidhd.avi")
# 1.2.4l: a Video CD file (MPEG-1 + MP2 in raw CD sectors) and a DVD program stream (MPEG-2 + AC-3), 8 s
import cdxa
sh(f"ffmpeg -loglevel error -y {SW.format(s='352x288', d=8)} -target pal-vcd {T}/vcd.mpg")
if not (os.environ.get("TSP_DIR") and os.path.exists(f"{T}/vcd.dat")): open(f"{T}/vcd.dat", "wb").write(cdxa.wrap(open(f"{T}/vcd.mpg", "rb").read()))
sh(f"ffmpeg -loglevel error -y {SW.format(s='720x576', d=8)} -c:v mpeg2video -b:v 4M -g 12 -bf 2 -c:a ac3 -b:a 192k -f vob {T}/dvd.vob")
# 1.2.4l: DivX 3, a keyframe a second, 24 s: a slow ARM falls 3 s behind ("keyframes only"), catches up, goes on
sh(f"ffmpeg -loglevel error -y {SW.format(s='640x352', d=24)} -c:v msmpeg4 -q:v 6 -g 25 -c:a libmp3lame -b:a 96k {T}/k2.avi")
sh(f"ffmpeg -loglevel error -y {SRC.format(s='1280x720', r=30)} -c:v libx264 -profile:v high -bf 3 -g 60 -pix_fmt yuv420p -c:a aac -ac 2 -f matroska {T}/bframes.mkv")
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 5 "
   f"-c:v libx264 -g 50 -pix_fmt yuv420p -c:a mp2 -b:a 192k -f mpegts {T}/mp2.ts")
# HLS: the 720p test stream cut into 1 s segments, a master playlist with a 1080p and a 720p variant,
# and a "live" copy of the media playlist (no #EXT-X-ENDLIST)
os.makedirs(f"{T}/hls", exist_ok=True)
sh(f"ffmpeg -loglevel error -y {SRC.format(s='1280x720', r=30)} -c:v libx264 -profile:v high -bf 3 -g 30 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/s720g30.ts")
sh(f"ffmpeg -loglevel error -y -i {T}/s720g30.ts -c copy -f hls -hls_time 1 -hls_list_size 0 -hls_playlist_type vod "
   f"-hls_segment_filename {T}/hls/seg%03d.ts {T}/hls/index.m3u8")
open(f"{T}/hls/master.m3u8", "w").write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=6000000,RESOLUTION=1920x1080\nhd/big.m3u8\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720,CODECS=\"avc1.640020,mp4a.40.2\"\nindex.m3u8?token=1\n")
open(f"{T}/hls/master2.m3u8", "w").write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\nmissing720.m3u8\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=900000,RESOLUTION=854x480\nindex.m3u8\n")
# 0.3.0: a 540p variant is chosen first (automatic); one picked from the list by its bit rate
open(f"{T}/hls/master3.m3u8", "w").write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=6000000,RESOLUTION=1920x1080\nhd/big.m3u8\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\nindex.m3u8?v=720\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=1600000,RESOLUTION=960x540\nindex.m3u8?v=540\n")
# 0.4.0: a channel whose address redirects to another server (Star TV): the variants are relative to the
# address that answered, not to the one in the list
open(f"{T}/hls/master_dyg.m3u8", "w").write("#EXTM3U\n#EXT-X-VERSION:3\n"
    "#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=3000000,RESOLUTION=1920x1080\nlive_1080p3000000kbps/index.m3u8?st=K1&e=1\n"
    "#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=1500000,RESOLUTION=1280x720\nlive_720p1500000kbps/index.m3u8?st=K1&e=1\n"
    "#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=900000,RESOLUTION=854x480\nlive_480p900000kbps/index.m3u8?st=K1&e=1\n")
# 0.4.0: a variant with sound only (Haber61's "480p")
os.makedirs(f"{T}/hls/nov", exist_ok=True)
for i in range(5):
    sh(f"ffmpeg -loglevel error -y -i {T}/hls/seg{i:03d}.ts -vn -c:a copy -copyts -f mpegts {T}/hls/nov/seg{i:03d}.ts")
open(f"{T}/hls/nov.m3u8", "w").write("#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:0\n#EXT-X-PLAYLIST-TYPE:VOD\n"
    + "".join(f"#EXTINF:1.000000,\nnov/seg{i:03d}.ts\n" for _ in range(3) for i in range(5)) + "#EXT-X-ENDLIST\n")
open(f"{T}/hls/master_nov.m3u8", "w").write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=210000,RESOLUTION=854x480\nnov.m3u8\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\nindex.m3u8\n")
# 0.4.0: 720p25 whose SPS has no VUI (no bitstream_restriction), IBBP with 2 references (Ciftci TV): the
# player adds the restriction for the decoder
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -f lavfi "
   f"-i sine=frequency=440:sample_rate=48000 -t 10 -c:v libx264 -profile:v main -bf 2 -b-pyramid none -refs 2 "
   f"-g 50 -pix_fmt yuv420p -c:a aac -f mpegts {T}/nvx.ts")
sh(f"python3 {ROOT}/tests/ts_strip_vui.py {T}/nvx.ts {T}/hls/novui.ts")
# 0.4.0: a "480p" variant that sends video units but no keyframe (Haber61 on its second test): IDR, SPS and
# PPS taken out; the player must go on to another variant
os.makedirs(f"{T}/hls/nok", exist_ok=True)
for i in range(5):
    sh(f"ffmpeg -loglevel error -y -i {T}/hls/seg{i:03d}.ts -c copy -bsf:v \"filter_units=remove_types=5|7|8\" -copyts "
       f"-f mpegts {T}/hls/nok/seg{i:03d}.ts")
open(f"{T}/hls/nok.m3u8", "w").write("#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:0\n#EXT-X-PLAYLIST-TYPE:VOD\n"
    + "".join(f"#EXTINF:1.000000,\nnok/seg{i:03d}.ts\n" for _ in range(3) for i in range(5)) + "#EXT-X-ENDLIST\n")
open(f"{T}/hls/master_nok.m3u8", "w").write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=1280000,RESOLUTION=854x480\nnok.m3u8\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\nindex.m3u8\n")
# 0.4.0: 720p25 with NAL HRD, pic_struct and buffering period / picture timing SEI (Ciftci TV); the mock
# decoder refuses such units like the Vita did, the player's second try leaves the timing out
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -f lavfi "
   f"-i sine=frequency=440:sample_rate=48000 -t 10 -c:v libx264 -profile:v main -bf 2 -b-pyramid none -refs 2 "
   f"-g 50 -b:v 1200k -maxrate 1200k -bufsize 600k -x264-params nal-hrd=vbr:pic-struct=1 -pix_fmt yuv420p "
   f"-c:a aac -f mpegts {T}/hls/timing.ts")
# 0.5.0: 720p25 with 4 reference pictures and the timing information: the HD decoder from the start
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -f lavfi "
   f"-i sine=frequency=440:sample_rate=48000 -t 6 -c:v libx264 -preset ultrafast -profile:v main -bf 2 -refs 4 "
   f"-g 50 -b:v 1500k -maxrate 1500k -bufsize 750k -x264-params nal-hrd=vbr:pic-struct=1 -pix_fmt yuv420p "
   f"-c:a aac -f mpegts {T}/hls/timing4.ts")
# 0.4.1: the same at 720p50 (the HD decoder is chosen for the frame rate)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=50 -f lavfi "
   f"-i sine=frequency=440:sample_rate=48000 -t 10 -c:v libx264 -preset ultrafast -profile:v main -bf 2 -b-pyramid none -refs 2 "
   f"-g 50 -b:v 1500k -maxrate 1500k -bufsize 750k -x264-params nal-hrd=vbr:pic-struct=1 -pix_fmt yuv420p "
   f"-c:a aac -f mpegts {T}/hls/timing50.ts")
# 1.2.4y: segments whose continuity counters start again where the last segment's ended (a packager that counts
# each segment on its own): the first packet of each segment looks like a repeat of the last one; it carries the
# start of the keyframe and must not be left out
segs = sorted(f for f in os.listdir(f"{T}/hls") if f.startswith("seg") and f.endswith(".ts"))
last_cc = {}
for n, f in enumerate(segs):
    b = bytearray(open(f"{T}/hls/{f}", "rb").read())
    first = {}
    for o in range(0, len(b) - 187, 188):
        pid = ((b[o + 1] & 0x1F) << 8) | b[o + 2]
        if pid not in first: first[pid] = b[o + 3] & 0x0F
    delta = {pid: (last_cc[pid] - c) % 16 if pid in last_cc else 0 for pid, c in first.items()}
    for o in range(0, len(b) - 187, 188):
        pid = ((b[o + 1] & 0x1F) << 8) | b[o + 2]
        b[o + 3] = (b[o + 3] & 0xF0) | (((b[o + 3] & 0x0F) + delta[pid]) % 16)
        last_cc[pid] = b[o + 3] & 0x0F
    open(f"{T}/hls/cc{n:03d}.ts", "wb").write(bytes(b))
# 1.2.5: low rate AAC, one and two channels (the stand-in decoder makes HE-AAC of them)
for nm, c in (("he1", 1), ("he2", 2)):
    sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=320x180:rate=25 -f lavfi -i sine=frequency=440:sample_rate=24000 -t 6 "
       f"-c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -ac {c} -f mpegts {T}/hls/{nm}.ts")
open(f"{T}/hls/cc.m3u8", "w").write(open(f"{T}/hls/index.m3u8").read().replace("seg", "cc"))
live = open(f"{T}/hls/index.m3u8").read().replace("#EXT-X-ENDLIST", "").replace("#EXT-X-PLAYLIST-TYPE:VOD\n", "")
open(f"{T}/hls/live.m3u8", "w").write(live)
# a live playlist that lists a whole day (~900 KB, more than the player's 512 KB buffer): 15000 old segments
# that are not there any more, then the real ones; the player has to start at the end, not hours back
i = live.index("#EXTINF")
old = "".join(f"#EXTINF:6.00000,\narchive/master_1080_primary_20261013_{n:05d}.ts\n" for n in range(15000))
open(f"{T}/hls/live_long.m3u8", "w").write(live[:i] + old + live[i:])
VSRC = ("-f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 12 "
        "-c:v libx264 -bf 2 -g 25 -keyint_min 25 -sc_threshold 0 -pix_fmt yuv420p -c:a aac -ac 2")
sh(f"ffmpeg -loglevel error -y {VSRC} {T}/film.mp4")
with open(f"{T}/ch.txt", "w", encoding="utf-8") as f:       # 1.2.6: with chapters
    f.write(";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1\nSTART=0\nEND=6\ntitle=Bir\n[CHAPTER]\nTIMEBASE=1/1\nSTART=6\nEND=12\ntitle=İki\n")
sh(f"ffmpeg -loglevel error -y {VSRC} {T}/film0.mkv")
sh(f"ffmpeg -loglevel error -y -i {T}/film0.mkv -i {T}/ch.txt -map 0 -map_chapters 1 -c copy {T}/film.mkv")
sh(f"ffmpeg -loglevel error -y {VSRC} -f mpegts {T}/film.ts")
sh(f"ffmpeg -loglevel error -y {VSRC} -f flv {T}/film.flv")
sh(f"ffmpeg -loglevel error -y -i {T}/s720.ts -c copy -f flv {T}/s720.flv")
# a stream where three AAC frames in the middle claim 7 channels (seen live after a skipped HLS segment)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 5 "
   f"-c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/glitch.ts")
g = bytearray(open(f"{T}/glitch.ts", "rb").read())
hits, seen = 0, 0
for o in range(0, len(g) - 188 + 1, 188):
    pid = ((g[o + 1] & 0x1F) << 8) | g[o + 2]
    if pid != 0x101: continue
    i = g.find(b"\xff\xf1", o + 4, o + 188)
    if i < 0 or i + 4 > o + 188: continue
    seen += 1
    if seen in (60, 61, 62):
        g[i + 2] = (g[i + 2] & 0xFE) | 1; g[i + 3] = (g[i + 3] & 0x3F) | (3 << 6); hits += 1   # channel config 7
assert hits == 3, hits
open(f"{T}/glitch.ts", "wb").write(g)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 3 "
   f"-c:v libx264 -flags +ilme+ildct -top 1 -g 25 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/i1080.ts")
sh_main(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=24000 -t 5 "
   f"-c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -profile:a aac_main -ac 2 -f mpegts {T}/aacmain.ts")
# a live stream whose sound is 3 s ahead of the picture in the file (seen on the device), 12 s
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 12 "
   f"-c:v libx264 -preset ultrafast -bf 2 -g 50 -b:v 1500k -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/a12.ts")
def shift_audio_n(src, dst, seconds, dur):
    d = open(src, "rb").read()
    p = [d[o:o + 188] for o in range(0, len(d) - 187, 188)]
    per_s = len(p) / float(dur)
    keyed = [((max(3, k + seconds * per_s) if ((x[1] & 0x1F) << 8 | x[2]) == 257 else k), k, x) for k, x in enumerate(p)]
    keyed.sort(key=lambda e: (e[0], e[1]))
    open(dst, "wb").write(b"".join(x for _, _, x in keyed))
shift_audio_n(f"{T}/a12.ts", f"{T}/aahead.ts", -3, 12)
# HLS 1080p as on the device: 10 s segments, the sound 8 s ahead of the picture in the stream, 30 s
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 30 "
   f"-c:v libx264 -preset ultrafast -bf 2 -g 50 -b:v 2000k -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/a30hd.ts")
shift_audio_n(f"{T}/a30hd.ts", f"{T}/a30ahead.ts", -8, 30)
os.makedirs(f"{T}/hls4", exist_ok=True)
ah4 = open(f"{T}/a30ahead.ts", "rb").read()
npk4 = len(ah4) // 188
pl4 = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:10\n#EXT-X-MEDIA-SEQUENCE:0\n"
for i in range(3):
    a, b = npk4 * i // 3, npk4 * (i + 1) // 3
    open(f"{T}/hls4/t{i}.ts", "wb").write(ah4[a * 188:b * 188])
    pl4 += f"#EXTINF:10.0,\nt{i}.ts\n"
open(f"{T}/hls4/t.m3u8", "w").write(pl4 + "#EXT-X-ENDLIST\n")
# the same as HLS: 2 s segments cut out of that file (the sound stays 3 s ahead inside them)
os.makedirs(f"{T}/hls2", exist_ok=True)
ah = open(f"{T}/aahead.ts", "rb").read()
npk = len(ah) // 188
pl = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:0\n"
for i in range(6):
    a, b = npk * i // 6, npk * (i + 1) // 6
    open(f"{T}/hls2/s{i}.ts", "wb").write(ah[a * 188:b * 188])
    pl += f"#EXTINF:2.0,\ns{i}.ts\n"
open(f"{T}/hls2/slow.m3u8", "w").write(pl + "#EXT-X-ENDLIST\n")
# HLS with a 1080p variant whose segments stop answering after one (404) and a 720p variant that plays
os.makedirs(f"{T}/hls3", exist_ok=True)
for i in range(6):
    open(f"{T}/hls3/s{i}.ts", "wb").write(open(f"{T}/hls2/s{i}.ts", "rb").read())
    if i == 3: open(f"{T}/hls3/h{i}.ts", "wb").write(open(f"{T}/hls2/s{i}.ts", "rb").read())   # live starts at #3
open(f"{T}/hls3/master.m3u8", "w").write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2200000,RESOLUTION=1920x1080\nhd.m3u8\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=1050000,RESOLUTION=1280x720\nsd.m3u8\n")
for name, pre in (("hd", "h"), ("sd", "s")):
    open(f"{T}/hls3/{name}.m3u8", "w").write("#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:0\n" +
        "".join(f"#EXTINF:2.0,\n{pre}{i}.ts\n" for i in range(6)))
# 1080p60 with B-pictures (more than the Vita decoder manages), 8 s
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=60 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 8 "
   f"-c:v libx264 -preset ultrafast -bf 2 -x264-params b-pyramid=0 -g 120 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/f1080_60.ts")
# 1.1: 1080p50, P every third picture (as many sports channels): the "even half"
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=50 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 8 "
   f"-c:v libx264 -preset ultrafast -bf 2 -x264-params b-pyramid=0:b-adapt=0 -g 100 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/f1080_50.ts")
# 1.1: 1080p50 without B-pictures (every picture a reference), 1 s groups: the "group trim"
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=50 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 8 "
   f"-c:v libx264 -preset ultrafast -bf 0 -refs 1 -g 50 -keyint_min 50 -sc_threshold 0 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/f1080_50p.ts")
# 1.2: 1080p25, 4 references and B-pictures, SPS without VUI (no bitstream_restriction): the 1920x1038 film and
# the 1080p50 channel that stopped giving pictures after "out of memory"
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 10 "
   f"-c:v libx264 -preset ultrafast -bf 3 -refs 4 -g 50 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/nv1080x.ts")
sh(f"python3 {ROOT}/tests/ts_strip_vui.py {T}/nv1080x.ts {T}/nv1080.ts")
for name, ac in (("fast60", "-c:a aac -ac 2"), ("fast60_ac3", "-c:a ac3")):
    sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=60 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 8 "
       f"-c:v libx264 -preset ultrafast -bf 2 -x264-params b-pyramid=0 -g 60 -pix_fmt yuv420p {ac} -f mpegts {T}/{name}.ts")
# 0.5.0: two audio tracks, Turkish AAC and English AC-3 (TS with ISO 639 descriptors, MKV with Language)
for ext, fmt in (("ts", "mpegts"), ("mkv", "matroska")):
    sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 "
       f"-f lavfi -i sine=frequency=880:sample_rate=48000 -t 6 -map 0:v -map 1:a -map 2:a -c:v libx264 -g 25 -pix_fmt yuv420p "
       f"-c:a:0 aac -c:a:1 ac3 -metadata:s:a:0 language=tur -metadata:s:a:1 language=eng -f {fmt} {T}/hls/twoaudio.{ext}")
# 1.4.2: Opus and Vorbis sound (Matroska / WebM): H.264 + Opus stereo, H.264 + Vorbis 44.1 kHz, H.264 + Opus 5.1,
# and an Opus-only WebM (the radio case); with FFMPEG_PREFIX (opus, vorbis built in) they play
for name, ac in (("opus.mkv", "-c:a libopus -b:a 96k -ac 2 -ar 48000"), ("vorbis.mkv", "-c:a libvorbis -q:a 3 -ac 2 -ar 44100"),
                 ("opus51.mkv", "-c:a libopus -b:a 192k -ac 6 -ar 48000 -mapping_family 1")):
    sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 6 "
       f"-c:v libx264 -g 25 -pix_fmt yuv420p {ac} {T}/hls/{name}")
sh(f"ffmpeg -loglevel error -y -f lavfi -i sine=frequency=440:sample_rate=48000 -t 6 -c:a libopus -b:a 64k {T}/hls/opus_only.webm")
# 0.6.0: HLS with the sound in playlists of its own (#EXT-X-MEDIA): picture-only TS segments, Turkish sound as
# audio-only TS segments, English as packed AAC (.aac with an ID3 time stamp, as Apple's packager makes them;
# the times are those of the TS segments, which the HLS muxer moved)
os.makedirs(f"{T}/alt", exist_ok=True)
sh(f"ffmpeg -loglevel error -y -i {T}/s720g30.ts -an -c copy -copyts -f hls -hls_time 1 -hls_list_size 0 -hls_playlist_type vod "
   f"-hls_segment_filename {T}/alt/av%03d.ts {T}/alt/altv.m3u8")
sh(f"ffmpeg -loglevel error -y -i {T}/s720g30.ts -vn -c copy -copyts -f hls -hls_time 1 -hls_list_size 0 -hls_playlist_type vod "
   f"-hls_segment_filename {T}/alt/aa%03d.ts {T}/alt/alttr.m3u8")
sh(f"ffmpeg -loglevel error -y -i {T}/s720g30.ts -vn -c copy -f adts {T}/alt/all.aac")
st = subprocess.run(f"ffprobe -v error -select_streams a:0 -show_entries stream=start_pts -of csv=p=0 {T}/alt/aa000.ts",
                    shell=True, capture_output=True, text=True).stdout.strip()
apts = int(st.split()[0].split(",")[0]) if st else 126000
adts = open(f"{T}/alt/all.aac", "rb").read()
frames, i = [], 0
while i + 7 <= len(adts):
    ln = ((adts[i + 3] & 3) << 11) | (adts[i + 4] << 3) | (adts[i + 5] >> 5)
    frames.append(adts[i:i + ln]); i += ln
def id3_ts(pts):
    owner = b"com.apple.streaming.transportStreamTimestamp\0"
    body = owner + (pts & 0x1FFFFFFFF).to_bytes(8, "big")
    frame = b"PRIV" + len(body).to_bytes(4, "big") + b"\0\0" + body
    n = len(frame)
    size = bytes([(n >> 21) & 0x7F, (n >> 14) & 0x7F, (n >> 7) & 0x7F, n & 0x7F])
    return b"ID3\x04\x00\x00" + size + frame
per = 47                                                     # about 1 s of 48 kHz AAC frames
pl = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:1\n#EXT-X-MEDIA-SEQUENCE:0\n#EXT-X-PLAYLIST-TYPE:VOD\n"
for k in range(0, len(frames), per):
    seg = id3_ts(apts + k * 1024 * 90000 // 48000) + b"".join(frames[k:k + per])
    open(f"{T}/alt/ae{k // per:03d}.aac", "wb").write(seg)
    pl += f"#EXTINF:{len(frames[k:k + per]) * 1024 / 48000:.3f},\nae{k // per:03d}.aac\n"
open(f"{T}/alt/alten.m3u8", "w").write(pl + "#EXT-X-ENDLIST\n")
open(f"{T}/alt/altm.m3u8", "w").write("#EXTM3U\n"
    "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",LANGUAGE=\"tr\",NAME=\"Turkce\",DEFAULT=YES,AUTOSELECT=YES,URI=\"alttr.m3u8\"\n"
    "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",LANGUAGE=\"en\",NAME=\"English\",DEFAULT=NO,AUTOSELECT=YES,URI=\"alten.m3u8\"\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720,CODECS=\"avc1.640020,mp4a.40.2\",AUDIO=\"aud\"\naltv.m3u8\n")
for f in ("altv", "alttr"):                                  # live copies (no #EXT-X-ENDLIST): both start 3 s from the end
    open(f"{T}/alt/{f}_l.m3u8", "w").write(open(f"{T}/alt/{f}.m3u8").read().replace("#EXT-X-ENDLIST\n", "").replace("#EXT-X-PLAYLIST-TYPE:VOD\n", ""))
open(f"{T}/alt/altml.m3u8", "w").write("#EXTM3U\n"
    "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",LANGUAGE=\"tr\",NAME=\"Turkce\",DEFAULT=YES,URI=\"alttr_l.m3u8\"\n"
    "#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720,AUDIO=\"a\"\naltv_l.m3u8\n")
# 0.6.0: a 40 s film for the fast / slow line tests (the queues' sizes)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 40 "
   f"-c:v libx264 -g 50 -b:v 600k -pix_fmt yuv420p -c:a aac -ac 2 -f matroska {T}/hls/long.mkv")
# 0.6.0: 5.1 AAC (the Vita's decoder takes two channels; FFmpeg's aac decoder mixes it down) in TS, MKV, MP4
for ext, fmt in (("ts", "mpegts"), ("mkv", "matroska"), ("mp4", "mp4")):
    sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 6 "
       f"-c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -ac 6 -b:a 256k -f {fmt} {T}/hls/aac51.{ext}")
# 1.2: 5.1 AAC with six different tones (the Vita's 0x1008 decoder learns its channel order from them)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 "
   + "".join(f"-f lavfi -i sine=frequency={f}:sample_rate=48000 " for f in (300, 500, 700, 70, 1100, 1300)) +
   f"-filter_complex \"[1:a][2:a][3:a][4:a][5:a][6:a]join=inputs=6:channel_layout=5.1[a]\" -map 0:v -map \"[a]\" -t 6 "
   f"-c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -b:a 256k -f mpegts {T}/hls/aac51d.ts")
# 0.7.0: a film with two text subtitle tracks (Turkish SRT, English ASS "SDH")
open(f"{T}/hls/subs_tr.srt", "w").write("1\n00:00:01,000 --> 00:00:02,000\nBir\n\n2\n00:00:03,000 --> 00:00:04,000\nİki\n\n")
open(f"{T}/hls/subs_en.ass", "w").write("[Script Info]\nScriptType: v4.00+\n\n[V4+ Styles]\nFormat: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, Alignment, MarginL, MarginR, MarginV, Encoding\n"
    "Style: Default,Arial,16,&Hffffff,&Hffffff,&H0,&H0,0,0,0,0,100,100,0,0,1,1,0,2,10,10,10,0\n\n[Events]\nFormat: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n"
    "Dialogue: 0,0:00:01.00,0:00:02.00,Default,,0,0,0,,{\\i1}One{\\i0}\\Nline two\nDialogue: 0,0:00:03.00,0:00:04.00,Default,,0,0,0,,Two\n")
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -i {T}/hls/subs_tr.srt -i {T}/hls/subs_en.ass "
   f"-map 0 -map 1 -map 2 -map 3 -t 5 -c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -ac 2 -c:s:0 srt -c:s:1 ass "
   f"-metadata:s:s:0 language=tur -metadata:s:s:1 language=eng -metadata:s:s:1 title=SDH {T}/hls/subs.mkv")
# 1.3: the same film with Turkish sound (automatic subtitles stay off)
sh(f"ffmpeg -loglevel error -y -i {T}/hls/subs.mkv -map 0 -c copy -metadata:s:a:0 language=tur {T}/hls/subs_trau.mkv")
# 1.0: a stream whose 33-bit TS clock wraps after about 6 s (2^33 / 90000 = 95443.7 s)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 12 "
   f"-c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -ac 2 -output_ts_offset 95436 -f mpegts {T}/wrap.ts")
M = f"{ROOT}/tests/mock_rt"
# with FFMPEG_PREFIX (an FFmpeg with the ac3/eac3 decoders, see run_a52_test.py) the AC-3 audio is decoded too
FP = os.environ.get("FFMPEG_PREFIX", "")
A52 = f"-DHAVE_A52 -I{FP}/include" if FP and os.path.exists(f"{FP}/lib/libavcodec.a") else ""
A52L = (f"{FP}/lib/libavcodec.a " + (f"{FP}/lib/libswresample.a " if os.path.exists(f"{FP}/lib/libswresample.a") else "") +
        f"{FP}/lib/libavutil.a") if A52 else ""
print("AC-3 decoding:", "with FFmpeg from " + FP if A52 else "not built in")
sh(f"gcc -O1 -g -fsanitize=address,undefined -Wall -Wextra -pthread -DSTALL_US=1500000ULL {A52} -I{ROOT}/src -I{M} "
   f"{ROOT}/tests/test_tsplayer.c {ROOT}/src/tsplayer.c {ROOT}/src/hevcdec.c {ROOT}/src/repeat.c {ROOT}/src/spsfix.c {ROOT}/src/tsdemux.c {ROOT}/src/hevcutil.c {ROOT}/src/mkvdemux.c {ROOT}/src/flvdemux.c {ROOT}/src/mpadec.c {ROOT}/src/a52dec.c {ROOT}/src/audiofx.c {ROOT}/src/aac51.c {ROOT}/src/vsurr.c {ROOT}/src/hls.c {ROOT}/src/dash.c {ROOT}/src/hlsaes.c {ROOT}/src/swvdec.c {ROOT}/src/avidemux.c {ROOT}/src/psdemux.c {ROOT}/src/pgs.c {ROOT}/src/curlio.c {ROOT}/src/vod.c {ROOT}/src/srt.c {M}/mock_rt.c {A52L} -lm -o {T}/test_tsplayer")
# 1.2.1: a channel whose picture size changes on the way (720p, then 1024x576, then 720p again)
sh(f"ffmpeg -loglevel error -y {SRC.format(s='1024x576', r=30)} -c:v libx264 -profile:v high -bf 3 -g 30 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/s576.ts")
sh(f"ffmpeg -loglevel error -y -i \"concat:{T}/s720g30.ts|{T}/s576.ts|{T}/s720g30.ts\" -c copy -f mpegts {T}/sizechange.ts")
# 1.2.4o: 1080p with a level far too small in its SPS (two channels on the device)
sh(f"ffmpeg -loglevel error -y {SRC.format(s='1920x1080', r=25)} -t 4 -c:v libx264 -profile:v high -level 1.3 -refs 1 -g 25 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/lv13.ts")
r = subprocess.run(f"{T}/test_tsplayer {T}/s720.ts {T}/s1080.ts {T}/hevc.ts {T}/midgop.ts {T}/dropped.ts "
                   f"{T}/opengop_mid.ts {T}/audio.ts {T}/scrambled.ts {T}/alate.ts {T}/aearly.ts {T}/mono441.ts {T}/ac3.ts {T}/bframes.mkv {T}/s1080.ts {T}/mp2.ts {T}/hls {T}/film.mp4 {T}/film.mkv {T}/film.ts {T}/film.flv {T}/s720.flv {T}/i1080.ts {T}/glitch.ts {T}/aacmain.ts {T}/fast60.ts {T}/fast60_ac3.ts {T}/aahead.ts {T}/hls2 {T}/hls3 {T}/hls4 {T}/f1080_60.ts {T}/wrap.ts {T}/f1080_50.ts {T}/f1080_50p.ts {T}/nv1080.ts {T}/sizechange.ts {T}/lv13.ts",
                   shell=True, capture_output=True, text=True)
print(r.stdout); print(r.stderr[-4000:])
sys.exit(r.returncode)
