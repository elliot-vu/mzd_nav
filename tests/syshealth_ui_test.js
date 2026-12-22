'use strict';
/* System Health GUI: model/render/scroll test in a vm sandbox with a tiny fake DOM (innerHTML is parsed into nodes).
 * Real /services-shaped JSON; checks cards have content, poll updates only changed nodes, detail scroll (drag via touch AND mouse,
 * keys/rotary), focus does not alter card geometry classes, ES5-only source. usage: node tests/syshealth_ui_test.js */
var fs = require('fs'), vm = require('vm'), path = require('path');
var SRC = fs.readFileSync(path.join(__dirname, '..', 'src/apps/syshealth/syshealth.js'), 'utf8');
var CSS = fs.readFileSync(path.join(__dirname, '..', 'src/apps/syshealth/syshealth.css'), 'utf8');
var fails = 0;
function ck(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }
ck(!/\b(let|const)\b|=>/.test(SRC), 'ES5 only (no let/const/arrow)');
ck(!/linear-gradient|box-shadow|animation|transition|[^-]transform|rgba/.test(CSS.replace(/\/\*[\s\S]*?\*\//g, '')), 'CSS flat: no gradient/shadow/animation/transition/transform/rgba');
ck(!/radius|svg/.test(CSS.replace(/\/\*[\s\S]*?\*\//g, '')), 'CSS: no border-radius, no svg rules');
ck(!/<svg|createElementNS|\bsvg\b/i.test(SRC.replace(/\/\*[\s\S]*?\*\//g, '')), 'JS: no SVG');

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
    { name: 'usercfg', label: 'usercfg', running: true, pid: 1, uptime_s: 100, rss_kb: 300, instances: 1, state: 'ok', color: 'green', restarts: 0, since_restart_s: -1, restart_hold: false, crash: 0, note: '', restartable: true, probe: 'ok', lib_loaded: 0, mode: { source: 'hkt', fallback: 1, autostreet: 0 }, last: '' },
    { name: 'navigation_hud_svc', label: 'Navigation HUD', running: true, uptime_s: 90, rss_kb: 900, instances: 1, state: 'ok', color: 'green', restarts: 0, restartable: true, probe: 'ok', mode: { nav_owner: 'none', limit_owner: 'none', lanes_owner: 'none', active: '', turn_event: 0, lanes: '0000', limit: 0, snapshot_ok: 1 } },
    { name: 'drive_assist_svc', label: 'Drive assist', running: true, uptime_s: 90, rss_kb: 900, instances: 1, state: 'ok', color: 'green', restarts: 0, restartable: true, probe: 'ok', mode: { source: 'hkt', fallback: 1, fix_age_s: 2, limit: 50, match_val: 50, way: 7, lane_count: 0, speed_idx: 1 } },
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

(function () {
    var m0 = T.model({ name: 'btle_shim', running: true, lib_loaded: 1, crash: 0, mode: { shim_starting: 1 }, color: 'green' }, false);
    var m1 = T.model({ name: 'btle_shim', running: true, lib_loaded: 1, crash: 0, mode: { shim_starting: 0 }, color: 'green' }, false);
    var m2 = T.model({ name: 'btle_shim', running: true, lib_loaded: 1, crash: 1, mode: { shim_starting: 0 }, color: 'yellow' }, false);
    ck(m0.num === '0' && m0.sub === 'Starting (health check)', 'shim card: starting shows 0 crashes + Starting text');
    ck(m1.sub === 'Preload in bds' && m2.num === '1' && m2.unit === 'crash', 'shim card: normal / real crash');
})();
ctx.SysHealth.open();
var root = doc.body.childNodes[0], body = root.childNodes[1];
var cards = body.getElementsByClassName('sh-card');
ck(cards.length === 4 && body.getElementsByClassName('sh-track').length === 0, 'fixed PAGE slots, no track (' + cards.length + ')');
ck(/Nav HUD|Nav/.test(cards[1].innerHTML) && /sh-num/.test(cards[0].innerHTML) && /sh-stat/.test(cards[3].innerHTML), 'cards have content');
var w0 = cards[0].writes;
timers[0]();   /* poll */
ck(cards[0].writes === w0, 'poll with identical data touches no slot node');
SVCS[2].mode.limit = 60; timers[0]();
ck(/>60</.test(cards[2].innerHTML) && cards[0].writes === w0, 'poll updates only the changed slot');
var left1 = cards[1].attrs.style || '';
T.key('rotateRight');
ck(cards[1].className.indexOf('focus') > 0 && cards[0].className.indexOf('focus') < 0, 'focus moves by class');
ck(cards[1].attrs.style === left1 && !cards[1].style.transform, 'focus does not change position/transform');
/* scroll to last page: every visible slot shows the right service, slots never move */
(function () {
    var lefts = [], k, n = SVCS.length, st, i, sl;
    for (k = 0; k < 4; k++) { lefts.push(cards[k].attrs.style); }
    for (k = 0; k < n && T.st().focus !== n - 1; k++) { T.key('rotateRight'); }
    st = T.st(); ck(st.focus === n - 1 && st.off === n - 4, 'scrolled to last page (focus ' + st.focus + ', off ' + st.off + ')');
    for (k = 0; k < 4; k++) {
        i = st.off + k; sl = cards[k];
        ck(sl.attrs.style === lefts[k] && /^left:\d+px$/.test(sl.attrs.style) && parseInt(sl.attrs.style.slice(5), 10) + 185 <= 778, 'slot ' + k + ' stays inside view');
        ck(sl.getAttribute('data-i') === String(i), 'slot ' + k + ' maps to service ' + i);
        ck(sl.innerHTML.indexOf(SVCS[i].label ? SVCS[i].label.slice(0, 3) : SVCS[i].name.slice(0, 3)) >= 0 || /sh-ct/.test(sl.innerHTML), 'slot ' + k + ' has service content');
        ck(sl.className.indexOf('hide') < 0, 'slot ' + k + ' visible');
    }
    ck(cards[3].className.indexOf('focus') > 0 && cards[3].getElementsByClassName('sh-ct').length === 1, 'last slot focused, one header only');
    for (k = 0; k < n && T.st().focus !== 0; k++) { T.key('rotateLeft'); }
    ck(T.st().off === 0 && cards[0].getAttribute('data-i') === '0', 'scroll back to first page rewrites slots');
}());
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
    var all = '';
    for (k = 0; k < c.length; k++) { all += c[k].innerHTML; }
    ck(/<span class="sh-i[^"]*" style="width:\d+px;height:\d+px;background:url\(apps\/syshealth\/img\/sign_ic_[a-z]+_\d+_[a-z]+_[a-z]+\.png\) no-repeat 0 0/.test(all), 'cards contain png icons (one file each)');
    ck(!/<svg|<text[\s>]/.test(all), 'no svg/<text> in cards');
    SVCS[3].mode = { link: 1, limit: 60, icon: 254, ndist: 300 }; timers[0]();
    ck(/>60</.test(c[3].innerHTML) || />60</.test(c[3].innerHTML.replace(/<[^>]*>/g, '><')), 'BLE card shows speed limit from mode.limit');
    (function () {
        function numOf() { var m = /<div class="sh-num">(.*?)<\/div>/.exec(c[3].innerHTML); return m ? m[1] : null; }
        SVCS[3].mode = { link: 1, limit: 60, icon: 254, ndist: -1 }; timers[0]();
        ck(numOf() === '', 'BLE ndist -1: number hidden (' + numOf() + ')');
        SVCS[3].mode = { link: 1, limit: 60, icon: 254, ndist: 4294967295 }; timers[0]();
        ck(numOf() === '', 'BLE ndist 4294967295: number hidden');
        SVCS[3].mode = { link: 1, limit: 60, icon: 254, ndist: 300 }; timers[0]();
        ck(/<b>300<\/b><i>m<\/i>/.test(numOf() || ''), 'BLE ndist 300 -> 300 m');
        SVCS[3].mode = { link: 1, limit: 60, icon: 254, ndist: 1500 }; timers[0]();
        ck(/<b>1\.5<\/b><i>km<\/i>/.test(numOf() || ''), 'BLE ndist 1500 -> 1.5 km');
    })();
    SVCS[3].mode = { link: 1, limit: 60, icon: 32, turn_event: 4, turn_side: 2, turn_angle: 0, ndist: 300 }; timers[0]();
    ck(c[3].innerHTML.indexOf('sign_ar_tR_88_c') >= 0, 'BLE card arrow follows mapped turn_event/side (turn right), not raw icon');
    SVCS[3].mode = { link: 1, limit: 60, icon: 31, turn_event: 4, turn_side: 1, turn_angle: 0, ndist: 300 }; timers[0]();
    ck(c[3].innerHTML.indexOf('sign_ar_tL_88_c') >= 0, 'BLE card arrow turn left');
    (function () {   /* BLE card layout: arrow row and sign row stacked, each inside card inner width (163px), arrow variant = card bg */
        var h = c[3].innerHTML, rows = h.split('class="sh-r"').slice(1), widths = [], ri, mm, re = /style="width:(\d+)px;height:\d+px/g, w;
        ck(rows.length === 2, 'BLE card has 2 stacked rows (arrow / bt+sign): ' + rows.length);
        for (ri = 0; ri < rows.length; ri++) { w = 0; while ((mm = re.exec(rows[ri].split('</div>')[0]))) { w += Number(mm[1]); } widths.push(w); }
        ck(widths[0] > 0 && widths[0] <= 163 && widths[1] > 0 && widths[1] + 10 <= 163, 'BLE rows fit card width: ' + widths.join(','));
        ck(rows[0].indexOf('sign_ar_') >= 0 && rows[0].indexOf('sign_sg_') < 0, 'arrow not on sign row');
        ck(rows[1].indexOf('sign_sg_r_c_56') >= 0, 'sign on its own row, card bg variant');
        ck(!/sign_ar_[A-Za-z0-9]+_\d+\.png/.test(all + h), 'arrow filenames carry bg variant');
        ck(/sign_ar_[A-Za-z0-9]+_88_c\.png/.test(c[0].innerHTML + c[3].innerHTML), 'unfocused card arrow uses bg c');
    })();
    SVCS[3].mode = { link: 1, lane_dirs: '0x03030105' }; timers[0]();
    if (process.env.HS_SERVICES) {   /* whole chain: real health_svc /services JSON (btle /health -> health_svc) -> JS card + detail */
        var real = JSON.parse(fs.readFileSync(process.env.HS_SERVICES, 'utf8')).services.filter(function (s) { return s.name === 'btle_svc'; })[0];
        SVCS[3] = real; timers[0]();
        ck(real && real.mode.limit === 60, 'chain: /services btle mode.limit=60');
        ck(/>60</.test(c[3].innerHTML), 'chain: BLE card shows 60 from real /services');
    }
    function laneIcons(html) { return (html.match(/sign_ln_\d+_off_[0-9a-f]{2}/g) || []).map(function (s) { return s.slice(-2); }).join(' '); }
    ck(laneIcons(c[3].innerHTML) === '03 03 01 05', 'BLE card renders each H50 direction in order');
    SVCS[3].mode = { link: 1, lane_dirs: '0x202020200020202020' }; timers[0]();
    ck(laneIcons(c[3].innerHTML) === '20 20 20 20 00 20 20 20 20', 'BLE card renders nine lanes including an unknown middle slot');
    ck((c[3].innerHTML.match(/width:16px;height:16px;background:url\(apps\/syshealth\/img\/sign_ln_/g) || []).length === 9, 'all nine lanes fit the card');
    SVCS[3].mode = { link: 0, lane_dirs: '0x03030105' }; timers[0]();
    ck(!laneIcons(c[3].innerHTML), 'BLE card hides lane icons when disconnected');
    var navMode = SVCS[1].mode;
    function hudGlyphs() { return (c[1].innerHTML.match(/sign_ln_\d+_(?:on|off)_[0-9a-f]{2}/g) || []).map(function (s) { var p = s.split('_'); return p[4] + ':' + p[3]; }).join(' '); }
    SVCS[1].mode = { lanes_owner: 'vietmap', lanes: '222201', snapshot_ok: 1 };
    SVCS[3].mode = { link: 1, lane_dirs: '0x030105' }; timers[0]();
    ck(hudGlyphs() === '03:off 01:off 05:on', 'HUD card takes Vietmap lane directions from btle_svc');
    SVCS[3].mode = { link: 1, lane_dirs: '0x03030105' }; timers[0]();
    ck(hudGlyphs() === '01:off 01:off 01:on', 'HUD card keeps plain arrows on Vietmap lane count mismatch');
    SVCS[1].mode = navMode;
    SVCS[3].mode = { link: 1, lane_dirs: '0x03030105' }; timers[0]();
    for (k = 0; k < 4 && T.st().focus !== 3; k++) { T.key('rotateRight'); }
    T.key('select');
    function bleLaneRow() {
        return rt.getElementsByClassName('sh-row').filter(function (r) { return /Lane guidance/.test(r.innerHTML); })[0];
    }
    var lane = bleLaneRow();
    ck(lane && laneIcons(lane.innerHTML) === '03 03 01 05', 'BLE detail shows lane guidance without an active turn');
    SVCS[3].mode.lane_dirs = '0x'; timers[0]();
    lane = bleLaneRow();
    ck(lane && /None/.test(lane.innerHTML) && !laneIcons(lane.innerHTML), 'BLE detail clears lane guidance on empty payload');
    (function () {
        var re = /url\(apps\/syshealth\/img\/([A-Za-z0-9_]+\.png)\)/g, m, n = 0, G = ctx.SysHealth._t.laneGlyph, mk, i, OK = ' 00 01 02 04 08 10 20 40 80 03 05 06 07 09 11 21 22 23 ', cur = {}, want = { 5: '05', 3: '03', 0: '00', 1: '01', 0x23: '23', 0x41: '03', 0x81: '05', 0x0A: '02', 0x18: '06', 0x11: '11', 0x09: '09', 0x25: '05', 0x24: '04', 0x28: '22', 0x0B: '03', 0xFF: '07', 0xC0: '06', 0x60: '22' };
        while ((m = re.exec(all))) { n++; ck(fs.existsSync(path.join(__dirname, '..', 'src/apps/syshealth/img', m[1])), 'rendered image exists on disk: ' + m[1]); }
        ck(n > 5, 'rendered cards reference image files (' + n + ')');
        for (i = 0; i < 256; i++) { mk = G(i); ck(OK.indexOf(' ' + mk + ' ') >= 0 && ctx.SysHealth._t.laneGlyph(i) === mk, 'laneGlyph(' + i + ') curated: ' + mk); }
        Object.keys(want).forEach(function (k) { ck(G(Number(k)) === want[k], 'laneGlyph(0x' + Number(k).toString(16) + ') = ' + want[k] + ' got ' + G(Number(k))); });
    }());
    ck(/<span class="sh-i sh-sign"[^>]*sign_sg_[rn]_[cfp]_\d+\.png/.test(all), 'sign uses own opaque png');
    (function () {
        var sg = ctx.SysHealth._t.sign, h, bgs = ['p', 'f'], i;
        ck(typeof sg === 'function', 'sign exposed for tests');
        if (typeof sg !== 'function') { return; }
        h = sg(50, 32);
        ck(/width:32px;height:32px;background:url\(apps\/syshealth\/img\/sign_sg_r_p_32\.png\)/.test(h), 'row sign uses 32px variant on row bg: ' + h.slice(0, 120));
        ck(/sign_sg_n_p_32\.png/.test(sg(0, 32)), 'row sign none uses 32px variant');
        ck(/width:56px;height:56px;background:url\(apps\/syshealth\/img\/sign_sg_r_c_56\.png\)/.test(sg(50)), 'card sign still 56px');
        ['sign_sg_r_p_32', 'sign_sg_r_f_32', 'sign_sg_n_p_32', 'sign_sg_n_f_32'].forEach(function (f) { ck(fs.existsSync(path.join(__dirname, '..', 'src/apps/syshealth/img', f + '.png')), 'row sign file exists: ' + f); });
    }());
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

/* PNG: tat ca anh trong src/apps/syshealth/img phai DAC (khong kenh alpha, khong tRNS) va khop bang SPR trong JS */
(function () {
    var dir = path.join(__dirname, '..', 'src/apps/syshealth/img'), files = fs.readdirSync(dir).filter(function (f) { return /\.png$/.test(f); }), sizes = {};
    function chunks(b) { var o = [], i = 8; while (i + 8 <= b.length) { var n = b.readUInt32BE(i); o.push(b.toString('latin1', i + 4, i + 8)); i += 12 + n; } return o; }
    ck(files.length >= 4, 'sprite PNGs present (' + files.length + ')');
    files.forEach(function (f) {
        var b = fs.readFileSync(path.join(dir, f)), ct = b[25];
        ck(b.toString('latin1', 1, 4) === 'PNG', f + ' is PNG');
        ck(ct !== 4 && ct !== 6, f + ' has no alpha channel (color type ' + ct + ')');
        ck(chunks(b).indexOf('tRNS') < 0, f + ' has no tRNS');
        sizes[f] = [b.readUInt32BE(16), b.readUInt32BE(20)];
    });
    var IMGS = vm.runInNewContext(SRC.match(/\/\*SPR-BEGIN\*\/([\s\S]*?)\/\*SPR-END\*\//)[1] + '; IMGS'), want = {}, nf = 0;
    function fname(sh, key, n) {
        var p = key.split('|');
        return sh === 'icons' ? 'sign_ic_' + n + '_' + p[0] + '_' + p[1] + '_' + p[2] : sh === 'arrows' ? 'sign_ar_' + n + '_' + p[0] + '_' + p[1] : sh === 'lanes' ? 'sign_ln_' + p[0] + '_' + p[1] + '_' + n : 'sign_sg_' + n + '_' + key;
    }
    Object.keys(IMGS).forEach(function (sh) {
        Object.keys(IMGS[sh]).forEach(function (k) {
            IMGS[sh][k].split(' ').forEach(function (n) {
                var f = fname(sh, k, n) + '.png', z = Number(k.split('|')[0]);
                want[f] = 1; nf++;
                ck(!!sizes[f], 'image exists: ' + f);
                if (sizes[f]) { ck(sizes[f][0] === z && sizes[f][1] === z, f + ' is ' + z + 'x' + z); }
            });
        });
    });
    files.forEach(function (f) { ck(want[f] === 1, 'no stray image on disk: ' + f); ck(/^sign_(ic|ar|ln|sg)_/.test(f), f + ' name prefix'); });
    ck(!/sign_spr_|SPR\.|\bSPR\b\s*=/.test(SRC.replace(/\/\*SPR-(BEGIN|END)\*\//g, '')), 'no sprite-sheet references left');
    ck(nf === files.length, 'file count matches table (' + nf + ')');
    /* installer_ui: data-URI PNG cung khong alpha */
    var ui = fs.readFileSync(path.join(__dirname, '..', 'src/installer_ui/www/ui.css'), 'utf8'), re = /base64,([A-Za-z0-9+\/=]+)\)/g, m, n = 0;
    while ((m = re.exec(ui))) { var bb = Buffer.from(m[1], 'base64'); n++; ck(bb[25] !== 4 && bb[25] !== 6 && chunks(bb).indexOf('tRNS') < 0, 'installer_ui icon #' + n + ' opaque'); }
    ck(n >= 9, 'installer_ui icons embedded (' + n + ')');
    ck(!/<svg|border-radius/.test(ui + fs.readFileSync(path.join(__dirname, '..', 'src/installer_ui/www/index.html'), 'utf8') + fs.readFileSync(path.join(__dirname, '..', 'src/installer_ui/www/ui.js'), 'utf8')), 'installer_ui: no svg, no border-radius');
}());

/* ao hoa dong chi tiet + khong cap nhat khi an */
(function () {
    function mk() {
        var tm = [], d = { createElement: doc.createElement, createTextNode: doc.createTextNode, getElementById: function () { return null; }, body: new Node('body'), head: new Node('head'), documentElement: new Node('html'), hidden: false, addEventListener: function (t, f) { (d.l = d.l || {})[t] = f; }, removeEventListener: function () {} };
        var c = { document: d, XMLHttpRequest: X, setTimeout: setTimeout, clearTimeout: clearTimeout, setInterval: function (f, ms) { tm.push({ f: f, ms: ms }); return tm.length; }, clearInterval: function (id) { tm[id - 1] = null; }, console: console };
        c.window = c; c.addEventListener = function (t, f) { (c.l = c.l || {})[t] = f; }; c.removeEventListener = function () {};
        vm.createContext(c); vm.runInContext(SRC, c); c.SysHealth.open();
        return { c: c, d: d, tm: tm };
    }
    function total(n) { var t = n.writes || 0, i; for (i = 0; i < n.childNodes.length; i++) { t += total(n.childNodes[i]); } return t; }
    var h = mk(), T2 = h.c.SysHealth._t, rt = h.d.body.childNodes[0], body = rt.childNodes[1], pool, vis, i, w;
    T2.key('select');
    pool = body.getElementsByClassName('sh-rin')[0].childNodes;
    vis = 0; for (i = 0; i < pool.length; i++) { if (pool[i].className.indexOf('hide') < 0) { vis++; } }
    ck(pool.length === 14 && vis > 0 && vis < pool.length + 1, 'detail: fixed pool of ' + pool.length + ' row nodes, ' + vis + ' visible');
    ck(T2.st().total > 338 && vis < 14, 'detail: total rows exceed viewport yet only visible ones are live (' + vis + ')');
    w = total(rt); T2.key('down'); T2.key('up');
    ck(total(rt) - w <= 4, 'detail: moving selection writes only the touched rows (' + (total(rt) - w) + ')');
    T2.pStart(100, 300); T2.pMove(100, 200); T2.pMove(100, 60); T2.pEnd();
    var firstTxt = ''; for (i = 0; i < pool.length; i++) { if (pool[i].className.indexOf('hide') < 0) { firstTxt += pool[i].innerHTML; } }
    ck(T2.st().dpx > 100 && firstTxt.indexOf('Status') < 0, 'detail: scrolled window recycles nodes (no first section any more)');
    /* an: ngung poll + khong ghi DOM; quay lai: ve day du 1 lan */
    h.d.hidden = true; h.d.l.visibilitychange();
    ck(h.tm.filter(function (t) { return t; }).every(function (t) { return t.ms !== 2000; }), 'hidden: poll timer stopped');
    w = total(rt); var bw = body.writes; reply = { services: SVCS }; T2.key('down'); T2.key('down');
    ck(total(rt) === w && body.writes === bw, 'hidden: no DOM writes while hidden');
    h.d.hidden = false; h.d.l.visibilitychange();
    ck(body.writes > bw, 'visible again: one full refresh');
    ck(h.tm.some(function (t) { return t && t.ms === 2000; }), 'visible again: poll restarted');
}());
/* distance formatting: snapshot dist = value*10 (Mazda unit), so_disp_dist = value*1000 (proto unit) */
(function () {
    var a = T.navDist(3000, 1), b = T.navDist(15, 3), c = T.cpDist(300000, 1), d = T.cpDist(1500, 3), e = T.cpDist(1500000, 2);
    ck(a.num === '300' && a.unit === 'm', 'navDist 3000 m*10 -> 300 m');
    ck(b.num === '1.5' && b.unit === 'km', 'navDist 15 km*10 -> 1.5 km');
    ck(c.num === '300' && c.unit === 'm', 'cpDist 300000 -> 300 m');
    ck(d.num === '15' && d.unit === 'km' || d.num === '1.5', 'cpDist km');
    ck(e.num === '1500' && e.unit === 'km', 'cpDist km10 unit');
    ck(T.navDist(undefined, 1).num === '--', 'navDist undefined -> --');
}());
/* usercfg Speed Limit Alert mode label */
(function () {
    var L = ['\u2014', 'Off', 'Visual', 'Audio & Visual'], i;
    for (i = 0; i < 4; i++) { ck(T.alertLabel({ alert: String(i) }) === L[i], 'alertLabel ' + i); }
    ck(T.alertLabel({}) === '\u2014' && T.alertLabel({ alert: '9' }) === '\u2014', 'alertLabel unknown');
}());
/* Secondary source / Secondary source enabled / secondary limit state */
(function () {
    function rowsOf(daMode, owner) {
        SVCS[1].mode.limit_owner = owner; SVCS[2].mode = daMode;
        ctx.SysHealth.close(); ctx.SysHealth.open();
        var r = T.rowsFor(SVCS[2]).rows, o = {}, i;
        for (i = 0; i < r.length; i++) { if (r[i].l) { o[r[i].l] = typeof r[i].v === 'function' ? '[fn]' : String(r[i].v); } }
        return o;
    }
    var base = { source: 'waze', fallback: 1, fix_age_s: 2, limit: 50, match_val: 50, way: 7, lane_count: 0 };
    function mk(ch) { var k, o = {}; for (k in base) { o[k] = base[k]; } for (k in ch) { o[k] = ch[k]; } return o; }
    var o = rowsOf(mk({}), 'splim');
    ck(o['Secondary limit'] === 'shown', 'secondary limit shown when navhud owner is splim');
    ck(/Yes/.test(o['Secondary source enabled']), 'Secondary source enabled: Yes');
    ck(/Waze/.test(o['Secondary source']), 'Secondary source: Waze');
    ck(o['Matched way'] === '7', 'matched way shown');
    ck(!o['Speed data'] && !o['Speed fallback'], 'old row names gone');
    o = rowsOf(mk({}), 'vietmap');
    ck(o['Secondary limit'] === 'hidden by Vietmap' && o['Matched limit'] === '[fn]' && o['Matched way'] === '7', 'hidden by Vietmap, matched data still live');
    o = rowsOf(mk({ fallback: 0 }), 'vietmap');
    ck(o['Secondary limit'] === 'secondary source disabled' && /No/.test(o['Secondary source enabled']), 'secondary source disabled + Enabled: No');
    o = rowsOf(mk({ limit: 0, match_val: 0, way: 0 }), 'none');
    ck(o['Secondary limit'] === 'no data' && !o['Matched way'], 'no data');
    o = rowsOf(mk({}), 'none');
    ck(o['Secondary limit'] === 'no data', 'matched but nobody owns -> no data');
    var u = T.rowsFor(SVCS[0]).rows, ul = {}, j;
    for (j = 0; j < u.length; j++) { if (u[j].l) { ul[u[j].l] = String(u[j].v); } }
    ck(ul['Secondary source'] && /Yes/.test(ul['Secondary source enabled']) && !ul['Lane guide'] && !ul['Speed data'], 'usercfg rows renamed, no lane/enabled row');
    var cm = T.model(SVCS[0], false);
    ck(/Secondary: Yes/.test(cm.vis) && !/OFF/.test(String(cm.num)), 'usercfg card shows secondary state, no OFF badge');
}());
console.log(fails ? fails + ' FAILED' : 'syshealth_ui_test: all ok');
process.exit(fails ? 1 : 0);
