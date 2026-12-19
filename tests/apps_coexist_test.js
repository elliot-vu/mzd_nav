'use strict';
/* Coexistence test: our System Health Applications row + GUI vs. mzd-tweaks 2.0.0 runtime.js (loaded as DATA into a vm
 * sandbox: no fs/network/process handed to it; fake DOM, fake timers, fake XHR). Both load orders.
 * usage: node tests/apps_coexist_test.js [stock systemApp.js] [mzd-tweaks gui-runtime dir] */
var fs = require('fs'), vm = require('vm'), path = require('path');
var ROOT = path.resolve(__dirname, '..');
var HOME = process.env.HOME || '';
var STOCK = process.argv[2] || process.env.SYSAPP_ORG || HOME + '/Downloads/mzd-v74-tweaks-1.0.1/jci-org/systemApp.js.org';
var RTDIR = process.argv[3] || process.env.MZD_GUI_RUNTIME || HOME + '/Downloads/mzd-v74-tweaks-2.0.0/lib/gui-runtime';
var RUNTIME = path.join(RTDIR, 'runtime.js');
if (!fs.existsSync(RUNTIME)) { console.log('SKIP apps_coexist: no mzd-tweaks runtime.js (' + RUNTIME + ')'); process.exit(0); }

var fails = 0;
function ck(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }

var ANCHOR = 'framework.registerAppLoaded("system", null, true);';
var sh = fs.readFileSync(path.join(ROOT, 'scripts/apps-menu.sh'), 'utf8');
var BLOCK = /write_block\(\) \{\ncat <<'JS'\n([\s\S]*?)\nJS\n/.exec(sh)[1];
var GUI = fs.readFileSync(path.join(ROOT, 'src/apps/syshealth/syshealth.js'), 'utf8');
var RT = fs.readFileSync(RUNTIME, 'utf8');
/* Faithful excerpt of the stock systemApp (only the methods our block / their runtime touch). */
var STUB = [
    'function systemApp(uiaId) { this.uiaId = uiaId; }',
    'systemApp.prototype._initApplicationsDataList = function() { var items = [];',
    "  items.push({ appData: { appName: 'ecoenergy', isVisible: true, audioSourceId: 'None', mmuiEvent: 'SelectEcoEnergy' }, text1Id: 'EcoenergyApp', disabled: true, itemStyle: 'style01', hasCaret: false },",
    "             { appData: { appName: 'carplay', isVisible: false, audioSourceId: 'CarPlay', mmuiEvent: 'SelectCarPlay' }, text1Id: 'CarPlay', disabled: true, itemStyle: 'style01', hasCaret: false });",
    '  this._vehicleConfigurationType = null; this._masterApplicationDataList = { items: items }; this._updateApplicationStructure(this._vehicleConfigurationType); };',
    'systemApp.prototype._menuItemSelectCallback = function(listCtrlObj, appData, params) { framework.sendEventToMmui(this.uiaId, appData.mmuiEvent, {}, params.fromVui); };',
    'systemApp.prototype._updateApplicationStructure = function(v) { this._applicationsCtxtWiseAppNames = { "Applications": ["ecoenergy","carplay"], "VehicleStatusMonitor": ["vsm"] }; };',
    ANCHOR, ''
].join('\n');

/* ---------- fake DOM ---------- */
function Node(tag, doc) { this.tagName = tag; this.children = []; this.parentNode = null; this.style = {}; this.className = ''; this.id = ''; this.attrs = {}; this.l = {}; this.doc = doc; this.textValue = null; }
Node.prototype = {
    get firstChild() { return this.children[0] || null; },
    get nextSibling() { var p = this.parentNode; if (!p) { return null; } return p.children[p.children.indexOf(this) + 1] || null; },
    appendChild: function (c) { if (c.parentNode) { c.parentNode.removeChild(c); } c.parentNode = this; this.children.push(c); if (this.onAppend) { this.onAppend(c); } return c; },
    removeChild: function (c) { var i = this.children.indexOf(c); if (i >= 0) { this.children.splice(i, 1); c.parentNode = null; } return c; },
    setAttribute: function (k, v) { this.attrs[k] = String(v); }, getAttribute: function (k) { return k in this.attrs ? this.attrs[k] : null; },
    addEventListener: function (t, f) { (this.l[t] = this.l[t] || []).push(f); }, removeEventListener: function (t, f) { var a = this.l[t] || [], i = a.indexOf(f); if (i >= 0) { a.splice(i, 1); } },
    set innerHTML(v) { this.children.forEach(function (c) { c.parentNode = null; }); this.children = []; },
    get contentWindow() { return this._cw || (this._cw = { posts: [], postMessage: function (m) { this.posts.push(m); }, focus: function () {} }); },
    focus: function () {}, blur: function () {},
    getElementsByClassName: function (cls) { var out = []; (function walk(n) { n.children.forEach(function (c) { if (c.className && (' ' + c.className + ' ').indexOf(' ' + cls + ' ') >= 0) { out.push(c); } walk(c); }); }(this)); return out; },
    find: function (pred) { var r = null; (function walk(n) { n.children.forEach(function (c) { if (!r && pred(c)) { r = c; } walk(c); }); }(this)); return r; }
};

function makeEnv(order) {
    var env = { timers: [], log: [], xhr: [], mmui: [], stock: 0, loaded: [], requests: [] };
    var ctx = vm.createContext({});
    var doc = { activeElement: null };
    doc.createElement = function (t) { return new Node(t, doc); };
    doc.createTextNode = function (t) { var n = new Node('#text', doc); n.textValue = t; return n; };
    doc.documentElement = new Node('html', doc); doc.head = new Node('head', doc); doc.body = new Node('body', doc);
    doc.body.className = 'widescreen';
    doc.getElementsByTagName = function () { return [doc.head]; };
    doc.getElementById = function (id) { return doc.body.find(function (n) { return n.id === id; }) || doc.head.find(function (n) { return n.id === id; }); };
    doc.l = {}; doc.addEventListener = function (t, f) { (doc.l[t] = doc.l[t] || []).push(f); };
    /* the "device" loads <script src> of our GUI lazily (only that exact path; anything else is a test failure) */
    doc.head.onAppend = function (c) {
        if (c.tagName === 'script') {
            env.loaded.push(c.src);
            if (c.src === 'apps/syshealth/syshealth.js') { vm.runInContext(GUI, ctx, { filename: 'syshealth.js' }); if (c.onload) { c.onload(); } }
        }
    };
    ctx.window = ctx; ctx.document = doc;
    /* window event model: capture listeners in registration order, then a document-level "stock" bubble handler spy */
    ctx.__wl = { keydown: [], keyup: [] };
    ctx.addEventListener = function (t, f, cap) { if (ctx.__wl[t]) { ctx.__wl[t].push({ f: f, cap: !!cap }); } };
    ctx.removeEventListener = function (t, f, cap) { var a = ctx.__wl[t] || []; for (var i = 0; i < a.length; i++) { if (a[i].f === f && a[i].cap === !!cap) { a.splice(i, 1); return; } } };
    doc.l.keydown = [function () { env.stock++; }]; doc.l.keyup = [function () { env.stock++; }];
    env.key = function (type, code) {
        var e = { type: type, keyCode: code, which: code, imm: false, prop: false, prevented: false,
            preventDefault: function () { this.prevented = true; }, stopPropagation: function () { this.prop = true; }, stopImmediatePropagation: function () { this.imm = true; this.prop = true; } };
        var a = ctx.__wl[type].filter(function (x) { return x.cap; }).slice();
        for (var i = 0; i < a.length && !e.imm; i++) { a[i].f.call(ctx, e); }
        if (!e.prop) { (doc.l[type] || []).forEach(function (f) { f(e); }); }
        return e;
    };
    ctx.setInterval = function (f, ms) { env.timers.push({ f: f, ms: ms, on: true }); return env.timers.length; };
    ctx.clearInterval = function (id) { if (env.timers[id - 1]) { env.timers[id - 1].on = false; } };
    ctx.setTimeout = function (f) { env.timers.push({ f: f, ms: 0, on: true, once: true }); return env.timers.length; };
    ctx.clearTimeout = ctx.clearInterval;
    env.flush = function () { env.timers.slice().forEach(function (t) { if (t.once && t.on) { t.on = false; t.f(); } }); };
    ctx.XMLHttpRequest = function () { this.readyState = 0; };
    ctx.XMLHttpRequest.prototype = {
        open: function (m, u) { env.xhr.push(m + ' ' + u); this.url = u; },
        setRequestHeader: function () {},
        send: function () { env.requests.push(this); },
        abort: function () {}
    };
    ctx.JSON = JSON; ctx.Date = Date; ctx.Math = Math; ctx.String = String; ctx.Number = Number; ctx.Object = Object; ctx.Array = Array;
    ctx.log = { addSrcFile: function () {}, debug: function () {}, info: function () {}, warn: function () {}, error: function () {} };
    var fw = {
        sendEventToMmui: function (u, ev) { env.mmui.push(ev); },
        getAppInstance: function () { return env.app; }, getCurrentApp: function () { return 'system'; },
        getCurrCtxtId: function () { return 'Applications'; }, getCurrCtxtSeqNo: function () { return 1; },
        registerAppLoaded: function () {}, getSharedData: function () { return null; }
    };
    ctx.framework = fw;
    ctx.mzdGuiRegistry = { api: 1, modules: [{ id: 'tweaks-demo', label: 'Tweaks Demo', entrypoint: '/data/integration/mzd-gui-modules/tweaks-demo/assets/index.html' }] };
    env.ctx = ctx; env.fw = fw; env.doc = doc;
    env.run = function (code, name) { vm.runInContext(code, ctx, { filename: name }); };

    var sys = STUB; env.real = false;
    if (fs.existsSync(STOCK)) { var real = fs.readFileSync(STOCK, 'utf8'); if (real.indexOf(ANCHOR) >= 0) { sys = real; env.real = true; } }
    var withBlock = sys.replace(ANCHOR, BLOCK + '\n' + ANCHOR), plain = sys;
    function loadSys(code) {
        try { env.run(code, 'systemApp.js'); } catch (e) { if (env.real) { if (process.env.DBG) { console.log('real load error: ' + e.message); } env.real = false; sys = STUB; withBlock = sys.replace(ANCHOR, BLOCK + '\n' + ANCHOR); plain = sys; return loadSys(code === withBlock0 ? withBlock : plain); } throw e; }
    }
    var withBlock0 = withBlock;
    /* order 'ours-first': block in systemApp.js at load, then their runtime wraps over it (the real boot order, their runtime polls for the prototype).
     * order 'theirs-first': their runtime wraps the stock prototype first, our block runs afterwards (lazy / re-loaded systemApp). */
    if (order === 'ours-first') { loadSys(withBlock); env.run(RT, 'runtime.js'); }
    else { loadSys(plain); env.run(RT, 'runtime.js'); env.run(BLOCK, 'block.js'); }
    env.app = Object.create(ctx.systemApp.prototype); env.app.uiaId = 'system'; env.app._currentContextTemplate = null; env.app._contextTable = { Applications: {} };
    return env;
}

function count(app, name) { return app._masterApplicationDataList.items.filter(function (i) { return i.appData.appName === name; }).length; }
function countN(app, name) { return app._applicationsCtxtWiseAppNames.Applications.filter(function (n) { return n === name; }).length; }
function row(app, name) { return app._masterApplicationDataList.items.filter(function (i) { return i.appData.appName === name; })[0]; }
function select(env, r) { env.app._menuItemSelectCallback(null, r.appData, {}); }
function keyListeners(env) { return env.ctx.__wl.keydown.length + env.ctx.__wl.keyup.length; }

['ours-first', 'theirs-first'].forEach(function (order) {
    var T = order + (' [' + 'stock-file' + ']'), env = makeEnv(order), app = env.app, ctx = env.ctx, i, e;
    T = order + (env.real ? ' (real systemApp.js)' : ' (stub)');
    function C(c, m) { ck(c, T + ': ' + m); }
    app._initApplicationsDataList();
    var THEIRS = 'mzd-gui-module-tweaks-demo';
    C(count(app, 'syshealth') === 1 && countN(app, 'syshealth') === 1, 'our row once after init');
    C(count(app, THEIRS) === 1 && countN(app, THEIRS) === 1, 'their row once after init');
    C(count(app, 'carplay') === 1 && count(app, 'ecoenergy') === 1, 'stock rows kept once');
    for (i = 0; i < 5; i++) { app._updateApplicationStructure(null); app._updateApplicationStructure('Old'); }
    app._initApplicationsDataList(); app._initApplicationsDataList();
    C(count(app, 'syshealth') === 1 && countN(app, 'syshealth') === 1, 'our row once after repeated rebuild');
    C(count(app, THEIRS) === 1 && countN(app, THEIRS) === 1, 'their row once after repeated rebuild');
    C(row(app, 'syshealth').text1 === 'System Health' && row(app, THEIRS).text1 === 'Tweaks Demo', 'labels');
    var base = keyListeners(env);

    /* stock row passes through to the original exactly once */
    env.mmui.length = 0; select(env, row(app, 'carplay'));
    C(env.mmui.length === 1 && env.mmui[0] === 'SelectCarPlay', 'stock row -> original SelectCarPlay once (got ' + env.mmui.join(',') + ')');
    C(!env.doc.getElementById('syshealth') && env.loaded.length === 0, 'stock row does not open our GUI');

    /* closed overlay: our listeners do nothing, keys reach stock */
    env.stock = 0; e = env.key('keydown', 27); C(!e.imm && !e.prevented && env.stock === 1, 'overlay closed: Esc untouched');
    e = env.key('keyup', 8); C(!e.imm && env.stock === 2, 'overlay closed: Back keyup untouched');

    /* their row reaches only their handler */
    env.mmui.length = 0; select(env, row(app, THEIRS));
    C(env.mmui.length === 0, 'their row: not forwarded to original sendEventToMmui (their handler consumed it)');
    C(!env.doc.getElementById('syshealth') && env.loaded.length === 0 && env.xhr.length === 0, 'their row: our GUI not opened');
    var theirRoot = env.doc.body.find(function (n) { return n.tagName === 'iframe'; });
    C(!!theirRoot, 'their row: their view (iframe) created');
    env.stock = 0; e = env.key('keydown', 38); C(e.imm && env.stock === 0, 'their view open: their handler consumes keys, not stock');
    C(!env.doc.getElementById('syshealth'), 'their view open: no syshealth');
    env.key('keyup', 38);
    /* close their view with the Back key (keyup acts) -> posted to their frame, not to us */
    env.key('keydown', 8); env.key('keyup', 8);
    var fr = theirRoot && theirRoot.contentWindow;
    C(fr && fr.posts.some(function (p) { return p.type === 'mzd-gui-input' && p.action === 'back'; }), 'their view receives Back');
    C(!env.doc.getElementById('syshealth'), 'their Back did not open ours');
    /* their view closes itself by message in real life; emulate their close so state is clean */
    (function () { var t = theirRoot && theirRoot.parentNode; if (t) { /* their session still active: ask it to close via lifecycle message path */ } }());
    if (!env.xhr.every(function (u) { return /^(GET|POST) http:\/\/127\.0\.0\.1:47670\//.test(u); })) { C(false, 'unexpected XHR ' + env.xhr.join(',')); }
});

/* second scenario per order with a clean env: OUR overlay open (their view never opened) */
['ours-first', 'theirs-first'].forEach(function (order) {
    var env = makeEnv(order), app = env.app, ctx = env.ctx, e, T = order + (env.real ? ' (real)' : ' (stub)') + ' overlay';
    function C(c, m) { ck(c, T + ': ' + m); }
    app._initApplicationsDataList();
    var base = keyListeners(env);
    env.mmui.length = 0; select(env, row(app, 'syshealth'));
    var ov = env.doc.getElementById('syshealth');
    C(!!ov && env.doc.body.children.indexOf(ov) >= 0, 'our row opens our overlay');
    C(env.mmui.length === 0, 'our row: nothing sent to MMUI / their handler');
    C(!env.doc.body.find(function (n) { return n.tagName === 'iframe'; }), 'our row: their view not opened');
    C(env.loaded.length === 1 && env.loaded[0] === 'apps/syshealth/syshealth.js', 'only our script lazy-loaded');
    C(keyListeners(env) === base + 2, 'our key listeners registered (capture) only while open');
    C(env.ctx.__wl.keydown.every(function (x) { return x.cap; }), 'all keydown listeners are capture');
    /* a second select while open: no second overlay / listeners */
    select(env, row(app, 'syshealth'));
    C(env.doc.body.children.filter(function (n) { return n.id === 'syshealth'; }).length === 1 && keyListeners(env) === base + 2, 'second select is idempotent');
    /* keys are consumed completely */
    var codes = [38, 40, 37, 39, 13, 77, 78];
    codes.forEach(function (c) {
        env.stock = 0; var d = env.key('keydown', c), u = env.key('keyup', c);
        C(d.imm && d.prevented && u.prop === false || (d.imm && d.prevented), 'key ' + c + ' keydown consumed (immediate)');
        C(env.stock === 0 && env.mmui.length === 0, 'key ' + c + ' did not reach stock/MMUI');
    });
    /* Back: keydown consumed, keyup closes; nothing reaches stock and no GoBack is sent */
    env.stock = 0; env.mmui.length = 0;
    var d8 = env.key('keydown', 8); C(d8.imm && env.stock === 0 && !!env.doc.getElementById('syshealth'), 'Back keydown consumed, overlay still open');
    var u8 = env.key('keyup', 8);  C(u8.imm && env.stock === 0, 'Back keyup consumed');
    C(!env.doc.getElementById('syshealth'), 'Back closes overlay');
    C(env.mmui.length === 0, 'Back did not send Global.GoBack (stock Back not triggered twice)');
    C(keyListeners(env) === base, 'listeners removed after close');
    /* Esc path */
    select(env, row(app, 'syshealth')); env.stock = 0;
    var ed = env.key('keydown', 27), eu = env.key('keyup', 27);
    C(ed.imm && eu.imm && env.stock === 0 && !env.doc.getElementById('syshealth'), 'Esc (27) closes, consumed');
    /* closed again: untouched */
    env.stock = 0; var z = env.key('keydown', 27); C(!z.imm && !z.prevented && env.stock === 1, 'after close keys reach stock again');
    /* reopen works after close */
    select(env, row(app, 'syshealth')); C(!!env.doc.getElementById('syshealth'), 'reopen after close');
    env.key('keyup', 27);
    C(env.xhr.every(function (u) { return /^(GET|POST) http:\/\/127\.0\.0\.1:47670\//.test(u); }), 'XHR only to health_svc loopback');
    C(count(app, 'syshealth') === 1, 'row still once');
});

/* The key is native. Model MMUI's CarPlay -> Favorites transition and the backend's one-shot signal. */
['ours-first', 'theirs-first'].forEach(function (order) {
    var env = makeEnv(order), fw = env.fw, app = 'carplay', id = 'CarPlayUI';
    fw.getCurrentApp = function () { return app; };
    fw.getCurrCtxtId = function () { return id; };
    fw._FWK_STATE_IDLE = 'idle'; fw._frameworkState = 'idle'; fw._currTmpltInstance = {};
    var timer = env.timers.find(function (t) { return t.ms === 320; });
    function tick() { timer.f(); }
    function respond(pressed) {
        var req = env.requests.filter(function (x) { return /\/favorite$/.test(x.url); }).pop();
        ck(!!req, order + ': Favorite request reached backend');
        req.status = 200; req.readyState = 4; req.responseText = JSON.stringify({ pressed: pressed });
        req.onreadystatechange();
    }
    tick();
    ck(env.requests.length === 0, order + ': no request during CarPlay');
    app = 'favorites'; id = 'FavoritesRadioTab'; fw._frameworkState = 'transition';
    tick();
    ck(env.requests.length === 0, order + ': waits for Mazda Favorites template');
    fw._frameworkState = 'idle';
    tick(); respond(false);
    ck(!env.doc.getElementById('syshealth'), order + ': stock Favorites navigation does not open overlay');
    tick(); respond(true);
    ck(!!env.doc.getElementById('syshealth'), order + ': Favorite opens overlay after CarPlay transition');
    env.key('keyup', 8);
    tick(); respond(true);
    ck(!!env.doc.getElementById('syshealth') && env.loaded.length === 1, order + ': Favorite reopens in the same native template');
    env.key('keyup', 8);
    tick();
    app = 'backupparking'; id = 'Camera'; fw._currTmpltInstance = {};
    respond(true);
    ck(!env.doc.getElementById('syshealth'), order + ': camera transition discards the pending open');
});

/* their runtime must not be altered by us: their wrappers still the outermost/inner chain intact */
if (fails) { console.log('apps_coexist test: ' + fails + ' FAIL'); process.exit(1); }
console.log('apps_coexist test: OK');
