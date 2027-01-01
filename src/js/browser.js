/* 1.2.7: the small browser a page's scripts run in (QuickJS, src/jsweb.c): a document they can read and change, timers,
 * fetch / XMLHttpRequest, a <video> that plays nothing and tells which address it was given. No picture is laid out.
 * From C: __net(method, url, headers, body, kind) __utf8(buffer) __enc(text) __found(url, type, how) __frame(url)
 * __flag(name) __cookie(url[, set]) __log(text) __run(code, name) __runModule(code, name) __ua */
(function (G) {
'use strict';
const net = G.__net, utf8 = G.__utf8, enc = G.__enc, found = G.__found, frame = G.__frame, flag = G.__flag, cookie = G.__cookie,
      log = G.__log, run = G.__run, runModule = G.__runModule, jobs = G.__jobs, nav = G.__nav, UA = G.__ua;
for (const k of ['__net', '__utf8', '__enc', '__found', '__frame', '__flag', '__cookie', '__log', '__run', '__runModule', '__jobs', '__nav', '__ua']) delete G[k];
const def = (o, k, v) => Object.defineProperty(o, k, { value: v, writable: true, configurable: true, enumerable: false });
const say = (what, e) => { let t; try { t = e && e.stack && e.message ? e.message + ' ' + String(e.stack).split('\n')[0].trim() : String(e && e.message || e); } catch (x) { t = '?'; } log(what + ': ' + t); };

/* ---- time: waiting is skipped, the order is kept ---- */
let vnow = 0, tseq = 1;
const timers = new Map(), heap = [];                       /* 1.2.10: a heap (all of them were looked through for each task) */
const before = (a, b) => a.at < b.at || (a.at === b.at && a.seq < b.seq);
function push(t) { let i = heap.length; heap.push(t); while (i) { const p = i - 1 >> 1; if (!before(t, heap[p])) break; heap[i] = heap[p]; i = p; } heap[i] = t; }
function pop() { const top = heap[0], t = heap.pop(), n = heap.length; if (n) { let i = 0; for (;;) { let c = 2 * i + 1; if (c >= n) break; if (c + 1 < n && before(heap[c + 1], heap[c])) c++; if (!before(heap[c], t)) break; heap[i] = heap[c]; i = c; } heap[i] = t; } return top; }
const lazy = [];                                           /* 1.2.10: other sites' scripts: when the page has nothing else to do */
function addTimer(fn, ms, args, every) {
    const id = tseq++;
    ms = Math.max(0, Number(ms) || 0);
    const t = { at: vnow + ms, seq: id, id, fn, args, every: every ? Math.max(ms, 10) : 0 };
    timers.set(id, t); push(t);
    return id;
}
const task = fn => { addTimer(fn, 0, []); };
G.setTimeout = (f, ms, ...a) => addTimer(f, ms, a, false);
G.setInterval = (f, ms, ...a) => addTimer(f, ms, a, true);
G.clearTimeout = G.clearInterval = id => { timers.delete(id); };
G.setImmediate = (f, ...a) => addTimer(f, 0, a, false);
G.clearImmediate = G.clearTimeout;
G.requestAnimationFrame = f => addTimer(() => f(vnow), 16, [], false);
G.cancelAnimationFrame = G.clearTimeout;
G.requestIdleCallback = f => addTimer(() => f({ didTimeout: false, timeRemaining: () => 20 }), 1, [], false);
G.cancelIdleCallback = G.clearTimeout;
if (!G.queueMicrotask) G.queueMicrotask = f => { Promise.resolve().then(f); };
function step(limit) {                                   /* the next one due: its time; -1: none (before limit) */
    while (heap.length && timers.get(heap[0].id) !== heap[0]) pop();   /* (cleared ones) */
    let b = heap[0];
    if (!b || b.at > limit) {
        if (!lazy.length || limit < lazy[0].at) return -1;
        b = lazy.shift();
    } else pop();
    if (b.at > vnow) vnow = b.at;
    if (b.every) { b.at = vnow + b.every; b.seq = tseq++; push(b); } else timers.delete(b.id);
    try { if (typeof b.fn === 'function') b.fn.apply(G, b.args); else run(String(b.fn), 'timer'); } catch (e) { report(e, 'timer'); }
    return vnow;
}
const T0 = Date.now();
def(G, 'performance', { now: () => vnow + 0.1, timeOrigin: T0, timing: { navigationStart: T0, fetchStart: T0, domLoading: T0, loadEventEnd: 0 }, navigation: { type: 0 },
    mark() {}, measure() {}, clearMarks() {}, clearMeasures() {}, getEntriesByType: () => [], getEntriesByName: () => [], getEntries: () => [], setResourceTimingBufferSize() {} });

/* ---- events ---- */
class Event {
    constructor(type, o) { o = o || {}; this.type = String(type); this.bubbles = !!o.bubbles; this.cancelable = !!o.cancelable; this.composed = !!o.composed;
        this.defaultPrevented = false; this.target = this.currentTarget = this.srcElement = null; this.eventPhase = 0; this.timeStamp = vnow; this.isTrusted = false; this._stop = 0; }
    preventDefault() { if (this.cancelable) this.defaultPrevented = true; }
    stopPropagation() { this._stop |= 1; }
    stopImmediatePropagation() { this._stop |= 3; }
    initEvent(t, b, c) { this.type = t; this.bubbles = !!b; this.cancelable = !!c; }
    composedPath() { const p = []; for (let n = this.target; n; n = n.parentNode || n.host) p.push(n); p.push(G); return p; }
    get returnValue() { return !this.defaultPrevented; } set returnValue(v) { if (!v) this.preventDefault(); }
    get cancelBubble() { return !!(this._stop & 1); } set cancelBubble(v) { if (v) this._stop |= 1; }
}
class CustomEvent extends Event { constructor(t, o) { super(t, o); this.detail = o && 'detail' in o ? o.detail : null; } initCustomEvent(t, b, c, d) { this.initEvent(t, b, c); this.detail = d; } }
const evSub = (name, props, Base) => { const C = { [name]: class extends (Base || Event) { constructor(t, o) { super(t, o); o = o || {}; for (const k in props) this[k] = k in o ? o[k] : props[k]; } } }[name]; def(G, name, C); return C; };
def(G, 'Event', Event); def(G, 'CustomEvent', CustomEvent);
const UIEvent = evSub('UIEvent', { view: null, detail: 0 });
const MouseEvent = evSub('MouseEvent', { clientX: 0, clientY: 0, screenX: 0, screenY: 0, pageX: 0, pageY: 0, button: 0, buttons: 0, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, relatedTarget: null }, UIEvent);
evSub('PointerEvent', { pointerId: 1, pointerType: 'mouse', isPrimary: true }, MouseEvent); evSub('WheelEvent', { deltaX: 0, deltaY: 0 }, MouseEvent);
evSub('KeyboardEvent', { key: '', code: '', keyCode: 0, which: 0 }, UIEvent); evSub('TouchEvent', { touches: [], changedTouches: [] }, UIEvent); evSub('FocusEvent', { relatedTarget: null }, UIEvent);
evSub('InputEvent', { data: null, inputType: '' }, UIEvent);
const MessageEvent = evSub('MessageEvent', { data: null, origin: '', source: null, ports: [] });
const ProgressEvent = evSub('ProgressEvent', { lengthComputable: false, loaded: 0, total: 0 });
const ErrorEvent = evSub('ErrorEvent', { message: '', filename: '', lineno: 0, colno: 0, error: null });
evSub('PopStateEvent', { state: null }); evSub('HashChangeEvent', { oldURL: '', newURL: '' }); evSub('StorageEvent', { key: null }); evSub('PromiseRejectionEvent', { promise: null, reason: null }); evSub('AnimationEvent', {}); evSub('TransitionEvent', {});
const LS = Symbol('listeners');
const addL = function (type, fn, o) {
    if (!fn) return;
    const t = this == null ? G : this, m = t[LS] || (def(t, LS, new Map()), t[LS]), cap = typeof o === 'object' && o ? !!o.capture : !!o;
    let a = m.get(type); if (!a) m.set(type, a = []);
    for (const l of a) if (l.fn === fn && l.cap === cap) return;
    const l = { fn, cap, once: !!(o && o.once) };
    a.push(l);
    if (o && o.signal && o.signal.addEventListener) o.signal.addEventListener('abort', () => { const i = a.indexOf(l); if (i >= 0) a.splice(i, 1); });
};
const remL = function (type, fn, o) {
    const t = this == null ? G : this, a = t[LS] && t[LS].get(type), cap = typeof o === 'object' && o ? !!o.capture : !!o;
    if (a) for (let i = 0; i < a.length; i++) if (a[i].fn === fn && a[i].cap === cap) { a.splice(i, 1); return; }
};
function fire1(t, ev, phase) {
    ev.currentTarget = t; ev.eventPhase = phase;
    const a = t[LS] && t[LS].get(ev.type);
    if (phase !== 1) {
        let h = t['on' + ev.type];
        if (typeof h !== 'function' && t.getAttribute) { const s = t.getAttribute('on' + ev.type); if (s) try { h = new Function('event', s); } catch (e) { h = null; } }
        if (typeof h === 'function') try { if ((t === G && ev.type === 'error' ? h.call(t, ev.message, ev.filename, ev.lineno, ev.colno, ev.error) : h.call(t, ev)) === false) ev.preventDefault(); } catch (e) { report(e, 'on' + ev.type); }
    }
    if (a) for (const l of a.slice()) {
        if (ev._stop & 2) break;
        if ((phase === 1 && !l.cap) || (phase === 3 && l.cap)) continue;
        if (l.once) { const i = a.indexOf(l); if (i >= 0) a.splice(i, 1); }
        try { if (typeof l.fn === 'function') l.fn.call(t, ev); else if (l.fn.handleEvent) l.fn.handleEvent(ev); } catch (e) { report(e, 'event ' + ev.type); }
    }
}
const dispatch = function (ev) {
    const t = this == null ? G : this, path = [];
    ev.target = ev.srcElement = t; ev._stop = 0;
    if (t.nodeType) { for (let n = t.parentNode || t.host; n; n = n.parentNode || n.host) path.push(n); if (t !== G) path.push(G); }
    for (let i = path.length - 1; i >= 0 && !(ev._stop & 1); i--) fire1(path[i], ev, 1);
    if (!(ev._stop & 1)) fire1(t, ev, 2);
    if (ev.bubbles) for (let i = 0; i < path.length && !(ev._stop & 1); i++) fire1(path[i], ev, 3);
    ev.currentTarget = null; ev.eventPhase = 0;
    return !ev.defaultPrevented;
};
class EventTarget {}
for (const [k, f] of [['addEventListener', addL], ['removeEventListener', remL], ['dispatchEvent', dispatch]]) { def(EventTarget.prototype, k, f); def(G, k, f); }
def(G, 'EventTarget', EventTarget);
let reporting = 0, nreports = 0;
function report(e, where) {
    if (nreports++ < 40) say('error in ' + where, e);
    if (reporting) return;
    reporting = 1;
    try { fire1(G, new ErrorEvent('error', { message: String(e && e.message || e), error: e, filename: where, cancelable: true }), 2); } catch (x) {}
    reporting = 0;
}
if (!G.DOMException) def(G, 'DOMException', class DOMException extends Error { constructor(m, n) { super(m); def(this, 'name', n || 'Error'); } });
const domErr = (m, n) => new G.DOMException(m, n);

/* ---- addresses ---- */
const SPECIAL = { 'http:': '80', 'https:': '443', 'ws:': '80', 'wss:': '443', 'ftp:': '21', 'file:': '' };
const pct = (s, re) => s.replace(re, c => encodeURIComponent(c).replace(/^([^%])$/, x => '%' + x.charCodeAt(0).toString(16).toUpperCase()));
const lone = s => { try { encodeURIComponent(s); return s; } catch (e) { return s.replace(/[\ud800-\udfff]/g, '\ufffd'); } };
function dots(p) { const o = []; const a = p.split('/'); for (let i = 1; i < a.length; i++) { const s = a[i], l = i === a.length - 1; if (s === '..' || /^(%2e|\.)(%2e|\.)$/i.test(s)) { o.pop(); if (l) o.push(''); } else if (s === '.' || /^%2e$/i.test(s)) { if (l) o.push(''); } else o.push(s); } return '/' + o.join('/'); }
class URLSearchParams {
    constructor(i) { this._l = []; this._u = null; if (i == null) return;
        if (typeof i === 'string') this._p(i); else if (i instanceof URLSearchParams) this._l = i._l.map(x => x.slice());
        else if (typeof i[Symbol.iterator] === 'function') for (const [k, v] of i) this._l.push([String(k), String(v)]); else for (const k in i) this._l.push([k, String(i[k])]); }
    _p(s) { if (s[0] === '?') s = s.slice(1); const d = x => { x = x.replace(/\+/g, ' '); try { return decodeURIComponent(x); } catch (e) { return x; } }; this._l = s ? s.split('&').filter(Boolean).map(p => { const i = p.indexOf('='); return i < 0 ? [d(p), ''] : [d(p.slice(0, i)), d(p.slice(i + 1))]; }) : []; }
    _c() { if (this._u) { const s = this.toString(); this._u._q = s ? '?' + s : ''; } }
    append(k, v) { this._l.push([String(k), String(v)]); this._c(); }
    set(k, v) { k = String(k); const i = this._l.findIndex(x => x[0] === k); if (i < 0) this._l.push([k, String(v)]); else { this._l[i][1] = String(v); this._l = this._l.filter((x, j) => j <= i || x[0] !== k); } this._c(); }
    delete(k) { this._l = this._l.filter(x => x[0] !== String(k)); this._c(); }
    get(k) { const x = this._l.find(x => x[0] === String(k)); return x ? x[1] : null; }
    getAll(k) { return this._l.filter(x => x[0] === String(k)).map(x => x[1]); }
    has(k) { return this._l.some(x => x[0] === String(k)); }
    sort() { this._l.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); this._c(); }
    forEach(f, t) { for (const [k, v] of this._l) f.call(t, v, k, this); }
    keys() { return this._l.map(x => x[0])[Symbol.iterator](); } values() { return this._l.map(x => x[1])[Symbol.iterator](); } entries() { return this._l.map(x => x.slice())[Symbol.iterator](); }
    [Symbol.iterator]() { return this.entries(); } get size() { return this._l.length; }
    toString() { const e = s => encodeURIComponent(lone(s)).replace(/%20/g, '+').replace(/[!'()~]/g, c => '%' + c.charCodeAt(0).toString(16).toUpperCase()); return this._l.map(x => e(x[0]) + '=' + e(x[1])).join('&'); }
}
class URL {
    constructor(u, b) {
        u = String(u).trim().replace(/[\t\n\r]/g, '');
        let m = /^([a-zA-Z][a-zA-Z0-9+.-]*):(.*)$/s.exec(u);
        if (m && SPECIAL[m[1].toLowerCase() + ':'] !== undefined && !/^[\/\\]/.test(m[2]) && b !== undefined && new URL(b).protocol === m[1].toLowerCase() + ':') { u = m[2]; m = null; }
        if (!m) {
            if (b === undefined) throw new TypeError('Invalid URL: ' + u);
            const B = b instanceof URL ? b : new URL(b);
            if (B._o) { if (u[0] === '#') { Object.assign(this, B); this._h = u; return; } throw new TypeError('Invalid URL: ' + u); }
            u = u.replace(/^[^?#]*/, x => x.replace(/\\/g, '/'));
            const o = B.protocol + '//' + (B.username ? B.username + (B.password ? ':' + B.password : '') + '@' : '') + B.host;
            if (u.startsWith('//')) u = B.protocol + u;
            else if (u[0] === '/') u = o + u;
            else if (u === '') u = o + B.pathname + B._q;
            else if (u[0] === '?') u = o + B.pathname + u;
            else if (u[0] === '#') u = o + B.pathname + B._q + u;
            else u = o + B.pathname.replace(/[^\/]*$/, '') + u;
            m = /^([a-zA-Z][a-zA-Z0-9+.-]*):(.*)$/s.exec(u);
        }
        this.protocol = m[1].toLowerCase() + ':';
        let r = m[2], i;
        this._h = ''; this._q = ''; this.username = this.password = ''; this._o = false;
        if ((i = r.indexOf('#')) >= 0) { this._h = pct(r.slice(i), /[ "<>`]|[^\x00-\x7f]/gu); r = r.slice(0, i); if (this._h === '#') this._h = ''; }
        if ((i = r.indexOf('?')) >= 0) { this._q = pct(lone(r.slice(i)), /[ "<>']|[^\x00-\x7f]/gu); r = r.slice(0, i); if (this._q === '?') this._q = ''; }
        if (SPECIAL[this.protocol] === undefined) { this._o = true; this.hostname = this.port = ''; this.pathname = r; return; }
        r = r.replace(/\\/g, '/').replace(/^\/*/, '');
        i = r.indexOf('/');
        let a = i < 0 ? r : r.slice(0, i);
        this.pathname = dots(pct(lone(i < 0 ? '/' : r.slice(i)), /[ "<>`{}]|[^\x00-\x7f]/gu));
        if ((i = a.lastIndexOf('@')) >= 0) { const c = a.slice(0, i).split(':'); this.username = c.shift(); this.password = c.join(':'); a = a.slice(i + 1); }
        const pm = /^(\[[^\]]*\]|[^:]*)(?::(\d*))?$/.exec(a);
        if (!pm || (!pm[1] && this.protocol !== 'file:')) throw new TypeError('Invalid URL: ' + u);
        this.hostname = pm[1].toLowerCase(); this.port = pm[2] && pm[2] !== SPECIAL[this.protocol] ? String(+pm[2]) : '';
    }
    get host() { return this.hostname + (this.port ? ':' + this.port : ''); } set host(v) { const [h, p] = String(v).split(':'); this.hostname = h; this.port = p || ''; }
    get origin() { return this._o ? 'null' : this.protocol + '//' + this.host; }
    get search() { return this._q; } set search(v) { v = String(v); this._q = v && v !== '?' ? (v[0] === '?' ? v : '?' + v) : ''; if (this._s) this._s._p(this._q); }
    get hash() { return this._h; } set hash(v) { v = String(v); this._h = v && v !== '#' ? (v[0] === '#' ? v : '#' + v) : ''; }
    get searchParams() { if (!this._s) { def(this, '_s', new URLSearchParams(this._q)); def(this._s, '_u', this); } return this._s; }
    get href() { return this._o ? this.protocol + this.pathname + this._q + this._h : this.protocol + '//' + (this.username ? this.username + (this.password ? ':' + this.password : '') + '@' : '') + this.host + this.pathname + this._q + this._h; }
    set href(v) { const n = new URL(v); delete this._s; Object.assign(this, n); }
    toString() { return this.href; } toJSON() { return this.href; }
    static canParse(u, b) { try { new URL(u, b); return true; } catch (e) { return false; } }
    static parse(u, b) { try { return new URL(u, b); } catch (e) { return null; } }
    static createObjectURL(o) { const u = 'blob:' + loc.origin + '/' + (tseq++); blobs.set(u, o); return u; }
    static revokeObjectURL(u) { }
}
const blobs = new Map();
def(G, 'URL', URL); def(G, 'URLSearchParams', URLSearchParams); def(G, 'webkitURL', URL);
let loc = new URL('about:blank'), baseHref = null;
const abs = u => { try { return new URL(u, baseHref || loc.href).href; } catch (e) { return String(u); } };

/* ---- the document ---- */
const VOID = new Set('area base br col embed hr img input link meta param source track wbr'.split(' ')), RAW = new Set(['script', 'style', 'textarea', 'title', 'noscript', 'xmp']);
const HTMLNS = 'http://www.w3.org/1999/xhtml', SVGNS = 'http://www.w3.org/2000/svg';
let doc = null;
class NodeList extends Array { item(i) { return this[i] || null; } namedItem(n) { return this.find(e => e.id === n || e.getAttribute('name') === n) || null; } static get [Symbol.species]() { return Array; } }
const list = a => { const l = new NodeList(); for (const x of a) l.push(x); return l; };
const observers = new Set();
const mutated = (t, rec) => { for (const o of observers) o._note(t, rec); };
/* 1.2.10: memory: an element's attributes in one small array (a Map each took most of a big page's memory), the words that
 * repeat (names, classes) kept once, what is nearly always the same on the prototype */
const words = new Map();
const word = s => { if (s.length > 96) return s; const w = words.get(s); if (w !== undefined) return w; if (words.size > 6000) words.clear(); words.set(s, s); return s; };
const uppers = new Map(), upper = s => { let u = uppers.get(s); if (u === undefined) uppers.set(s, u = s.toUpperCase()); return u; };
class Attrs {
    constructor() { this.l = null; }
    get size() { return this.l ? this.l.length >> 1 : 0; }
    get(k) { const l = this.l; if (l) for (let i = 0; i < l.length; i += 2) if (l[i] === k) return l[i + 1]; return undefined; }
    has(k) { const l = this.l; if (l) for (let i = 0; i < l.length; i += 2) if (l[i] === k) return true; return false; }
    set(k, v) { const l = this.l || (this.l = []); for (let i = 0; i < l.length; i += 2) if (l[i] === k) { l[i + 1] = v; return this; } l.push(word(k), word(v)); return this; }
    delete(k) { const l = this.l; if (l) for (let i = 0; i < l.length; i += 2) if (l[i] === k) { l.splice(i, 2); return true; } return false; }
    keys() { const r = []; for (let i = 0; this.l && i < this.l.length; i += 2) r.push(this.l[i]); return r; }
    [Symbol.iterator]() { const r = []; for (let i = 0; this.l && i < this.l.length; i += 2) r.push([this.l[i], this.l[i + 1]]); return r[Symbol.iterator](); }
}
class Node extends EventTarget {
    constructor(type, name) { super(); if (this.nodeType !== type) this.nodeType = type; this.nodeName = name; this.parentNode = this.firstChild = this.lastChild = this.nextSibling = this.previousSibling = null; }
    get ownerDocument() { return this === doc ? null : doc; }
    get parentElement() { return this.parentNode && this.parentNode.nodeType === 1 ? this.parentNode : null; }
    get childNodes() { const l = new NodeList(); for (let c = this.firstChild; c; c = c.nextSibling) l.push(c); return l; }
    get isConnected() { let n = this; while (n.parentNode || n.host) n = n.parentNode || n.host; return n === doc; }
    get baseURI() { return baseHref || loc.href; }
    hasChildNodes() { return !!this.firstChild; }
    getRootNode() { let n = this; while (n.parentNode) n = n.parentNode; return n; }
    contains(o) { for (; o; o = o.parentNode) if (o === this) return true; return false; }
    compareDocumentPosition(o) { if (o === this) return 0; if (this.contains(o)) return 20; if (o.contains && o.contains(this)) return 10; const p = n => { const a = []; for (; n; n = n.parentNode) a.unshift(n); return a; }, a = p(this), b = p(o); if (a[0] !== b[0]) return 1; let i = 0; while (a[i] === b[i]) i++; for (let n = a[i]; n; n = n.nextSibling) if (n === b[i]) return 4; return 2; }
    isSameNode(o) { return o === this; } isEqualNode(o) { return !!o && (o === this || (o.outerHTML || o.data) === (this.outerHTML || this.data)); }
    normalize() {} lookupNamespaceURI() { return null; }
    _unlink() { const p = this.parentNode; if (!p) return; if (this.previousSibling) this.previousSibling.nextSibling = this.nextSibling; else p.firstChild = this.nextSibling; if (this.nextSibling) this.nextSibling.previousSibling = this.previousSibling; else p.lastChild = this.previousSibling; this.parentNode = this.nextSibling = this.previousSibling = null; }
    _link(n, ref) { n.parentNode = this; if (ref) { n.nextSibling = ref; n.previousSibling = ref.previousSibling; if (ref.previousSibling) ref.previousSibling.nextSibling = n; else this.firstChild = n; ref.previousSibling = n; } else { n.previousSibling = this.lastChild; if (this.lastChild) this.lastChild.nextSibling = n; else this.firstChild = n; this.lastChild = n; } }
    insertBefore(n, ref) {
        if (!n || !n.nodeType) throw new TypeError('not a Node');
        if (n.firstChild ? n.contains(this) : n === this) throw domErr('The new child contains the parent', 'HierarchyRequestError');
        if (ref && ref.parentNode !== this) throw domErr('The node before which the new node is to be inserted is not a child of this node', 'NotFoundError');
        const a = n.nodeType === 11 ? n.childNodes : [n];
        for (const c of a) { if (c === ref) ref = c.nextSibling; if (c.parentNode) { const was = c.parentNode; c._unlink(); if (n.nodeType !== 11 && observers.size) mutated(was, { type: 'childList', removedNodes: list([c]), addedNodes: list([]) }); } this._link(c, ref || null); }
        if (a.length && observers.size) mutated(this, { type: 'childList', addedNodes: list(a), removedNodes: list([]) });
        if (this.isConnected) for (const c of a) connected(c);
        if (this._kids) this._kids(a);
        return n;
    }
    appendChild(n) { return this.insertBefore(n, null); }
    removeChild(n) { if (!n || n.parentNode !== this) throw domErr('The node to be removed is not a child of this node', 'NotFoundError'); const was = this.isConnected; n._unlink(); if (observers.size) mutated(this, { type: 'childList', removedNodes: list([n]), addedNodes: list([]) }); if (was) gone(n); return n; }
    replaceChild(n, o) { const r = o.nextSibling; this.removeChild(o); this.insertBefore(n, r === n ? n.nextSibling : r); return o; }
    get textContent() { if (this.nodeType === 9) return null; let s = ''; for (let c = this.firstChild; c; c = c.nextSibling) if (c.nodeType !== 8) s += c.nodeType === 3 ? c.data : c.textContent; return s; }
    set textContent(v) { while (this.firstChild) this.removeChild(this.firstChild); if (v != null && v !== '') this.appendChild(new Text(String(v))); }
    get nodeValue() { return null; } set nodeValue(v) {}
    cloneNode(deep) {
        let n;
        if (this.nodeType === 3) return new Text(this.data); if (this.nodeType === 8) return new Comment(this.data);
        if (this.nodeType === 11) n = new DocumentFragment(); else { n = make(this.localName, this.namespaceURI); for (const [k, v] of this._a) n._a.set(k, v); n._cloned && n._cloned(this); }
        if (deep) for (let c = this.firstChild; c; c = c.nextSibling) n._link(c.cloneNode(true), null);
        return n;
    }
}
Object.assign(Node, { ELEMENT_NODE: 1, ATTRIBUTE_NODE: 2, TEXT_NODE: 3, COMMENT_NODE: 8, DOCUMENT_NODE: 9, DOCUMENT_TYPE_NODE: 10, DOCUMENT_FRAGMENT_NODE: 11, DOCUMENT_POSITION_DISCONNECTED: 1, DOCUMENT_POSITION_PRECEDING: 2, DOCUMENT_POSITION_FOLLOWING: 4, DOCUMENT_POSITION_CONTAINS: 8, DOCUMENT_POSITION_CONTAINED_BY: 16 });
for (const k of ['ELEMENT_NODE', 'TEXT_NODE', 'COMMENT_NODE', 'DOCUMENT_NODE', 'DOCUMENT_FRAGMENT_NODE']) Node.prototype[k] = Node[k];
class CharacterData extends Node {
    constructor(t, n, d) { super(t, n); this._d = d == null ? '' : String(d); }
    get data() { return this._d; } set data(v) { this._d = v == null ? '' : String(v); if (observers.size) mutated(this, { type: 'characterData', addedNodes: list([]), removedNodes: list([]) }); }
    get nodeValue() { return this._d; } set nodeValue(v) { this.data = v; } get textContent() { return this._d; } set textContent(v) { this.data = v; } get length() { return this._d.length; }
    appendData(s) { this.data += s; } substringData(o, n) { return this._d.substr(o, n); } replaceData(o, n, s) { this.data = this._d.slice(0, o) + s + this._d.slice(o + n); } deleteData(o, n) { this.replaceData(o, n, ''); } insertData(o, s) { this.replaceData(o, 0, s); }
}
class Text extends CharacterData { constructor(d) { super(3, '#text', d); } get wholeText() { return this._d; } splitText(o) { const t = new Text(this._d.slice(o)); this.data = this._d.slice(0, o); if (this.parentNode) this.parentNode.insertBefore(t, this.nextSibling); return t; } }
class Comment extends CharacterData { constructor(d) { super(8, '#comment', d); } }
const nodes = a => { if (a.length === 1 && a[0] && a[0].nodeType) return a[0]; const f = new DocumentFragment(); for (const x of a) f.appendChild(x && x.nodeType ? x : new Text(x)); return f; };
const childMixin = {
    remove() { if (this.parentNode) this.parentNode.removeChild(this); }, before(...a) { if (this.parentNode) this.parentNode.insertBefore(nodes(a), this); },
    after(...a) { if (this.parentNode) this.parentNode.insertBefore(nodes(a), this.nextSibling); }, replaceWith(...a) { const p = this.parentNode, r = this.nextSibling; if (p) { p.removeChild(this); p.insertBefore(nodes(a), r); } },
    get nextElementSibling() { let n = this.nextSibling; while (n && n.nodeType !== 1) n = n.nextSibling; return n; }, get previousElementSibling() { let n = this.previousSibling; while (n && n.nodeType !== 1) n = n.previousSibling; return n; } };
const mix = (C, m) => Object.defineProperties(C.prototype, Object.getOwnPropertyDescriptors(m));
mix(CharacterData, childMixin);

/* selectors: a, #b, .c, [d=e], :not(), :first-child ..., "a b", "a > b", "a + b", "a ~ b", "a, b" */
const selCache = new Map();
function parseSel(s) {
    let r = selCache.get(s);
    if (r) return r;
    const src = s; let i = 0;
    const ident = () => { let o = ''; while (i < s.length) { const c = s[i]; if (c === '\\') { const m = /^\\([0-9a-f]{1,6}) ?/i.exec(s.slice(i)); if (m) { o += String.fromCodePoint(parseInt(m[1], 16)); i += m[0].length; } else { o += s[i + 1] || ''; i += 2; } } else if (/[\w\-\u0080-\uffff]/.test(c)) { o += c; i++; } else break; } return o; };
    const compound = () => {
        const t = [];
        for (;;) {
            const c = s[i];
            if (c === '*') { i++; t.push(() => true); }
            else if (c === '#') { i++; const v = ident(); t.push(e => e._a.get('id') === v); }
            else if (c === '.') { i++; const v = ident(); if (!v) throw domErr("'" + src + "' is not a valid selector", 'SyntaxError'); t.push(e => { const k = e._a.get('class'); return !!k && (' ' + k.replace(/\s+/g, ' ') + ' ').includes(' ' + v + ' '); }); }
            else if (c === '[') {
                const m = /^\[\s*([^\s=~|^$*\]]+)\s*(?:([~|^$*]?=)\s*(?:"((?:[^"\\]|\\.)*)"|'((?:[^'\\]|\\.)*)'|([^\s\]]+))\s*([is])?\s*)?\]/i.exec(s.slice(i));
                if (!m) throw domErr("'" + src + "' is not a valid selector", 'SyntaxError');
                i += m[0].length;
                const k = m[1].replace(/\\/g, '').toLowerCase(), op = m[2], ci = m[6] === 'i', lc = x => ci ? x.toLowerCase() : x, v = lc((m[3] !== undefined ? m[3] : m[4] !== undefined ? m[4] : m[5] || '').replace(/\\(.)/g, '$1'));
                t.push(e => { let a = e._a.get(k); if (a === undefined) return false; if (!op) return true; a = lc(a); return op === '=' ? a === v : op === '^=' ? !!v && a.startsWith(v) : op === '$=' ? !!v && a.endsWith(v) : op === '*=' ? !!v && a.includes(v) : op === '~=' ? a.split(/\s+/).includes(v) : a === v || a.startsWith(v + '-'); });
            } else if (c === ':') {
                i++; if (s[i] === ':') i++;
                const n = ident().toLowerCase(); let arg = null;
                if (s[i] === '(') { let d = 1, j = i + 1; while (j < s.length && d) { if (s[j] === '(') d++; else if (s[j] === ')') d--; j++; } arg = s.slice(i + 1, j - 1); i = j; }
                const idx = (e, last, type) => { let k = 1; for (let x = last ? e.nextElementSibling : e.previousElementSibling; x; x = last ? x.nextElementSibling : x.previousElementSibling) if (!type || x.localName === e.localName) k++; return k; };
                const nth = a => { a = a.trim().toLowerCase(); if (a === 'odd') a = '2n+1'; if (a === 'even') a = '2n'; const m = /^([+-]?\d*)n\s*(?:([+-])\s*(\d+))?$/.exec(a); const A = m ? (m[1] === '' || m[1] === '+' ? 1 : m[1] === '-' ? -1 : +m[1]) : 0, B = m ? (m[3] ? +(m[2] + m[3]) : 0) : +a; return k => A ? (k - B) / A >= 0 && (k - B) % A === 0 : k === B; };
                if (n === 'not') { const q = parseSel(arg); t.push(e => !q.some(x => matchSel(e, x))); }
                else if (n === 'is' || n === 'where' || n === 'matches') { const q = parseSel(arg); t.push(e => q.some(x => matchSel(e, x))); }
                else if (n === 'has') { t.push(e => { try { return !!e.querySelector(/^\s*>/.test(arg) ? ':scope ' + arg : arg); } catch (x) { return false; } }); }
                else if (n === 'first-child') t.push(e => idx(e) === 1); else if (n === 'last-child') t.push(e => idx(e, 1) === 1); else if (n === 'only-child') t.push(e => idx(e) === 1 && idx(e, 1) === 1);
                else if (n === 'first-of-type') t.push(e => idx(e, 0, 1) === 1); else if (n === 'last-of-type') t.push(e => idx(e, 1, 1) === 1);
                else if (n === 'nth-child') { const f = nth(arg.split(' of ')[0]); t.push(e => f(idx(e))); } else if (n === 'nth-last-child') { const f = nth(arg); t.push(e => f(idx(e, 1))); } else if (n === 'nth-of-type') { const f = nth(arg); t.push(e => f(idx(e, 0, 1))); }
                else if (n === 'empty') t.push(e => !e.firstChild); else if (n === 'root') t.push(e => e === doc.documentElement); else if (n === 'scope') t.push((e, sc) => e === sc);
                else if (n === 'checked') t.push(e => !!e.checked || !!e.selected); else if (n === 'disabled') t.push(e => e._a.has('disabled')); else if (n === 'enabled') t.push(e => !e._a.has('disabled'));
                else if (n === 'defined' || n === 'link' || n === 'any-link') t.push(e => n === 'defined' || e._a.has('href')); else if (/^[a-z-]+$/.test(n)) t.push(() => false); else throw domErr("'" + src + "' is not a valid selector", 'SyntaxError');
            } else if (c && /[\w\-\\\u0080-\uffff]/.test(c)) { const v = ident(), l = v.toLowerCase(); if (s[i] === '|') { i++; continue; } t.push(e => e.localName === l || e.localName === v); }
            else break;
        }
        if (!t.length) throw domErr("'" + src + "' is not a valid selector", 'SyntaxError');
        return t;
    };
    r = [];
    s = s.trim();
    do {
        while (/\s/.test(s[i] || '')) i++;
        const c = [{ comb: '', t: compound() }];
        for (;;) {
            const m = /^\s*([>+~])?\s*/.exec(s.slice(i)), had = m[0].length;
            i += had;
            if (i >= s.length || s[i] === ',') break;
            if (!had) throw domErr("'" + src + "' is not a valid selector", 'SyntaxError');
            c.push({ comb: m[1] || ' ', t: compound() });
        }
        r.push(c);
    } while (s[i++] === ',');
    if (selCache.size > 500) selCache.clear();
    selCache.set(src, r);
    return r;
}
function matchSel(e, c, sc, k) {
    if (k === undefined) k = c.length - 1;
    if (!e || e.nodeType !== 1) return false;
    for (const f of c[k].t) if (!f(e, sc)) return false;
    if (!k) return true;
    const b = c[k].comb;
    if (b === '>') return matchSel(e.parentNode, c, sc, k - 1);
    if (b === '+') return matchSel(e.previousElementSibling, c, sc, k - 1);
    if (b === '~') { for (let p = e.previousElementSibling; p; p = p.previousElementSibling) if (matchSel(p, c, sc, k - 1)) return true; return false; }
    for (let p = e.parentNode; p; p = p.parentNode) if (matchSel(p, c, sc, k - 1)) return true;
    return false;
}
/* 1.2.10: the elements inside root, in the page's order (it was a generator: slow) */
const nextEl = (n, root) => { for (;;) { if (n.firstChild) n = n.firstChild; else { while (n !== root && !n.nextSibling) { n = n.parentNode; if (!n) return null; } if (n === root) return null; n = n.nextSibling; } if (n.nodeType === 1) return n; } };
function walk(root) { const l = []; for (let n = nextEl(root, root); n; n = nextEl(n, root)) l.push(n); return l; }
const parentMixin = {
    querySelector(s) { const q = parseSel(String(s)); for (let e = nextEl(this, this); e; e = nextEl(e, this)) for (const c of q) if (matchSel(e, c, this)) return e; return null; },
    querySelectorAll(s) { const q = parseSel(String(s)), r = new NodeList(); for (let e = nextEl(this, this); e; e = nextEl(e, this)) for (const c of q) if (matchSel(e, c, this)) { r.push(e); break; } return r; },
    getElementsByTagName(n) { n = String(n).toLowerCase(); const r = new NodeList(); for (let e = nextEl(this, this); e; e = nextEl(e, this)) if (n === '*' || e.localName === n || e.localName.toLowerCase() === n) r.push(e); return r; },
    getElementsByTagNameNS(x, n) { return this.getElementsByTagName(n); },
    getElementsByClassName(n) { return this.querySelectorAll(String(n).trim().split(/\s+/).map(x => '.' + x.replace(/[^\w-]/g, c => '\\' + c)).join('')); },
    get children() { const l = new NodeList(); for (let c = this.firstChild; c; c = c.nextSibling) if (c.nodeType === 1) l.push(c); return l; },
    get firstElementChild() { let n = this.firstChild; while (n && n.nodeType !== 1) n = n.nextSibling; return n; }, get lastElementChild() { let n = this.lastChild; while (n && n.nodeType !== 1) n = n.previousSibling; return n; },
    get childElementCount() { return this.children.length; },
    append(...a) { this.appendChild(nodes(a)); }, prepend(...a) { this.insertBefore(nodes(a), this.firstChild); }, replaceChildren(...a) { while (this.firstChild) this.removeChild(this.firstChild); if (a.length) this.append(...a); } };
class DocumentFragment extends Node { constructor() { super(11, '#document-fragment'); } getElementById(id) { for (let e = nextEl(this, this); e; e = nextEl(e, this)) if (e._a.get('id') === id) return e; return null; } }
mix(DocumentFragment, parentMixin);
class ShadowRoot extends DocumentFragment { constructor(h) { super(); this.host = h; this.mode = 'open'; this.adoptedStyleSheets = []; } get innerHTML() { return inner(this); } set innerHTML(v) { setInner(this, v); } }

class DOMTokenList {
    constructor(e, a) { def(this, '_e', e); def(this, '_n', a); }
    _l() { return (this._e._a.get(this._n) || '').split(/\s+/).filter(Boolean); } _s(l) { this._e.setAttribute(this._n, l.join(' ')); }
    contains(c) { return this._l().includes(String(c)); } add(...c) { const l = this._l(), n = l.length; for (const x of c) if (!l.includes(String(x))) l.push(String(x)); if (l.length !== n) this._s(l); }
    remove(...c) { const l = this._l(), k = l.filter(x => !c.includes(x)); if (k.length !== l.length) this._s(k); }
    toggle(c, f) { const h = this.contains(c); if (f === undefined ? h : !f) { this.remove(c); return false; } this.add(c); return true; }
    replace(a, b) { if (!this.contains(a)) return false; this.remove(a); this.add(b); return true; } supports() { return true; }
    item(i) { return this._l()[i] || null; } get length() { return this._l().length; } get value() { return this._e._a.get(this._n) || ''; } set value(v) { this._e.setAttribute(this._n, v); }
    forEach(f) { this._l().forEach(f); } [Symbol.iterator]() { return this._l()[Symbol.iterator](); } toString() { return this.value; }
}
const dash = k => k.replace(/[A-Z]/g, c => '-' + c.toLowerCase()), camel = k => k.replace(/-([a-z])/g, (x, c) => c.toUpperCase());
function styleOf() {
    const m = new Map();
    const base = { setProperty(k, v) { if (v === '' || v == null) m.delete(k); else m.set(k, String(v)); }, getPropertyValue(k) { return m.get(k) || ''; }, removeProperty(k) { const v = m.get(k) || ''; m.delete(k); return v; }, getPropertyPriority() { return ''; }, item(i) { return [...m.keys()][i] || ''; } };
    return new Proxy(base, {
        get(t, k) { if (typeof k !== 'string') return t[k]; if (k in base) return base[k]; if (k === 'cssText') return [...m].map(([a, b]) => a + ': ' + b + ';').join(' '); if (k === 'length') return m.size; if (k === 'cssFloat') k = 'float'; return m.get(dash(k)) || ''; },
        set(t, k, v) { if (k === 'cssText') { m.clear(); for (const p of String(v).split(';')) { const i = p.indexOf(':'); if (i > 0) m.set(p.slice(0, i).trim(), p.slice(i + 1).trim()); } } else base.setProperty(dash(String(k)), v); return true; },
        has() { return true; } });
}
const esc = s => s.search(/[&<>]/) < 0 ? s : s.replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
function outer(n) {
    if (n.nodeType === 3) return n.parentNode && RAW.has(n.parentNode.localName) && n.parentNode.localName !== 'title' && n.parentNode.localName !== 'textarea' ? n._d : esc(n._d);
    if (n.nodeType === 8) return '<!--' + n._d + '-->';
    if (n.nodeType !== 1) return inner(n);
    let s = '<' + n.localName;
    const l = n._a.l; if (l) for (let i = 0; i < l.length; i += 2) { const v = l[i + 1]; s += ' ' + l[i] + '="' + (v.indexOf('&') < 0 && v.indexOf('"') < 0 ? v : v.replace(/&/g, '&amp;').replace(/"/g, '&quot;')) + '"'; }
    s += '>';
    return VOID.has(n.localName) ? s : s + inner(n.localName === 'template' && n._c ? n._c : n) + '</' + n.localName + '>';
}
const inner = n => { const p = []; for (let c = n.firstChild; c; c = c.nextSibling) p.push(outer(c)); return p.join(''); };
function setInner(e, v) { while (e.firstChild) e.removeChild(e.firstChild); const f = new DocumentFragment(); parse(v == null ? '' : String(v), f, true); (e.localName === 'template' ? e.content : e).appendChild(f); }
const RECT = { x: 0, y: 0, left: 0, top: 0, width: 960, height: 540, right: 960, bottom: 540, toJSON() { return this; } };
class Attr { constructor(k, v, e) { this.name = this.nodeName = this.localName = k; this.value = this.nodeValue = v; this.ownerElement = e; this.specified = true; this.nodeType = 2; } }
let upgrading = null;
const defsByClass = new Map(), defs = new Map(), waiting = new Map();
class Element extends Node {
    constructor(tag, ns) { super(1, ns && ns !== HTMLNS ? tag : upper(word(String(tag)))); this.localName = ns && ns !== HTMLNS ? word(tag) : word(String(tag).toLowerCase()); if (ns && ns !== HTMLNS) this.namespaceURI = ns; def(this, '_a', new Attrs()); }
    get tagName() { return this.nodeName; }
    getAttribute(k) { const v = this._a.get(this.namespaceURI === HTMLNS ? String(k).toLowerCase() : String(k)); return v === undefined ? null : v; }
    setAttribute(k, v) { k = this.namespaceURI === HTMLNS ? String(k).toLowerCase() : String(k); v = String(v); const old = this._a.has(k) ? this._a.get(k) : null; this._a.set(k, v); if (k === 'style' && this._st) this._st.cssText = v; if (this._attr) this._attr(k, v); if (observers.size) mutated(this, { type: 'attributes', attributeName: k, oldValue: old, addedNodes: list([]), removedNodes: list([]) }); if (this._ce && this.attributeChangedCallback && (this.constructor.observedAttributes || []).includes(k)) try { this.attributeChangedCallback(k, old, v, null); } catch (e) { report(e, this.localName); } }
    removeAttribute(k) { k = String(k).toLowerCase(); if (!this._a.has(k)) return; const old = this._a.get(k); this._a.delete(k); if (this._attr) this._attr(k, null); mutated(this, { type: 'attributes', attributeName: k, oldValue: old, addedNodes: list([]), removedNodes: list([]) }); if (this._ce && this.attributeChangedCallback && (this.constructor.observedAttributes || []).includes(k)) try { this.attributeChangedCallback(k, old, null, null); } catch (e) { report(e, this.localName); } }
    hasAttribute(k) { return this._a.has(String(k).toLowerCase()); } hasAttributes() { return this._a.size > 0; } getAttributeNames() { return [...this._a.keys()]; }
    toggleAttribute(k, f) { const h = this.hasAttribute(k); if (f === undefined ? h : !f) { this.removeAttribute(k); return false; } if (!h) this.setAttribute(k, ''); return true; }
    getAttributeNS(n, k) { return this.getAttribute(k); } setAttributeNS(n, k, v) { this.setAttribute(k, v); } removeAttributeNS(n, k) { this.removeAttribute(k); } hasAttributeNS(n, k) { return this.hasAttribute(k); }
    getAttributeNode(k) { const v = this.getAttribute(k); return v === null ? null : new Attr(k, v, this); } setAttributeNode(a) { this.setAttribute(a.name, a.value); } removeAttributeNode(a) { this.removeAttribute(a.name); }
    get attributes() { const l = new NodeList(); for (const [k, v] of this._a) { const a = new Attr(k, v, this); l.push(a); if (!(k in l)) l[k] = a; } l.getNamedItem = k => this.getAttributeNode(k); return l; }
    get id() { return this._a.get('id') || ''; } set id(v) { this.setAttribute('id', v); } get className() { return this._a.get('class') || ''; } set className(v) { this.setAttribute('class', v); }
    get classList() { return this._cl || (def(this, '_cl', new DOMTokenList(this, 'class')), this._cl); } set classList(v) { this.className = v; }
    get innerHTML() { return inner(this.localName === 'template' && this._c ? this._c : this); } set innerHTML(v) { setInner(this, v); }
    get outerHTML() { return outer(this); } set outerHTML(v) { const f = new DocumentFragment(); parse(String(v), f, true); this.replaceWith(f); }
    insertAdjacentHTML(w, h) { const f = new DocumentFragment(); parse(String(h), f, true); this.insertAdjacentElement(w, f); }
    insertAdjacentElement(w, n) { w = String(w).toLowerCase(); if (w === 'beforebegin') this.parentNode && this.parentNode.insertBefore(n, this); else if (w === 'afterbegin') this.insertBefore(n, this.firstChild); else if (w === 'beforeend') this.appendChild(n); else this.parentNode && this.parentNode.insertBefore(n, this.nextSibling); return n; }
    insertAdjacentText(w, t) { this.insertAdjacentElement(w, new Text(t)); }
    matches(s) { return parseSel(String(s)).some(c => matchSel(this, c, this)); } closest(s) { const q = parseSel(String(s)); for (let e = this; e && e.nodeType === 1; e = e.parentNode) if (q.some(c => matchSel(e, c, this))) return e; return null; }
    getBoundingClientRect() { return Object.assign({}, RECT); } getClientRects() { return [this.getBoundingClientRect()]; }
    scrollIntoView() {} scrollTo() {} scroll() {} scrollBy() {} setPointerCapture() {} releasePointerCapture() {} hasPointerCapture() { return false; } requestFullscreen() { return Promise.resolve(); } animate() { return { finished: Promise.resolve(), cancel() {}, play() {}, pause() {}, finish() {}, addEventListener() {}, onfinish: null }; } getAnimations() { return []; } checkVisibility() { return true; }
    get clientWidth() { return 960; } get clientHeight() { return 540; } get scrollWidth() { return 960; } get scrollHeight() { return 540; } get clientTop() { return 0; } get clientLeft() { return 0; }
    attachShadow(o) { def(this, '_sh', new ShadowRoot(this)); this._sh.mode = o && o.mode || 'open'; return this._sh; } get shadowRoot() { return this._sh && this._sh.mode === 'open' ? this._sh : null; }
    get slot() { return this.getAttribute('slot') || ''; } get part() { return new DOMTokenList(this, 'part'); }
}
Element.prototype.webkitMatchesSelector = Element.prototype.msMatchesSelector = Element.prototype.matches;
mix(Element, childMixin); mix(Element, parentMixin);
class HTMLElement extends Element {
    constructor(tag) {
        if (upgrading && new.target !== undefined && defsByClass.has(new.target)) { const e = upgrading; upgrading = null; return e; }
        super(defsByClass.has(new.target) ? defsByClass.get(new.target) : tag || 'unknown');
        if (defsByClass.has(new.target)) def(this, '_ce', 1);
    }
    get style() { if (!this._st) { def(this, '_st', styleOf()); const s = this._a.get('style'); if (s) this._st.cssText = s; } return this._st; } set style(v) { this.style.cssText = v; }
    get dataset() { return this._ds || (def(this, '_ds', new Proxy({}, { get: (t, k) => typeof k === 'string' ? this._a.get('data-' + dash(k)) : undefined, set: (t, k, v) => { this.setAttribute('data-' + dash(k), v); return true; }, has: (t, k) => typeof k === 'string' && this._a.has('data-' + dash(k)), deleteProperty: (t, k) => { this.removeAttribute('data-' + dash(k)); return true; }, ownKeys: () => [...this._a.keys()].filter(k => k.startsWith('data-')).map(k => camel(k.slice(5))), getOwnPropertyDescriptor: (t, k) => typeof k === 'string' && this._a.has('data-' + dash(k)) ? { value: this._a.get('data-' + dash(k)), enumerable: true, configurable: true, writable: true } : undefined })), this._ds); }
    get innerText() { return this.textContent; } set innerText(v) { this.textContent = v; } get outerText() { return this.textContent; }
    get offsetWidth() { return 960; } get offsetHeight() { return 540; } get offsetTop() { return 0; } get offsetLeft() { return 0; } get offsetParent() { return this.parentElement; }
    get tabIndex() { return +(this.getAttribute('tabindex') || 0); } set tabIndex(v) { this.setAttribute('tabindex', v); }
    get hidden() { return this._a.has('hidden'); } set hidden(v) { this.toggleAttribute('hidden', !!v); }
    focus() { if (doc) doc._act = this; } blur() { if (doc) doc._act = null; } attachInternals() { return { setFormValue() {}, setValidity() {}, states: new Set() }; }
    click() { for (const t of ['pointerdown', 'mousedown', 'pointerup', 'mouseup']) this.dispatchEvent(new MouseEvent(t, { bubbles: true, cancelable: true, composed: true })); this.dispatchEvent(new MouseEvent('click', { bubbles: true, cancelable: true, composed: true })); }
}
const reflect = (C, ks) => { for (const k of ks) { const a = k === 'htmlFor' ? 'for' : k === 'httpEquiv' ? 'http-equiv' : k.toLowerCase(); Object.defineProperty(C.prototype, k, { get() { return this._a.get(a) || ''; }, set(v) { this.setAttribute(a, v); }, configurable: true, enumerable: true }); } };
const reflectB = (C, ks) => { for (const k of ks) Object.defineProperty(C.prototype, k, { get() { return this._a.has(k.toLowerCase()); }, set(v) { this.toggleAttribute(k.toLowerCase(), !!v); }, configurable: true, enumerable: true }); };
const reflectU = (C, ks) => { for (const k of ks) Object.defineProperty(C.prototype, k, { get() { const v = this._a.get(k); return v === undefined ? '' : abs(v); }, set(v) { this.setAttribute(k, v); }, configurable: true, enumerable: true }); };
reflect(HTMLElement, ['title', 'lang', 'dir', 'role', 'accessKey', 'nonce']);
class SVGElement extends Element { get style() { return this._st || (def(this, '_st', styleOf()), this._st); } get dataset() { return {}; } getBBox() { return RECT; } getTotalLength() { return 0; } focus() {} blur() {} }

const TAGS = {};
const tag = (name, tags, Base, body) => { const C = { [name]: class extends (Base || HTMLElement) {} }[name]; if (body) mix(C, body); for (const t of tags.split(' ')) if (t) TAGS[t] = C; def(G, name, C); return C; };
for (const [n, t] of [['HTMLDivElement', 'div'], ['HTMLSpanElement', 'span'], ['HTMLParagraphElement', 'p'], ['HTMLUListElement', 'ul'], ['HTMLLIElement', 'li'], ['HTMLHeadingElement', 'h1 h2 h3 h4 h5 h6'], ['HTMLHeadElement', 'head'], ['HTMLHtmlElement', 'html'], ['HTMLTableElement', 'table'], ['HTMLPictureElement', 'picture'], ['HTMLLabelElement', 'label'], ['HTMLSlotElement', 'slot'], ['HTMLTitleElement', 'title'], ['HTMLUnknownElement', '']]) tag(n, t);
tag('HTMLBodyElement', 'body');
const Anchor = tag('HTMLAnchorElement', 'a area', null, { toString() { return this.href; } }); reflectU(Anchor, ['href']); reflect(Anchor, ['target', 'rel', 'download', 'type']);
for (const k of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash', 'origin']) Object.defineProperty(Anchor.prototype, k, { get() { try { return new URL(this.href)[k]; } catch (e) { return ''; } }, set(v) { try { const u = new URL(this.href); u[k] = v; this.href = u.href; } catch (e) {} }, configurable: true });
const Img = tag('HTMLImageElement', 'img', null, { _attr(k, v) { if (k === 'src' && v) { this.complete = false; task(() => { this.complete = true; this.dispatchEvent(new Event('load')); }); } }, decode() { return Promise.resolve(); }, get naturalWidth() { return 1; }, get naturalHeight() { return 1; } }); reflectU(Img, ['src']); reflect(Img, ['alt', 'srcset', 'sizes', 'loading', 'crossOrigin', 'width', 'height']);
def(G, 'Image', function Image(w, h) { return make('img'); }); G.Image.prototype = Img.prototype;
const Link = tag('HTMLLinkElement', 'link', null, { _conn() { if (/stylesheet|preload|prefetch/.test(this._a.get('rel') || '')) task(() => this.dispatchEvent(new Event('load'))); }, get sheet() { return { cssRules: [], insertRule() { return 0; }, deleteRule() {} }; }, get relList() { return new DOMTokenList(this, 'rel'); } }); reflectU(Link, ['href']); reflect(Link, ['rel', 'as', 'type', 'media', 'crossOrigin', 'integrity']);
const Meta = tag('HTMLMetaElement', 'meta'); reflect(Meta, ['name', 'content', 'httpEquiv', 'charset']);
const Style = tag('HTMLStyleElement', 'style', null, { get sheet() { return this._s || (def(this, '_s', { cssRules: [], insertRule(r, i) { this.cssRules.splice(i || 0, 0, { cssText: r }); return i || 0; }, deleteRule() {} }), this._s); } }); reflect(Style, ['type', 'media']);
const Btn = tag('HTMLButtonElement', 'button'); reflect(Btn, ['type', 'name', 'value']); reflectB(Btn, ['disabled']);
tag('HTMLFormElement', 'form', null, { submit() { this._go(); }, reset() {}, requestSubmit() { if (this.dispatchEvent(new Event('submit', { bubbles: true, cancelable: true }))) this._go(); },
    _go() { if (/^post$/i.test(this._a.get('method') || '')) return; const u = new URL(abs(this._a.get('action') || loc.href)), q = new URLSearchParams(); for (const e of this.elements) { const k = e._a.get('name'); if (!k || e._a.has('disabled') || /^(submit|button|image|reset|file)$/i.test(e.type || '') || e.localName === 'button' || (/^(checkbox|radio)$/i.test(e.type || '') && !e.checked)) continue; q.append(k, e.value); } u.search = q.toString(); G.location.href = u.href; }, get elements() { return this.querySelectorAll('input,select,textarea,button'); }, checkValidity() { return true; } }); reflect(TAGS.form, ['action', 'method', 'name', 'target']);
const field = { get value() { return this._v !== undefined ? this._v : this._a.get('value') || (this.localName === 'textarea' ? this.textContent : ''); }, set value(v) { def(this, '_v', v == null ? '' : String(v)); }, get checked() { return this._ck !== undefined ? this._ck : this._a.has('checked'); }, set checked(v) { def(this, '_ck', !!v); }, get form() { return this.closest('form'); }, select() {}, setSelectionRange() {}, checkValidity() { return true; }, setCustomValidity() {}, get defaultValue() { return this._a.get('value') || ''; }, set defaultValue(v) { this.setAttribute('value', v); } };
for (const [n, t] of [['HTMLInputElement', 'input'], ['HTMLTextAreaElement', 'textarea']]) { const C = tag(n, t, null, field); reflect(C, ['type', 'name', 'placeholder', 'autocomplete', 'min', 'max', 'step']); reflectB(C, ['disabled', 'readOnly', 'required', 'multiple', 'defaultChecked']); }
Object.defineProperty(TAGS.input.prototype, 'type', { get() { return this._a.get('type') || 'text'; }, set(v) { this.setAttribute('type', v); }, configurable: true });
const Opt = tag('HTMLOptionElement', 'option', null, { get value() { return this._a.has('value') ? this._a.get('value') : this.textContent; }, set value(v) { this.setAttribute('value', v); }, get text() { return this.textContent; }, get selected() { return this._se !== undefined ? this._se : this._a.has('selected'); }, set selected(v) { def(this, '_se', !!v); } });
tag('HTMLSelectElement', 'select', null, { get options() { return this.querySelectorAll('option'); }, get selectedIndex() { const o = this.options, i = o.findIndex(x => x.selected); return i < 0 && o.length ? 0 : i; }, set selectedIndex(v) { this.options.forEach((o, i) => { o.selected = i === v; }); }, get value() { const o = this.options[this.selectedIndex]; return o ? o.value : ''; }, set value(v) { this.options.forEach(o => { o.selected = o.value === String(v); }); }, get type() { return 'select-one'; } }); reflect(TAGS.select, ['name']);
tag('HTMLTemplateElement', 'template', null, { get content() { return this._c || (def(this, '_c', new DocumentFragment()), this._c); }, _cloned(o) { if (o._c) def(this, '_c', o._c.cloneNode(true)); } });
const ctx2d = new Proxy(function () {}, { get: (t, k) => k === 'measureText' ? () => ({ width: 10 }) : k === 'getImageData' ? (x, y, w, h) => ({ data: new Uint8ClampedArray(4 * (w || 1) * (h || 1)), width: w, height: h }) : k === Symbol.toPrimitive ? () => '' : () => ctx2d, set: () => true });
tag('HTMLCanvasElement', 'canvas', null, { getContext(t) { return t === '2d' ? ctx2d : null; }, toDataURL() { return 'data:,'; }, toBlob(f) { task(() => f(null)); }, captureStream() { return {}; } });
const Frm = tag('HTMLIFrameElement', 'iframe frame', null, { _conn() { this._go(); }, _attr(k) { if ((k === 'src' || k === 'srcdoc') && this.isConnected) this._go(); }, _go() { const s = this._a.get('src'); if (s && s !== this._was) { def(this, '_was', s); if (/^(https?:)?\/\/|^[^:]*$/.test(s)) frame(abs(s)); }
    const d = this._a.get('srcdoc'); if (d && d !== this._wasd && this.parentNode) { def(this, '_wasd', d); const f = new DocumentFragment(); parse(d, f, false); task(() => { if (this.parentNode) this.parentNode.insertBefore(f, this.nextSibling); }); }   /* 1.2.15: a page written in the attribute: as a part of this one */
    task(() => this.dispatchEvent(new Event('load'))); }, get contentWindow() { return this._w || (def(this, '_w', Object.assign(new EventTarget(), { postMessage(d) { told(d); }, location: { href: 'about:blank', replace() {} }, document: { open() {}, write() {}, close() {}, body: null, addEventListener() {} } })), this._w); }, get contentDocument() { return null; } }); reflectU(Frm, ['src']); reflect(Frm, ['name', 'allow', 'width', 'height', 'srcdoc', 'referrerPolicy', 'loading']); reflectB(Frm, ['allowFullscreen']);

/* the player: what it is given is what we look for */
/* 1.2.15: a page and its inner player tell each other the address in a message (each runs alone here): what is in it */
let ntold = 0;
function told(d) {
    if (d == null || ntold > 200) return; ntold++;
    let t; try { t = typeof d === 'string' ? d : JSON.stringify(d); } catch (e) { return; }
    if (!t || t.length > 100000 || !/\.(m3u8|mpd|mp4)\b/i.test(t)) return;
    for (const m of t.replace(/\\\//g, '/').replace(/\\u0026/gi, '&').match(/https?:\/\/[^\s"'<>\\]+/gi) || []) if (/\.(m3u8|mpd|mp4)(?=$|[?#;&])/i.test(m)) given(m, '', 'a message');
}
const isVid = (u, type) => /mpegurl|dash\+xml|^video\//i.test(type || '');
function given(u, type, how) {
    if (!u) return;
    if (/^(blob|data):/i.test(u)) {                         /* 1.2.15: a master playlist made inside the page: the quality of it that fits, by its own address */
        const b = blobs.get(u), i = u.indexOf(','); let t = '';
        try { if (b instanceof Blob) t = b.size < 200000 ? utf8(b._b) : ''; else if (/^data:/i.test(u)) t = /;base64/i.test(u.slice(0, i)) ? atob(u.slice(i + 1)) : decodeURIComponent(u.slice(i + 1)); } catch (e) {}
        if (/^\s*#EXTM3U/.test(t) && t.includes('#EXT-X-STREAM-INF')) {
            const l = t.split(/\r?\n/), v = [], group = l.filter(x => /^#EXT-X-MEDIA:.*TYPE=AUDIO/.test(x) && /URI=/.test(x)).map(x => (/GROUP-ID="([^"]*)"/.exec(x) || [])[1]);
            for (let k = 0; k < l.length; k++) if (l[k].startsWith('#EXT-X-STREAM-INF')) {
                let n = k + 1; while (n < l.length && (!l[n].trim() || l[n][0] === '#')) n++;
                const h = +(/RESOLUTION=\d+x(\d+)/.exec(l[k]) || [])[1] || 0, a = (/AUDIO="([^"]*)"/.exec(l[k]) || [])[1];
                if (/^https?:\/\//i.test(l[n] || '') && !/hvc1|hev1|av01|vp09/i.test(l[k]) && !group.includes(a)) v.push({ u: l[n].trim(), s: (h > 720 ? 720 - h : h || 1) * 1e8 + (+(/BANDWIDTH=(\d+)/.exec(l[k]) || [])[1] || 0) });
            }
            v.sort((x, y) => y.s - x.s);
            if (v.length) { found(v[0].u, 'application/x-mpegurl', 'a playlist made in the page'); return; }
        }
    }
    if (/^(blob|data|mediasource):/i.test(u)) { if (/^data:[^,]*mpegurl/i.test(u) || (blobs.get(u) instanceof Blob)) log('a playlist or video made inside the page (blob): not playable here'); return; }
    found(abs(u), type || '', how);
}
class TimeRanges { constructor(a) { this._r = a || []; } get length() { return this._r.length; } start(i) { return this._r[i][0]; } end(i) { return this._r[i][1]; } }
const Media = tag('HTMLMediaElement', '', null, {
    _attr(k, v) { if (k === 'src' && v !== null) this._open(v); }, _kids(a) { for (const c of a) if (c.localName === 'source') this._src(c); },
    _src(c) { const s = c._a.get('src'); if (s && blobs.get(s) instanceof MediaSource) { this._open(s); return; } if (s) given(s, c._a.get('type') || (this.localName === 'video' ? 'video/' : ''), '<source>'); },
    _open(u) { def(this, '_last', u); const ms = blobs.get(u); if (ms instanceof MediaSource) { task(() => ms._open()); return; } if (this.localName === 'video' || isVid(u, '')) given(u, 'video/', '<video>'); task(() => { for (const t of ['loadstart', 'durationchange', 'loadedmetadata', 'loadeddata', 'canplay', 'canplaythrough']) { this.readyState = 4; this.dispatchEvent(new Event(t)); } }); },
    get currentSrc() { return this.src; }, get srcObject() { return this._so || null; }, set srcObject(v) { def(this, '_so', v); if (v instanceof MediaSource) task(() => v._open()); },
    canPlayType(t) { return /mpegurl|video\/mp4|audio\/(mp4|aac|mpeg)|avc1|mp4a/i.test(t) && !/hev1|hvc1|av01|vp0?9|webm|ogg/i.test(t) ? 'maybe' : ''; },
    load() { const s = this.getAttribute('src'); if (!s) for (const c of this.querySelectorAll('source')) this._src(c); }, play() { this.paused = false; task(() => { this.dispatchEvent(new Event('play')); this.dispatchEvent(new Event('playing')); }); return Promise.resolve(); }, pause() { this.paused = true; },
    addTextTrack() { return { mode: 'hidden', cues: [], addCue() {}, removeCue() {}, addEventListener() {} }; }, setMediaKeys() { flag('drm'); return Promise.reject(domErr('No DRM', 'NotSupportedError')); }, get buffered() { return new TimeRanges(); }, get seekable() { return new TimeRanges(); }, get played() { return new TimeRanges(); }, get textTracks() { return this._tt || (def(this, '_tt', Object.assign(new NodeList(), { addEventListener() {}, removeEventListener() {} })), this._tt); }, get error() { return null; }, get mediaKeys() { return null; }, captureStream() { return {}; } });
for (const [k, v] of Object.entries({ paused: true, ended: false, muted: false, volume: 1, currentTime: 0, duration: NaN, playbackRate: 1, defaultPlaybackRate: 1, readyState: 0, networkState: 0, seeking: false, videoWidth: 0, videoHeight: 0, defaultMuted: false, HAVE_NOTHING: 0, HAVE_METADATA: 1, HAVE_CURRENT_DATA: 2, HAVE_FUTURE_DATA: 3, HAVE_ENOUGH_DATA: 4 })) Object.defineProperty(Media.prototype, k, { value: v, writable: true, configurable: true, enumerable: true });
reflectU(Media, ['src']); reflectB(Media, ['autoplay', 'loop', 'controls']); reflect(Media, ['preload', 'crossOrigin']);
const Vid = tag('HTMLVideoElement', 'video', Media, { requestVideoFrameCallback() { return 0; }, getVideoPlaybackQuality() { return { totalVideoFrames: 0, droppedVideoFrames: 0 }; } }); reflectU(Vid, ['poster']); reflectB(Vid, ['playsInline']);
tag('HTMLAudioElement', 'audio', Media); def(G, 'Audio', function Audio(s) { const a = make('audio'); if (s) a.src = s; return a; });
const Src = tag('HTMLSourceElement', 'source', null, { _attr(k) { if ((k === 'src' || k === 'type') && this.parentNode && this.parentNode._src) this.parentNode._src(this); } }); reflectU(Src, ['src']); reflect(Src, ['type', 'media', 'srcset', 'sizes']);
const Trk = tag('HTMLTrackElement', 'track', null, { get track() { return { mode: 'disabled', cues: [], addEventListener() {} }; } }); reflectU(Trk, ['src']); reflect(Trk, ['kind', 'label', 'srclang']);
class SourceBuffer extends EventTarget { constructor() { super(); this.updating = false; this.timestampOffset = 0; this.mode = 'segments'; } get buffered() { return new TimeRanges(); } appendBuffer() { task(() => { this.dispatchEvent(new Event('updatestart')); this.dispatchEvent(new Event('update')); this.dispatchEvent(new Event('updateend')); }); } remove() { this.appendBuffer(); } abort() {} changeType() {} }
class MediaSource extends EventTarget { constructor() { super(); this.readyState = 'closed'; this.sourceBuffers = []; this.activeSourceBuffers = []; this.duration = NaN; } _open() { if (this.readyState === 'closed') { this.readyState = 'open'; this.dispatchEvent(new Event('sourceopen')); } } addSourceBuffer() { const b = new SourceBuffer(); this.sourceBuffers.push(b); return b; } removeSourceBuffer() {} endOfStream() { this.readyState = 'ended'; } setLiveSeekableRange() {} static isTypeSupported(t) { return /avc1|mp4a|video\/mp4|audio\/mp4/i.test(t) && !/hev1|hvc1|av01|vp0?9/i.test(t); } }
def(G, 'MediaSource', MediaSource); def(G, 'WebKitMediaSource', MediaSource); def(G, 'SourceBuffer', SourceBuffer); def(G, 'TimeRanges', TimeRanges);

/* ---- scripts ---- */
const TEST = /challenges\.cloudflare\.com|\/cdn-cgi\/challenge-platform\/|hcaptcha\.com|recaptcha|captcha-delivery\.com|geo\.captcha/i;
const ADS = /(google-analytics|googletagmanager|googlesyndication|doubleclick|googleadservices|adservice\.google|connect\.facebook|facebook\.com\/tr|hotjar|clarity\.ms|scorecardresearch|mc\.yandex|segment\.(io|com)|amplitude|mixpanel|sentry\.io|sentry-cdn|newrelic|nr-data|cloudflareinsights|quantserve|criteo|taboola|outbrain|adnxs|amazon-adsystem|chartbeat|imasdk\.googleapis|onesignal|intercom|fullstory|bugsnag|datadoghq|optimizely|cookielaw|onetrust|cookiebot|\/(matomo|piwik|umami|plausible|gtag|gtm|analytics)(\.min)?\.js)/i;
function ask(method, url, headers, body, kind) {
    if (TEST.test(url)) { flag('robot'); return { status: 0, url, buf: null }; }     /* never loaded, never answered */
    if (ADS.test(url)) return { status: 0, url, buf: null };
    return net(method, url, headers || '', body == null ? null : body, kind);
}
/* 1.2.15: the advert libraries TV sites' players wait for: never loaded; in their place small ones that say "no advert", as
 * the real ones do when there is none: the player goes on with its video (without them "google is not defined" ended it) */
const any = new Proxy(function () {}, { get: (t, k) => k === Symbol.toPrimitive ? () => '' : k === Symbol.iterator ? () => [][Symbol.iterator]() : k === 'then' ? undefined : k === 'length' ? 0 : any, set: () => true, apply: () => any, construct: () => any });
const names = new Proxy({}, { get: (t, k) => typeof k === 'string' ? k : undefined });      /* (an enum: each name its own value) */
function fakeIma() {
    const g = G.google || (G.google = {});
    if (g.ima) return;
    const rest = o => new Proxy(o, { get: (t, k) => k in t || typeof k !== 'string' ? t[k] : k === 'then' ? undefined : k === 'getSettings' ? () => new S() : /^(is|has|get)[A-Z]/.test(k) ? () => null : /^[a-z]/.test(k) ? () => {} : undefined });
    const err = { getErrorCode: () => 1009, getVastErrorCode: () => 303, getMessage: () => 'No advert', getType: () => 'adLoadError', getInnerError: () => null, toString: () => 'AdError 1009: No advert' };
    const talks = (why, on) => class {                       /* what is asked for answers with its error event */
        constructor() { const m = []; return rest(Object.assign(this, { addEventListener(t, f, c, me) { for (const x of [].concat(t)) m.push([x, f, me]); }, removeEventListener(t, f) { for (let i = m.length; i--;) if (m[i][0] === t && m[i][1] === f) m.splice(i, 1); },
            [on](q) { task(() => { for (const [t, f, me] of m.slice()) if (t === why) try { f.call(me || this, { type: why, getError: () => err, getUserRequestContext: () => null, getStreamData: () => ({ errorMessage: 'No stream' }), target: this }); } catch (e) { report(e, 'advert'); } }); } })); } };
    const plain = () => class { constructor() { return rest(this); } };
    const E = () => Object.assign(plain(), { Type: names }), S = Object.assign(plain(), { VpaidMode: names, CompanionBackfillMode: names, FeatureFlags: names });
    g.ima = { VERSION: '3.600.0', AdDisplayContainer: plain(), AdsLoader: talks('AD_ERROR', 'requestAds'), AdsRequest: plain(), AdsRenderingSettings: plain(), AdPodInfo: plain(), CompanionAdSelectionSettings: Object.assign(plain(), { CreativeType: names, ResourceType: names, SizeCriteria: names }),
        ImaSdkSettings: S, settings: new S(), AdError: Object.assign(plain(), { ErrorCode: names, Type: names }), AdErrorEvent: E(), AdEvent: E(), AdsManagerLoadedEvent: E(), ViewMode: names, UiElements: names, OmidAccessMode: names, OmidVerificationVendor: names, secureSignals: any,
        dai: { api: { StreamManager: talks('error', 'requestStream'), StreamRequest: plain(), LiveStreamRequest: plain(), VODStreamRequest: plain(), PodStreamRequest: plain(), UiSettings: plain(), DaiSdkSettings: plain(), StreamEvent: Object.assign(plain(), { Type: new Proxy({}, { get: (t, k) => typeof k === 'string' ? k.toLowerCase() : undefined }) }) } } };
}
function fakeTags() {                                        /* googletag: its commands run, its adverts never come */
    const t = G.googletag || (G.googletag = {}), was = t.cmd || [], go = f => { try { if (typeof f === 'function') f(); } catch (e) { report(e, 'googletag'); } return 1; };
    if (t.apiReady) return;
    for (const k of ['pubads', 'defineSlot', 'defineOutOfPageSlot', 'companionAds', 'content', 'sizeMapping', 'enableServices', 'display', 'destroySlots', 'setConfig', 'enums']) if (!(k in t)) t[k] = any;
    t.apiReady = t.pubadsReady = true; t.cmd = { push: (...a) => { a.forEach(go); return 1; } };
    for (const f of [].concat(was)) go(f);
}
const INSTEAD = [[/\/\/imasdk\.googleapis\.com\//i, fakeIma], [/\/tag\/js\/gpt\.js/i, fakeTags],
    [/\/\/(www\.)?youtube(-nocookie)?\.com\/(iframe_api|player_api)/i, () => frame('https://www.youtube.com/embed/')]];   /* (its player: only said) */
const isJs = t => !t || /^(text|application)\/(x-)?(java|ecma)script$/i.test(t.split(';')[0].trim());
const Scr = tag('HTMLScriptElement', 'script', null, { _conn() { if (!this._done) startScript(this); }, _attr(k) { if (k === 'src' && !this._done && this.isConnected) startScript(this); }, _kids() { if (!this._done && this.isConnected) startScript(this); }, _cloned(o) { if (o._done) def(this, '_done', 0); }, get text() { return this.textContent; }, set text(v) { this.textContent = v; }, get async() { return this._as !== undefined ? this._as : this._a.has('async'); }, set async(v) { def(this, '_as', !!v); } });
Scr.supports = t => t === 'classic' || t === 'module' || t === 'importmap';
reflectU(Scr, ['src']); reflect(Scr, ['type', 'charset', 'crossOrigin', 'integrity', 'referrerPolicy', 'event', 'htmlFor']); reflectB(Scr, ['defer', 'noModule']);
let importMap = { imports: {}, scopes: {} };
def(G, '__resolveModule', (base, name) => { if (/^(\.{0,2}\/|[a-z][a-z0-9+.-]*:)/i.test(name)) return new URL(name, base && /^https?:/.test(base) ? base : baseHref || loc.href).href; const m = importMap.imports || {}; if (m[name]) return abs(m[name]); for (const k of Object.keys(m).sort((a, b) => b.length - a.length)) if (k.endsWith('/') && name.startsWith(k)) return abs(m[k]) + name.slice(k.length); throw new TypeError('module "' + name + '" is not known'); });
const resolveModule = G.__resolveModule; delete G.__resolveModule;
/* RegExp.$1 ... (old: Zepto): only for a page that uses it (every search is slower with it) */
let legacy = false;
function legacyRegExp() {
    legacy = true;
    const ex = RegExp.prototype.exec; let last = null;
    const f = function exec(s) { const m = ex.call(this, s); if (m) last = m; return m; };
    def(RegExp.prototype, 'exec', f); def(RegExp.prototype, 'test', function test(s) { return f.call(this, s) !== null; });
    for (let i = 1; i < 10; i++) Object.defineProperty(RegExp, '$' + i, { get: () => last && last[i] || '', configurable: true });
}
function runScript(e, code, url) {
    if (!legacy && code.includes('RegExp.$')) legacyRegExp();
    const was = doc._cur;
    const mod = (e._a.get('type') || '').trim().toLowerCase() === 'module';
    doc._cur = mod ? null : e;
    try { if (mod) runModule(code, url); else run(code, url); } catch (x) { report(x, url.replace(/^.*\/(?=[^\/]+$)/, '').slice(0, 60)); }
    if (!was) jobs();                                     /* 1.2.8: the waiting promises run before the script is over, as in a browser: currentScript is still it (Next.js) */
    doc._cur = was;
}
function loadScript(e) {
    const src = e._a.get('src');
    if (src === undefined) { runScript(e, e.textContent, loc.href + '#inline'); return; }
    let u = abs(src), code = null;
    if (/^data:/i.test(u)) { const i = u.indexOf(','); code = /;base64/i.test(u.slice(0, i)) ? atob(u.slice(i + 1)) : decodeURIComponent(u.slice(i + 1)); }
    else if (/^blob:/i.test(u)) { const b = blobs.get(u); if (b instanceof Blob) code = utf8(b._b); }
    else if ((code = INSTEAD.find(x => x[0].test(u)))) { log('not loaded, stood in for: ' + u.slice(0, 100)); code[1](); e.dispatchEvent(new Event('load')); return; }   /* 1.2.15 */
    else { code = null; const r = ask('GET', u, '', null, 'script'); if (r.status >= 200 && r.status < 300 && r.buf) code = utf8(r.buf); u = r.url || u; }
    if (code === null) { e.dispatchEvent(new Event('error')); return; }
    runScript(e, code, u);
    e.dispatchEvent(new Event('load'));
}
/* 1.2.10: a script from another site that the page adds itself, or marks async (statistics, adverts, a menu shared by sites):
 * nothing may count on when it comes, so it comes after the page's own work. Not from a place its fixed scripts come from too */
const siteOf = h => { const p = h.split('.'); if (p.length < 3 || /^[\d.]+$/.test(h)) return h; return p.slice(p[p.length - 1].length === 2 && p[p.length - 2].length < 4 ? -3 : -2).join('.'); };
const trusted = new Set();
const foreign = e => { try { const h = new URL(abs(e._a.get('src'))).hostname; return !!h && siteOf(h) !== siteOf(loc.hostname) && !trusted.has(h); } catch (x) { return false; } };
const addLazy = e => { lazy.push({ at: vnow + 1000, id: 0, fn: () => loadScript(e), args: [] }); };
function startScript(e) {
    const t = (e._a.get('type') || '').trim().toLowerCase();
    if (e._noexec) return;
    if (t === 'importmap') { def(e, '_done', 1); try { const m = JSON.parse(e.textContent); Object.assign(importMap.imports, m.imports); } catch (x) {} return; }
    if (t !== 'module' && !isJs(t)) return;
    if (!e._a.has('src') && !e.firstChild) return;
    if (t !== 'module' && e._a.has('nomodule')) return;
    def(e, '_done', 1);
    if (parsing) { queue.push(e); return; }
    if (e._a.has('src') && foreign(e)) addLazy(e);
    else if (e._a.has('src') || t === 'module') task(() => loadScript(e)); else loadScript(e);
}
let parsing = 0, queue = [];
function connected(n) {
    if (n.nodeType !== 1) return;
    const all = walk(n); all.unshift(n);
    for (const e of all) { if (!e.isConnected) continue; if (e._a.size) named(e._a.get('id')); const C = defs.get(e.localName); if (C && !e._ce) upgrade(e, C); if (e._conn) e._conn(); if (e._src) { if (e._a.has('src') && e._last !== e._a.get('src')) e._open(e._a.get('src')); for (const c of e.querySelectorAll('source')) e._src(c); } if (e._ce && e.connectedCallback) try { e.connectedCallback(); } catch (x) { report(x, e.localName); } }
}
function gone(n) { if (n.nodeType !== 1 || !defs.size) return; for (const e of [n, ...walk(n)]) if (e._ce && e.disconnectedCallback) try { e.disconnectedCallback(); } catch (x) { report(x, e.localName); } }
function upgrade(e, C) {
    def(e, '_ce', 1); Object.setPrototypeOf(e, C.prototype); upgrading = e;
    try { new C(); } catch (x) { report(x, e.localName); }
    upgrading = null;
    if (e.attributeChangedCallback) for (const k of C.observedAttributes || []) if (e._a.has(k)) try { e.attributeChangedCallback(k, null, e._a.get(k), null); } catch (x) { report(x, e.localName); }
}
def(G, 'customElements', { define(n, C) { if (defs.has(n)) throw domErr('already defined: ' + n, 'NotSupportedError'); void C.observedAttributes; defs.set(n, C); defsByClass.set(C, n); if (doc && !parsing) for (const e of walk(doc)) if (e.localName === n && !e._ce) { upgrade(e, C); if (e.connectedCallback) try { e.connectedCallback(); } catch (x) { report(x, n); } } const w = waiting.get(n); if (w) w.f(C); }, get: n => defs.get(n), whenDefined(n) { if (defs.has(n)) return Promise.resolve(defs.get(n)); let w = waiting.get(n); if (!w) { w = {}; w.p = new Promise(f => { w.f = f; }); waiting.set(n, w); } return w.p; }, upgrade() {} });

for (const [k, v] of [['nodeType', 1], ['namespaceURI', HTMLNS], ['prefix', null], ['scrollTop', 0], ['scrollLeft', 0]]) def(Element.prototype, k, v);
def(Text.prototype, 'nodeType', 3); def(Comment.prototype, 'nodeType', 8);
function make(t, ns) {
    t = String(t);
    if (ns && ns !== HTMLNS) return new SVGElement(t, ns);
    t = t.toLowerCase();
    const D = defs.get(t);
    if (D) try { return new D(); } catch (e) { report(e, t); }
    return new (TAGS[t] || HTMLElement)(t);
}
const ENT = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: '\u00a0', copy: '\u00a9', reg: '\u00ae', hellip: '\u2026', mdash: '\u2014', ndash: '\u2013', laquo: '\u00ab', raquo: '\u00bb', rsquo: '\u2019', lsquo: '\u2018', rdquo: '\u201d', ldquo: '\u201c', bull: '\u2022', middot: '\u00b7', times: '\u00d7' };
const unesc = s => s.indexOf('&') < 0 ? s : s.replace(/&(?:#x([0-9a-f]+)|#(\d+)|([a-z]+));?/gi, (m, h, d, n) => { if (n) return ENT[n] || ENT[n.toLowerCase()] || m; const c = h ? parseInt(h, 16) : +d; return c > 0 && c < 0x110000 ? String.fromCodePoint(c) : m; });
const CLOSES = { li: ['li'], option: ['option'], tr: ['tr', 'td', 'th'], td: ['td', 'th'], th: ['td', 'th'], dd: ['dd', 'dt'], dt: ['dd', 'dt'] };
const ATTR = /([^\s=\/>"']+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))?/g;
/* html into root; frag: a piece (innerHTML): its scripts do not run */
function parse(h, root, frag) {
    let cur = root, i = 0, svg = 0;
    const n = h.length, text = s => { if (s) cur._link(new Text(s), null); };
    const place = nm => {                                    /* a whole page: html, head, body are there from the start */
        if (frag || root !== doc) return;
        if (cur === doc.head && !/^(title|meta|link|script|style|base|noscript|template)$/.test(nm)) cur = doc.body;
    };
    while (i < n) {
        const lt = h.indexOf('<', i);
        if (lt < 0) { place('#'); text(unesc(h.slice(i))); break; }
        if (lt > i) { const s = h.slice(i, lt); if (cur !== doc?.head || s.trim()) { if (s.trim()) place('#'); text(unesc(s)); } }
        const c = h[lt + 1];
        if (c === '!') { if (h.startsWith('<!--', lt)) { let e = h.indexOf('-->', lt + 4); if (e < 0) e = n; cur._link(new Comment(h.slice(lt + 4, e)), null); i = e + 3; } else { const e = h.indexOf('>', lt); i = e < 0 ? n : e + 1; } continue; }
        if (c === '?') { let e = h.indexOf('>', lt); if (e < 0) e = n; cur._link(new Comment(h.slice(lt + 1, e)), null); i = e + 1; continue; }
        if (c === '/') {
            const e = h.indexOf('>', lt); if (e < 0) break;
            const nm = h.slice(lt + 2, e).trim().toLowerCase(); i = e + 1;
            if (nm === 'head' && cur === doc?.head) { cur = doc.body; continue; }
            if (!frag && root === doc && (nm === 'body' || nm === 'html')) continue;
            let p = cur; while (p && p !== root && p.localName.toLowerCase() !== nm) p = p.parentNode || p._tp;
            if (p && p !== root && p !== doc?.body && p !== doc?.head) { if (nm === 'svg') svg = 0; cur = p.parentNode || p._tp || root; if (cur && cur.nodeType === 11 && cur._tp) cur = cur._tp && cur; }
            continue;
        }
        if (!c || !/[a-zA-Z]/.test(c)) { text('<'); i = lt + 1; continue; }
        let e = lt + 1, q = '';                              /* the tag's end, quotes minded */
        { const gt = h.indexOf('>', lt); if (gt < 0) break; const s = h.slice(lt, gt); if (s.indexOf('"') < 0 && s.indexOf("'") < 0) e = gt; else for (; e < n; e++) { const x = h[e]; if (q) { const z = h.indexOf(q, e); if (z < 0) { e = n; break; } e = z; q = ''; } else if (x === '>') break; else if ((x === '"' || x === "'") && /=\s*$/.test(h.slice(Math.max(lt, e - 8), e))) q = x; } }
        const m = /^[^\s\/>]+/.exec(h.slice(lt + 1, Math.min(e, lt + 80))), raw = m[0], nm = raw.toLowerCase();
        i = e + 1;
        const at = []; ATTR.lastIndex = 0;
        { const s = h.slice(lt + 1 + raw.length, e); let a; while ((a = ATTR.exec(s))) at.push([svg ? a[1] : a[1].toLowerCase(), unesc(a[2] !== undefined ? a[2] : a[3] !== undefined ? a[3] : a[4] || '')]); }
        if (!frag && root === doc && (nm === 'html' || nm === 'head' || nm === 'body')) { const t = nm === 'html' ? doc.documentElement : doc[nm]; for (const [k, v] of at) if (!t._a.has(k)) t._a.set(k, v); if (nm !== 'html') cur = t; continue; }
        place(nm);
        if (nm === 'svg') svg = 1;
        const cl = CLOSES[nm]; if (cl) while (cur !== root && cl.includes(cur.localName)) cur = cur.parentNode;
        if (cur.localName === 'p' && /^(p|div|ul|ol|section|article|h[1-6]|table|form|header|footer|nav|main|aside|blockquote|pre)$/.test(nm)) cur = cur.parentNode;
        const el = make(svg ? raw : nm, svg ? SVGNS : undefined);
        for (const [k, v] of at) if (!el._a.has(k)) { el._a.set(k, v); }
        cur._link(el, null);
        if (nm === 'base' && !baseHref && el._a.get('href')) baseHref = new URL(el._a.get('href'), loc.href).href;
        if (h[e - 1] === '/' && svg || VOID.has(nm)) { if (nm === 'svg') svg = 0; continue; }
        if (RAW.has(nm) && !svg) {
            const re = new RegExp('</' + nm + '[\\s>/]', 'ig'); re.lastIndex = i; const z = re.exec(h), end = z ? z.index : n, s = h.slice(i, end);
            if (s) el._link(new Text(nm === 'title' || nm === 'textarea' ? unesc(s) : s), null);
            if (frag && nm === 'script') def(el, '_noexec', 1);
            const g = h.indexOf('>', end); i = g < 0 ? n : g + 1; continue;
        }
        if (nm === 'template') { const end = h.toLowerCase().indexOf('</template', i); if (end >= 0) { parse(h.slice(i, end), el.content, true); const g = h.indexOf('>', end); i = g < 0 ? n : g + 1; } continue; }
        cur = el;
    }
}
class Document extends Node {
    constructor() { super(9, '#document'); this.readyState = 'loading'; this._cur = null; this._act = null; this.compatMode = 'CSS1Compat'; this.characterSet = this.charset = this.inputEncoding = 'UTF-8'; this.contentType = 'text/html'; this.hidden = false; this.visibilityState = 'visible'; this.styleSheets = []; this.adoptedStyleSheets = []; this.fonts = Object.assign(new EventTarget(), { ready: Promise.resolve(), load: () => Promise.resolve([]), check: () => true }); this.fullscreenElement = null; this.fullscreenEnabled = false; this.designMode = 'off'; this.scrollingElement = null; }
    get documentElement() { return this.firstElementChild; } get head() { return this._head; } get body() { return this._body; } set body(v) {}
    get defaultView() { return G; } get currentScript() { return this._cur; } get activeElement() { return this._act || this._body; } get location() { return G.location; } set location(v) { G.location.href = v; } get URL() { return loc.href; } get documentURI() { return loc.href; } get domain() { return loc.hostname; } set domain(v) {} get referrer() { return this._ref || ''; }
    get implementation() { return { createHTMLDocument: t => { const d = new DOMParser().parseFromString('<title></title>', 'text/html'); return d; }, hasFeature: () => true, createDocument: () => new DOMParser().parseFromString('', 'text/html') }; }
    get title() { const t = this.querySelector('title'); return t ? t.textContent.trim() : ''; } set title(v) { let t = this.querySelector('title'); if (!t) this._head.appendChild(t = make('title')); t.textContent = v; }
    get cookie() { return cookie(loc.href); } set cookie(v) { cookie(loc.href, String(v)); }
    get scripts() { return this.getElementsByTagName('script'); } get images() { return this.getElementsByTagName('img'); } get links() { return this.querySelectorAll('a[href]'); } get forms() { return this.getElementsByTagName('form'); } get embeds() { return this.getElementsByTagName('embed'); } get doctype() { return { name: 'html', nodeType: 10 }; }
    createElement(t) { return make(t); } createElementNS(ns, t) { return make(String(t).replace(/^.*:/, ''), ns); } createTextNode(t) { return new Text(t); } createComment(t) { return new Comment(t); } createDocumentFragment() { return new DocumentFragment(); } createAttribute(k) { return new Attr(k, '', null); }
    createEvent(t) { return /custom/i.test(t) ? new CustomEvent('') : /mouse/i.test(t) ? new MouseEvent('') : new Event(''); } createRange() { return { setStart() {}, setEnd() {}, collapse() {}, selectNode() {}, selectNodeContents() {}, deleteContents() {}, getBoundingClientRect: () => RECT, getClientRects: () => [], createContextualFragment: h => { const f = new DocumentFragment(); parse(String(h), f, true); for (const s of f.querySelectorAll('script')) def(s, '_noexec', 0); return f; }, commonAncestorContainer: this._body, cloneRange() { return this; }, detach() {} }; }
    createTreeWalker(root, what, filter) {
        const f = filter && (filter.acceptNode ? n => filter.acceptNode(n) : filter), ok = n => what && what !== -1 && what !== 0xFFFFFFFF && !(what & (1 << (n.nodeType - 1))) ? 3 : f ? f(n) : 1;
        return { root, currentNode: root, whatToShow: what, filter,
            _next(n, skip) { if (n.firstChild && !skip) return n.firstChild; while (n && n !== root) { if (n.nextSibling) return n.nextSibling; n = n.parentNode; } return null; },
            nextNode() { let n = this.currentNode, r = 1; for (;;) { n = this._next(n, r === 2); if (!n) return null; r = ok(n); if (r === 1) return (this.currentNode = n); } },
            previousNode() { let n = this.currentNode; while (n && n !== root) { let p = n.previousSibling; if (p) { while (p.lastChild) p = p.lastChild; n = p; } else n = n.parentNode; if (!n || n === root) return null; if (ok(n) === 1) return (this.currentNode = n); } return null; },
            firstChild() { for (let c = this.currentNode.firstChild; c; c = c.nextSibling) if (ok(c) === 1) return (this.currentNode = c); return null; },
            nextSibling() { for (let c = this.currentNode.nextSibling; c; c = c.nextSibling) if (ok(c) === 1) return (this.currentNode = c); return null; },
            parentNode() { let p = this.currentNode; while (p && p !== root) { p = p.parentNode; if (p && ok(p) === 1) return (this.currentNode = p); } return null; } };
    }
    createNodeIterator(r, w, f) { return this.createTreeWalker(r, w, f); } importNode(n, d) { return n.cloneNode(d); } adoptNode(n) { if (n.parentNode) n.parentNode.removeChild(n); return n; }
    getElementById(id) { id = String(id); for (let e = nextEl(this, this); e; e = nextEl(e, this)) if (e._a.get('id') === id) return e; return null; } getElementsByName(n) { return this.querySelectorAll('[name="' + String(n).replace(/["\\]/g, '\\$&') + '"]'); }
    write(...a) { const f = new DocumentFragment(); parse(a.join(''), f, false); const c = this._cur; if (c && c.parentNode) c.parentNode.insertBefore(f, c.nextSibling); else this._body.appendChild(f); } writeln(...a) { this.write(...a, '\n'); } open() { return this; } close() {}
    hasFocus() { return true; } execCommand() { return false; } queryCommandSupported() { return false; } elementFromPoint() { return this._body; } elementsFromPoint() { return [this._body]; } getSelection() { return G.getSelection(); } exitFullscreen() { return Promise.resolve(); } hasStorageAccess() { return Promise.resolve(true); }
}
mix(Document, parentMixin);
class DOMParser { parseFromString(h) { const keep = doc, kb = baseHref; const d = new Document(); doc = d; skeleton(d); try { parse('<head>' + String(h), d, false); } finally { doc = keep; baseHref = kb; } d.readyState = 'complete'; return d; } }
class XMLSerializer { serializeToString(n) { return outer(n); } }
function skeleton(d) { const h = make('html'); d._link(h, null); d._head = make('head'); d._body = make('body'); h._link(d._head, null); h._link(d._body, null); d.scrollingElement = h; }
for (const [k, v] of Object.entries({ Node, Element, HTMLElement, SVGElement, CharacterData, Text, Comment, DocumentFragment, ShadowRoot, Document, HTMLDocument: Document, DOMParser, XMLSerializer, NodeList, HTMLCollection: NodeList, NamedNodeMap: NodeList, DOMTokenList, Attr, CSSStyleDeclaration: class {}, DOMRect: class { constructor(x, y, w, h) { Object.assign(this, { x, y, width: w, height: h, left: x, top: y, right: x + w, bottom: y + h }); } }, CSSStyleSheet: class { constructor() { this.cssRules = []; } replaceSync() {} replace() { return Promise.resolve(this); } insertRule() { return 0; } }, Window: Object, SVGSVGElement: SVGElement, NodeFilter: { SHOW_ALL: 0xFFFFFFFF, SHOW_ELEMENT: 1, SHOW_TEXT: 4, SHOW_COMMENT: 128, FILTER_ACCEPT: 1, FILTER_REJECT: 2, FILTER_SKIP: 3 } })) def(G, k, v);
/* 1.2.8: "oninput" in document (React asks so; without it, it treated the page as an old IE: no onChange) */
for (const k of 'abort animationend animationiteration animationstart auxclick beforeinput blur canplay canplaythrough change click close contextmenu copy cut dblclick drag dragend dragenter dragleave dragover dragstart drop durationchange emptied ended error focus input invalid keydown keypress keyup load loadeddata loadedmetadata loadstart mousedown mouseenter mouseleave mousemove mouseout mouseover mouseup paste pause play playing pointercancel pointerdown pointermove pointerout pointerover pointerup progress ratechange reset resize scroll seeked seeking select stalled submit suspend timeupdate toggle touchcancel touchend touchmove touchstart transitionend volumechange waiting wheel'.split(' '))
    for (const P of [HTMLElement.prototype, SVGElement.prototype, Document.prototype]) def(P, 'on' + k, null);
def(Document.prototype, 'onreadystatechange', null); def(Document.prototype, 'onselectionchange', null); def(Document.prototype, 'onvisibilitychange', null);
class MutationObserver {
    constructor(f) { this._f = f; this._t = []; this._q = []; this._p = false; }
    observe(t, o) { this._t.push([t, o || {}]); observers.add(this); } disconnect() { this._t = []; this._q = []; observers.delete(this); } takeRecords() { const q = this._q; this._q = []; return q; }
    _note(t, r) { for (const [n, o] of this._t) if ((t === n || (o.subtree && n.contains(t))) && ((r.type === 'childList' && o.childList) || (r.type === 'attributes' && (o.attributes || o.attributeFilter) && (!o.attributeFilter || o.attributeFilter.includes(r.attributeName))) || (r.type === 'characterData' && o.characterData))) { this._q.push(Object.assign({ target: t, previousSibling: null, nextSibling: null, attributeName: null, oldValue: null }, r)); if (!this._p) { this._p = true; queueMicrotask(() => { this._p = false; const q = this.takeRecords(); if (q.length) try { this._f(q, this); } catch (e) { report(e, 'MutationObserver'); } }); } return; } }
}
const seen = (name, entry) => def(G, name, class { constructor(f) { this._f = f; this.root = null; this.rootMargin = '0px'; this.thresholds = [0]; } observe(t) { task(() => { try { this._f([entry(t)], this); } catch (e) { report(e, name); } }); } unobserve() {} disconnect() {} takeRecords() { return []; } });
seen('IntersectionObserver', t => ({ target: t, isIntersecting: true, intersectionRatio: 1, boundingClientRect: RECT, intersectionRect: RECT, rootBounds: RECT, time: vnow }));   /* (everything is "seen": players that wait to be scrolled to) */
seen('ResizeObserver', t => ({ target: t, contentRect: RECT, borderBoxSize: [{ inlineSize: 960, blockSize: 540 }], contentBoxSize: [{ inlineSize: 960, blockSize: 540 }] }));
for (const k of ['DocumentType', 'ProcessingInstruction', 'CDATASection', 'Range', 'Selection', 'TreeWalker', 'NodeIterator', 'XPathResult', 'SVGPathElement', 'MediaQueryList', 'PictureInPictureWindow', 'RemotePlayback', 'VideoPlaybackQuality', 'TextTrack', 'TextTrackList', 'TextTrackCueList', 'AudioTrackList', 'WakeLock', 'Notification', 'ReportingObserver']) if (!(k in G)) def(G, k, class {});   /* 1.2.15: asked for by name (instanceof) */
def(G, 'MutationObserver', MutationObserver); def(G, 'WebKitMutationObserver', MutationObserver); def(G, 'PerformanceObserver', class { observe() {} disconnect() {} static get supportedEntryTypes() { return []; } });

/* ---- data and the network ---- */
/* 1.2.8: streams (Next.js reads its page data through one) */
class ReadableStream {
    constructor(src) { const S = def; S(this, '_q', []); S(this, '_w', []); S(this, '_end', 0); S(this, '_src', src || {}); S(this, '_pull', false); this.locked = false; const t = this;
        S(this, '_c', { enqueue(v) { if (t._end) throw new TypeError('closed'); if (t._w.length) t._w.shift().ok({ done: false, value: v }); else t._q.push(v); }, close() { t._end = 1; for (const w of t._w.splice(0)) w.ok({ done: true, value: undefined }); }, error(e) { t._end = 2; t._e = e; for (const w of t._w.splice(0)) w.no(e); }, get desiredSize() { return t._end ? 0 : 1 - t._q.length; } });
        if (src && src.start) { const r = src.start(this._c); if (r && r.then) r.then(null, e => this._c.error(e)); } }
    _read() { if (this._q.length) return Promise.resolve({ done: false, value: this._q.shift() }); if (this._end === 1) return Promise.resolve({ done: true, value: undefined }); if (this._end === 2) return Promise.reject(this._e);
        return new Promise((ok, no) => { this._w.push({ ok, no }); if (this._src.pull && !this._pull) { this._pull = true; Promise.resolve().then(() => this._src.pull(this._c)).then(() => { this._pull = false; }, e => this._c.error(e)); } }); }
    getReader() { this.locked = true; return { read: () => this._read(), releaseLock: () => { this.locked = false; }, cancel: () => this.cancel(), closed: new Promise(() => {}) }; }
    cancel(r) { if (!this._end) this._c.close(); return Promise.resolve(this._src.cancel && this._src.cancel(r)); }
    tee() { const a = [], mk = () => { let c; const s = new ReadableStream({ start(x) { c = x; } }); a.push(c); return s; }, out = [mk(), mk()], go = () => this._read().then(r => { for (const c of a) if (!c.desiredSize && r.done) c.close(); else if (r.done) c.close(); else c.enqueue(r.value); if (!r.done) go(); }, e => a.forEach(c => c.error(e))); go(); return out; }
    pipeTo(w) { const k = w.getWriter(), go = () => this._read().then(r => r.done ? k.close() : Promise.resolve(k.write(r.value)).then(go)); return go(); }
    pipeThrough(t) { this.pipeTo(t.writable); return t.readable; }
    async *[Symbol.asyncIterator]() { for (;;) { const r = await this._read(); if (r.done) return; yield r.value; } }
}
class WritableStream { constructor(k) { def(this, '_k', k || {}); if (this._k.start) this._k.start({ error() {} }); } getWriter() { const k = this._k; return { ready: Promise.resolve(), write: async v => { if (k.write) await k.write(v, { error() {} }); }, close: async () => { if (k.close) await k.close(); }, abort: async () => {}, releaseLock() {}, closed: Promise.resolve() }; } }
class TransformStream { constructor(t) { t = t || {}; let c; this.readable = new ReadableStream({ start(x) { c = x; } }); const k = { enqueue: v => c.enqueue(v), terminate: () => c.close(), error: e => c.error(e) }; if (t.start) t.start(k); this.writable = new WritableStream({ write: v => t.transform ? t.transform(v, k) : c.enqueue(v), close: async () => { if (t.flush) await t.flush(k); c.close(); } }); } }
def(G, 'ReadableStream', ReadableStream); def(G, 'WritableStream', WritableStream); def(G, 'TransformStream', TransformStream);
def(G, 'TextDecoderStream', class extends TransformStream { constructor() { super({ transform: (v, c) => c.enqueue(utf8(bytes(v))) }); } }); def(G, 'TextEncoderStream', class extends TransformStream { constructor() { super({ transform: (v, c) => c.enqueue(new Uint8Array(enc(String(v)))) }); } });
const bytes = x => x instanceof ArrayBuffer ? x : ArrayBuffer.isView(x) ? x.buffer.slice(x.byteOffset, x.byteOffset + x.byteLength) : x instanceof Blob ? x._b : enc(String(x));
class Blob { constructor(p, o) { const a = (p || []).map(x => new Uint8Array(bytes(x))); let n = 0; for (const x of a) n += x.length; const u = new Uint8Array(n); n = 0; for (const x of a) { u.set(x, n); n += x.length; } def(this, '_b', u.buffer); this.size = n; this.type = o && o.type || ''; } text() { return Promise.resolve(utf8(this._b)); } arrayBuffer() { return Promise.resolve(this._b.slice(0)); } slice(a, b, t) { return new Blob([this._b.slice(a, b)], { type: t }); } }
def(G, 'Blob', Blob); def(G, 'File', class File extends Blob { constructor(p, n, o) { super(p, o); this.name = n; } });
def(G, 'FileReader', class FileReader extends EventTarget { _r(v) { task(() => { this.result = v; this.readyState = 2; this.dispatchEvent(new ProgressEvent('load')); this.dispatchEvent(new ProgressEvent('loadend')); }); } readAsText(b) { this._r(utf8(b._b)); } readAsArrayBuffer(b) { this._r(b._b); } readAsDataURL(b) { let s = ''; for (const c of new Uint8Array(b._b)) s += String.fromCharCode(c); this._r('data:' + b.type + ';base64,' + btoa(s)); } });
def(G, 'TextDecoder', class TextDecoder { constructor(e) { this.encoding = e || 'utf-8'; } decode(b) { return b === undefined ? '' : utf8(bytes(b)); } });
def(G, 'TextEncoder', class TextEncoder { get encoding() { return 'utf-8'; } encode(s) { return new Uint8Array(enc(s === undefined ? '' : String(s))); } encodeInto(s, u) { const b = this.encode(s); u.set(b.subarray(0, u.length)); return { read: s.length, written: Math.min(b.length, u.length) }; } });
const B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
if (!G.btoa) def(G, 'btoa', s => { s = String(s); let o = ''; for (let i = 0; i < s.length; i += 3) { const a = s.charCodeAt(i), b = s.charCodeAt(i + 1), c = s.charCodeAt(i + 2); if (a > 255 || b > 255 || c > 255) throw domErr('not Latin1', 'InvalidCharacterError'); const n = a << 16 | (b || 0) << 8 | (c || 0); o += B64[n >> 18] + B64[n >> 12 & 63] + (i + 1 < s.length ? B64[n >> 6 & 63] : '=') + (i + 2 < s.length ? B64[n & 63] : '='); } return o; });
if (!G.atob) def(G, 'atob', s => { s = String(s).replace(/[\s=]/g, ''); let o = '', n = 0, k = 0; for (const c of s) { const v = B64.indexOf(c); if (v < 0) throw domErr('not base64', 'InvalidCharacterError'); n = n << 6 | v; if ((k += 6) >= 8) { k -= 8; o += String.fromCharCode(n >> k & 255); } } return o; });
class Headers {
    constructor(i) { def(this, '_m', new Map()); if (i) { if (i instanceof Headers) i.forEach((v, k) => this.append(k, v)); else if (typeof i[Symbol.iterator] === 'function') for (const [k, v] of i) this.append(k, v); else for (const k in i) this.append(k, i[k]); } }
    append(k, v) { k = String(k).toLowerCase(); this._m.set(k, this._m.has(k) ? this._m.get(k) + ', ' + v : String(v)); } set(k, v) { this._m.set(String(k).toLowerCase(), String(v)); } get(k) { const v = this._m.get(String(k).toLowerCase()); return v === undefined ? null : v; } has(k) { return this._m.has(String(k).toLowerCase()); } delete(k) { this._m.delete(String(k).toLowerCase()); }
    forEach(f, t) { this._m.forEach((v, k) => f.call(t, v, k, this)); } keys() { return this._m.keys(); } values() { return this._m.values(); } entries() { return this._m.entries(); } [Symbol.iterator]() { return this._m.entries(); }
}
const FORBID = /^(host|content-length|connection|cookie|user-agent|referer|origin|accept-encoding|transfer-encoding|te|upgrade|keep-alive|sec-.*|proxy-.*)$/i;
const hdrText = (h, url, method) => { let s = ''; h.forEach((v, k) => { if (!FORBID.test(k) && /^[\w!#$%&'*+.^`|~-]+$/.test(k)) s += k + ': ' + String(v).replace(/[\r\n]+/g, ' ') + '\r\n'; }); try { if (new URL(url).origin !== loc.origin || !/^(GET|HEAD)$/.test(method)) s += 'Origin: ' + loc.origin + '\r\n'; } catch (e) {} return s; };
const guess = b => { const s = utf8(b.slice(0, 200)).trim(); return s.startsWith('#EXTM3U') ? 'application/vnd.apple.mpegurl' : /^[\[{]/.test(s) ? 'application/json; charset=utf-8' : s[0] === '<' ? 'text/html; charset=utf-8' : 'text/plain; charset=utf-8'; };
class FormData { constructor(f) { def(this, '_l', []); if (f && f.elements) for (const e of f.elements) if (e.name) this.append(e.name, e.value); } append(k, v) { this._l.push([String(k), v]); } set(k, v) { this.delete(k); this.append(k, v); } get(k) { const x = this._l.find(x => x[0] === k); return x ? x[1] : null; } getAll(k) { return this._l.filter(x => x[0] === k).map(x => x[1]); } has(k) { return this._l.some(x => x[0] === k); } delete(k) { this._l = this._l.filter(x => x[0] !== k); } forEach(f) { for (const [k, v] of this._l) f(v, k, this); } entries() { return this._l[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); } }
Object.defineProperty(FormData.prototype, '_l', { writable: true, value: null });
function bodyOf(b, h) {
    if (b == null) return null;
    if (b instanceof URLSearchParams) { if (!h.has('content-type')) h.set('content-type', 'application/x-www-form-urlencoded;charset=UTF-8'); return bytes(b.toString()); }
    if (b instanceof FormData) { const d = '----VitaIPTV' + tseq++; h.set('content-type', 'multipart/form-data; boundary=' + d); return bytes(b._l.map(([k, v]) => '--' + d + '\r\nContent-Disposition: form-data; name="' + k + '"\r\n\r\n' + (v instanceof Blob ? utf8(v._b) : v) + '\r\n').join('') + '--' + d + '--\r\n'); }
    if (typeof b === 'string' && !h.has('content-type')) h.set('content-type', 'text/plain;charset=UTF-8');
    return bytes(b);
}
class Body {
    _i(b) { def(this, '_b', b == null ? null : b); this.bodyUsed = false; }
    arrayBuffer() { this.bodyUsed = true; return Promise.resolve(this._b ? this._b : new ArrayBuffer(0)); } text() { return this.arrayBuffer().then(utf8); } json() { return this.text().then(JSON.parse); } blob() { return this.arrayBuffer().then(b => new Blob([b])); } bytes() { return this.arrayBuffer().then(b => new Uint8Array(b)); } formData() { return this.text().then(t => { const f = new FormData(); new URLSearchParams(t).forEach((v, k) => f.append(k, v)); return f; }); }
    get body() { const b = this._b; return b ? this._bs || (def(this, '_bs', new ReadableStream({ start(c) { c.enqueue(new Uint8Array(b)); c.close(); } })), this._bs) : null; }
}
class Request extends Body { constructor(u, o) { super(); o = o || {}; const r = u instanceof Request ? u : null; this.url = r ? r.url : abs(u); this.method = String(o.method || r && r.method || 'GET').toUpperCase(); this.headers = new Headers(o.headers || r && r.headers); this.signal = o.signal || r && r.signal || null; this.credentials = o.credentials || 'same-origin'; this.mode = o.mode || 'cors'; this.cache = this.redirect = this.referrer = ''; this._i(o.body !== undefined ? bodyOf(o.body, this.headers) : r ? r._b : null); } clone() { return new Request(this); } }
class Response extends Body { constructor(b, o) { super(); o = o || {}; this.status = o.status === undefined ? 200 : o.status; this.statusText = o.statusText || (this.status === 200 ? 'OK' : ''); this.headers = new Headers(o.headers); this.url = o.url || ''; this.type = 'basic'; this.redirected = false; this._i(b == null ? null : bodyOf(b, this.headers)); } get ok() { return this.status >= 200 && this.status < 300; } clone() { return new Response(this._b, this); } static json(d, o) { return new Response(JSON.stringify(d), o); } static error() { return new Response(null, { status: 0 }); } }
def(G, 'Headers', Headers); def(G, 'Request', Request); def(G, 'Response', Response); def(G, 'FormData', FormData);
class AbortSignal extends EventTarget { constructor() { super(); this.aborted = false; this.reason = undefined; } throwIfAborted() { if (this.aborted) throw this.reason; } static timeout() { return new AbortSignal(); } static abort(r) { const s = new AbortSignal(); s.aborted = true; s.reason = r || domErr('Aborted', 'AbortError'); return s; } static any(a) { const s = new AbortSignal(); for (const x of a) x.addEventListener('abort', () => abortS(s, x.reason)); return s; } }
const abortS = (s, r) => { if (!s.aborted) { s.aborted = true; s.reason = r === undefined ? domErr('The operation was aborted', 'AbortError') : r; s.dispatchEvent(new Event('abort')); } };
def(G, 'AbortSignal', AbortSignal); def(G, 'AbortController', class AbortController { constructor() { this.signal = new AbortSignal(); } abort(r) { abortS(this.signal, r); } });
function local(u) { if (/^data:/i.test(u)) { const i = u.indexOf(','), s = u.slice(i + 1); if (/;base64/i.test(u.slice(0, i))) { const b = atob(s), a = new Uint8Array(b.length); for (let k = 0; k < b.length; k++) a[k] = b.charCodeAt(k); return a.buffer; } return enc(decodeURIComponent(s)); } if (/^blob:/i.test(u)) { const b = blobs.get(u); return b instanceof Blob ? b._b : null; } return undefined; }
/* 1.2.10: loading a page of the site before the visitor asks for it (Next.js and others, for each link): not answered */
const early = r => /^(GET|HEAD)$/.test(r.method) && (['next-router-prefetch', 'next-router-segment-prefetch', 'x-purpose', 'purpose', 'x-moz', 'sec-purpose'].some(k => { const v = r.headers.get(k); return v !== null && (k[0] === 'n' || /prefetch/i.test(v)); }) ||
    (r.method === 'HEAD' && doc.links.some(a => a.href.split('#')[0] === r.url.split('#')[0])));
def(G, 'fetch', (u, o) => new Promise((ok, no) => {
    const r = new Request(u, o);
    if (early(r)) return;
    task(() => {
        if (r.signal && r.signal.aborted) return no(r.signal.reason);
        const l = local(r.url), a = l !== undefined ? { status: l ? 200 : 0, buf: l, url: r.url } : ask(r.method, r.url, hdrText(r.headers, r.url, r.method), r._b, 'fetch');
        if (!a.status) return no(new TypeError('Failed to fetch'));
        const b = a.buf || new ArrayBuffer(0);
        ok(new Response(b, { status: a.status, url: a.url, headers: { 'content-type': guess(b), 'content-length': String(b.byteLength) } }));
    });
}));
class XMLHttpRequest extends EventTarget {
    constructor() { super(); this.readyState = 0; this.status = 0; this.statusText = ''; this.responseType = ''; this.responseURL = ''; this.timeout = 0; this.withCredentials = false; this.upload = new EventTarget(); def(this, '_h', new Headers()); def(this, '_n', 0); def(this, '_buf', null); }
    open(m, u, a) { this._m = String(m).toUpperCase(); this._u = abs(u); this._async = a !== false; this._h = new Headers(); this._n++; this.status = 0; this._buf = null; this._st(1); }
    _st(n) { this.readyState = n; this.dispatchEvent(new Event('readystatechange')); }
    setRequestHeader(k, v) { this._h.append(k, v); } overrideMimeType() {} getResponseHeader(k) { k = String(k).toLowerCase(); return this.readyState < 2 || !this._buf ? null : k === 'content-type' ? guess(this._buf) : k === 'content-length' ? String(this._buf.byteLength) : k === 'date' ? new Date().toUTCString() : null; } getAllResponseHeaders() { return this.readyState < 2 || !this._buf ? '' : 'content-type: ' + guess(this._buf) + '\r\ncontent-length: ' + this._buf.byteLength + '\r\n'; }
    send(b) {
        const n = this._n, body = bodyOf(/^(GET|HEAD)$/.test(this._m) ? null : b, this._h);
        const go = () => {
            if (n !== this._n) return;
            const l = local(this._u), a = l !== undefined ? { status: l ? 200 : 0, buf: l, url: this._u } : ask(this._m, this._u, hdrText(this._h, this._u, this._m), body, 'xhr');
            if (n !== this._n) return;
            this.status = a.status; this.statusText = a.status === 200 ? 'OK' : ''; this.responseURL = a.url || this._u; this._buf = a.status ? a.buf || new ArrayBuffer(0) : null;
            const p = { loaded: this._buf ? this._buf.byteLength : 0, total: this._buf ? this._buf.byteLength : 0, lengthComputable: true };
            if (a.status) { this._st(2); this._st(3); this.dispatchEvent(new ProgressEvent('progress', p)); }
            this._st(4);
            this.dispatchEvent(new ProgressEvent(a.status ? 'load' : 'error', p)); this.dispatchEvent(new ProgressEvent('loadend', p));
        };
        this.dispatchEvent(new ProgressEvent('loadstart'));
        if (this._async) task(go); else go();
    }
    abort() { this._n++; if (this.readyState > 0 && this.readyState < 4) { this.readyState = 4; this.dispatchEvent(new ProgressEvent('abort')); this.dispatchEvent(new ProgressEvent('loadend')); } this.readyState = 0; }
    get responseText() { return this._buf ? utf8(this._buf) : ''; } get responseXML() { return this._buf ? new DOMParser().parseFromString(this.responseText) : null; }
    get response() { if (this.readyState < 4 || !this._buf) return this.responseType && this.responseType !== 'text' ? null : ''; switch (this.responseType) { case 'json': try { return JSON.parse(this.responseText); } catch (e) { return null; } case 'arraybuffer': return this._buf; case 'blob': return new Blob([this._buf]); case 'document': return this.responseXML; default: return this.responseText; } }
}
[['UNSENT', 0], ['OPENED', 1], ['HEADERS_RECEIVED', 2], ['LOADING', 3], ['DONE', 4]].forEach(([k, v]) => { XMLHttpRequest[k] = v; XMLHttpRequest.prototype[k] = v; });
for (const k of ['_m', '_u', '_async']) Object.defineProperty(XMLHttpRequest.prototype, k, { value: undefined, writable: true });
def(G, 'XMLHttpRequest', XMLHttpRequest);
class Never extends EventTarget { constructor(u) { super(); this.url = String(u || ''); this.readyState = 0; task(() => { this.readyState = 3; this.dispatchEvent(new Event('error')); this.dispatchEvent(new Event('close')); }); } send() {} close() {} postMessage() {} terminate() {} }
def(G, 'WebSocket', class WebSocket extends Never {}); Object.assign(G.WebSocket, { CONNECTING: 0, OPEN: 1, CLOSING: 2, CLOSED: 3 }); def(G, 'EventSource', class EventSource extends Never {}); def(G, 'Worker', class Worker extends EventTarget { postMessage() {} terminate() {} }); def(G, 'SharedWorker', class SharedWorker { constructor() { this.port = new MessagePort(); } });   /* (one that never answers: they do a player's parts of the video) */
class MessagePort extends EventTarget { postMessage(d) { const o = this._o; if (o) task(() => o.dispatchEvent(new MessageEvent('message', { data: d }))); } start() {} close() {} }
def(G, 'MessagePort', MessagePort); def(G, 'MessageChannel', class MessageChannel { constructor() { this.port1 = new MessagePort(); this.port2 = new MessagePort(); def(this.port1, '_o', this.port2); def(this.port2, '_o', this.port1); } }); def(G, 'BroadcastChannel', class BroadcastChannel extends EventTarget { postMessage() {} close() {} });

/* ---- the window ---- */
for (const n of ['TextTrack', 'TextTrackList', 'TextTrackCue', 'VTTCue', 'MediaError', 'MediaKeys', 'MediaKeySystemAccess', 'MediaKeySession', 'Navigator', 'History', 'Location', 'Screen', 'Performance', 'CSSRule', 'StyleSheet', 'Range', 'Selection', 'MutationRecord', 'DOMStringMap', 'DataTransfer', 'Touch', 'AudioContext', 'Notification', 'HTMLObjectElement', 'HTMLEmbedElement', 'HTMLDialogElement', 'HTMLDataListElement', 'HTMLFieldSetElement', 'HTMLProgressElement', 'HTMLPreElement', 'HTMLOListElement', 'HTMLBRElement', 'HTMLHRElement', 'SVGGraphicsElement', 'SVGPathElement'])
    if (!(n in G)) def(G, n, { [n]: class extends (/^(TextTrack|AudioContext)/.test(n) ? EventTarget : Object) { constructor(a, b, c) { super(); if (/Cue$/.test(n)) Object.assign(this, { startTime: a, endTime: b, text: c }); } } }[n]);
/* an element with an id is also a name of the window */
const named = id => { if (id && !(id in G)) Object.defineProperty(G, id, { get: () => doc.getElementById(id) || undefined, set: v => Object.defineProperty(G, id, { value: v, writable: true, configurable: true, enumerable: true }), configurable: true, enumerable: false }); };
const store = () => { const m = new Map(), api = { getItem: k => m.has(String(k)) ? m.get(String(k)) : null, setItem: (k, v) => { m.set(String(k), String(v)); }, removeItem: k => { m.delete(String(k)); }, clear: () => m.clear(), key: i => [...m.keys()][i] || null }; return new Proxy(api, { get: (t, k) => k === 'length' ? m.size : k in api ? api[k] : typeof k === 'string' && m.has(k) ? m.get(k) : undefined, set: (t, k, v) => { m.set(String(k), String(v)); return true; }, has: (t, k) => k in api || m.has(k), deleteProperty: (t, k) => { m.delete(k); return true; }, ownKeys: () => [...m.keys()], getOwnPropertyDescriptor: (t, k) => m.has(k) ? { value: m.get(k), enumerable: true, configurable: true, writable: true } : undefined }); };
def(G, 'localStorage', store()); def(G, 'sessionStorage', store()); def(G, 'Storage', class Storage {});
const goTo = u => { const t = abs(u); if (/^https?:/i.test(t) && t.replace(/#.*/, '') !== loc.href.replace(/#.*/, '')) { log('the page wanted to go to ' + t); nav(t); } else if (/^https?:/i.test(t)) { loc = new URL(t); } };
const location = { get href() { return loc.href; }, set href(v) { goTo(v); }, assign: goTo, replace: goTo, reload() {}, toString() { return loc.href; }, get origin() { return loc.origin; }, ancestorOrigins: [] };
for (const k of ['protocol', 'host', 'hostname', 'port', 'pathname', 'search', 'hash']) Object.defineProperty(location, k, { get: () => loc[k], set: v => { const u = new URL(loc.href); u[k] = v; goTo(u.href); }, enumerable: true });
Object.defineProperty(G, 'location', { get: () => location, set: v => goTo(v), configurable: false });
let hist = [null];
def(G, 'history', { get length() { return hist.length; }, get state() { return hist[hist.length - 1]; }, scrollRestoration: 'auto', pushState(s, t, u) { hist.push(s); if (u != null) loc = new URL(u, loc.href); }, replaceState(s, t, u) { hist[hist.length - 1] = s; if (u != null) loc = new URL(u, loc.href); }, back() {}, forward() {}, go() {} });
def(G, 'navigator', { userAgent: UA, appVersion: UA.replace(/^Mozilla\//, ''), appName: 'Netscape', appCodeName: 'Mozilla', product: 'Gecko', vendor: 'Google Inc.', platform: 'Win32', language: 'en-US', languages: ['en-US', 'en'], onLine: true, cookieEnabled: true, hardwareConcurrency: 4, deviceMemory: 4, maxTouchPoints: 0, doNotTrack: null, plugins: [], mimeTypes: [], javaEnabled: () => false, sendBeacon: () => true, vibrate: () => false, clipboard: { writeText: () => Promise.resolve(), readText: () => Promise.resolve('') }, connection: { effectiveType: '4g', downlink: 10, saveData: false, addEventListener() {} }, permissions: { query: () => Promise.resolve({ state: 'denied', addEventListener() {} }) }, mediaSession: { setActionHandler() {}, metadata: null, playbackState: 'none' }, mediaDevices: { enumerateDevices: () => Promise.resolve([]), addEventListener() {} }, mediaCapabilities: { decodingInfo: () => Promise.resolve({ supported: true, smooth: true, powerEfficient: true }) }, requestMediaKeySystemAccess: n => { if (n !== 'org.w3.clearkey') flag('drm'); return Promise.reject(domErr('No DRM', 'NotSupportedError')); }, getBattery: () => Promise.reject(domErr('no', 'NotAllowedError')), locks: { request: (n, a, b) => Promise.resolve((b || a)({ name: n })) }, storage: { estimate: () => Promise.resolve({ quota: 1e8, usage: 0 }), persist: () => Promise.resolve(false) } });
for (const k of ['window', 'self', 'top', 'parent', 'frames']) Object.defineProperty(G, k, { value: G, writable: true, configurable: true });
Object.assign(G, { innerWidth: 1280, innerHeight: 720, outerWidth: 1280, outerHeight: 720, devicePixelRatio: 1, scrollX: 0, scrollY: 0, pageXOffset: 0, pageYOffset: 0, screenX: 0, screenY: 0, isSecureContext: true, crossOriginIsolated: false, origin: '', name: '', closed: false, opener: null, length: 0, frameElement: null, onload: null, onerror: null, onunhandledrejection: null, onmessage: null, onpopstate: null, onhashchange: null, onresize: null });
def(G, 'screen', { width: 1280, height: 720, availWidth: 1280, availHeight: 720, colorDepth: 24, pixelDepth: 24, orientation: { type: 'landscape-primary', angle: 0, addEventListener() {}, lock: () => Promise.resolve() } });
def(G, 'visualViewport', Object.assign(new EventTarget(), { width: 1280, height: 720, scale: 1, offsetLeft: 0, offsetTop: 0 }));
G.matchMedia = q => { const m = /\((min|max)-width:\s*([\d.]+)/.exec(q); return Object.assign(new EventTarget(), { matches: m ? (m[1] === 'min' ? 1280 >= +m[2] : 1280 <= +m[2]) : /hover: hover|pointer: fine|landscape/.test(q), media: q, onchange: null, addListener() {}, removeListener() {} }); };
G.getComputedStyle = e => { const s = e && e.style || styleOf(); return new Proxy(s, { get: (t, k) => { const v = t[k]; return v ? v : k === 'display' ? 'block' : k === 'visibility' ? 'visible' : k === 'opacity' ? '1' : k === 'position' ? 'static' : k === 'getPropertyValue' ? (n => t.getPropertyValue(n)) : v; } }); };
G.getSelection = () => ({ removeAllRanges() {}, addRange() {}, getRangeAt: () => doc.createRange(), rangeCount: 0, toString: () => '', anchorNode: null, focusNode: null, isCollapsed: true });
for (const k of ['alert', 'scroll', 'scrollTo', 'scrollBy', 'focus', 'blur', 'print', 'stop', 'close', 'moveTo', 'resizeTo', 'reportError']) G[k] = () => {};
G.confirm = () => true; G.prompt = () => null; G.open = () => null;                 /* (no pop-ups) */
G.postMessage = (d, o) => { told(d); task(() => G.dispatchEvent(new MessageEvent('message', { data: d, origin: loc.origin, source: G }))); };
G.structuredClone = G.structuredClone || (v => { const m = new Map(), c = x => { if (typeof x !== 'object' || x === null) return x; if (m.has(x)) return m.get(x); if (x instanceof Date) return new Date(+x); if (x instanceof Map) { const r = new Map(); m.set(x, r); x.forEach((v, k) => r.set(c(k), c(v))); return r; } if (x instanceof Set) { const r = new Set(); m.set(x, r); x.forEach(v => r.add(c(v))); return r; } if (x instanceof ArrayBuffer) return x.slice(0); if (ArrayBuffer.isView(x)) return x.slice ? x.slice() : x; const r = Array.isArray(x) ? [] : {}; m.set(x, r); for (const k of Object.keys(x)) r[k] = c(x[k]); return r; }; return c(v); });
def(G, 'crypto', { getRandomValues(a) { const u = new Uint8Array(a.buffer, a.byteOffset, a.byteLength); for (let i = 0; i < u.length; i++) u[i] = Math.random() * 256; return a; }, randomUUID() { return 'xxxxxxxx-xxxx-4xxx-8xxx-xxxxxxxxxxxx'.replace(/x/g, () => (Math.random() * 16 | 0).toString(16)); } });
def(G, 'CSS', { supports: () => false, escape: s => String(s).replace(/[^\w-]/g, c => '\\' + c) });
def(G, 'indexedDB', { open() { const r = new EventTarget(); r.error = domErr('no database', 'UnknownError'); task(() => r.dispatchEvent(new Event('error'))); return r; }, deleteDatabase() { return new EventTarget(); } });
let nlogs = 0; const cl = k => (...a) => { if ((k === 'error' || k === 'warn') && nlogs++ < 12) { let s = ''; for (const x of a) try { s += ' ' + (x instanceof Error ? x.message : typeof x === 'object' ? JSON.stringify(x) : String(x)); } catch (e) { s += ' ?'; } log('console.' + k + ':' + s.slice(0, 300)); } };
def(G, 'console', { log: cl('log'), info: cl('info'), debug: cl('debug'), warn: cl('warn'), error: cl('error'), trace() {}, table() {}, dir() {}, group() {}, groupCollapsed() {}, groupEnd() {}, time() {}, timeEnd() {}, timeLog() {}, assert() {}, count() {}, clear() {} });
if (!G.Intl) {
    const d2 = n => String(n).padStart(2, '0');
    class DateTimeFormat { constructor(l, o) { this._o = o || {}; } format(d) { d = d === undefined ? new Date() : new Date(d); return d.getFullYear() + '-' + d2(d.getMonth() + 1) + '-' + d2(d.getDate()); } formatToParts(d) { d = d === undefined ? new Date() : new Date(d); return [['year', d.getFullYear()], ['month', d2(d.getMonth() + 1)], ['day', d2(d.getDate())], ['hour', d2(d.getHours())], ['minute', d2(d.getMinutes())], ['second', d2(d.getSeconds())]].map(([type, value]) => ({ type, value: String(value) })); } resolvedOptions() { return { locale: 'en-US', timeZone: 'UTC', calendar: 'gregory', numberingSystem: 'latn' }; } static supportedLocalesOf() { return ['en-US']; } }
    class NumberFormat { constructor(l, o) { this._o = o || {}; } format(n) { const f = this._o.maximumFractionDigits; return f === undefined ? String(n) : Number(n).toFixed(f); } formatToParts(n) { return [{ type: 'integer', value: this.format(n) }]; } resolvedOptions() { return { locale: 'en-US' }; } static supportedLocalesOf() { return ['en-US']; } }
    def(G, 'Intl', { DateTimeFormat, NumberFormat, PluralRules: class { select(n) { return n === 1 ? 'one' : 'other'; } resolvedOptions() { return { locale: 'en-US' }; } }, Collator: class { compare(a, b) { return a < b ? -1 : a > b ? 1 : 0; } }, RelativeTimeFormat: class { format(n, u) { return n + ' ' + u; } }, ListFormat: class { format(a) { return [...a].join(', '); } }, DisplayNames: class { of(c) { return c; } }, Locale: class { constructor(l) { this.language = String(l).split('-')[0]; this.baseName = l; } toString() { return this.baseName; } }, getCanonicalLocales: l => [].concat(l || []) });
}

/* ---- called from C ---- */
const go = {
    load(html, url, ref) {
        loc = new URL(url); G.origin = loc.origin;
        doc = new Document(); def(doc, '_ref', ref || '');
        def(G, 'document', doc);
        parsing = 1;
        skeleton(doc);
        def(G, 'HTMLElement', HTMLElement);
        parse('<head>' + html.replace(/^\ufeff/, ''), doc, false);
        for (const e of walk(doc)) { if (e._a.size) named(e._a.get('id')); if (e.localName === 'script') startScript(e); }
        parsing = 0;
        const now = [], later = [], async = [];
        for (const e of queue) (e._a.has('src') && e._a.has('async') ? async : (e._a.get('type') || '').toLowerCase() === 'module' || (e._a.has('src') && e._a.has('defer')) ? later : now).push(e);
        queue = [];
        for (const l of [now, later]) for (const e of l) if (e._a.has('src')) try { trusted.add(new URL(abs(e._a.get('src'))).hostname); } catch (x) {}
        const step1 = l => { for (const e of l) task(() => loadScript(e)); };
        step1(now);
        task(() => { for (const e of walk(doc)) if (e.localName !== 'script' && (e.localName !== 'iframe' || e._a.has('srcdoc'))) { if (e._conn) e._conn(); if (e._attr && e._a.has('src')) e._attr('src', e._a.get('src')); if (e._src) for (const c of e.querySelectorAll('source')) e._src(c); } });
        task(() => { doc.readyState = 'interactive'; doc.dispatchEvent(new Event('readystatechange')); step1(later); step1(async.filter(e => !foreign(e))); async.filter(foreign).forEach(addLazy);
            task(() => { doc.dispatchEvent(new Event('DOMContentLoaded', { bubbles: true }));
                task(() => { doc.readyState = 'complete'; doc.dispatchEvent(new Event('readystatechange')); fire1(G, new Event('load'), 2); fire1(G, new Event('pageshow'), 2); }); }); });
    },
    step, resolveModule,
    /* nothing more happens: what a visitor would do: press play. How many were pressed */
    press() {
        const S = '.vjs-big-play-button,.jw-icon-display,.plyr__control--overlaid,button[aria-label*="play" i],[class*="play-button" i],[class*="playbutton" i],[class*="play-btn" i],[class*="btn-play" i],[class*="play_btn" i],[class*="playbtn" i],[id*="play-button" i],[id*="playbutton" i],[id*="play-btn" i],[class~="play" i],[id="play" i],[class*="poster" i],[data-poster],.play-wrapper,[class*="play-icon" i],[class*="player-overlay" i],video';
        let n = 0;
        const may = e => e.localName === 'video' || (e._a.l !== null && (e._a.has('data-poster') || /play|poster|jw-icon/i.test((e._a.get('class') || '') + ' ' + (e._a.get('id') || '') + ' ' + (e._a.get('aria-label') || ''))));   /* (1.2.10: first the cheap test) */
        for (const e of walk(doc)) { if (n >= 6) break; if (!may(e) || !e.matches(S)) continue; if (e.closest('a[href^="http"]')) continue; n++; try { e.click(); } catch (x) { report(x, 'click'); } }
        return n;
    },
    /* 1.2.8: the site's own search box: the words typed into it, then Enter. 1 = done, 0 = no box (a "search" button pressed: ask again), -1 = none at all */
    search(words) {
        const S = 'input[type="search"],[role="searchbox"],[role="search"] input,form[action*="search" i] input[type="text"],form[action*="search" i] input:not([type]),input[name="q" i],input[name="s" i],input[name*="search" i],input[name="query" i],input[name="keyword" i],input[name="ara" i],input[name="arama" i],input[id*="search" i],input[class*="search" i],input[placeholder*="search" i],input[placeholder*="ara" i],input[placeholder*="buscar" i],input[placeholder*="suche" i],input[placeholder*="cherch" i],input[aria-label*="search" i]';
        const box = doc.querySelectorAll(S).find(e => e.localName === 'input' && !e._a.has('disabled') && !/^(hidden|checkbox|radio|submit|button|image|file|password|email)$/i.test(e.type));
        if (!box) {
            const b = doc.querySelector('button[aria-label*="search" i],button[aria-label*="ara" i],[role="button"][aria-label*="search" i],button[class*="search" i],a[class*="search" i],[data-toggle*="search" i],button[id*="search" i]');
            if (!b) return -1;
            log('no search box yet: "' + (b._a.get('aria-label') || b._a.get('class') || '') + '" pressed'); b.click(); return 0;
        }
        log('search box: ' + (box._a.get('name') || box._a.get('id') || box._a.get('placeholder') || box._a.get('class') || '?'));
        box.focus(); box.dispatchEvent(new Event('focus')); box.dispatchEvent(new Event('focusin', { bubbles: true }));
        const set = Object.getOwnPropertyDescriptor(TAGS.input.prototype, 'value').set;   /* (not React's own setter: it must see a change) */
        set.call(box, words);
        box.dispatchEvent(new G.InputEvent('input', { bubbles: true, data: words, inputType: 'insertText' })); box.dispatchEvent(new Event('change', { bubbles: true }));
        task(() => {
            const k = { key: 'Enter', code: 'Enter', keyCode: 13, which: 13, bubbles: true, cancelable: true };
            let go = box.dispatchEvent(new G.KeyboardEvent('keydown', k));
            go = box.dispatchEvent(new G.KeyboardEvent('keypress', k)) && go;
            box.dispatchEvent(new G.KeyboardEvent('keyup', k));
            const f = box.form;
            if (go && f) f.requestSubmit();
        });
        return 1;
    },
    /* 1.2.10: how many pages of the site it shows as pictures with a link; 0 while it loads, and (not a home page) when it has a player */
    list(home) {
        if (doc.readyState !== 'complete' || (!home && doc.querySelector('video,iframe'))) return 0;
        const s = new Set(), h = siteOf(loc.hostname);
        for (const a of doc.links) if (a.querySelector('img') && siteOf(a.hostname || '') === h) s.add(a.href);
        return s.size;
    },
    url() { return loc.href; },
    html() { return doc ? outer(doc.documentElement) + walk(doc).map(e => e._sh ? inner(e._sh) : '').join('') : ''; },
    rejected(e) { if (nreports++ < 40) say('promise', e); }
};
return go;
})
