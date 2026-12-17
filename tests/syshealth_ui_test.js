'use strict';
/* System Health GUI: model/render/scroll test in a vm sandbox with a tiny fake DOM (innerHTML is parsed into nodes).
 * Real /services-shaped JSON; checks cards have content, poll updates only changed nodes, detail scroll (drag via touch AND mouse,
 * keys/rotary), focus does not alter card geometry classes, ES5-only source. usage: node tests/syshealth_ui_test.js */
var fs = require('fs'), vm = require('vm'), path = require('path');
var SRC = fs.readFileSync(path.join(__dirname, '..', 'apps/syshealth/syshealth.js'), 'utf8');
var CSS = fs.readFileSync(path.join(__dirname, '..', 'apps/syshealth/syshealth.css'), 'utf8');
var fails = 0;
function ck(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }
ck(!/\b(let|const)\b|=>/.test(SRC), 'ES5 only (no let/const/arrow)');
ck(!/linear-gradient|box-shadow|animation|transition|[^-]transform|rgba/.test(CSS.replace(/\/\*[\s\S]*?\*\//g, '')), 'CSS flat: no gradient/shadow/animation/transition/transform/rgba');

function Node(tag) { this.tagName = tag; this.childNodes = []; this.parentNode = null; this.style = {}; this.className = ''; this.attrs = {}; this._h = ''; this.nodeType = 1; this.writes = 0; }
Node.prototype.appendChild = function (c) { c.parentNode = this; this.childNodes.push(c); return c; };
Node.prototype.removeChild = function (c) { var i = this.childNodes.indexOf(c); if (i >= 0) { this.childNodes.splice(i, 1); } return c; };
Node.prototype.setAttribute = function (k, v) { this.attrs[k] = String(v); };
Node.prototype.getAttribute = function (k) { return k in this.attrs ? this.attrs[k] : null; };
Node.prototype.addEventListener = function (t, f) { (this.l = this.l || {})[t] = f; };
Node.prototype.getElementsByClassName = function (c) {
    var r = [];
    (function w(n) { var i, cl; for (i = 0; i < n.childNodes.length; i++) { cl = ' ' + (n.childNodes[i].className || '') + ' '; if (cl.indexOf(' ' + c + ' ') >= 0) { r.push(n.childNodes[i]); } w(n.childNodes[i]); } }(this));
    return r;
};
Node.prototype.getElementsByTagName = function (t) {
    var r = [];
    (function w(n) { var i; for (i = 0; i < n.childNodes.length; i++) { if (n.childNodes[i].tagName === t) { r.push(n.childNodes[i]); } w(n.childNodes[i]); } }(this));
    return r;
};
Object.defineProperty(Node.prototype, 'firstChild', { get: function () { return this.childNodes[0] || null; } });
Object.defineProperty(Node.prototype, 'lastChild', { get: function () { return this.childNodes[this.childNodes.length - 1] || null; } });
Object.defineProperty(Node.prototype, 'nextSibling', { get: function () { var p = this.parentNode; return p ? p.childNodes[p.childNodes.indexOf(this) + 1] || null : null; } });
Object.defineProperty(Node.prototype, 'innerHTML', {
    get: function () { return this._h; },
    set: function (h) {
        var re = /<(\/?)([a-zA-Z0-9]+)([^>]*?)(\/?)>|([^<]+)/g, m, stack = [this], n, cm, cur;
        this._h = h; this.childNodes = []; this.writes++;
        while ((m = re.exec(h))) {
            cur = stack[stack.length - 1];
            if (m[5] !== undefined) { cur.appendChild({ nodeType: 3, text: m[5], style: {}, childNodes: [] }); continue; }
            if (m[1]) { if (stack.length > 1) { stack.pop(); } continue; }
            n = new Node(m[2]); cm = /class="([^"]*)"/.exec(m[3]); if (cm) { n.className = cm[1]; }
            cm = /(data-[a-z]+|style)="([^"]*)"/g; var dm; while ((dm = cm.exec(m[3]))) { n.attrs[dm[1]] = dm[2]; }
            cur.appendChild(n); if (!m[4]) { stack.push(n); }
        }
    }
});
var doc = { createElement: function (t) { return new Node(t); }, createTextNode: function (t) { return { nodeType: 3, text: t, style: {}, childNodes: [] }; }, getElementById: function () { return null; }, body: new Node('body'), head: new Node('head'), documentElement: new Node('html') };

var SVCS = [
    { name: 'usercfg', label: 'usercfg', running: true, pid: 1, uptime_s: 100, rss_kb: 300, instances: 1, state: 'ok', color: 'green', restarts: 0, since_restart_s: -1, restart_hold: false, crash: 0, note: '', restartable: true, probe: 'ok', lib_loaded: 0, mode: { enabled: 1, source: 'hkt', lanes: 1, autostreet: 0, alertdemo: 0 }, last: '' },
    { name: 'navigation_hud_svc', label: 'Navigation HUD', running: true, uptime_s: 90, rss_kb: 900, instances: 1, state: 'ok', color: 'green', restarts: 0, restartable: true, probe: 'ok', mode: { nav_owner: 'none', limit_owner: 'none', lanes_owner: 'none', active: '', turn_event: 0, lanes: '0000', limit: 0, snapshot_ok: 1 } },
    { name: 'drive_assist_svc', label: 'Drive assist', running: true, uptime_s: 90, rss_kb: 900, instances: 1, state: 'ok', color: 'green', restarts: 0, restartable: true, probe: 'ok', mode: { source: 'hkt', fix_age_s: 2, limit: 50, lane_count: 0, speed_idx: 1 } },
    { name: 'btle_svc', label: 'BLE', running: true, state: 'warn', color: 'yellow', restarts: 1, since_restart_s: 20, restartable: true, probe: 'ok', mode: { link: 0 } },
    { name: 'carplay', label: 'CarPlay (jciCARPLAY)', running: false, state: 'down', color: 'red', note: 'jciCARPLAY not running', restartable: false, mode: {} },
    { name: 'btle_shim', label: 'BLE shim (bds)', running: true, state: 'ok', color: 'green', lib_loaded: 1, crash: 0, mode: {} },
    { name: 'health_svc', label: 'Health', running: true, state: 'ok', color: 'green', uptime_s: 5, mode: {} },
    { name: 'broken', label: 'Broken' }   /* missing fields everywhere must not break */
];
var reply = { services: SVCS }, timers = [], listeners = {};
function X() { this.open = function () {}; this.setRequestHeader = function () {}; this.send = function () { var s = this; s.readyState = 4; s.status = 200; s.responseText = JSON.stringify(reply); s.onreadystatechange(); }; }
var ctx = { document: doc, XMLHttpRequest: X, setTimeout: setTimeout, clearTimeout: clearTimeout, setInterval: function (f) { timers.push(f); return timers.length; }, clearInterval: function () {}, console: console, Date: Date, JSON: JSON, Math: Math, Number: Number, String: String, parseInt: parseInt, isNaN: isNaN };
ctx.window = ctx; ctx.addEventListener = function (t, f) { listeners[t] = f; }; ctx.removeEventListener = function () {};
vm.createContext(ctx); vm.runInContext(SRC, ctx);
var T = ctx.SysHealth._t;

/* pure scroll logic */
var rows = [], i; rows.push({ sec: 'a' }); for (i = 0; i < 12; i++) { rows.push({ l: 'r' + i }); }
var lay = T.layout(rows); ck(lay.total === 30 + 12 * 48, 'layout total'); ck(lay.tops[1] === 30 && lay.tops[2] === 78, 'layout tops');
ck(T.clampPx(-5, lay.total) === 0 && T.clampPx(9999, lay.total) === lay.total - 338, 'clampPx');
ck(T.reveal(0, lay.tops[12], 48, lay.total) === lay.tops[12] + 48 - 338, 'reveal down');
ck(T.reveal(400, 30, 48, lay.total) === 30, 'reveal up');

ctx.SysHealth.open();
var root = doc.body.childNodes[0], body = root.childNodes[1];
var cards = body.getElementsByClassName('sh-card');
ck(cards.length === SVCS.length, 'one card per service (' + cards.length + ')');
ck(/Nav HUD|Nav/.test(cards[1].innerHTML) && /sh-num/.test(cards[0].innerHTML) && /sh-stat/.test(cards[3].innerHTML), 'cards have content');
ck(/—/.test(cards[7].innerHTML), 'missing fields show em dash');
ck(/Not running/.test(cards[4].innerHTML), 'down card status');
var w0 = cards[0].writes;
timers[0]();   /* poll */
ck(body.getElementsByClassName('sh-card')[0] === cards[0] && cards[0].writes === w0, 'poll with identical data touches no card node');
SVCS[2].mode.limit = 60; timers[0]();
ck(/>60</.test(cards[2].innerHTML) && cards[0].writes === w0, 'poll updates only the changed card');
/* focus keeps layout: only class changes, same inline left */
var left1 = cards[1].attrs.style || '';
T.key('rotateRight');
ck(cards[1].className.indexOf('focus') > 0 && cards[0].className.indexOf('focus') < 0, 'focus moves by class');
ck(cards[1].attrs.style === left1 && !cards[1].style.transform, 'focus does not change position/transform');
T.key('select');
var s = T.st(); ck(s.view === 'detail' && s.total > 338, 'detail opened, rows overflow (' + s.total + ')');
var rin = body.getElementsByClassName('sh-rin')[0];
ck(rin && rin.childNodes.length > 5, 'detail rows rendered');
/* rotary scrolls rows */
var k; for (k = 0; k < 14; k++) { T.key('rotateRight'); }
s = T.st(); ck(s.dpx > 0 || s.dzone === 'bar', 'rotary advances through rows (dpx ' + s.dpx + ', zone ' + s.dzone + ')');
for (k = 0; k < 40; k++) { T.key('rotateRight'); if (T.st().dzone === 'bar') { break; } }
ck(T.st().dzone === 'bar', 'rotary reaches the buttons');
T.key('up'); ck(T.st().dzone === 'rows', 'up returns to rows');
for (k = 0; k < 40; k++) { T.key('up'); }
s = T.st(); ck(s.dpx === 0, 'up scrolls back to top');
T.key('down'); T.key('down');
ck(T.st().drow >= 1, 'down moves selected row');
/* drag: touch-style and mouse-style share pStart/pMove */
T.pStart(100, 300); T.pMove(100, 250); T.pMove(100, 100); T.pEnd();
s = T.st(); ck(s.dpx > 100, 'drag up scrolls rows (dpx ' + s.dpx + ')');
ck(/top:-/.test('top:' + rin.style.top) || rin.style.top === (-s.dpx) + 'px', 'rows offset applied to DOM');
T.pStart(100, 100); T.pMove(100, 200); T.pMove(100, 600); T.pEnd();
ck(T.st().dpx === 0, 'drag down returns to top');
/* real touch/mouse events reach the same logic */
var ev = function (t, x, y) { return { touches: [{ clientX: x, clientY: y }], clientX: x, clientY: y, button: 0, preventDefault: function () {}, target: root }; };
ctx.SysHealth.close(); ctx.SysHealth.open(); root = doc.body.childNodes[doc.body.childNodes.length - 1]; var rl = root.l || {};
ck(typeof rl.mousedown === 'function' && typeof rl.touchstart === 'function', 'both mouse and touch handlers registered');
if (rl.mousedown) {
    T.key('select'); /* list -> detail */
    rl.mousedown(ev('m', 100, 300)); listeners.mousemove(ev('m', 100, 200)); listeners.mousemove(ev('m', 100, 80)); listeners.mouseup(ev('m', 100, 80));
    ck(T.st().dpx > 100, 'mouse drag scrolls rows (dpx ' + T.st().dpx + ')');
}

/* hardening: one card throwing -> plain-text fallback, others fine; SVG balanced */
(function () {
    ctx.SysHealth.close(); ctx.SysHealth.open();
    var rt = doc.body.childNodes[doc.body.childNodes.length - 1], c = rt.getElementsByClassName('sh-card'), k;
    T.fail('btle_svc'); SVCS[3].state = 'warn2'; timers[0]();
    ck(c[3].innerHTML.indexOf('render error: injected') >= 0 && /BLE/.test(c[3].innerHTML), 'throwing card shows fallback text');
    ck(/sh-num/.test(c[0].innerHTML) && /sh-num/.test(c[1].innerHTML), 'other cards still render');
    ck(ctx.SysHealth._errs.length >= 1 && ctx.SysHealth._errs.length <= 10, '_errs recorded');
    T.fail(null); timers[0]();
    ck(/sh-num/.test(c[3].innerHTML) || c[3].innerHTML.indexOf('render error') < 0, 'card recovers');
    var bad = 0, all = '', tag = /<(\/?)([a-zA-Z0-9]+)([^>]*?)(\/?)>/g, m, st, h;
    for (k = 0; k < c.length; k++) { all += c[k].innerHTML; }
    ck(/<svg/.test(all), 'cards contain svg');
    (all.match(/<svg[\s\S]*?<\/svg>/g) || []).forEach(function (x) {
        st = []; tag.lastIndex = 0; h = 0;
        if (/\/>/.test(x)) { h = 1; }
        while ((m = tag.exec(x))) { if (m[1]) { if (st.pop() !== m[2]) { h = 1; } } else if (!m[4]) { st.push(m[2]); } }
        if (st.length || h) { bad++; }
    });
    ck(/<span class="sh-sign"[^>]*img\/sign_\d+\.png/.test(all), 'sign uses png span');
    ck(!/<text[\s>]/.test(all), 'no svg <text> in cards');
    ck(bad === 0, 'svg balanced, explicit closing tags (bad ' + bad + ')');
    ck(!/<text[^>]*><\/text>/.test('') && !/\.sh-card\{[^}]*overflow/.test(CSS), 'css: .sh-card has no overflow');
}());

/* auto-close on MMUI context change (fake window.framework) */
(function () {
    function mk(fw) {
        var tm = [], cl = [], d = { createElement: doc.createElement, createTextNode: doc.createTextNode, getElementById: function () { return null; }, body: new Node('body'), head: new Node('head'), documentElement: new Node('html') };
        var c = { document: d, XMLHttpRequest: X, setTimeout: setTimeout, clearTimeout: clearTimeout, setInterval: function (f, ms) { tm.push({ f: f, ms: ms }); return tm.length; }, clearInterval: function (id) { cl.push(id); }, console: console, Date: Date, JSON: JSON, Math: Math, Number: Number, String: String, parseInt: parseInt, isNaN: isNaN };
        c.window = c; c.addEventListener = function () {}; c.removeEventListener = function () {}; if (fw) { c.framework = fw; }
        vm.createContext(c); vm.runInContext(SRC, c); c.SysHealth.open();
        return { c: c, d: d, tm: tm, cl: cl, open: function () { return d.body.childNodes.length === 1; } };
    }
    function fwk(o) { return { getCurrentApp: function () { return o.app; }, getCurrCtxtId: function () { return o.id; }, getCurrCtxtSeqNo: function () { return o.seq; } }; }
    var o = { app: 'system', id: 'Apps', seq: 5 }, h = mk(fwk(o)), ck2 = h.tm[h.tm.length - 1];
    ck(ck2.ms >= 200 && ck2.ms <= 300, 'ctx timer ~280ms');
    ck2.f(); ck(h.open(), 'unchanged context stays open');
    o.id = 'Home'; ck2.f(); ck(!h.open(), 'context id change closes'); ck(h.cl.indexOf(h.tm.length) >= 0, 'ctx timer cleared on close');
    o = { app: 'system', id: 'Apps', seq: 5 }; h = mk(fwk(o)); ck2 = h.tm[h.tm.length - 1];
    o.seq = 6; ck2.f(); ck(!h.open(), 'seqNo change closes');
    o = { app: 'system', id: 'Apps', seq: 5 }; h = mk(fwk(o)); ck2 = h.tm[h.tm.length - 1];
    o.app = 'backupparking'; ck2.f(); ck(!h.open(), 'app change closes');
    h = mk(null); ck(h.tm.length === 1 && h.open(), 'no framework: only poll timer, stays open');
})();
console.log(fails ? fails + ' FAILED' : 'syshealth_ui_test: all ok');
process.exit(fails ? 1 : 0);
