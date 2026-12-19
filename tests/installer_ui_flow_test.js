// Page <-> helper/shell request flow with a virtual clock and a slow fake shell. Run: node tests/installer_ui_flow_test.js
var fs = require('fs'), vm = require('vm');
var js = fs.readFileSync(__dirname + '/../src/installer_ui/www/ui.js', 'utf8');
var fails = 0;
function ok(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }

function run(opts) {
    var now = 1000000, timers = [], seq = 0, els = {}, shown = [], ctx;
    var shell = { rbp: 0, state: 'home', feature: '', slot: null, busyUntil: 0, got: [], dropped: [], opts: opts };
    function after(ms, fn) { timers.push({ at: now + ms, fn: fn, id: ++seq }); }
    function El(id) {
        var e = { id: id, className: '', innerHTML: '', style: {}, attrs: {}, firstChild: null, lastChild: null,
            getAttribute: function (k) { return k === 'data-t' ? 'tok' : (this.attrs[k] === undefined ? null : this.attrs[k]); },
            setAttribute: function (k, v) { this.attrs[k] = v; }, addEventListener: function (t, h) { this.handlers = this.handlers || {}; this.handlers[t] = h; },
            getElementsByTagName: function () { return []; }, parentNode: null };
        return e;
    }
    function $(id) { return els[id] || (els[id] = El(id)); }
    function DateX() { this.t = now; }
    DateX.prototype.getTime = function () { return this.t; };
    // the shell: processes the one-slot request file; open takes opts.openMs virtual ms (home -> menu)
    function shellStep() {
        if (shell.slot && now >= shell.busyUntil) {
            var a = shell.slot; shell.slot = null;
            if (shell.state === 'home') {
                if (a === 'reboot' && shell.rbp) { shell.got.push(a); shell.state = 'ask'; }
                else if (a.indexOf('open-') === 0) { shell.got.push(a); shell.state = 'menu'; shell.feature = a.substr(5); }
                else { shell.dropped.push(a); }
            } else if (shell.state === 'ask') {
                shell.got.push(a); shell.state = 'home';
            } else if (shell.state === 'done') {
                if (a === 'later') { shell.got.push(a); shell.busyUntil = now + 2500; shell.state = 'cleanup'; }
                else { shell.dropped.push(a); }
            } else if (shell.state === 'home' && false) {
            } else if (shell.state === 'menu') {
                if (a === 'back') { shell.got.push(a); shell.state = 'home'; shell.feature = ''; }
                else if (a === 'install' || a === 'uninstall' || a === 'logs') { shell.got.push(a); shell.state = 'running'; }
                else { shell.dropped.push(a); }
            }
        }
    }
    function tick() { if (shell.state === 'cleanup' && now >= shell.busyUntil) { shell.state = 'home'; shell.rbp = 1; } }
    function status() {
        tick();
        var s = { state: shell.state, feature: shell.feature, features: [{ id: 'nav', title: 'HUD', desc: 'd', status: 's', on: 0, ok: true }],
            pkg: { actions: ['install', 'uninstall', 'logs'] }, installed: 0, pct: 0, step: '', msg: '', steps: [], stepi: 0, log_tail: [] };
        if (shell.state === 'running') { s.action = 'install'; }
        if (shell.state === 'cleanup') { s.state = 'done'; s.action = 'install'; }
        if (shell.state === 'done') { s.action = 'install'; }
        s.reboot_pending = shell.rbp ? 1 : 0;
        if (shell.state === 'ask') { s.msg = 'sure?'; s.ask_h = 'Reboot now?'; s.ask_yes = 'Reboot'; s.ask_no = 'Not now'; }
        if (shell.opts.reboot) { s.pkg.reboot = ['install']; }
        return JSON.stringify(s);
    }
    function XHR() {}
    XHR.prototype.open = function (m, p) { this.m = m; this.p = p.replace(/[?&]t=tok$/, ''); };
    XHR.prototype.setRequestHeader = function () {};
    XHR.prototype.send = function (body) {
        var x = this;
        after(20, function () {
            shellStep();
            x.readyState = 4;
            if (x.m === 'GET' && x.p.indexOf('/input') === 0) {
                var since = parseInt(/since=(\d+)/.exec(x.p + '')[1], 10);
                x.status = 200; x.responseText = JSON.stringify({ seq: shell.iseq, ev: shell.ievs.slice(Math.max(0, since - (shell.iseq - shell.ievs.length))) });
            } else if (x.m === 'POST' && x.p === '/probe') { shell.probes.push(body); x.status = 204; x.responseText = ''; }
            else if (x.m === 'GET') {
                if (shell.opts.dead) { x.status = 0; x.responseText = ''; } else { x.status = 200; x.responseText = status(); }
            } else if (body === 'a=ready') { x.status = 204; x.responseText = ''; }
            else if (shell.slot) { x.status = 409; x.responseText = ''; }
            else {
                x.status = 204; x.responseText = '';
                shell.slot = body.substr(2);
                if (shell.state === 'home' && !shell.opts.dead) { shell.busyUntil = Math.max(shell.busyUntil, now) + 0; }
                if (shell.slot.indexOf('open-') === 0) { shell.busyUntil = now + shell.opts.openMs; }
            }
            x.onreadystatechange();
        });
    };
    var root = $('iu'), winh = {};
    shell.iseq = 0; shell.ievs = []; shell.probes = [];
    ctx = { document: { getElementById: function (id) { return id === 'iu' ? root : $(id); } }, window: { addEventListener: function (t, h) { winh[t] = h; } },
        XMLHttpRequest: XHR, Date: DateX, setTimeout: function (f, ms) { after(ms || 0, f); }, setInterval: function (f, ms) {
            (function r() { after(ms, function () { f(); r(); }); }()); }, console: console };
    vm.runInNewContext(js, ctx);
    function adv(ms) {
        var end = now + ms;
        while (true) {
            var best = null, i;
            for (i = 0; i < timers.length; i++) { if (timers[i].at <= end && (!best || timers[i].at < best.at || (timers[i].at === best.at && timers[i].id < best.id))) { best = timers[i]; } }
            if (!best) { break; }
            timers.splice(timers.indexOf(best), 1); now = Math.max(now, best.at);
            try { best.fn(); } catch (e) { fails++; console.log('EXC ' + e); }
        }
        now = end;
    }
    function screenOn() { var k, r = []; for (k in els) { if (/^s-/.test(k) && / on$/.test(els[k].className)) { r.push(k); } } return r.join(','); }
    return { win: winh, $: $, adv: adv, shell: shell, screen: screenOn, click: function (id, act) {
        var n = $(id); if (act) { n.attrs['data-act'] = act; }
        root.handlers.click({ target: n }); } };
}

var HOME_ROW = ['h-0', 'open'];
// 1) slow shell (3 s home->menu): open then install clicked immediately -> shell gets both, page never returns to home
var r = run({ openMs: 3000 });
r.adv(2500);
ok(r.screen() === 's-home', 'starts on home, got ' + r.screen());
r.click('h-0', 'open'); r.adv(300);
ok(r.screen() === 's-menu', 'optimistic menu, got ' + r.screen());
r.click('c-install', 'install'); r.adv(100);
ok(r.screen() === 's-prog', 'starting screen at once, got ' + r.screen());
var t, bad = '';
for (t = 0; t < 120; t++) { r.adv(500); if (r.screen() !== 's-prog' && r.screen() !== '') { bad = r.screen(); } }
ok(bad === '', 'never left the progress screen (saw ' + bad + ')');
ok(r.shell.got.join() === 'open-nav,install', 'shell got open then install, got ' + r.shell.got.join());
ok(r.shell.dropped.length === 0, 'nothing dropped ' + r.shell.dropped.join());
// 2) shell never leaves home: error screen after PEND_MS, no silent home
r = run({ openMs: 1e12, dead: false });
r.adv(2500); r.click('h-0', 'open'); r.adv(300); r.click('c-install', 'install');
r.adv(60000);
ok(r.screen() === 's-done', 'no-response gives the error screen, got ' + r.screen());
ok(/did not respond/.test(r.$('d-p').innerHTML), 'error text says did not respond: ' + r.$('d-p').innerHTML);

// 3) Done screen of an action that needs a reboot: 2 buttons; Reboot later keeps Done until the shell is home, then home shows the reboot button
r = run({ openMs: 100, reboot: 1 });
r.adv(2500); r.shell.state = 'done'; r.adv(2500);
ok(r.screen() === 's-done', 'done screen, got ' + r.screen());
ok(!/hide/.test(r.$('b-reboot').className), 'Reboot now visible');
ok(r.$('b-exit2').innerHTML === 'Reboot later' && r.$('b-exit2').attrs['data-act'] === 'later', 'Reboot later button');
ok(/after a reboot/.test(r.$('d-cd').innerHTML), 'reboot text');
r.click('b-exit2'); r.adv(1500);
ok(r.screen() === 's-done', 'stays on done during cleanup, got ' + r.screen());
r.adv(5000);
ok(r.screen() === 's-home', 'home after cleanup, got ' + r.screen());
ok(!/hide/.test(r.$('b-reboot-h').className), 'home Reboot now button follows reboot_pending');
ok(/Reboot required/.test(r.$('iu-pilltxt').innerHTML), 'Reboot required pill');
r.click('b-reboot-h', 'reboot'); r.adv(3000);
ok(r.screen() === 's-ask' && r.$('ask-h').innerHTML === 'Reboot now?' && r.$('b-yes').innerHTML === 'Reboot', 'confirm screen, got ' + r.screen());
ok(r.shell.got.join() === 'later,reboot', 'shell got later,reboot: ' + r.shell.got.join());
// 4) no pending -> home has no reboot button
r = run({ openMs: 100 }); r.adv(2500);
ok(/hide/.test(r.$('b-reboot-h').className), 'no reboot button without pending');
// 5) commander (evdev) events: applied once by seq, move focus / select / back; DOM keys are logged to the probe
r = run({ openMs: 100 }); r.adv(2500);
function ev(list) { var i; for (i = 0; i < list.length; i++) { r.shell.ievs.push(list[i]); r.shell.iseq++; } }
function foc() { var k, f = ''; for (k in r.els) { } return f; }
r.adv(600);                                   // first poll resyncs
ev(['select']); r.adv(700);
ok(r.shell.got.join() === 'open-nav' || r.shell.got.length === 1, 'evdev select opened the only package (got ' + r.shell.got.join() + ')');
r.adv(2000);
ok(r.screen() === 's-menu', 'menu after evdev select, got ' + r.screen());
ev(['back']); r.adv(1500);
ok(r.screen() === 's-home', 'evdev back returns home, got ' + r.screen());
var n0 = r.shell.got.length; r.adv(2000);
ok(r.shell.got.length === n0, 'events are not applied twice');
r.win.keydown({ keyCode: 77, preventDefault: function () {}, stopPropagation: function () {} }); r.adv(300);
ok(r.shell.probes.join() === 'k=77', 'DOM keyCode posted to /probe: ' + r.shell.probes.join());
console.log(fails ? 'installer_ui_flow_test: ' + fails + ' FAIL' : 'installer_ui_flow_test: all ok');
process.exit(fails ? 1 : 0);
