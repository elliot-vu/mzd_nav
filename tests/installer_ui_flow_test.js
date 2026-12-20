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
                else if (a === 'logs-all' && shell.opts.logsAll) { shell.got.push(a); shell.state = 'running'; }
                else if (a.indexOf('open-') === 0 && shell.opts.refuse) { shell.got.push(a); shell.refused = 1; }
                else if (a.indexOf('open-') === 0) { shell.got.push(a); shell.state = 'menu'; shell.feature = a.substr(5); }
                else { shell.dropped.push(a); }
            } else if (shell.state === 'ask') {
                shell.got.push(a); shell.state = (a === 'yes' && !shell.opts.neverReboot) ? 'rebooting' : 'home';
            } else if (shell.state === 'done') {
                // "Reboot later": home is written FIRST (fresh reboot_pending), the slow cleanup/exec follows (later requests wait)
                if (a === 'later') { shell.got.push(a); shell.busyUntil = now + 2500; shell.state = 'home'; shell.rbp = 1; shell.laterAt = now; }
                else if (a === 'reboot' && !shell.opts.neverReboot) { shell.got.push(a); shell.state = 'rebooting'; }
                else { shell.dropped.push(a); }
            } else if (shell.state === 'home' && false) {
            } else if (shell.state === 'menu') {
                if (a === 'back') { shell.got.push(a); shell.state = 'home'; shell.feature = ''; }
                else if (a === 'install' || a === 'uninstall' || a === 'logs') { shell.got.push(a); shell.state = 'running'; }
                else { shell.dropped.push(a); }
            }
        }
    }
    function tick() {}
    function status() {
        tick();
        var s = { state: shell.state, feature: shell.feature, features: [{ id: 'nav', title: 'HUD', desc: 'd', status: shell.opts.status || 's', upd: shell.opts.upd || '', iver: shell.opts.iver || '', on: shell.opts.on ? 1 : 0, ok: !shell.refused, why: shell.refused ? 'bad' : '',
                actions: ['install', 'logs'], reboot: ['install'], version: '9.9', install_desc: 'Install HUD', uninstall_desc: 'Remove HUD', logs_desc: 'Save HUD logs', confirm: 'Really?' }],
            pkg: { actions: ['install', 'logs'], install_desc: 'Install HUD', logs_desc: 'Save HUD logs' }, installed: shell.opts.on ? 1 : 0, version: '9.9', pct: 0, step: '', msg: '', steps: [], stepi: 0, log_tail: [] };
        if (shell.state === 'running') { s.action = 'install'; }
        if (shell.opts.stale && shell.laterAt && now < shell.laterAt + 1500 && shell.state === 'home') { s.state = 'done'; s.action = 'install'; }
        if (shell.state === 'done') { s.action = 'install'; }
        s.reboot_pending = shell.rbp ? 1 : 0;
        s.logs_all = shell.opts.logsAll ? 1 : 0;
        if (shell.state === 'ask') { s.msg = 'sure?'; s.ask_h = 'Reboot now?'; s.ask_yes = 'Reboot'; s.ask_no = 'Not now'; }
        if (shell.opts.reboot) { s.pkg.reboot = ['install']; }
        return JSON.stringify(s);
    }
    function XHR() {}
    XHR.prototype.open = function (m, p) { this.m = m; this.p = p.replace(/[?&]t=tok$/, ''); };
    XHR.prototype.setRequestHeader = function () {};
    XHR.prototype.send = function (body) {
        var x = this, w, until;
        if (x.m === 'GET' && x.p.indexOf('/status') === 0) { shell.nstatus++; }
        if (x.m === 'GET' && x.p.indexOf('/input') === 0) {
            shell.ninput++; shell.open++; if (shell.open > shell.maxOpen) { shell.maxOpen = shell.open; }
            w = /wait=(\d+)/.exec(x.p); until = now + (w ? parseInt(w[1], 10) * 1000 : 0);
            if (shell.opts.inputDown) { after(20, function () { shell.open--; x.readyState = 4; x.status = 0; x.responseText = ''; x.onreadystatechange(); }); return; }
            // long-poll: parked until an action newer than since= exists or wait= seconds passed
            (function park() {
                var since = parseInt(/since=(\d+)/.exec(x.p)[1], 10);
                if (since === shell.iseq && now < until) { after(10, park); return; }
                after(20, function () {
                    shell.open--; x.readyState = 4; x.status = 200;
                    x.responseText = JSON.stringify({ seq: shell.iseq, ev: shell.ievs.slice(Math.max(0, since - (shell.iseq - shell.ievs.length))) });
                    x.onreadystatechange();
                });
            }());
            return;
        }
        after(20, function () {
            shellStep();
            x.readyState = 4;
            if (false) {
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
    shell.iseq = 0; shell.ievs = []; shell.probes = []; shell.nstatus = 0; shell.ninput = 0; shell.open = 0; shell.maxOpen = 0; shell.refused = 0;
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
r.click('b-exit2');
ok(r.screen() === 's-home', 'home drawn synchronously on click, got ' + r.screen());
r.adv(5000);
ok(r.screen() === 's-home', 'home stays, got ' + r.screen());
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
// 6) instant menu: everything is on screen right after the click, long before the (3 s) shell confirms; actions stay held
r = run({ openMs: 3000, on: 1 }); r.adv(2500);
r.click('h-0', 'open');
ok(r.screen() === 's-menu', 'menu shown synchronously on click, got ' + r.screen());
ok(r.shell.state === 'home', 'shell has not opened the package yet');
ok(r.$('iu-name').innerHTML === 'HUD' && r.$('iu-sub').innerHTML === 'd', 'header from the row: ' + r.$('iu-name').innerHTML);
ok(r.$('t-install').innerHTML === 'Update', 'Install/Update label from the row: ' + r.$('t-install').innerHTML);
ok(/Installed/.test(r.$('iu-pilltxt').innerHTML) && /9\.9/.test(r.$('iu-pilltxt').innerHTML), 'pill from the row: ' + r.$('iu-pilltxt').innerHTML);
ok(!/hide/.test(r.$('c-install').className) && /hide/.test(r.$('c-uninstall').className) && !/hide/.test(r.$('c-logs').className), 'cards = the row\'s actions');
ok(r.$('d-logs').innerHTML === 'Save HUD logs' && r.$('cf-p').innerHTML === 'Really?', 'labels from the row');
ok(/focus/.test(r.$('c-install').className), 'first card focused');
r.click('c-logs', 'logs'); r.adv(1500);
ok(r.shell.got.join() === '' && r.shell.slot === 'open-nav', 'action held while the shell is still opening (got ' + r.shell.got.join() + ', slot ' + r.shell.slot + ')');
r.adv(4000);
ok(r.shell.got.join() === 'open-nav,logs' && r.shell.dropped.length === 0, 'released once the shell is in the menu: ' + r.shell.got.join());
// 7) adaptive /status poll: ~1/s idle, ~5/s while a request is in flight
r = run({ openMs: 3000 }); r.adv(3000);
var s0 = r.shell.nstatus; r.adv(5000);
ok(r.shell.nstatus - s0 >= 4 && r.shell.nstatus - s0 <= 6, 'idle: about one /status a second, got ' + (r.shell.nstatus - s0) + ' in 5 s');
r.click('h-0', 'open'); s0 = r.shell.nstatus; r.adv(2000);
ok(r.shell.nstatus - s0 >= 7, 'pending: fast /status poll, got ' + (r.shell.nstatus - s0) + ' in 2 s');
r.adv(3000); s0 = r.shell.nstatus; r.adv(5000);
ok(r.screen() === 's-menu' && r.shell.nstatus - s0 <= 6, 'back to the idle rate in the menu, got ' + (r.shell.nstatus - s0));
// 8) long-poll /input: one parked request at a time, few requests when idle, each notch applied once and at once
r = run({ openMs: 100 }); r.adv(3000);
var i0 = r.shell.ninput; r.adv(16000);
ok(r.shell.ninput - i0 <= 3, 'idle long-poll: ' + (r.shell.ninput - i0) + ' /input requests in 16 s');
ok(r.shell.maxOpen === 1, 'never more than one /input request open, saw ' + r.shell.maxOpen);
r.click('h-0', 'open'); r.adv(1500);
ok(r.screen() === 's-menu', 'menu, got ' + r.screen());
ev(['next']); r.adv(60);
ok(/focus/.test(r.$('c-logs').className) && !/focus/.test(r.$('c-install').className), 'one notch = one step, applied within 60 ms');
ev(['next', 'next']); r.adv(200);
ok(/focus/.test(r.$('b-exit').className), 'two quick notches = two steps (to Exit): ' + r.$('b-back').className + '/' + r.$('b-exit').className);
r.adv(3000);
ok(/focus/.test(r.$('b-exit').className), 'nothing replayed later');
ok(r.shell.maxOpen === 1, 'still one /input at a time, saw ' + r.shell.maxOpen);
r.click('c-install', 'install'); r.adv(12000); i0 = r.shell.ninput; r.adv(20000);
ok(r.screen() === 's-prog' && r.shell.ninput === i0, 'no /input while the progress screen is up (' + (r.shell.ninput - i0) + ')');
r.shell.state = 'done'; r.adv(3000); i0 = r.shell.ninput; r.adv(1000);
ok(r.screen() === 's-done' && r.shell.open === 1, 'long-poll restarted after the progress screen (open=' + r.shell.open + ')');
// 9) /input failing: backs off (about 2 requests a second), the page keeps working by touch
r = run({ openMs: 100, inputDown: 1 }); r.adv(3000); i0 = r.shell.ninput; r.adv(5000);
ok(r.shell.ninput - i0 >= 8 && r.shell.ninput - i0 <= 11, 'input error back-off, got ' + (r.shell.ninput - i0) + ' in 5 s');
r.click('h-0', 'open'); r.adv(1000);
ok(r.screen() === 's-menu' && r.shell.got.join() === 'open-nav', 'touch still works');
// 10) the shell refuses to open the package: back at home at once with the row disabled (no 20 s wait)
r = run({ openMs: 500, refuse: 1 }); r.adv(2500);
r.click('h-0', 'open'); r.adv(100);
ok(r.screen() === 's-menu', 'optimistic menu');
r.adv(1500);
ok(r.screen() === 's-home' && / off/.test(r.$('h-0').className), 'refused open returns home quickly, got ' + r.screen() + ' ' + r.$('h-0').className);
// 11) loading state: static wait screen with the "Checking packages" line, no controls; touch/keys ignored; auto-moves to home
r = run({ openMs: 100 }); r.shell.state = 'loading'; r.adv(1500);
ok(r.screen() === 's-wait', 'loading shows the static wait screen, got ' + r.screen());
ok(/Loading/.test(r.$('wait-h').innerHTML) && /Checking packages/.test(r.$('wait-sub').innerHTML), 'loading text: ' + r.$('wait-h').innerHTML + ' / ' + r.$('wait-sub').innerHTML);
ok(/Loading/.test(r.$('iu-pilltxt').innerHTML), 'pill says Loading');
r.click('h-0', 'open'); r.win.keydown && r.win.keydown({ keyCode: 13, preventDefault: function () {}, stopPropagation: function () {} }); r.adv(500);
ok(r.screen() === 's-wait' && r.shell.got.length === 0, 'touch and keys ignored while loading (got ' + r.shell.got.join() + ' on ' + r.screen() + ')');
r.shell.state = 'home'; r.adv(1500);
ok(r.screen() === 's-home', 'loading -> home automatically, got ' + r.screen());
r.shell.state = 'loading'; r.adv(1500);
ok(r.screen() === 's-home', 'a stale loading status never replaces a later screen, got ' + r.screen());

// 12) home "Save Logs" (all packages): shown only with logs_all; touch -> request logs-all at once -> progress screen
r = run({ openMs: 100 }); r.adv(2500);
ok(/hide/.test(r.$('b-logs-h').className), 'no Save Logs button without logs_all');
r = run({ openMs: 100, logsAll: 1 }); r.adv(2500);
ok(!/hide/.test(r.$('b-logs-h').className), 'Save Logs button visible with logs_all');
r.click('b-logs-h', 'logs-all'); r.adv(1500);
ok(r.shell.got.join() === 'logs-all', 'shell got logs-all: ' + r.shell.got.join() + ' dropped ' + r.shell.dropped.join());
ok(r.screen() === 's-prog', 'progress screen after Save Logs, got ' + r.screen());
// 13) commander: focus order rows -> Save Logs -> Exit; select on Save Logs sends logs-all
r = run({ openMs: 100, logsAll: 1 }); r.adv(2500);
function ev2(list) { var i; for (i = 0; i < list.length; i++) { r.shell.ievs.push(list[i]); r.shell.iseq++; } }
r.adv(600); ev2(['next']); r.adv(700);
ok(/focus/.test(r.$('b-logs-h').className) && !/focus/.test(r.$('b-exit-h').className), 'next from the only row focuses Save Logs: ' + r.$('b-logs-h').className);
ev2(['next']); r.adv(700);
ok(/focus/.test(r.$('b-exit-h').className), 'next again focuses Exit');
ev2(['prev']); r.adv(700); ev2(['select']); r.adv(1500);
ok(r.shell.got.join() === 'logs-all', 'commander select on Save Logs sent logs-all: ' + r.shell.got.join());
// 14) shell refuses logs-all (no package with logs any more): dropped request, page does not hang for good
r = run({ openMs: 100 }); r.adv(2500); r.$('b-logs-h').attrs['data-act'] = 'logs-all'; r.shell.opts.logsAll = 0;
r.click('b-logs-h', 'logs-all'); r.adv(1500);
ok(r.shell.dropped.join() === 'logs-all' || r.shell.got.length === 0, 'logs-all without logs_all is dropped by the shell');

// 15) Reboot later: home at once; a stale Done status does not bounce it; an early open-<id> and a double tap still work
r = run({ openMs: 100, reboot: 1, stale: 1 });
r.adv(2500); r.shell.state = 'done'; r.adv(2500);
r.click('b-exit2'); r.click('b-exit2');
ok(r.screen() === 's-home', 'later: home on the click, got ' + r.screen());
ok(/Reboot required/.test(r.$('iu-pilltxt').innerHTML), 'later: Reboot required pill at once');
var sc = ''; for (t = 0; t < 30; t++) { r.adv(100); if (r.screen() !== 's-home') { sc = r.screen(); } }
ok(sc === '', 'later: stale done never bounced the screen (saw ' + sc + ')');
ok(r.shell.got.join() === 'later', 'later: sent once: ' + r.shell.got.join());
r.click('h-0', 'open'); r.adv(4000);
ok(r.screen() === 's-menu' && r.shell.got.join() === 'later,open-nav', 'early open-<id> after later works: ' + r.screen() + ' ' + r.shell.got.join());
// 16) Reboot now on Done: wait screen "Rebooting" synchronously; stale done ignored; double tap sends once; rebooting kept even when polls fail
r = run({ openMs: 100, reboot: 1 });
r.adv(2500); r.shell.state = 'done'; r.adv(2500);
r.click('b-reboot', 'reboot'); r.click('b-reboot', 'reboot');
ok(r.screen() === 's-wait' && /Rebooting/.test(r.$('wait-h').innerHTML), 'reboot: wait screen at once, got ' + r.screen());
r.adv(3000);
ok(r.screen() === 's-wait' && r.shell.got.join() === 'reboot', 'reboot: stays and sent once: ' + r.screen() + ' ' + r.shell.got.join());
r.shell.opts.dead = 1; r.adv(60000);
ok(r.screen() === 's-wait' && /Rebooting/.test(r.$('wait-h').innerHTML), 'reboot: kept while polls fail, got ' + r.screen());
// 17) the shell never reaches "rebooting": back to what it says after PEND_MS so the user can retry
r = run({ openMs: 100, reboot: 1, neverReboot: 1 });
r.adv(2500); r.shell.state = 'done'; r.adv(2500);
r.click('b-reboot', 'reboot'); r.adv(5000);
ok(r.screen() === 's-wait', 'reboot timeout: still waiting at 5 s, got ' + r.screen());
r.adv(25000);
ok(r.screen() === 's-done', 'reboot timeout: back to Done, got ' + r.screen());
// 18) home reboot question: drawn at once with the shell texts; stale home ignored; yes -> Rebooting; no -> home at once
r = run({ openMs: 100, reboot: 1 });
r.adv(2500); r.shell.rbp = 1; r.adv(2500);
r.click('b-reboot-h', 'reboot');
ok(r.screen() === 's-ask' && r.$('ask-h').innerHTML === 'Reboot now?' && r.$('b-no').innerHTML === 'Not now', 'ask drawn at once, got ' + r.screen());
r.adv(3000);
ok(r.screen() === 's-ask', 'ask stays, got ' + r.screen());
r.click('b-yes', 'yes');
ok(r.screen() === 's-wait' && /Rebooting/.test(r.$('wait-h').innerHTML), 'yes -> Rebooting at once, got ' + r.screen());
r.adv(2000);
ok(r.screen() === 's-wait' && r.shell.got.join() === 'reboot,yes', 'yes sent once: ' + r.shell.got.join());
r = run({ openMs: 100, reboot: 1 });
r.adv(2500); r.shell.rbp = 1; r.adv(2500);
r.click('b-reboot-h', 'reboot'); r.adv(1000); r.click('b-no', 'no');
ok(r.screen() === 's-home', 'no -> home at once, got ' + r.screen());
sc = ''; for (t = 0; t < 30; t++) { r.adv(100); if (r.screen() !== 's-home') { sc = r.screen(); } }
ok(sc === '', 'no: stale ask does not bounce (saw ' + sc + ')');
// 16) version / update markers: row class + status, home pill, menu texts (instant menu from the row == shell-confirmed menu)
function upd(upd, iver, status, on) { return run({ openMs: 600, on: on === 0 ? 0 : 1, upd: upd, iver: iver, status: status }); }
r = upd('update', '3.2', 'Update \u00b7 3.2 \u2192 3.3'); r.adv(2500);
ok(/u-update/.test(r.$('h-0').className) && /on/.test(r.$('h-0').className), 'update row marker: ' + r.$('h-0').className);
ok(/Update/.test(r.$('h-0').innerHTML) && /3\.2/.test(r.$('h-0').innerHTML), 'update row status text');
ok(/yellow/.test(r.$('iu-pill').className) && r.$('iu-pilltxt').innerHTML === '1 update available', 'home pill: ' + r.$('iu-pilltxt').innerHTML);
r.click('h-0', 'open');
ok(r.$('t-install').innerHTML === 'Update' && r.$('d-install').innerHTML === 'Update 3.2 \u2192 9.9', 'instant update menu: ' + r.$('d-install').innerHTML);
ok(/yellow/.test(r.$('iu-pill').className) && /3\.2/.test(r.$('iu-pilltxt').innerHTML), 'menu pill: ' + r.$('iu-pilltxt').innerHTML);
r.adv(3000);
ok(r.$('t-install').innerHTML === 'Update' && r.$('d-install').innerHTML === 'Update 3.2 \u2192 9.9', 'shell menu keeps the same text: ' + r.$('d-install').innerHTML);
r = upd('update', '9.9', 'Update \u00b7 9.9 (new build)'); r.adv(2500); r.click('h-0', 'open');
ok(r.$('d-install').innerHTML === 'Update 9.9 (new build)', 'new build text: ' + r.$('d-install').innerHTML);
r = upd('update', '', 'Update \u00b7 9.9'); r.adv(2500); r.click('h-0', 'open');
ok(r.$('d-install').innerHTML === 'Update to 9.9', 'unknown installed version text: ' + r.$('d-install').innerHTML);
r = upd('current', '9.9', 'Up to date \u00b7 9.9'); r.adv(2500);
ok(/u-current/.test(r.$('h-0').className) && /green/.test(r.$('iu-pill').className) && r.$('iu-pilltxt').innerHTML === 'All up to date', 'current row + All up to date pill: ' + r.$('iu-pilltxt').innerHTML);
r.click('h-0', 'open'); r.adv(3000);
ok(r.$('t-install').innerHTML === 'Reinstall' && r.$('d-install').innerHTML === 'Already up to date (9.9)' && /green/.test(r.$('iu-pill').className), 'current menu: ' + r.$('t-install').innerHTML + ' / ' + r.$('d-install').innerHTML);
r = upd('older', '10.0', 'Newer installed \u00b7 10.0'); r.adv(2500);
ok(/u-older/.test(r.$('h-0').className), 'older row marker');
r.click('h-0', 'open');
ok(r.$('t-install').innerHTML === 'Install older' && r.$('d-install').innerHTML === 'Replace 10.0 with older 9.9', 'older menu: ' + r.$('d-install').innerHTML);
r = upd('', '', 'Not installed \u00b7 9.9', 0); r.adv(2500);
ok(r.$('iu-pilltxt').innerHTML === '1 feature' && !/ u-/.test(r.$('h-0').className), 'not installed: plain count pill, no marker');
r.click('h-0', 'open');
ok(r.$('t-install').innerHTML === 'Install', 'not installed: Install');

console.log(fails ? 'installer_ui_flow_test: ' + fails + ' FAIL' : 'installer_ui_flow_test: all ok');
process.exit(fails ? 1 : 0);
