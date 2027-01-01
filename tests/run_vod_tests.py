#!/usr/bin/env python3
"""Tests src/vod.c (films and episodes: MP4 / MKV / TS files, length and seeking). Needs gcc, ffmpeg."""
import os, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
T = tempfile.mkdtemp(prefix="vod_")
def sh(c):
    r = subprocess.run(c, shell=True, capture_output=True, text=True)
    if r.returncode: print(r.stdout, r.stderr[-3000:]); sys.exit(1)
    return r
LEN = 60
SRC = (f"-f lavfi -i testsrc2=size=320x240:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t {LEN} "
       "-c:v libx264 -profile:v high -bf 2 -g 50 -keyint_min 50 -sc_threshold 0 -pix_fmt yuv420p -c:a aac -ac 2")
sh(f"ffmpeg -loglevel error -y {SRC} {T}/end.mp4")
sh(f"ffmpeg -loglevel error -y {SRC} -movflags +faststart {T}/start.mp4")
sh(f"ffmpeg -loglevel error -y {SRC} -cluster_time_limit 1000 {T}/film.mkv")
sh(f"ffmpeg -loglevel error -y {SRC} -f mpegts {T}/film.ts")
with open(f"{T}/subs.srt", "w", encoding="utf-8") as f:
    f.write("1\n00:00:01,000 --> 00:00:03,000\nMerhaba dünya\n\n2\n00:00:25,000 --> 00:00:27,500\nİkinci\nsatır\n\n"
            "3\n00:00:40,000 --> 00:00:42,000\nSon satır\n\n")
SRCI, SRCO = SRC.split(" -c:v ", 1)
sh(f"ffmpeg -loglevel error -y {SRCI.replace(f' -t {LEN}', '')} -i {T}/subs.srt -t {LEN} -c:v {SRCO} -map 0:v -map 1:a -map 2:s -c:s mov_text -metadata:s:s:0 language=tur "
   f"-movflags +faststart {T}/sub.mp4")
sh(f"{sys.executable} {ROOT}/tests/mkv_audio_cues.py {T}/film.mkv {T}/acues.mkv")   # 1.2.4s
# 1.2.6: a film of 14 Mbit/s with clusters of 5 s (8 MB and more), its index at the end; and chapters
with open(f"{T}/ch.txt", "w", encoding="utf-8") as f:
    f.write(";FFMETADATA1\n")
    for a, b, t in ((0, 20, "Açılış"), (20, 45, "Ortası"), (45, 60, "Ç" * 60)): f.write(f"[CHAPTER]\nTIMEBASE=1/1\nSTART={a}\nEND={b}\ntitle={t}\n")
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 240 -vf noise=alls=60:allf=t "
   f"-c:v libx264 -preset ultrafast -b:v 14M -minrate 14M -maxrate 14M -bufsize 14M -g 125 -pix_fmt yuv420p -c:a aac -ac 2 -cluster_time_limit 5000 -cluster_size_limit 30000000 {T}/big.mkv")
sh(f"ffmpeg -loglevel error -y -i {T}/film.mkv -i {T}/ch.txt -map 0 -map_metadata 1 -map_chapters 1 -c copy {T}/ch.mkv")
sh(f"ffmpeg -loglevel error -y -i {T}/film.mkv -i {T}/ch.txt -map 0 -map_metadata 1 -map_chapters 1 -c copy {T}/ch.mp4")
sh(f"gcc -O1 -g -fsanitize=address,undefined -Wall -Wextra -I{ROOT}/src {ROOT}/tests/test_vod.c {ROOT}/src/vod.c "
   f"{ROOT}/src/mkvdemux.c {ROOT}/src/tsdemux.c {ROOT}/src/hevcutil.c -o {T}/test_vod")
r = subprocess.run(f"{T}/test_vod {LEN * 1000} {T}/end.mp4 {T}/start.mp4 {T}/film.mkv {T}/film.ts {T}/sub.mp4 {T}/acues.mkv {T}/big.mkv {T}/ch.mkv {T}/ch.mp4", shell=True, capture_output=True, text=True)
print(r.stdout); print(r.stderr[-4000:])
sys.exit(r.returncode)
