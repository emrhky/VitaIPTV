#!/usr/bin/env python3
"""tsplayer over real HTTPS (libcurl + OpenSSL) against a local server: a plain stream and HLS.
   Needs gcc, ffmpeg, openssl (the TLS itself is third_party/mbedtls)."""
import os, ssl, subprocess, sys, tempfile, threading, time
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from functools import partial
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mbedtls_pc
MCF, MLIB = mbedtls_pc.build()
T = tempfile.mkdtemp(prefix="tsps_")
def sh(c):
    r = subprocess.run(c, shell=True, capture_output=True, text=True)
    if r.returncode: print(r.stdout, r.stderr[-3000:]); sys.exit(1)
sh(f"ffmpeg -loglevel error -y -f lavfi -i testsrc2=size=1280x720:rate=30 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 5 "
   f"-c:v libx264 -profile:v high -bf 3 -g 60 -pix_fmt yuv420p -c:a aac -ac 2 -f mpegts {T}/s720.ts")
os.makedirs(f"{T}/hls")
sh(f"ffmpeg -loglevel error -y -i {T}/s720.ts -c copy -f hls -hls_time 1 -hls_list_size 0 -hls_playlist_type vod "
   f"-hls_segment_filename {T}/hls/seg%03d.ts {T}/hls/index.m3u8")
os.makedirs(f"{T}/one")                      # 1.2.10: fMP4 HLS as parts of one file
sh(f"ffmpeg -loglevel error -y -i {T}/s720.ts -c copy -bsf:a aac_adtstoasc -f hls -hls_segment_type fmp4 -hls_flags single_file -hls_time 1 -hls_list_size 0 -hls_playlist_type vod "
   f"-hls_segment_filename {T}/one/one.mp4 {T}/one/index.m3u8")
VSRC = ("-f lavfi -i testsrc2=size=640x360:rate=25 -f lavfi -i sine=frequency=440:sample_rate=48000 -t 12 "
        "-c:v libx264 -bf 2 -g 25 -keyint_min 25 -sc_threshold 0 -pix_fmt yuv420p -c:a aac -ac 2")
sh(f"ffmpeg -loglevel error -y {VSRC} {T}/film.mp4")
sh(f"ffmpeg -loglevel error -y {VSRC} {T}/film.mkv")
# 1.2.2: AES-128 HLS (the key named in the playlist): without an IV (the sequence number) and with one; a key that is missing
for name, iv in (("aes", ""), ("aesiv", "\n0a1b2c3d4e5f60718293a4b5c6d7e8f9")):
    os.makedirs(f"{T}/{name}")
    open(f"{T}/{name}/key.bin", "wb").write(bytes(range(16, 32)))
    open(f"{T}/{name}/ki.txt", "w").write(f"key.bin\n{T}/{name}/key.bin{iv}\n")
    sh(f"ffmpeg -loglevel error -y -i {T}/s720.ts -c copy -f hls -hls_time 1 -hls_list_size 0 -hls_playlist_type vod "
       f"-hls_key_info_file {T}/{name}/ki.txt -hls_segment_filename {T}/{name}/seg%03d.ts {T}/{name}/index.m3u8")
open(f"{T}/aes/nokey.m3u8", "w").write(open(f"{T}/aes/index.m3u8").read().replace('URI="key.bin"', 'URI="gone.bin"'))
open(f"{T}/hls/master.m3u8", "w").write("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=2500000,RESOLUTION=1280x720\nindex.m3u8\n")
sh(f"openssl req -x509 -newkey rsa:2048 -nodes -keyout {T}/k.pem -out {T}/c.pem -days 2 -subj /CN=localhost")
STALLED = []                                # 0.6.0: /stall/...: the first request into the film's middle sends a little, then nothing
class Quiet(SimpleHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):                       # "Range: bytes=a-b" for films, like nginx
        rng = self.headers.get("Range")
        stall = self.path.startswith("/stall/")
        if stall: self.path = self.path[6:]
        path = self.translate_path(self.path)
        if not rng or not os.path.isfile(path): return super().do_GET()
        size = os.path.getsize(path)
        a, _, b = rng.split("=", 1)[1].partition("-")
        a = int(a); b = int(b) if b else size - 1
        b = min(b, size - 1)
        self.send_response(206)
        self.send_header("Content-Length", str(b - a + 1))
        self.send_header("Content-Range", f"bytes {a}-{b}/{size}")
        self.end_headers()
        if stall and not STALLED and size * 3 // 10 < a < size * 9 // 10:
            STALLED.append(a)
            with open(path, "rb") as f:
                f.seek(a)
                try: self.wfile.write(f.read(10000)); self.wfile.flush()
                except Exception: pass
            time.sleep(25)                  # (the player gives up on this request and asks again)
            return
        with open(path, "rb") as f:
            f.seek(a)
            left = b - a + 1
            try:
                while left > 0:
                    d = f.read(min(65536, left))
                    if not d: break
                    self.wfile.write(d); left -= len(d)
            except (BrokenPipeError, ConnectionResetError, ssl.SSLError): pass
srv = ThreadingHTTPServer(("127.0.0.1", 0), partial(Quiet, directory=T))
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(f"{T}/c.pem", f"{T}/k.pem")
srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
threading.Thread(target=srv.serve_forever, daemon=True).start()
# 0.6.0: the same files over plain http:// (through our own socket too)
psrv = ThreadingHTTPServer(("127.0.0.1", 0), partial(Quiet, directory=T))
threading.Thread(target=psrv.serve_forever, daemon=True).start()
# 1.2.11: a server that keeps its connections open: an HLS film's requests go over a few of them
CONNS = []
class Keep(Quiet):
    protocol_version = "HTTP/1.1"
    def setup(self): CONNS.append(0); super().setup()
    def do_GET(self): CONNS[-1] += 1; super().do_GET()
ksrv = ThreadingHTTPServer(("127.0.0.1", 0), partial(Keep, directory=T)); ksrv.daemon_threads = True
ksrv.socket = ctx.wrap_socket(ksrv.socket, server_side=True)
threading.Thread(target=ksrv.serve_forever, daemon=True).start()
M = f"{ROOT}/tests/mock_rt"
sh(f"gcc -O1 -g -fsanitize=address,undefined -Wall -Wextra -pthread {MCF} -DSTALL_US=1500000ULL -I{ROOT}/src -I{M} "
   f"{ROOT}/tests/test_tsplayer.c {ROOT}/src/tsplayer.c {ROOT}/src/hevcdec.c {ROOT}/src/repeat.c {ROOT}/src/spsfix.c {ROOT}/src/tsdemux.c {ROOT}/src/hevcutil.c {ROOT}/src/mkvdemux.c {ROOT}/src/flvdemux.c {ROOT}/src/mpadec.c {ROOT}/src/a52dec.c {ROOT}/src/audiofx.c {ROOT}/src/aac51.c {ROOT}/src/vsurr.c {ROOT}/src/hls.c {ROOT}/src/dash.c {ROOT}/src/hlsaes.c {ROOT}/src/swvdec.c {ROOT}/src/avidemux.c {ROOT}/src/psdemux.c {ROOT}/src/pgs.c "
   f"{ROOT}/src/curlio.c {ROOT}/src/vod.c {ROOT}/src/srt.c {M}/mock_rt.c {MLIB} -lm -o {T}/test_https")
env = dict(os.environ, HTTPS_BASE=f"https://127.0.0.1:{srv.server_address[1]}",
           HTTPS_KEEP=f"https://127.0.0.1:{ksrv.server_address[1]}", HTTP_BASE=f"http://127.0.0.1:{psrv.server_address[1]}")
r = subprocess.run([f"{T}/test_https"], capture_output=True, text=True, env=env, timeout=300)
print(r.stdout); print(r.stderr[-3000:])
print(f"HLS film over kept connections: {sum(CONNS)} requests, {len(CONNS)} connections")
sys.exit(r.returncode or not (sum(CONNS) >= 10 and len(CONNS) <= 4))
