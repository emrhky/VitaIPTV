#!/usr/bin/env python3
"""SPS fix test (PC): an x264 stream gets its VUI removed (like the 720p channels whose SPS has no
bitstream_restriction); tests/test_spsfix adds the restriction back. ffmpeg must decode the same pictures
and see the restriction; a stream that has it stays byte for byte the same. Needs gcc and ffmpeg."""
import os, subprocess, sys, tempfile
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
T = tempfile.mkdtemp(prefix="spsfix_")
def sh(c): subprocess.run(c, shell=True, check=True)
def out(c): return subprocess.run(c, shell=True, check=True, capture_output=True, text=True).stdout + \
                   subprocess.run(c, shell=True, capture_output=True, text=True).stderr

sh(f"gcc -O1 -Wall -Wextra -fsanitize=address,undefined -I{ROOT}/src {ROOT}/tests/test_spsfix.c {ROOT}/src/spsfix.c -o {T}/tsf")
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -t 4 -c:v libx264 -profile:v main "
   f"-bf 2 -refs 2 -g 50 -pix_fmt yuv420p {T}/x.h264")

sys.path.insert(0, os.path.join(ROOT, "tests"))
from strip_vui import strip
open(f"{T}/novui.h264", "wb").write(strip(open(f"{T}/x.h264", "rb").read()))

print(out(f"{T}/tsf {T}/x.h264 {T}/x_fix.h264").strip())
assert open(f"{T}/x.h264", "rb").read() == open(f"{T}/x_fix.h264", "rb").read(), "a stream with the restriction changed"
# 1.2.4y: a stream tagged BT.709 (video_signal_type in the VUI: 4 bits, then colour description): read 5 bits, the
# rest of the VUI was misread, its restriction not seen and the SPS "fixed" (changed) for nothing
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -t 2 -c:v libx264 -profile:v main -bf 2 -refs 2 "
   f"-g 50 -pix_fmt yuv420p -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv {T}/c.h264")
print(out(f"{T}/tsf {T}/c.h264 {T}/c_fix.h264").strip())
assert open(f"{T}/c.h264", "rb").read() == open(f"{T}/c_fix.h264", "rb").read(), "a BT.709 stream with the restriction changed"
res = out(f"{T}/tsf {T}/novui.h264 {T}/fix.h264").strip(); print(res)
import re
m = re.search(r"sps (\d+), changed (\d+), reorder (\d+)", res)
assert m and int(m.group(1)) > 0 and m.group(1) == m.group(2), res
tr = out(f"ffmpeg -i {T}/fix.h264 -c:v copy -bsf:v trace_headers -frames:v 1 -f null -")
assert "bitstream_restriction_flag                                  1 = 1" in tr and "max_dec_frame_buffering" in tr
warn = out(f"ffmpeg -v warning -i {T}/fix.h264 -f null -").strip()
assert not warn, warn
a = [l for l in out(f"ffmpeg -loglevel error -i {T}/x.h264 -f framemd5 -").splitlines() if l and l[0] != '#']
b = [l for l in out(f"ffmpeg -loglevel error -i {T}/fix.h264 -f framemd5 -").splitlines() if l and l[0] != '#']
assert len(a) == 100 and a == b, (len(a), len(b))
print(f"same {len(b)} pictures, restriction added")

# 0.4.0, the second try (Ciftci TV: NAL HRD + pic_struct + buffering period / picture timing SEI, no
# restriction): HRD and pic_struct out, restriction in, SEI out; the pictures stay the same
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -t 4 -c:v libx264 -profile:v main -bf 2 "
   f"-b-pyramid none -refs 2 -g 50 -b:v 1200k -maxrate 1200k -bufsize 600k -x264-params nal-hrd=vbr:pic-struct=1 "
   f"-pix_fmt yuv420p {T}/h.h264")
tr = out(f"ffmpeg -i {T}/h.h264 -c:v copy -bsf:v trace_headers -frames:v 1 -f null -")
assert "nal_hrd_parameters_present_flag                             1 = 1" in tr and "pic_struct_present_flag                                     1 = 1" in tr, "x264 gave no HRD"
info = out(f"{T}/tsf {T}/h.h264 {T}/h_same.h264").strip(); print(info)
assert "nal_hrd 1" in info and "pic_struct 1" in info and "restriction 1" in info and "changed 0" in info
assert open(f"{T}/h.h264", "rb").read() == open(f"{T}/h_same.h264", "rb").read()
res = out(f"{T}/tsf {T}/h.h264 {T}/h_drop.h264 -t").strip(); print(res)
m = re.search(r"sps (\d+), changed (\d+), reorder (-?\d+), sei left out (\d+)", res)
assert m and m.group(1) == m.group(2) and int(m.group(4)) >= 100, res
tr = out(f"ffmpeg -i {T}/h_drop.h264 -c:v copy -bsf:v trace_headers -frames:v 1 -f null -")
assert "nal_hrd_parameters_present_flag                             0 = 0" in tr
assert "pic_struct_present_flag                                     0 = 0" in tr
assert "bitstream_restriction_flag                                  1 = 1" in tr and "nal_unit_type                                           00110 = 6" not in tr
warn = out(f"ffmpeg -v warning -i {T}/h_drop.h264 -f null -").strip()
assert not warn, warn
a = [l for l in out(f"ffmpeg -loglevel error -i {T}/h.h264 -f framemd5 -").splitlines() if l and l[0] != '#']
b = [l for l in out(f"ffmpeg -loglevel error -i {T}/h_drop.h264 -f framemd5 -").splitlines() if l and l[0] != '#']
assert len(a) == 100 and a == b, (len(a), len(b))
# the same with a stream without the restriction (as the channel): it is added
print("timing dropped, same pictures")
# 1.2.4o: 1920x1080 with a level far too small (on the device: 1.3 and 2.1; the HD decoder refused the pictures):
# the level becomes 4.1, nothing else changes (same pictures); a right level (4.2, 720p at 3.1) stays as it is
for lv, want in (("1.3", 41), ("2.1", 41), ("4.2", 0)):
    sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1920x1080:rate=25 -t 2 -c:v libx264 -profile:v high "
       f"-level {lv} -refs 1 -g 25 -pix_fmt yuv420p {T}/l.h264")
    tr = out(f"ffmpeg -i {T}/l.h264 -c:v copy -bsf:v trace_headers -frames:v 1 -f null -")
    have = int(re.search(r"level_idc\s+[01]+ = (\d+)", tr).group(1))
    res = out(f"{T}/tsf {T}/l.h264 {T}/l_fix.h264 -l").strip(); print(f"level {lv} (SPS {have}):", res.replace(chr(10), "; "))
    assert "mbs 120x68" in res, res
    tr = out(f"ffmpeg -i {T}/l_fix.h264 -c:v copy -bsf:v trace_headers -frames:v 1 -f null -")
    got = int(re.search(r"level_idc\s+[01]+ = (\d+)", tr).group(1))
    if want:
        assert got == want and "changed 0" not in res, (got, res)
        a = [l for l in out(f"ffmpeg -loglevel error -i {T}/l.h264 -f framemd5 -").splitlines() if l and l[0] != '#']
        b = [l for l in out(f"ffmpeg -loglevel error -i {T}/l_fix.h264 -f framemd5 -").splitlines() if l and l[0] != '#']
        assert len(a) == 50 and a == b, (len(a), len(b))
    else:
        assert got == have and open(f"{T}/l.h264", "rb").read() == open(f"{T}/l_fix.h264", "rb").read()
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=25 -t 1 -c:v libx264 -level 3.1 -pix_fmt yuv420p {T}/l7.h264")
res = out(f"{T}/tsf {T}/l7.h264 {T}/l7_fix.h264 -l").strip()
assert "changed 0" in res and open(f"{T}/l7.h264", "rb").read() == open(f"{T}/l7_fix.h264", "rb").read(), res
print("level fix: 1.3 and 2.1 at 1080p -> 4.1, same pictures; 4.2 and 720p 3.1 unchanged")
print("ALL SPSFIX TESTS PASSED")
