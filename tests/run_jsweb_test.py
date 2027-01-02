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
     "@menu.example/nav.js": "window.NAV=1", "@st.example/matomo.js": "window.BAD=1", "need.js": "", "need.js.need": "never"}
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
 # 1.2.8: as Next.js: a promise's job still sees the script it came from; page data through a stream
 "current": ("<video id=v></video><script id=me>Promise.resolve().then(()=>{const c=document.currentScript;if(c instanceof HTMLScriptElement&&c.id==='me')v.src='https://cdn.test/v/master.m3u8'});if(document.currentScript.id!=='me')throw 1</script>", [HLS], []),
 "stream": ("<video id=v></video><script>const e=new TextEncoder;let c;const s=new ReadableStream({start(x){c=x;c.enqueue(e.encode('{\"f\":\"/api/'))}});setTimeout(()=>{c.enqueue(e.encode('s.json\"}'));c.close()},50);(async()=>{let t='';const r=s.pipeThrough(new TextDecoderStream).getReader();for(;;){const{done,value}=await r.read();if(done)break;t+=value}const b=(await fetch(JSON.parse(t).f)).body.getReader(),d=new TextDecoder;let o='';for(;;){const{done,value}=await b.read();if(done)break;o+=d.decode(value,{stream:true})}v.src=JSON.parse(o).stream})()</script>", [HLS], []),
 # 1.2.10: another site's script added by the page: after the page's own work; statistics never; tasks in order (a heap), a cleared one not
 "lazy": ("<video id=v></video><script>window.o=[];const s=document.createElement('script');s.src='https://menu.example/nav.js';s.onload=()=>o.push('nav');document.head.append(s);const m=document.createElement('script');m.src='https://st.example/matomo.js';document.head.append(m);let c=setTimeout(()=>o.push('no'),200);for(let i=30;i>0;i--)setTimeout(()=>o.push(i),i*10);clearTimeout(c);setTimeout(()=>o.push('own'),400);setTimeout(()=>{if(o.slice(0,30).join()===Array.from({length:30},(x,i)=>i+1).join()&&o[30]==='own'&&o[31]==='nav'&&window.NAV)v.src='https://cdn.test/v/master.m3u8'},5000)</script>", [HLS], ["matomo"]),
 # links loaded before they are asked for (Next.js): not sent, no error
 "early": ("<a href=/movie/1>1</a><video id=v></video><script>let bad=0;const h={'next-router-prefetch':'1'};fetch('/movie/1.txt',{headers:h}).then(()=>bad=1,()=>bad=1);fetch('/movie/1',{method:'HEAD'}).then(()=>bad=1,()=>bad=1);setTimeout(()=>{if(!bad)v.src='https://cdn.test/v/master.m3u8'},1000)</script>", [HLS], ["movie/1"]),
 "attrs": ("<div id=d class='a  b' data-x=1 title='<&quot;>'></div><video id=v></video><script>const e=d,c=e.cloneNode(true);e.setAttribute('q','&');e.removeAttribute('title');e.scrollTop=5;const x=document.createElement('p');if(e.getAttributeNames().join()==='id,class,data-x,q'&&e.outerHTML==='<div id=\"d\" class=\"a  b\" data-x=\"1\" q=\"&amp;\"></div>'&&c.title==='<\">'&&c.attributes.length===4&&x.scrollTop===0&&e.scrollTop===5&&x.namespaceURI.includes('xhtml')&&x.nodeType===1&&x.outerHTML==='<p></p>'&&document.createTextNode('a<b').nodeType===3&&!x.hasAttributes())v.src='https://cdn.test/v/master.m3u8'</script>", [HLS], []),
 "drm": ("<script>navigator.requestMediaKeySystemAccess('com.widevine.alpha',[{}]).catch(()=>{})</script>", ["drm"], ["video"]),
 "robot": ("<script src='https://challenges.cloudflare.com/turnstile/v0/api.js'></script><script>fetch('/cdn-cgi/challenge-platform/scripts/jsd/main.js').catch(()=>{})</script>", ["robot", "requests 0"], ["video"]),
 "lan": ("<script>for(const h of ['192.168.1.1','127.0.0.1:8090','10.0.0.2','localhost','[::1]','0x7f.1','2130706433','router','u@172.16.0.1'])fetch('http://'+h+'/a.json').catch(()=>{});const v=document.createElement('video');v.src='http://192.168.1.9/x.m3u8'</script>", ["requests 0"], ["video"]),
 # 1.2.15: the advert library is never loaded, the player goes on; a master playlist made in the page; an address in a message; srcdoc
 "ima": ("<div id=ad></div><video id=v></video><script src='//imasdk.googleapis.com/js/sdkloader/ima3.js'></script><script>const I=google.ima,go=()=>{v.src='https://cdn.test/v/master.m3u8'};I.settings.setLocale('tr');const c=new I.AdDisplayContainer(ad,v);c.initialize();const l=new I.AdsLoader(c);l.getSettings().setVpaidMode(I.ImaSdkSettings.VpaidMode.ENABLED);l.addEventListener(I.AdsManagerLoadedEvent.Type.ADS_MANAGER_LOADED,()=>{throw 1});l.addEventListener(I.AdErrorEvent.Type.AD_ERROR,e=>{if(e.getError().getErrorCode()===1009)go()},false);const r=new I.AdsRequest();r.adTagUrl='https://ads.test/x';l.requestAds(r)</script>", [HLS, "requests 0", "errors 0"], []),
 "gpt": ("<video id=v></video><script>window.googletag=window.googletag||{cmd:[]};googletag.cmd.push(()=>{googletag.pubads().enableSingleRequest();googletag.enableServices();v.src='https://cdn.test/v/master.m3u8'})</script><script async src='https://securepubads.g.doubleclick.net/tag/js/gpt.js'></script>", [HLS, "requests 0"], []),
 "blobmaster": ("<video id=v></video><script>v.src=URL.createObjectURL(new Blob(['#EXTM3U\\n#EXT-X-STREAM-INF:BANDWIDTH=9,RESOLUTION=1920x1080\\nhttps://cdn.test/v/1080.m3u8\\n#EXT-X-STREAM-INF:BANDWIDTH=5,RESOLUTION=1280x720\\nhttps://cdn.test/v/master.m3u8\\n#EXT-X-STREAM-INF:BANDWIDTH=2,RESOLUTION=640x360\\nhttps://cdn.test/v/360.m3u8\\n'],{type:'application/x-mpegURL'}))</script>", [HLS], ["blob", "video hls https://cdn.test/v/1080.m3u8", "video hls https://cdn.test/v/360.m3u8"]),
 "blobsound": ("<video id=v></video><script>v.src='data:application/x-mpegurl,'+encodeURIComponent('#EXTM3U\\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",URI=\"https://cdn.test/a.m3u8\"\\n#EXT-X-STREAM-INF:BANDWIDTH=9,AUDIO=\"a\"\\nhttps://cdn.test/v/1080.m3u8\\n')</script>", ["blob"], ["video"]),
 "message": ("<iframe id=f src='//p.test/e'></iframe><script>f.contentWindow.postMessage(JSON.stringify({o:{src:'https://cdn.test/v/master.m3u8'}}),'*');f.contentWindow.postMessage({a:1},'*')</script>", [HLS], []),
 "srcdoc": ("<iframe srcdoc=\"<video src='https://cdn.test/v/master.m3u8'></video>\"></iframe>", [HLS], []),
 "youtube": ("<div id=p></div><script>const t=document.createElement('script');t.src='https://www.youtube.com/iframe_api';document.head.append(t);function onYouTubeIframeAPIReady(){new YT.Player('p',{videoId:'x'})}</script>", ["frame https://www.youtube.com/embed/", "requests 0"], ["video"]),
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
open(f"{T}/s/stuck.html", "w").write("<script>setTimeout(()=>{for(;;);},10)</script>")
r = subprocess.run([f"{T}/t", f"{T}/s", "stuck.html"], capture_output=True, text=True, env=dict(os.environ, TASK="500"))
check("one task too long: given up", "ended time" in r.stdout and int(re.search(r"; (\d+) ms", r.stdout)[1]) < 1500, r.stdout)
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
a, b = src.index("/* ---- 1.2.8: a web page's links as a list"), src.index("/* 1.5: an archive film opened")
open(f"{T}/loadweb_part.h", "w").write(src[a:b])
ad = open(f"{ROOT}/src/app/address.c").read()                # 1.2.14
open(f"{T}/address_part.h", "w").write(ad[ad.index("/* the first bytes the server sends"):ad.index("/* a playlist just saved with")])
UP = []
class A14(BaseHTTPRequestHandler):                           # 1.2.14: media.ccc.de's interface, a DLNA server, addresses of all kinds
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def out(self, b, code=200, ct="application/json"):
        b = b.encode() if isinstance(b, str) else b
        self.send_response(code); self.send_header("Content-Type", ct); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        p = self.path; UP.append(p)
        ev = lambda i: {"guid": f"g{i}", "title": f"Talk {i}", "slug": f"38c3-{i}-talk", "description": "Konu", "duration": 3661, "length": 1, "thumb_url": f"http://t.test/{i}.jpg", "poster_url": f"http://t.test/{i}p.jpg", "release_date": "2026-01-02T00:00:00Z", "conference_title": "38C3", "persons": ["a", "b"], "url": "x"}
        if p == "/public/events/recent?per_page=100&page=1": self.out(json.dumps({"events": [ev(i) for i in range(100)]}))
        elif p == "/public/events/recent?per_page=100&page=2": self.out(json.dumps({"events": [ev(i) for i in range(100, 103)]}))
        elif p == "/public/events/search?per_page=100&page=1&q=linux%20kernel": self.out(json.dumps({"events": [dict(ev(7), recordings=[{"mime_type": "video/mp4", "recording_url": "x"}])]}))
        elif p.startswith("/public/events/search"): self.out(json.dumps({"events": []}))
        elif p == "/public/conferences": self.out(json.dumps({"conferences": [{"acronym": "38c3", "title": "38C3", "logo_url": "http://t.test/l.png"}]}))
        elif p == "/public/conferences/38c3": self.out(json.dumps({"acronym": "38c3", "title": "38C3", "events": [ev(1), ev(2)]}))
        elif p == "/public/events/38c3-1-talk":
            b = f"http://{self.headers['Host']}"
            R = lambda m, h, f, l="eng": {"mime_type": m, "height": h, "width": h * 2, "recording_url": f"{b}/f/{f}", "language": l}
            self.out(json.dumps(dict(ev(1), recordings=[R("video/webm", 720, "a.webm"), R("video/mp4", 1080, "hd.mp4"), R("audio/mpeg", 0, "a.mp3"), R("video/mp4", 576, "sd.mp4"), R("application/x-subrip", 0, "s.srt", "deu")])))
        elif p == "/f/s.srt": self.out("1\n00:00:01,000 --> 00:00:02,000\nHallo\n")
        elif p == "/desc.xml": self.out(DESC, ct="text/xml")
        elif p == "/a/list": self.out("\xef\xbb\xbf#EXTM3U\n#EXTINF:-1,A\nhttp://x/1.ts\n".encode("latin1"))
        elif p == "/a/hls": self.out("#EXTM3U\n#EXT-X-VERSION:3\n#EXTINF:6,\na.ts\n")
        elif p == "/a/mpd": self.out("<?xml version='1.0'?>\n<MPD type='static'></MPD>")
        elif p == "/a/film": self.out(b"\0\0\0\x18ftypisom" + b"\0" * 9000)
        elif p == "/a/page": self.out("<!doctype html><title>x</title>")
        elif p == "/a/live":                                  # a stream without an end
            self.send_response(200); self.send_header("Connection", "close"); self.end_headers()
            try:
                while True: self.wfile.write((b"\x47" + b"\0" * 187) * 20)
            except OSError: pass
        else: self.out("no", 404)
    def do_POST(self):
        b = self.rfile.read(int(self.headers["Content-Length"])).decode(); UP.append(("POST", self.path, b, self.headers.get("SOAPAction")))
        oid = re.search("<ObjectID>(.*?)</ObjectID>", b).group(1); st = int(re.search("<StartingIndex>(.*?)<", b).group(1))
        if self.path != "/ctl/cd": return self.out("no", 404)
        import html
        if oid == "0": d, n, t = '<container id="64" parentID="0" childCount="2"><dc:title>Videolar</dc:title><upnp:class>object.container.storageFolder</upnp:class></container><container id="a&amp;b:1"><dc:title>M\u00fczik &amp; ses</dc:title></container>', 2, 2
        elif oid == "64": d, n, t = "".join(DITEM.format(i=i, h=self.headers["Host"]) for i in range(st, min(st + 100, 130))), min(100, 130 - st), 130
        elif oid == "a&amp;b:1": d, n, t = "", 0, 0
        else: return self.out("no", 500)
        d = '<DIDL-Lite xmlns:dc="x" xmlns:upnp="y">' + d + "</DIDL-Lite>"
        self.out(f'<?xml version="1.0"?><s:Envelope xmlns:s="e"><s:Body><u:BrowseResponse xmlns:u="z"><Result>{html.escape(d)}</Result><NumberReturned>{n}</NumberReturned><TotalMatches>{t}</TotalMatches><UpdateID>1</UpdateID></u:BrowseResponse></s:Body></s:Envelope>', ct="text/xml")
DESC = """<?xml version="1.0"?><root xmlns="urn:schemas-upnp-org:device-1-0"><device><friendlyName>Modem &amp; USB</friendlyName><iconList><icon><mimetype>image/png</mimetype><url>/i.png</url></icon></iconList>
<serviceList><service><serviceType>urn:schemas-upnp-org:service:ConnectionManager:1</serviceType><controlURL>/ctl/cm</controlURL></service><service><serviceType>urn:schemas-upnp-org:service:ContentDirectory:1</serviceType><controlURL>/ctl/cd</controlURL></service></serviceList></device></root>"""
DITEM = '<item id="64$0${i}" parentID="64"><dc:title>Film {i}</dc:title><upnp:class>object.item.videoItem</upnp:class><res protocolInfo="http-get:*:video/mpeg:DLNA.ORG_CI=1" duration="1:00:00.000">http://{h}/t/{i}.mpg</res><res size="5" duration="1:02:03.000" protocolInfo="http-get:*:video/x-matroska:*">http://{h}/m/{i}.mkv?a=1&amp;b=2</res></item>'
import socket
asrv = ThreadingHTTPServer(("0.0.0.0", 0), A14)
threading.Thread(target=asrv.serve_forever, daemon=True).start()
AB = f"http://127.0.0.2:{asrv.server_port}"
udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); udp.bind(("127.0.0.1", 0))
UDP_ON = [1]
def ssdp():
    while True:
        b, frm = udp.recvfrom(2000)
        if UDP_ON[0] and b.startswith(b"M-SEARCH * HTTP/1.1\r\n") and b"MAN: \"ssdp:discover\"" in b: udp.sendto(f"HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nLocation: http://127.0.0.1:{asrv.server_port}/desc.xml\r\nST: x\r\n\r\n".encode(), frm)
threading.Thread(target=ssdp, daemon=True).start()
A14D = f"""-DCCC_HOST='"127.0.0.2"' -DCCC_WEB='"{AB}/"' -DCCC_API='"{AB}/public/"' -DSSDP_IP='"127.0.0.1"' -DSSDP_PORT={udp.getsockname()[1]} -DDLNA_MS=1200"""
cc(f"gcc {SAN} {MCF} -DHAVE_TLS {A14D} -DWEB_JS_MS=15000 -DJF_FILE='\"{T}/jf.txt\"' -DPT_INDEX='\"localhost\"' -I{T} -I{Q} -I{ROOT}/src {ROOT}/tests/test_loadweb.c {ROOT}/src/curlio.c {ROOT}/src/hls.c {ROOT}/src/dash.c {ROOT}/src/jsweb.c {ROOT}/src/websrc.c {ROOT}/src/addr.c {ROOT}/src/dlna.c {ROOT}/src/iptv.c {ROOT}/src/srt.c {QO} {MLIB} -lm -lpthread -o {T}/lw")
LOG = []
import time
ROBFEED = [1]
FEED = """<?xml version="1.0"?>\n<rss xmlns:itunes="x"><channel><title>Yayin</title><itunes:image href="/i.jpg"/>
<item><title><![CDATA[Bölüm 1 & co]]></title><enclosure url="/pod/1.mp3?a=1&amp;b=2" type="audio/mpeg" length="5"/><itunes:duration>1:02:00</itunes:duration><pubDate>Tue, 22 Dec 2026 10:00:00 GMT</pubDate><description>&lt;p&gt;Metin&lt;/p&gt;</description></item>
<item><title>Yazi</title><link>/feed/page</link></item></channel></rss>"""
PT_HEAD = '<title>PT</title><meta property="og:platform" content="PeerTube"/>' + "<script>1</script>" * 5 + "<script src=/app.js></script>"
INDEX = [1]
def pt_items(a, b): return [{"id": i, "uuid": f"u{i}", "shortUUID": f"a{i}", "name": f"Film {i}", "duration": 65, "isLive": False, "thumbnailPath": f"/t/{i}.jpg", "channel": {"name": "k", "id": 3}} for i in range(a, b)]
MPD1 = """<MPD type='static' mediaPresentationDuration='PT8S'><Period><AdaptationSet mimeType='video/mp4'>%s<SegmentTemplate duration='2' media='$Number$.m4s' initialization='i'/><Representation id='1' codecs='%s' width='640' height='360' bandwidth='1'/></AdaptationSet></Period></MPD>"""
OC_ON = [1]
class M13(BaseHTTPRequestHandler):                           # 1.2.13: MediaCMS, Owncast, DASH pages, Jellyfin (by the path or Host)
    protocol_version = "HTTP/1.1"
    TOK = [0]
    def log_message(self, *a): pass
    def out(self, b, code=200):
        b = b.encode() if isinstance(b, str) else b
        self.send_response(code); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_POST(self):
        b = self.rfile.read(int(self.headers.get("Content-Length", 0))); LOG.append(("POST", self.path, b.decode(), dict(self.headers)))
        if self.path != "/jf/Users/AuthenticateByName": return self.out("no", 405)
        j = json.loads(b)
        if j != {"Username": 'ali "x"', "Pw": "gizli\\1"} or 'Client="Vita IPTV"' not in self.headers.get("Authorization", ""): return self.out("no", 401)
        M13.TOK[0] += 1
        self.out(json.dumps({"User": {"Name": "ali", "Id": "uid1"}, "SessionInfo": {"Id": "s"}, "AccessToken": f"tok{M13.TOK[0]}"}))
    def do_GET(self):
        p = self.path; h = f"http://{self.headers['Host']}"
        LOG.append(("GET", p, "", dict(self.headers)))
        if p.startswith("/jf/"): return self.jf(p[3:])
        item = lambda i, t="video": {"title": f"Clip {i}", "url": f"{h}/view?m=t{i}", "duration": 61, "thumbnail_url": f"/th/{i}.jpg", "media_type": t, "friendly_token": f"t{i}", "user": "u"}
        if p == "/api/v1/media?show=latest": self.out(json.dumps({"count": 5, "next": f"{h}/api/v1/media?page=2&show=latest", "previous": None, "results": [item(1), item(2, "image"), item(3)]}))
        elif p == "/api/v1/media?page=2&show=latest": self.out(json.dumps({"count": 5, "next": None, "previous": "x", "results": [item(4)]}))
        elif p == "/api/v1/search?q=clip": self.out(json.dumps({"count": 1, "next": None, "results": [item(3)]}))
        elif p == "/api/v1/media/t1": self.out(json.dumps(dict(item(1), hls_info={"master_file": "/media/hls/x/master.m3u8", "720_playlist": "/media/hls/y.m3u8"}, original_media_url="/o.mov", subtitles_info=[{"src": "/s/tr.vtt", "srclang": "tr"}], poster_url="/po.jpg")))
        elif p == "/api/v1/media/t3": self.out(json.dumps(dict(item(3), hls_info={}, subtitles_info=[], encodings_info={str(y): {"h264": {"url": f"/e/{y}.mp4", "status": "success" if y != 480 else "fail"}, "vp9": {"url": f"/e/{y}.webm"}} for y in (2160, 1080, 720, 480)})))
        elif p == "/media/hls/x/master.m3u8": self.out("#EXTM3U\n#EXTINF:4,\na.ts\n#EXT-X-ENDLIST\n")
        elif p == "/s/tr.vtt": self.out("WEBVTT\n\n00:00.000 --> 00:02.000\nSelam\n")
        elif p == "/oc/" : self.out(f"<title>Kanal</title><meta property='og:image' content='/i.png'><meta property=og:video content='{h}/hls/stream.m3u8'><meta property=og:video content='{h}/embed/video'><script src=/app.js></script>")
        elif p == "/api/status": self.out(json.dumps({"online": bool(OC_ON[0]), "versionNumber": "0.2.3", "streamTitle": "x"}))
        elif p == "/dash/": self.out("<title>D</title><video><source src='/d/1.mpd' type='application/dash+xml'></video>")
        elif p == "/dash/drm": self.out("<title>D</title><video><source src='/d/2.mpd' type='application/dash+xml'></video>")
        elif p == "/dash/both": self.out("<title>D</title><video><source src='/d/1.mpd' type='application/dash+xml'><source src='/v.mp4' type='video/mp4'></video>")
        elif p == "/d/1.mpd": self.out(MPD1 % ("", "avc1.42c01e"))
        elif p == "/d/2.mpd": self.out(MPD1 % ("<ContentProtection schemeIdUri='x'/>", "avc1.42c01e"))
        elif p in ("/", "/view?m=t1", "/latest"): self.out("<title>MC</title><script>var MediaCMS = {}; window.MediaCMS = MediaCMS;</script><script src=/app.js></script>")
        else: self.out("no", 404)
    def jf(self, p):
        p, _, key = p.rpartition("ApiKey="); p = p.rstrip("?&")
        if key != f"tok{M13.TOK[0]}": return self.out("no", 401)
        fold = lambda i, n, **k: dict({"Id": i, "Name": n, "IsFolder": True, "ImageTags": {}}, **k)
        def film(i, n, codec="h264", cont="mkv", ac="ac3", **k):
            return dict({"Id": i, "Name": n, "IsFolder": False, "MediaType": "Video", "Type": "Movie", "RunTimeTicks": 36610000000, "ImageTags": {"Primary": "a"}, "Overview": "Konu", "Container": cont,
                         "MediaSources": [{"Id": "ms" + i, "Container": cont, "MediaStreams": [{"Type": "Video", "Codec": codec, "Width": 1920, "Height": 804, "BitDepth": 8, "Profile": "High", "Index": 0},
                         {"Type": "Audio", "Codec": ac, "Index": 1}, {"Type": "Subtitle", "Codec": "subrip", "Index": 2, "IsExternal": True, "IsTextSubtitleStream": True, "Language": "tur"},
                         {"Type": "Subtitle", "Codec": "subrip", "Index": 3, "IsExternal": False, "IsTextSubtitleStream": True, "Language": "eng"}]}]}, **k)
        L = lambda *a, n=None: self.out(json.dumps({"Items": a, "TotalRecordCount": n or len(a), "StartIndex": 0}))
        if p == "/Users/uid1/Views": L(fold("lib1", "Filmler", CollectionType="movies"), fold("tv", "TV", CollectionType="livetv"), fold("lib2", "Diziler", CollectionType="tvshows"))
        elif p.startswith("/Users/uid1/Items?ParentId=lib1&") and "StartIndex=0&" in p: L(film("f1", "Film A", ProductionYear=1999), film("f2", "Film B", "hevc"), n=3)
        elif p.startswith("/Users/uid1/Items?ParentId=lib1&") and "StartIndex=2&" in p: L(film("f3", "Film C"), n=3)
        elif p.startswith("/Users/uid1/Items?ParentId=lib2&"): L(film("e1", "Pilot", Type="Episode", IndexNumber=2, ParentIndexNumber=1, SeriesName="Dizi"))
        elif p.startswith("/Users/uid1/Items?Recursive=true") and p.endswith("SearchTerm=film%20b"): L(film("f2", "Film B", "hevc"))
        elif p.startswith("/Users/uid1/Items?Recursive=true"): L()
        elif p == "/Users/uid1/Items/f1": self.out(json.dumps(film("f1", "Film A")))
        elif p == "/Users/uid1/Items/f2": self.out(json.dumps(film("f2", "Film B", "hevc")))
        elif "/Subtitles/" in p: self.out("1\n00:00:01,000 --> 00:00:02,000\nSelam\n")
        else: self.out("no", 404)
class PT(BaseHTTPRequestHandler):                            # a PeerTube site
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def out(self, b, code=200):
        b = b.encode(); self.send_response(code); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        p = self.path
        LOG.append(("GET", p, "", dict(self.headers)))
        if self.headers["Host"].startswith("localhost"):     # 1.2.12: the search over all the sites
            me = f"http://127.0.0.1:{self.server.server_port}"
            it = [dict(x, url=f"{me}/videos/watch/{x['shortUUID']}", thumbnailUrl=f"{me}/t/x.jpg", thumbnailPath=None) for x in pt_items(5, 7)] + pt_items(8, 9)
            if INDEX[0] or "search=deniz" in p: self.out(json.dumps({"total": 3, "data": it}))
            else: self.out('{"error":"x"}', 400)
        elif p.startswith("/api/v1/videos?start=0"): self.out(json.dumps({"total": 60, "data": pt_items(0, 50)}))
        elif p.startswith("/api/v1/videos?start=50"): self.out(json.dumps({"total": 60, "data": pt_items(50, 60)}))
        elif p.startswith("/api/v1/video-channels/kanal@x.org/videos?"): self.out(json.dumps({"total": 3, "data": pt_items(0, 3)}))
        elif p.startswith("/api/v1/video-playlists/9/videos?"): self.out(json.dumps({"total": 2, "data": [{"position": 1, "video": None}, {"position": 2, "video": pt_items(7, 8)[0]}]}))
        elif p.startswith("/api/v1/search/videos?") and "search=kara%20deniz" in p: self.out(json.dumps({"total": 1, "data": pt_items(5, 6)}))
        elif p.startswith("/api/v1/search/"): self.out(json.dumps({"total": 0, "data": []}))
        elif p == "/api/v1/videos/a5": self.out(json.dumps({"uuid": "u5", "name": "Film 5", "description": "D", "previewPath": "/l/5.jpg", "files": [], "streamingPlaylists": [{"playlistUrl": f"http://{self.headers['Host']}/h/m.m3u8", "files": [{"resolution": {"id": 720}, "fileUrl": "https://x.test/f.mp4"}]}]}))
        elif p == "/api/v1/videos/a5/captions": self.out(json.dumps({"total": 1, "data": [{"language": {"id": "fr"}, "captionPath": "/lazy/5-fr.vtt"}]}))
        elif p == "/api/v1/videos/a6": self.out(json.dumps({"uuid": "u6", "name": "Film 6", "streamingPlaylists": [], "files": [{"resolution": {"id": r}, "fileUrl": f"/f/{r}.mp4"} for r in (2160, 1080, 720, 480)]}))
        elif p == "/h/m.m3u8": self.out("#EXTM3U\n#EXTINF:4,\na.ts\n#EXT-X-ENDLIST\n")
        elif p == "/lazy/5-fr.vtt": self.out("WEBVTT\n\n00:00.000 --> 00:02.000\nBonjour\n")
        elif p.startswith("/api/"): self.out("{}", 404)
        else: self.out(PT_HEAD)
ASK = """<title>Dizi 5</title><meta name="csrf-token" content="tok9"><script src=/app.js></script><script>$(function() { var ad = '/vmap?video_id=' + 5; $.post(window.EV + "/events", { a: 1 });
  setTimeout(function() { $.post('/ajax/stream', { video_id: 134589 }, function(streamResponse) { if (streamResponse.code !== 200) return;
  ADMPlayer.init({ playerId: 'x', poster: streamResponse.image_url, source: streamResponse.video_url, controls: true }); }); }, 100); });</script>"""
class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def log_message(self, *a): pass
    def out(self, b, code=200, hd=()):
        b = b.encode(); self.send_response(code)
        for k, v in hd: self.send_header(k, v)
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def site(self, p):                                       # 1.2.8: small sites as they are usually built
        card = lambda u, t, i: f'<article><a href="{u}"><img src="/p/{i}.jpg"></a><h3><a href="{u}">{t}</a></h3></article>'
        head = "<title>S</title><header><a href=/login>Login</a><nav><a href=/s/genre/x>X</a></nav></header>"
        form = '<form action="/s/find"><input type=search name=q><input type=hidden name=t value=v></form>'
        foot = "<footer><a href=/s/privacy>Privacy</a></footer>"
        if p == "/s/": self.out(head + form + card("/s/film/1", "Film One", 1) + card("/s/film/2", "Film Two", 2) + card("/s/show", "Dizi", 3) + card("/s/js", "Kapalı", 4) + "<a rel=next href='/s/?page=2'>2</a>" + foot)
        elif p == "/s/?page=2": self.out(head + form + card("/s/film/1", "Film One", 1) + card("/s/film/9", "Film Nine", 9) + foot)
        elif p == "/s/film/1": self.out("<title>Film One</title>" + form + "<video src=/v/1.mp4></video>" + card("/s/film/2", "Film Two", 2) + foot)
        elif p == "/s/film/7" or p == "/watch/7": self.out("<title>Kara Deniz</title><video src=/v/7.mp4></video>")
        elif p == "/s/show": self.out(head + form + card("/s/film/2", "Film Two", 2) + card("/s/extra", "Extra", 5) + "<ul><li><a href=/s/show/1>1. Bölüm</a><li><a href=/s/show/2>2. Bölüm</a></ul>" + card("/s/film/1", "Film One", 1) + foot)
        elif p == "/s/show/1": self.out("<title>B1</title><video src=/v/e1.m3u8></video><a href=/s/show/2>2. Bölüm</a>")
        elif p == "/s/js": self.out(head + "<script>1</script>" * 5 + card("/s/film/1", "Film One", 1) + card("/s/film/2", "Film Two", 2))
        elif p.startswith("/s/find?q=kara%20deniz"): self.out(head + form + card("/s/film/3", "Popüler", 3) + card("/s/film/4", "Karaman", 4) + card("/s/film/7", "Kara Deniz", 7) + card("/s/film/5", "Other", 5))
        elif p.startswith("/s/find"): self.out(head + form + "<p>No results</p>" + foot)
        elif p == "/none/": self.out("<a href=/none/a>Sayfa A</a><a href=/none/b>Sayfa B</a>")
        elif p == "/os/": self.out("<link rel=search type='application/opensearchdescription+xml' href=/os.xml><a href=/none/a>Sayfa A</a><a href=/none/b>Sayfa B</a>")
        elif p == "/os.xml": self.out(f'<OpenSearchDescription><Url type="text/html" template="http://{self.headers["Host"]}/s/find?q={{searchTerms}}"/></OpenSearchDescription>')
        elif p == "/spa/": self.out("<div id=a></div><script>const L=(x)=>a.innerHTML='<input class=search-in>'+x.map(i=>`<a href=/watch/${i[0]}><img src=/p/${i[0]}.jpg><h3>${i[1]}</h3></a>`).join('');fetch('/spa/l.json').then(r=>r.json()).then(L);document.addEventListener('keydown',e=>{if(e.key==='Enter')fetch('/spa/q.json?q='+encodeURIComponent(e.target.value)).then(r=>r.json()).then(L)})</script>")
        elif p == "/spa/l.json": self.out('[[1,"Bir"],[2,"Iki"],[3,"Uc"]]')
        elif p == "/spa/q.json?q=kara%20deniz": self.out('[[7,"Kara Deniz"],[8,"Karaman"]]')
        elif p == "/": self.out("".join(card(f"/big/{i}", f"Film {chr(65 + i)}", i) for i in range(8)) + "<script src=/app.js></script>")
        elif p == "/hls10/": self.out("<title>F</title><video src=/hls10/m.m3u8></video><video src=/hls10/c-fr.vtt></video>")
        elif p == "/hls10/m.m3u8": self.out("#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=640x360\nv.m3u8\n")
        elif p == "/hls10/v.m3u8": self.out("#EXTM3U\n#EXT-X-MAP:URI=\"o.mp4\",BYTERANGE=\"9@0\"\n#EXTINF:4,\n#EXT-X-BYTERANGE:9@9\no.mp4\n#EXT-X-ENDLIST\n")
        elif p == "/hls10/c-fr.vtt": self.out("WEBVTT\n\n00:00.000 --> 00:02.000\nBonjour\n")
        elif p == "/gen/": self.out("<title>G</title><div id=a></div><script>setInterval(()=>{},50);setTimeout(()=>a.innerHTML=Array.from({length:14},(x,i)=>`<a href=/g/${i}><img src=/p/${i}.jpg><h3>Film ${String.fromCharCode(65+i)}</h3></a>`).join(''),700)</script>")
        elif p == "/sp/": self.out("<a href=/sp/a>Sayfa A</a><a href=/sp/b>Sayfa B</a><a href=/sp/search>Search</a>")
        elif p == "/sp/search": self.out(form)
        elif p == "/sj/": self.out("<a href=/sj/a>Sayfa A</a><a href=/sj/b>Sayfa B</a><a href=/sj/ara>Ara</a>")
        elif p == "/sj/ara": self.out("<div id=a></div><script>a.innerHTML='<input class=search-in>';document.addEventListener('keydown',e=>{if(e.key==='Enter')fetch('/spa/q.json?q='+encodeURIComponent(e.target.value)).then(r=>r.json()).then(x=>a.innerHTML=x.map(i=>`<a href=/watch/${i[0]}>${i[1]}</a>`).join(''))})</script>")
        # 1.2.11: PeerTube, feeds, providers
        elif p == "/rob/": self.out("<title>Just a moment...</title><script src=/cdn-cgi/challenge-platform/h/b/orchestrate/chl_page/v1></script>", 403)
        elif p == "/feed/": self.out(FEED if ROBFEED[0] else "<title>Just a moment...</title><script src=/cdn-cgi/challenge-platform/h/b/orchestrate/chl_page/v1></script>", 200 if ROBFEED[0] else 403)
        elif p == "/endless/": self.out("<title>E</title><input type=search name=q id=q><div id=a></div><script>let n=0;const go=()=>fetch('/busy/x?'+(++n)).then(go,go);go();q.onkeydown=e=>{if(e.key==='Enter')a.innerHTML=Array.from({length:5},(x,i)=>`<a href=/g/${i}><img src=/p/${i}.jpg><h3>Deniz ${String.fromCharCode(65+i)}</h3></a>`).join('')}</script>")
        elif p == "/busy/": self.out("<title>G</title><div id=a></div><script>let n=0;const go=()=>fetch('/busy/x?'+(++n)).then(go,go);setTimeout(()=>{a.innerHTML=Array.from({length:14},(x,i)=>`<a href=/g/${i}><img src=/p/${i}.jpg><h3>Film ${String.fromCharCode(65+i)}</h3></a>`).join('');go()},700)</script>")
        elif p.startswith("/busy/x"): time.sleep(0.15); self.out("{}")
        elif p == "/feedpage/": self.out("<title>N</title><link rel=alternate type=application/rss+xml title='N Comments Feed' href=/feed/c><link rel=alternate type=application/rss+xml href=/feed/pod.xml><p>x</p>")
        elif p == "/feed/pod.xml": self.out(FEED)
        elif p == "/feed/page": self.out("<title>Yazi</title><video src=/v/f.mp4></video>")
        elif p == "/feed/empty": self.out("<rss><channel><title>x</title></channel></rss>")
        elif p == "/prov/": self.out("<title>Pr</title><iframe src='https://player.mux.com/abcdefghijklmnopqrstuvwxyz0123'></iframe>")
        elif p == "/pre/": self.out(head + "".join(card(f"/pre/{i}", f"Bölüm {i}", i) for i in range(1, 7)))   # 1.2.15: scripts fetched while others run, kept for the next page
        elif re.fullmatch("/pre/[1-6]", p): self.out(f"<title>B{p[-1]}</title><video id=v></video>" + "".join(f"<script src=/pre/s{i}.js></script>" for i in range(5)) + "<script src=/pre/gtag/js.js></script>")
        elif re.fullmatch("/pre/s[0-4].js", p): time.sleep(.3); self.out("{const t=Date.now()+500;while(Date.now()<t);}window.n=(window.n||0)+1;" + ("if(n===5)v.src='/v/pre'+location.pathname.slice(-1)+'.m3u8'" if p[-4] == "4" else ""))
        elif p == "/yt/": self.out("<title>Y</title><iframe src=https://www.youtube.com/embed/x></iframe>")
        elif p == "/head/": self.out("<title>H</title><video id=v></video><script>(async()=>{for(const u of ['/a','/b','/chunk']){const r=await fetch(u,{method:'HEAD'});if(r.status!==200||(await r.text())!=='')return}v.src='/v/h.m'+'p4'})()</script>")
        elif p == "/slow/": self.out("<div id=a></div><script>a.innerHTML='<input class=search-in>';const burn=()=>{for(let i=0;i<3e5;i++);setTimeout(burn,0)};burn();document.addEventListener('keydown',e=>{if(e.key==='Enter')fetch('/spa/q.json?q='+encodeURIComponent(e.target.value)).then(r=>r.json()).then(x=>a.innerHTML=x.map(i=>`<a href=/watch/${i[0]}>${i[1]}</a>`).join(''))})</script>")
        elif p == "/lists/": self.out(card("/lists/a", "Tür", 1) + card("/lists/b", "Film", 2))
        elif p in ("/lists/a", "/lists/b"): self.out(("<meta property=og:type content=video.movie>" if p[-1] == "b" else "") + "<title>L</title>" + "".join(card(f"/l/{i}", f"Film {chr(65 + i)}", i) for i in range(12)) + "<video id=v></video><script>v.src='/v/l.m'+'p4'</script>")
        elif p == "/both/": self.out("<title>Fragman</title><video src=/v/t.mp4></video>" + "".join(card(f"/s/film/{i}", f"Film {i}", i) for i in range(1, 5)))
        else: self.out("no", 404)
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        LOG.append(("POST", self.path, body, dict(self.headers)))
        h = self.headers
        if self.path.startswith("/ajax/"):                   # 1.2.18: as jQuery asks
            ok = self.path == "/ajax/stream" and body == "video_id=134589" and h.get("X-CSRF-TOKEN") == "tok9" and h.get("X-Requested-With") == "XMLHttpRequest" and "s=1" in (h.get("Cookie") or "") \
                 and h.get("Content-Type", "").startswith("application/x-www-form-urlencoded") and h.get("Referer", "").endswith("/ask/") and h.get("Origin", "") == f"http://{h['Host']}"
            return self.out(json.dumps({"code": 200, "image_url": "/p/1.jpg", "video_url": "/live/x.m3u8"}) if ok else '{"code":403}')
        ok = body == '{"id":7}' and h.get("X-Key") == "k" and "s=1" in (h.get("Cookie") or "") and h.get("Origin", "").startswith("http://127.0.0.1") and h.get("Referer", "").endswith("/player") \
             and h.get("Content-Type") == "application/json"
        self.out(json.dumps({"hls": "/live/x.m3u8"}) if ok else "{}", 200 if ok else 403)
    def do_HEAD(self):                                       # 1.2.9: a length, no body
        LOG.append(("HEAD", self.path, "", dict(self.headers)))
        if "chunk" in self.path: self.send_response(200); self.send_header("Transfer-Encoding", "chunked"); self.end_headers(); return
        self.send_response(200); self.send_header("Content-Length", "5000"); self.send_header("Content-Encoding", "gzip"); self.end_headers()
    def do_GET(self):
        LOG.append(("GET", self.path, "", dict(self.headers)))
        p = self.path
        if p == "/watch": self.out("<title>Bir film</title>" + "<script>1</script>" * 4 + "<div id=app></div><script src=/app.js></script>", hd=[("Set-Cookie", "s=1; Path=/")])
        elif p == "/app.js": self.out("const f=document.createElement('iframe');f.src='/player';document.getElementById('app').append(f)")
        elif p == "/player": self.out("<video id=v></video><script>fetch('/api',{method:'POST',headers:{'X-Key':'k','Content-Type':'application/json'},body:JSON.stringify({id:7})}).then(r=>r.json()).then(j=>{v.src=j.hls})</script>")
        elif p == "/live/x.m3u8": self.out("#EXTM3U\n#EXTINF:6,\ns.ts\n#EXT-X-ENDLIST\n")
        elif p == "/plain": self.out("<title>P</title><video src=/a.mp4></video><script src=/app.js></script>")
        elif p in ("/ask/", "/askno/"): self.out(ASK.replace("/ajax/stream", "/ajax/no") if "no" in p else ASK, hd=[("Set-Cookie", "s=1; Path=/")])   # 1.2.18
        elif p == "/" or p.startswith(("/s/", "/none", "/hls10", "/gen", "/sp/", "/sj/", "/yt/", "/pre/", "/busy", "/rob", "/endless", "/feed", "/prov", "/head", "/slow", "/lists", "/os", "/spa", "/big", "/both", "/watch/")): self.site(p)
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
for js in "01":
    c, o, a = lw("/ask/", js)
    check("load_web: the page's own question for its video is asked without its scripts", c == 0 and "RESULT 0" in o and f"ITEM Dizi 5 | {B}/live/x.m3u8|" in o and [x[:2] for x in LOG] == [("GET", "/ask/"), ("POST", "/ajax/stream"), ("GET", "/live/x.m3u8")], a)
c, o, a = lw("/askno/", "0")
check("load_web: ... and the answer without a video is in webcheck.txt", c == 0 and "RESULT -1" in o and 'answer: {"code":403}' in a, a)
# ---- 1.2.8: a page's links, the site's search, O ----
def site(*a, js="0", tmpl="-", path="/s/"):
    LOG.clear()
    r = subprocess.run([f"{T}/lw", B + path, js, tmpl, *map(str, a)], capture_output=True, text=True, cwd=T, timeout=90)
    parts = [x.split("\n") for x in r.stdout.split("== ")]
    items = [[l[5:] for l in p if l.startswith("ITEM ")] for p in parts]
    return r.returncode, items, r.stdout + r.stderr + open(f"{T}/webcheck.txt").read(), [x[1] for x in LOG]
c, it, a, lg = site(1, "o", "o")
check("links: the home page's cards, X plays the page's one video, O goes back without loading", c == 0 and it[0][:2] == ["Search the site | web-search:", f"Film One | web:{B}/s/film/1 | poster {B}/p/1.jpg"]
      and it[0][-1] == f"Next page | web-more:{B}/s/?page=2" and len(it[0]) == 6 and len(it[1]) == 1 and it[1][0].startswith(f"Film One | {B}/v/1.mp4|") and "SINGLE 1" in a and it[2] == it[0] and "NOBACK" in a and lg == ["/s/", "/s/film/1"], a)
c, it, a, lg = site(3, 1, "o", "o")
check("links: a series: its episodes first, without the links known already", c == 0 and [x.split(" | ")[0] for x in it[1]] == ["Search the site", "1. Bölüm", "2. Bölüm", "Extra"] and "/v/e1.m3u8|" in it[2][0] and it[3] == it[1] and it[4] == it[0], a)
c, it, a, lg = site(4)
check("links: a page with neither: says why, the list stays", c == 0 and "RESULT -1 The site makes its video with JavaScript: turn on" in a and it[1] == it[0], a)
c, it, a, lg = site(5)
check("links: the next page is added to the list", c == 0 and [x.split(" | ")[0] for x in it[1]] == ["Search the site", "Film One", "Film Two", "Dizi", "Kapalı", "Film Nine"] and "SEL 5" in a, a)
c, it, a, lg = site("s=kara deniz", 1, "o", "o")
check("search: the site's own form, titles with the words first", c == 0 and "/s/find?q=kara%20deniz&t=v" in lg and it[1][1].startswith("Kara Deniz |") and it[1][2].startswith("Karaman") and len(it[1]) == 5 and "/v/7.mp4|" in it[2][0] and it[4] == it[0], a)
c, it, a, lg = site("s=zzz")
check("search: nothing", c == 0 and "RESULT -1 Nothing found" in a and it[1] == it[0], a)
c, it, a, lg = site("s=kara deniz", path="/none/")
check("search: a site without one", c == 0 and "search was not found" in a, a)
c, it, a, lg = site("s=kara deniz", path="/none/", tmpl="/s/find?q=%s")
check("search: the address written in the playlist", c == 0 and it[1][1].startswith("Kara Deniz |"), a)
c, it, a, lg = site("s=kara deniz", path="/os/")
check("search: OpenSearch", c == 0 and "/os.xml" in lg and it[1][1].startswith("Kara Deniz |"), a)
c, it, a, lg = site("s=kara deniz", 1, js="1", path="/spa/")
check("search: a page made by scripts: its links, its search box, the result's video", c == 0 and [x.split(" | ")[0] for x in it[0]] == ["Search the site", "Bir", "Iki", "Uc"] and it[1][1].startswith("Kara Deniz |") and "/v/7.mp4|" in it[2][0], a)
c, it, a, lg = site(js="1", path="/")
check("a home page with enough links: no scripts, the look for a video offered", c == 0 and "/app.js" not in lg and it[0][-1].startswith("Look for a video on this page | web-video:") , a)
c, it, a, lg = site(2, path="/both/")
check("a page with a video and a list: both", c == 0 and it[0][1].startswith("Links on this page | web-links:") and len(it[1]) == 2 or len(it[0]) == 2, a)
# ---- 1.2.9 ----
import time
t = time.time(); c, it, a, lg = site(js="1", path="/head/")
check("HEAD: no waiting for a body that does not come", c == 0 and "/v/h.mp4|" in it[0][0] and [x[0] for x in LOG].count("HEAD") == 3 and time.time() - t < 6, a)
t = time.time(); c, it, a, lg = site("s=kara deniz", js="1", path="/slow/")
check("search: a page that never rests: the words get in all the same", c == 0 and it[1][1].startswith("Kara Deniz |") and lg.count("/slow/") == 2, a)
c, it, a, lg = site("s=kara deniz", js="1", path="")
check("a home page without its last /: listed at once, its scripts once for the search", c == 0 and it[0][-1].startswith("Look for") and lg.count("/app.js") == 1 and lg.count("/") == 2, a)
c, it, a, lg = site(1, 13, js="1", path="/lists/")
check("a page that is mostly a list: no scripts; the look for a video plays it", c == 0 and len(it[1]) == 14 and it[1][13].startswith("Look for") and "/v/l.mp4|" in it[2][0] and "SINGLE 1" in a, a)
c, it, a, lg = site(2, js="1", path="/lists/")
check("the same with og:type video: its scripts run at once", c == 0 and len(it[1]) == 1 and "/v/l.mp4|" in it[1][0], a)
# ---- 1.2.10 ----
c, it, a, lg = site(path="/hls10/")
check("a film as HLS: a film, its subtitles with it, one video", c == 0 and len(it[0]) == 1 and "FILM 0" in a and "SUBS fre 1 for it" in a, a)
c, it, a, lg = site(js="1", path="/gen/")
check("scripts that make a list: enough when it stands", c == 0 and len(it[0]) == 16 and it[0][-1].startswith("Look for") and "scripts of" in a and ": list;" in a, a)
c, it, a, lg = site("s=kara deniz", js="0", path="/sp/")
check("search: through the page its search link opens (a form there)", c == 0 and "/sp/search" in lg and it[1][1].startswith("Kara Deniz |"), a)
c, it, a, lg = site("s=kara deniz", js="1", path="/sj/")
check("search: the search page's box, the heavy page not run again", c == 0 and it[1][1].startswith("Kara Deniz |") and lg.count("/sj/ara") >= 1 and lg.count("/sj/") == 1, a)
# ---- 1.2.15 ----
c, it, a, lg = site(1, "o", 2, js="1", path="/pre/")
ms = [int(x) for x in re.findall(r"requests, (\d+) ms", a)]
check("scripts: fetched while the ones before them run, not again for the next page", c == 0 and "/v/pre1.m3u8|" in it[1][0] and "/v/pre2.m3u8|" in it[3][0] and all(lg.count(f"/pre/s{i}.js") == 1 for i in range(5)) and not any("gtag" in x for x in lg[:lg.index("/pre/s4.js")]) and ms[0] < 3700 and ms[1] < 3000, f"{ms} {lg}\n" + a)
c, it, a, lg = site(js="1", path="/yt/")
check("a YouTube player: said, not run", c == 0 and "is on YouTube" in a and not any("youtube" in x for x in lg), a)
# ---- 1.2.11 ----
t = time.time(); c, it, a, lg = site(js="1", path="/busy/")
check("scripts that never rest: the list ends them", c == 0 and len(it[0]) == 16 and ": list;" in a and time.time() - t < 11, a)
c, it, a, lg = site(1, js="1", path="/feed/pod.xml")
check("a feed: a podcast's file, a page", c == 0 and it[0][0].startswith(f"Bölüm 1 & co | {B}/pod/1.mp3?a=1&b=2|") and f"poster {B}/i.jpg" in it[0][0] and it[0][1].startswith(f"Yazi | web:{B}/feed/page") and "FILM 0" in a, a)
c, it, a, lg = site(1, "o", js="1", path="/feedpage/")
check("a page without anything but a feed: the feed; its row's page plays, O goes back", c == 0 and len(it[0]) == 2 and "/feed/c" not in lg and "/v/f.mp4|" in it[1][0] and it[2] == it[0], a)
c, it, a, lg = site(path="/feed/empty")
check("a feed with nothing", c == 0 and "Nothing to play in this feed" in a, a)
c, it, a, lg = site(js="1", path="/prov/")
check("a provider's player: its documented playlist", c == 0 and it[0][0].startswith("Pr | https://stream.mux.com/abcdefghijklmnopqrstuvwxyz0123.m3u8|"), a)
psrv = ThreadingHTTPServer(("127.0.0.1", 0), PT)
threading.Thread(target=psrv.serve_forever, daemon=True).start()
B0, B = B, f"http://127.0.0.1:{psrv.server_port}"
c, it, a, lg = site(51, "o", js="1", path="/")
check("PeerTube: the home page's list by its interface, the next part, no scripts", c == 0 and it[0][1] == f"Film 0 \u00b7 1:05 | web:{B}/w/a0 | poster {B}/t/0.jpg" and len(it[0]) == 52 and it[0][51].startswith("Next page | web-more:") and len(it[1]) == 61 and it[1][60].startswith("Film 59") and "/app.js" not in lg, a)
c, it, a, lg = site(6, "o", js="1", path="/")
check("PeerTube: a row plays at once: HLS as a film, its subtitles; the page itself is not read", c == 0 and it[1][0].startswith(f"Film 5 | {B}/h/m.m3u8|") and "SUBS fre 1 for it" in a and "/w/a5" not in lg and "SINGLE 1" in a and it[2] == it[0], a)
c, it, a, lg = site("s=kara deniz", 1, js="1", path="/c/kanal@x.org/videos")
check("PeerTube: a channel; the search", c == 0 and len(it[0]) == 4 and it[1][1].startswith("Film 5") and len(it[1]) == 2 and "/h/m.m3u8|" in it[2][0], a)
c, it, a, lg = site("s=yok", js="1", path="/w/p/9")
check("PeerTube: a playlist; a search without a result", c == 0 and [x.split(" ")[1] for x in it[0][1:]] == ["7"] and "RESULT -1 Nothing found" in a and "/app.js" not in lg, a)
c, it, a, lg = site(js="1", path="/w/a6")
check("PeerTube: a video's page: its file up to 720p", c == 0 and "/f/720.mp4|" in it[0][0] and "/app.js" not in lg, a)
c, it, a, lg = site(js="1", path="/w/a9")
check("PeerTube: no answer: as any other page", c == 0 and "0 videos" in a and "/app.js" in lg, a)
# ---- 1.2.12 ----
P0 = B; B = f"http://localhost:{psrv.server_port}"
c, it, a, lg = site(1, js="1", path="/")
check("the search over all PeerTube sites: the newest; a row plays from its own site", c == 0 and [x.split(" | ")[1] for x in it[0][1:]] == [f"web:{P0}/videos/watch/a5", f"web:{P0}/videos/watch/a6"] and "poster " + P0 in it[0][1] and it[1][0].startswith(f"Film 5 | {P0}/h/m.m3u8|") and "/videos/watch/a5" not in lg, a)
INDEX[0] = 0
c, it, a, lg = site("s=deniz", js="1", path="/")
check("... without a list: its search row alone, the search works", c == 0 and len(it[0]) == 1 and it[0][0].endswith("web-search:") and len(it[1]) == 3, a)
# ---- 1.2.14 ----
B0_, B = B, AB
c, it, a, lg = site(2, "o", 101, "s=linux kernel", "s=yok", path="/")
check("media.ccc.de: the newest, a talk (the bigger one up to 720p, subtitles), the next page, the search", c == 0 and it[0][1] == f"Talk 0 \u00b7 1:01:01 | web:{AB}/v/38c3-0-talk | poster http://t.test/0.jpg" and len(it[0]) == 102
      and it[1][0].startswith(f"Talk 1 | {AB}/f/sd.mp4|") and len(it[3]) == 104 and it[4][1].startswith("Talk 7") and "Nothing found" in a, a)
c, it, a, lg = site(path="/v/38c3-1-talk")
check("media.ccc.de: a talk's address", c == 0 and it[0][0].startswith(f"Talk 1 | {AB}/f/sd.mp4|") and "SUBS ger 1 for it" in a and "FILM 0" in a, a)
c, it, a, lg = site(1, path="/c/38c3")
check("media.ccc.de: a conference", c == 0 and len(it[0]) == 3 and "/f/sd.mp4" in a, a)
c, it, a, lg = site(1, path="/b")
check("media.ccc.de: the conferences", c == 0 and it[0][1].startswith("38C3 | web:") and len(it[1]) == 3, a)
os.environ["DLNA"] = "1"
c, it, a, lg = site(0, 100, "o", 1, path="/")
D = f"http://127.0.0.1:{asrv.server_port}"
check("DLNA: the only server's folders, a folder's films (the file itself, not the converted one), the next part", c == 0 and [x.split(" | ")[0] for x in it[0]] == ["Videolar", "M\u00fczik & ses"] and it[0][0].split(" | ")[1] == f"web:dlna:0:1:64:{D}/ctl/cd"
      and len(it[1]) == 101 and it[1][3] == f"Film 3 | {D}/m/3.mkv?a=1&b=2" and it[1][100].startswith("Next page | web-more:dlna:100:1:64:") and len(it[2]) == 130 and it[2][129].startswith("Film 129") and len(it[3]) == 2 and "No folders or video files here" in a, a)
check("DLNA: asked as the service wants", any(isinstance(x, tuple) and x[3] == '"urn:schemas-upnp-org:service:ContentDirectory:1#Browse"' for x in UP), str(UP[-3:]))
UDP_ON[0] = 0
c, it, a, lg = site(path="/")
check("DLNA: nobody answers: said", c == 0 and "No media server (DLNA) answered" in a, a)
del os.environ["DLNA"]
os.environ["ADR"] = "1"
def adr(u):
    r = subprocess.run([f"{T}/lw", u, "0"], capture_output=True, text=True, cwd=T, timeout=60)
    return r.stdout.split("ADR ")[-1].strip() + r.stderr[-1500:]
for p, w in (("list", "n 1 st 200 http 0 kind 2 film 0"), ("hls", "n 1 st 200 http 0 kind 1 film 0"), ("mpd", "n 1 st 200 http 0 kind 1 film 0"), ("film", "n 1 st 200 http 0 kind 1 film 1"),
             ("page", "n 1 st 200 http 0 kind 3 film 0"), ("live", "n 1 st 200 http 0 kind 1 film 0"), ("none", "n 0 st 404 http 0 kind -1 film 0")):
    x = adr(f"{D}/a/{p}")
    check(f"an address: {p}", x == f"{w} {D}/a/{p}", x)
x = adr(f"https://127.0.0.1:{asrv.server_port}/a/list")
check("an address: https:// typed, the server has only http", x == f"n 1 st 200 http 1 kind 2 film 0 {D}/a/list", x)
x = adr("https://127.0.0.1:9/a")
check("an address: nobody there: stays https", x.startswith("n 0 st 0 http 0") and x.endswith("https://127.0.0.1:9/a"), x)
del os.environ["ADR"]
B = B0_
# ---- 1.2.13 ----
msrv = ThreadingHTTPServer(("127.0.0.1", 0), M13)
threading.Thread(target=msrv.serve_forever, daemon=True).start()
B = f"http://127.0.0.1:{msrv.server_port}"
c, it, a, lg = site(1, "o", 2, js="1", path="/")
check("MediaCMS: its list without scripts; a video as HLS with subtitles; one as its best file up to 720p", c == 0 and it[0][1] == f"Clip 1 \u00b7 1:01 | web:{B}/view?m=t1 | poster {B}/th/1.jpg" and len(it[0]) == 4 and it[0][3].startswith("Next page")
      and it[1][0].startswith(f"Clip 1 | {B}/media/hls/x/master.m3u8|") and "SUBS tur 1 for it" in a and it[3][0].startswith(f"Clip 3 | {B}/e/720.mp4|") and "/app.js" not in lg, a)
c, it, a, lg = site(3, "s=clip", js="1", path="/")
check("MediaCMS: the next part, the search", c == 0 and [x.split(" ")[1] for x in it[1][1:]] == ["1", "3", "4"] and it[2][1].startswith("Clip 3") and len(it[2]) == 2, a)
c, it, a, lg = site(js="1", path="/view?m=t1")
check("MediaCMS: a video's page", c == 0 and "/media/hls/x/master.m3u8|" in it[0][0], a)
c, it, a, lg = site(js="1", path="/oc/")
check("Owncast: on: the channel", c == 0 and len(it[0]) == 1 and it[0][0].startswith(f"Kanal | {B}/hls/stream.m3u8|") and "FILM 0" not in a, a)
OC_ON[0] = 0
c, it, a, lg = site(js="1", path="/oc/")
check("Owncast: off: said", c == 0 and "This Owncast channel is not live now" in a and "/app.js" not in lg, a)
c, it, a, lg = site(js="1", path="/dash/")
check("DASH: a film to play", c == 0 and it[0][0].startswith(f"D | {B}/d/1.mpd|") and "FILM 0" in a, a)
c, it, a, lg = site(js="0", path="/dash/drm")
check("DASH with DRM: said", c == 0 and "RESULT -1 The video is protected (DRM)" in a, a)
c, it, a, lg = site(js="0", path="/dash/both")
check("DASH beside a file: the file", c == 0 and len(it[0]) == 1 and "/v.mp4|" in it[0][0], a)
JF = f"{T}/jf.txt"
if os.path.exists(JF): os.remove(JF)
os.environ["JF"] = 'ali "x"|gizli\\1'
c, it, a, lg = site(2, 1, "o", 2, "o", 3, js="1", path="/jf/web/index.html#/home")
U = f"{B}/jf/Users/uid1/Items"
check("Jellyfin: the libraries, a folder, a film as it is, a film converted, the next part", c == 0 and [x.split(" | ")[0] for x in it[0]] == ["Search the site", "Continue watching", "Filmler", "Diziler"]
      and it[1][1] == f"Film A (1999) \u00b7 1:01:01 | web:{U}/f1 | poster {B}/jf/Items/f1/Images/Primary?maxHeight=360&quality=80&format=Jpg"
      and it[2][0].startswith(f"Film A | {B}/jf/Videos/f1/stream?static=true&MediaSourceId=msf1&ApiKey=tok1 |") and "SUBS tur 1 for it" in a and a.count("SUBS") >= 3 and "SUBS eng 1" in a
      and it[4][0].startswith(f"Film B | {B}/jf/Videos/f2/master.m3u8?MediaSourceId=msf2&VideoCodec=h264") and "converts this one (hevc)" in a and it[6][3].startswith("Film C") and "FILM 0" in a, a)
check("Jellyfin: the key is in no row and not in the report", "ApiKey" not in "".join(it[0] + it[1] + it[6]) and all("ApiKey" not in x for x in a.split("\n") if x.startswith((" ", "page", "http"))), a)
c, it, a, lg = site(3, "s=film b", "s=yok", js="1", path="/jf")
check("Jellyfin: the kept key (no second login), a series' episode, the search", c == 0 and not any("AuthenticateByName" in x for x in lg) and it[1][1].startswith("S01E02 Pilot") and it[2][1].startswith("Film B") and "Nothing found" in a, a)
M13.TOK[0] = 5
c, it, a, lg = site(js="1", path="/jf")
check("Jellyfin: the key is not good any more: in again", c == 0 and len(it[0]) == 4 and "tok6" in open(JF).read() and open(JF).read().count("\n") == 1, a)
os.environ["JF"] = "ali|x"
c, it, a, lg = site(js="1", path="/jf")
check("Jellyfin: a wrong password: said", c == 0 and "Jellyfin: wrong username or password" in a and sum("Authenticate" in x for x in lg) == 1, a)
del os.environ["JF"]
B = B0
c, it, a, lg = site(1, js="1", path="/rob/")
check("a robot test: the site's open feed", c == 0 and it[0][0].startswith("Bölüm 1") and "open feed is listed" in a and lg.count("/rob/") == 1, a)
ROBFEED[0] = 0
c, it, a, lg = site(js="1", path="/rob/")
check("a robot test for the feed too: said, nothing else asked", c == 0 and "robot test" in a and "RESULT -1" in a and lg.count("/feed/") == 1 and "/rss.xml" not in lg, a)
t = time.time(); c, it, a, lg = site("s=deniz", js="1", path="/endless/")
check("search: scripts that never rest: its results end it", c == 0 and it[1][1].startswith("Deniz A") and int(a.rsplit(" requests, ", 1)[1].split()[0]) < 7000, a)
for i in range(7): site(path="/none/")
w = open(f"{T}/webcheck.txt").read()
check("webcheck.txt keeps five pages", w.count("web page check") == 5 and w.startswith("Vita IPTV "), w)
print("all jsweb tests passed" if not bad else f"{bad} jsweb tests FAILED")
sys.exit(1 if bad else 0)
