#!/usr/bin/env python3
"""1.2.7: web pages' own JavaScript: the page browser (src/jsweb.c, src/js/browser.js, QuickJS) with small pages written
   here, then load_web (src/app/loading.c) with the real downloader against a local server. Needs gcc.
   JSW_PAGES=DIR: also every DIR/*.html there must give a video (pages with real libraries, not in the repository)."""
import json, os, re, subprocess, sys, tempfile, threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mbedtls_pc
T = tempfile.mkdtemp(prefix="jsw_")
bad = 0
def cc(cmd):
    c = subprocess.run(cmd, shell=True, capture_output=True, text=True)
    if c.returncode: print(c.stdout, c.stderr[-4000:]); sys.exit(1)
def check(name, ok, out=""):
    global bad
    print(("ok    " if ok else "FAIL  ") + name)
    if not ok: bad += 1; print(out[-3000:])
if subprocess.run([sys.executable, f"{ROOT}/tools/js2h.py", "--check"]).returncode: sys.exit(1)
Q = f"{ROOT}/third_party/quickjs"
ps = [subprocess.Popen(f"gcc -c -std=gnu11 -O2 -w -D_GNU_SOURCE -include {Q}/qjs_port.h {Q}/{f}.c -o {T}/{f}.o", shell=True) for f in ("quickjs", "libregexp", "libunicode", "dtoa")]
if any(p.wait() for p in ps): sys.exit(1)
QO = " ".join(f"{T}/{f}.o" for f in ("quickjs", "libregexp", "libunicode", "dtoa"))
SAN = "-O1 -g -fsanitize=address,undefined -std=gnu99 -Wall -D_GNU_SOURCE -DHAVE_JS"
cc(f"gcc {SAN} -I{Q} {ROOT}/tests/test_jsweb.c {ROOT}/src/jsweb.c {ROOT}/src/websrc.c {ROOT}/src/iptv.c {QO} -lm -lpthread -o {T}/t")

# ---- pages (site.test); cdn.test has a playlist with two qualities ----
MASTER = '#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=800000,CODECS="avc1.42e01e,mp4a.40.2"\nlow/index.m3u8\n'
F = {"@cdn.test/v/master.m3u8": MASTER, "@cdn.test/v/low/index.m3u8": "#EXTM3U\n#EXTINF:6,\ns0.ts\n#EXT-X-ENDLIST\n",
     "api/s.json": '{"title":"Film","stream":"https://cdn.test/v/master.m3u8","file":"/m/film.mp4?a=1&b=2"}',
     "api/tok.post": '{"stream":"https://cdn.test/v/master.m3u8"}', "api/tok.need": "x-key: k1",
     "lib/m.js": "export const j = async u => (await fetch(u)).json(); export default class { static #n = 1; get n() { return this.constructor.#n; } }",
     "lib/late.js": "export function play(u) { document.querySelector('video').src = u; }",
     "lib/chunk.js": "window.onChunk(3);", "jsonp.js": "cb({u:'https://cdn.test/v/master.m3u8'})",
     "need.js": "", "need.js.need": "never"}
S = "fetch('/api/s.json').then(r=>r.json())"
HLS, MP4 = "video hls https://cdn.test/v/master.m3u8", "video file https://site.test/m/film.mp4?a=1&b=2"
P = {
 # name: (body, lines that must be in the answer, lines that must not)
 "fetch": (f"<div id=p></div><script>{S}.then(j=>{{const v=document.createElement('video');v.src=j.file;p.append(v)}})</script>", [MP4], []),
 "xhr_post": ("<button class=big-play-button>x</button><video id=v></video><script>document.querySelector('.big-play-button').onclick=()=>{const x=new XMLHttpRequest;x.open('POST','/api/tok');x.setRequestHeader('X-Key','k1');x.responseType='json';x.onload=()=>{v.src=x.response.stream};x.send(JSON.stringify({id:5}))}</script>", [HLS], []),
 "module": ("<video></video><script type=module>import K,{j} from '/lib/m.js';const a=await j('/api/s.json');if(new K().n===1&&import.meta.url.includes('site.test')){(await import('./lib/late.js')).play(a.stream)}</script>", [HLS], []),
 "importmap": ("<script type=importmap>{\"imports\":{\"m\":\"/lib/m.js\"}}</script><video></video><script type=module>import {j} from 'm';document.querySelector('video').src=(await j('/api/s.json')).stream</script>", [HLS], []),
 "chunks": ("<video></video><script>onChunk=n=>{if(n===3&&s.async)document.querySelector('video').setAttribute('src','https://cdn.test/v/master.m3u8')};const s=document.createElement('script');s.async=true;s.src='/lib/chunk.js';s.onload=()=>{loaded=1};document.head.appendChild(s)</script>", [HLS], []),
 "jsonp": ("<video id=v></video><script>function cb(o){v.innerHTML='<source type=\"application/x-mpegURL\" src=\"'+o.u+'\">'}document.write('<scr'+'ipt src=\"/jsonp.js\"></scr'+'ipt>')</script>", [HLS], []),
 "mse": ("<video id=v></video><script>const m=new MediaSource;m.addEventListener('sourceopen',async()=>{m.addSourceBuffer('video/mp4; codecs=\"avc1.42E01E\"');const t=await(await fetch('https://cdn.test/v/master.m3u8')).text();fetch(new URL(t.split('\\n')[2],'https://cdn.test/v/'))});v.src=URL.createObjectURL(m)</script>", [HLS], ["low/index"]),
 "element": ("<my-v data-u='https://cdn.test/v/master.m3u8'></my-v><template id=t><video></video></template><script>customElements.define('my-v',class extends HTMLElement{static observedAttributes=['data-u'];attributeChangedCallback(k,a,b){this.u=b}connectedCallback(){const s=this.attachShadow({mode:'open'});s.append(document.importNode(t.content,true));s.querySelector('video').src=this.u}})</script>", [HLS], []),
 "seen": ("<div class=lazy></div><script>new IntersectionObserver((e,o)=>{if(e[0].isIntersecting){o.disconnect();e[0].target.innerHTML='<video src=/m/film.mp4?a=1&amp;b=2></video>'}}).observe(document.querySelector('div.lazy'));new MutationObserver(()=>{window.mo=1}).observe(document.body,{childList:true,subtree:true})</script>", [MP4], []),
 "late": ("<script>let n=0;const i=setInterval(()=>{if(++n===8){clearInterval(i);const f=document.createElement('iframe');f.src='//player.test/e/5';document.body.appendChild(f)}},1000)</script>", ["frame https://player.test/e/5"], ["video"]),
 "go": ("<script>setTimeout(()=>{location.href='/next?x=1'},500)</script>", ["frame https://site.test/next?x=1"], []),
 "cookie": ("<video id=v></video><script>document.cookie='a=1; path=/';localStorage.setItem('k','m3u8');if(document.cookie==='a=1'&&localStorage.k==='m3u8')v.src='https://cdn.test/v/master.'+localStorage.getItem('k')</script>", [HLS], []),
 "legacy": ("<video id=v></video><script>/(\\w+)\\.m3u8/.test('x/master.m3u8');v.src='https://cdn.test/v/'+RegExp.$1+'.m3u8'</script>", [HLS], []),
 "dom": ("<ul><li class='a b'>1<li id=two>2<li>3</ul><p>x<p>y<table><tr><td>1<td>2</table><video id=v></video><script>const q=s=>document.querySelectorAll(s).length;const e=document.createElement('div');e.innerHTML='<a href=\"/x?y\">&lt;t&gt;</a><!--c--><br>';"
         "const ok=[q('ul>li')===3,q('li.a.b:first-child')===1,q('li:nth-child(2n+1)')===2,q('#two~li')===1,q('li:not(.a)')===2,q('p')===2,q('td+td')===1,q('[id^=tw i]')===1,e.firstChild.href==='https://site.test/x?y',e.textContent==='<t>',e.childNodes.length===3,e.outerHTML==='<div><a href=\"/x?y\">&lt;t&gt;</a><!--c--><br></div>',"
         "new URL('../c?d#e','https://h.test/a/b/x').href==='https://h.test/a/c?d#e',new URLSearchParams('a=1&b=%20x').get('b')===' x',atob(btoa('hey'))==='hey',e.cloneNode(true).querySelector('a').closest('div')!==e,new TextDecoder().decode(new TextEncoder().encode('çğ€'))==='çğ€'];console.warn(JSON.stringify(ok));if(ok.every(Boolean))v.src='https://cdn.test/v/master.m3u8'</script>", [HLS], []),
 "gate": ("<script>const s=document.createElement('script');s.src='/need.js';s.onerror=()=>{const v=document.createElement('video');v.src='/m/film.mp4?a=1&b=2'};document.head.append(s)</script>", [MP4], []),
 "drm": ("<script>navigator.requestMediaKeySystemAccess('com.widevine.alpha',[{}]).catch(()=>{})</script>", ["drm"], ["video"]),
 "robot": ("<script src='https://challenges.cloudflare.com/turnstile/v0/api.js'></script><script>fetch('/cdn-cgi/challenge-platform/scripts/jsd/main.js').catch(()=>{})</script>", ["robot", "requests 0"], ["video"]),
 "lan": ("<script>for(const h of ['192.168.1.1','127.0.0.1:8090','10.0.0.2','localhost','[::1]','0x7f.1','2130706433','router','u@172.16.0.1'])fetch('http://'+h+'/a.json').catch(()=>{});const v=document.createElement('video');v.src='http://192.168.1.9/x.m3u8'</script>", ["requests 0"], ["video"]),
 "blob": ("<video id=v></video><script>v.src=URL.createObjectURL(new Blob(['#EXTM3U'],{type:'application/vnd.apple.mpegurl'}))</script>", ["blob"], ["video"]),
 "none": ("<script>setInterval(()=>{},10)</script>", ["ended finished"], ["video"]),
 "loop": ("<script>while(1){}</script>", ["ended time"], []),
 "loop2": ("<script>const f=()=>{Promise.resolve().then(f)};f()</script>", ["ended time"], []),
 "memory": ("<script>const a=[];while(1)a.push(new Array(1000).fill(7))</script>", ["ended memory"], []),
 "deep": ("<script>function f(){return f()+1}try{f()}catch(e){fetch('/m/film.mp4?a=1&b=2').catch(()=>{})}</script><script>JSON.parse('['.repeat(300000))</script>", [MP4], []),
 "broken": ("<div <p class='a <script>x</scr <<<>>&#xffffffff; </nope><video src=/m/film.mp4?a=1&b=2", [], []),
}
for n, c in F.items():
    p = f"{T}/s/{n}"; os.makedirs(os.path.dirname(p), exist_ok=True); open(p, "w").write(c)
for n, (b, want, no) in P.items():
    open(f"{T}/s/{n}.html", "w").write(f"<!doctype html><html><head><title>T</title></head><body>{b}</body></html>")
    env = dict(os.environ, MAXMS="2500", MEMMB="24")
    r = subprocess.run([f"{T}/t", f"{T}/s", f"{n}.html", "-v"], capture_output=True, text=True, env=env, timeout=120)
    out = "\n".join(l for l in r.stdout.split("\n") if not l.startswith("  "))
    check(n, r.returncode == 0 and all(w in out for w in want) and not any(re.search(rf"^{re.escape(w)} ", out, re.M) or (w not in ("video",) and w in out) for w in no), r.stdout + r.stderr)
r = subprocess.run([f"{T}/t", f"{T}/s", "fetch.html"], capture_output=True, text=True, env=dict(os.environ, STOPAT="1"))
check("stopped by the user", r.returncode == 0 and "ended stopped" in r.stdout, r.stdout + r.stderr)
D = os.environ.get("JSW_PAGES")
if D:
    for f in sorted(x for x in os.listdir(D) if x.endswith(".html")):
        r = subprocess.run([f"{T}/t", D, f], capture_output=True, text=True, timeout=120)
        check("library page " + f, r.returncode == 0 and "\nvideo " in r.stdout, r.stdout + r.stderr)

# ---- load_web ----
MCF, MLIB = mbedtls_pc.build()
src = open(f"{ROOT}/src/app/loading.c", encoding="utf-8").read()
a, b = src.index("#define WEB_UA"), src.index("/* 1.5: an archive film opened")
open(f"{T}/loadweb_part.h", "w").write(src[a:b])
cc(f"gcc {SAN} {MCF} -DHAVE_TLS -I{T} -I{Q} -I{ROOT}/src {ROOT}/tests/test_loadweb.c {ROOT}/src/curlio.c {ROOT}/src/hls.c {ROOT}/src/jsweb.c {ROOT}/src/websrc.c {ROOT}/src/iptv.c {QO} {MLIB} -lm -lpthread -o {T}/lw")
LOG = []
class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def out(self, b, code=200, hd=()):
        b = b.encode(); self.send_response(code)
        for k, v in hd: self.send_header(k, v)
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        LOG.append(("POST", self.path, body, dict(self.headers)))
        h = self.headers
        ok = body == '{"id":7}' and h.get("X-Key") == "k" and "s=1" in (h.get("Cookie") or "") and h.get("Origin", "").startswith("http://127.0.0.1") and h.get("Referer", "").endswith("/player") \
             and h.get("Content-Type") == "application/json"
        self.out(json.dumps({"hls": "/live/x.m3u8"}) if ok else "{}", 200 if ok else 403)
    def do_GET(self):
        LOG.append(("GET", self.path, "", dict(self.headers)))
        p = self.path
        if p == "/watch": self.out("<title>Bir film</title>" + "<script>1</script>" * 4 + "<div id=app></div><script src=/app.js></script>", hd=[("Set-Cookie", "s=1; Path=/")])
        elif p == "/app.js": self.out("const f=document.createElement('iframe');f.src='/player';document.getElementById('app').append(f)")
        elif p == "/player": self.out("<video id=v></video><script>fetch('/api',{method:'POST',headers:{'X-Key':'k','Content-Type':'application/json'},body:JSON.stringify({id:7})}).then(r=>r.json()).then(j=>{v.src=j.hls})</script>")
        elif p == "/live/x.m3u8": self.out("#EXTM3U\n#EXTINF:6,\ns.ts\n#EXT-X-ENDLIST\n")
        elif p == "/plain": self.out("<title>P</title><video src=/a.mp4></video><script src=/app.js></script>")
        elif p == "/empty": self.out("<title>E</title>" + "<script>1</script>" * 5)
        else: self.out("no", 404)
srv = ThreadingHTTPServer(("127.0.0.1", 0), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
B = f"http://127.0.0.1:{srv.server_port}"
def lw(path, js):
    LOG.clear()
    r = subprocess.run([f"{T}/lw", B + path, js], capture_output=True, text=True, cwd=T, timeout=120)
    return r.returncode, r.stdout, r.stdout + r.stderr + open(f"{T}/webcheck.txt").read()
c, o, a = lw("/watch", "0")
check("load_web, JavaScript off: only the page is read", c == 0 and "RESULT -1" in o and "turn on" in o and [x[1] for x in LOG] == ["/watch"], a)
c, o, a = lw("/watch", "1")
check("load_web, JavaScript on: page -> inner page -> POST -> HLS", c == 0 and "RESULT 0" in o and f"ITEM Bir film | {B}/live/x.m3u8|" in o and "Referer=" in o and "player" in o and "Cookies=web" in o, a)
c, o, a = lw("/plain", "1")
check("load_web: a video written in the page: no scripts run", c == 0 and "/a.mp4" in o and [x[1] for x in LOG] == ["/plain"], a)
c, o, a = lw("/empty", "1")
check("load_web: scripts without a video", c == 0 and "scripts ran, but no video" in o, a)
print("all jsweb tests passed" if not bad else f"{bad} jsweb tests FAILED")
sys.exit(1 if bad else 0)
