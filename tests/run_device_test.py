#!/usr/bin/env python3
"""1.2.17: "Videos on the Vita" (the places, the search for all videos) and "All folders" (tests/test_device.c)."""
import os, shutil, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
T = tempfile.mkdtemp(prefix="dev_")
s = open(f"{ROOT}/src/app/device.c", encoding="utf-8").read()
open(f"{T}/device_part.h", "w", encoding="utf-8").write(s[s.index("#define DEV_MAX"):s.index("static const char *dev_home_line")])
open(f"{T}/access_part.h", "w", encoding="utf-8").write(open(f"{ROOT}/src/app/access.c", encoding="utf-8").read())
big = b"x" * 300000
def put(p, d=big):
    os.makedirs(os.path.dirname(f"{T}/v/{p}"), exist_ok=True)
    open(f"{T}/v/{p}", "wb").write(d)
put("ux0/film.mkv"); put("ux0/note.txt"); put("ux0/video/a/b/c/deep.avi"); put("ux0/video/small.mp4", b"x"); put("ux0/data/VitaIPTV/my.ts"); put("ux0/app/PCSE1/game.mp4")
put("ux0/picture/CAMERA/cam.mp4"); put("ux0/license/x"); put("ux0/music/song.mp3"); put("photo0/CAMERA/cam.mp4"); put("music0/song.mp3"); put("uma0/x/card.ts")
deep = "ux0/data/" + "/".join("d%02d" % i for i in range(14)); put(deep + "/too_deep.mkv"); put("ux0/data/" + "n" * 200 + "/" + "m" * 200 + "/long.mkv")
r = subprocess.run(f"gcc -g -fsanitize=address,undefined -Wall -Wno-unused-function -Wno-unused-variable -Wno-format-truncation -I{T} {ROOT}/tests/test_device.c -o {T}/t && {T}/t {T}/v 5", shell=True, capture_output=True, text=True)
print(r.stdout[-3000:], r.stderr[-3000:])
shutil.rmtree(T, ignore_errors=True)
sys.exit(r.returncode)
