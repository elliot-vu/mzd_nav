/* Installer page logic. ES5, no libraries. Polls GET /status (200 ms while a request is in flight, 1 s when idle),
   posts POST /action, long-polls GET /input for commander turns. A package's menu is drawn from the home data
   (features[] carries actions/labels) the moment its row is chosen; the shell's confirmation only releases actions. */
(function () {
    'use strict';
    var root = document.getElementById('iu');
    var T = root.getAttribute('data-t');
    var $ = function (id) { return document.getElementById(id); };
    var screen = '', st = null, pending = 0, pendingAt = 0, fi = 0, items = [], shown = 0, target = 0, lastAct = '';
    var lastStepi = -1, lastStepAct = '', stepSince = 0;
    var feats = [], hf = 0, hoff = 0, pendTo = '', PAGE = 4, hrow = [];
    var ready = false, errHold = false, started = false, runAt = 0, PEND_MS = 20000;
    var rbAt = 0, rbSeen = 0, laterAt = 0, askKind = '', noUntil = 0, guardAt = 0;   // reboot-wait / stale-done / reboot-ask / tap guard
    var rbp = 0, lg = 0, sel = '', held = '', outq = [], sending = false, sendAt = 0, md = null, pgen = 0, pbusy = false;

    function esc(t) { return String(t === undefined || t === null ? '' : t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;'); }
    function xhr(method, path, body, cb, tmo) {
        var x = new XMLHttpRequest(), done = false;
        function fin(ok, text, code) { if (done) { return; } done = true; if (cb) { cb(ok, text, code); } }
        try {
            x.open(method, path + (path.indexOf('?') < 0 ? '?' : '&') + 't=' + T, true); x.timeout = tmo || 4000;
            if (body) { x.setRequestHeader('Content-Type', 'application/x-www-form-urlencoded'); }
            x.onreadystatechange = function () { if (x.readyState === 4) { fin(x.status >= 200 && x.status < 300, x.responseText, x.status); } };
            x.ontimeout = function () { fin(false, '', 0); }; x.onerror = function () { fin(false, '', 0); };
            x.send(body || null);
        } catch (e) { fin(false, '', 0); }
    }
    function post(a, cb) { xhr('POST', '/action', 'a=' + a, cb); }
    // One-slot request file on the shell side: the helper answers 409 while the previous request is unconsumed. Requests go
    // through a FIFO and are retried on 409/failure (up to PEND_MS), so none is silently lost or reordered.
    function pump() {
        var a;
        if (sending || !outq.length) { return; }
        a = outq[0]; sending = true;
        post(a, function (ok, text, code) {
            sending = false;
            if (ok || code === 400) { outq.shift(); pump(); return; }
            if (new Date().getTime() - sendAt > PEND_MS) { outq = []; return; }
            setTimeout(pump, 300);
        });
    }
    function send(a) { if (!outq.length) { sendAt = new Date().getTime(); } outq.push(a); pump(); }

    var SCR = { wait: 's-wait', home: 's-home', menu: 's-menu', confirm: 's-confirm', ask: 's-ask', prog: 's-prog', done: 's-done' };
    function focusables() {
        if (screen === 'menu') { return cardEls.concat([$('b-back'), $('b-exit')]); }
        if (screen === 'confirm') { return [$('b-cancel'), $('b-doun')]; }
        if (screen === 'ask') { return [$('b-no'), $('b-yes')]; }
        if (screen === 'done') { var r = [], b = $('b-reboot'), e = $('b-exit2'); if (b.className.indexOf('hide') < 0) { r.push(b); } r.push(e); return r; }
        return [];
    }
    // Menu cards = the open package's declared actions, in that order.
    var CARD = { install: 'c-install', uninstall: 'c-uninstall', logs: 'c-logs' }, cardKey = null, cardEls = [];
    function layoutCards() {
        var a = (md && md.actions && md.actions.length) ? md.actions : ['install', 'uninstall', 'logs'], k, key = a.join(' '), id, el;
        if (key === cardKey) { return false; }
        cardKey = key; cardEls = [];
        for (id in CARD) { if (CARD.hasOwnProperty(id)) { setCls(CARD[id], 'iu-card hide'); } }
        for (k = 0; k < a.length; k++) {
            if (!CARD[a[k]]) { continue; }
            el = $(CARD[a[k]]); el.style.left = (36 + 248 * cardEls.length) + 'px';
            setCls(CARD[a[k]], 'iu-card'); cardEls.push(el);
        }
        return true;
    }
    // Menu data of a package: from its home row (instant, before the shell opened it) or from the shell's menu status.
    function featBy(id) { var i; for (i = 0; i < feats.length; i++) { if (feats[i].id === id) { return feats[i]; } } return null; }
    function menuOf(f, pk, inst, ver) {
        f = f || {}; pk = pk || f;
        return { title: f.title || '', desc: f.desc || '', installed: inst ? 1 : 0, version: ver || '', upd: f.upd || '', iver: f.iver || '', status: f.status || '', actions: pk.actions || [],
            install_desc: pk.install_desc || '', uninstall_desc: pk.uninstall_desc || '', logs_desc: pk.logs_desc || '', confirm: pk.confirm || '' };
    }
    function drawMenu(m) {
        md = m;
        if (m.title) { setTxt('iu-name', esc(m.title)); setTxt('iu-sub', esc(m.desc)); }
        if (layoutCards() && screen === 'menu') { setFocus(fi); }
        setTxt('t-install', updTitle(m));
        setTxt('d-install', esc(updDesc(m)));
        setTxt('d-uninstall', esc(m.uninstall_desc || 'Remove everything this package installed'));
        setTxt('d-logs', esc(m.logs_desc || 'Copy diagnostics to the USB drive'));
        setTxt('cf-h', esc('Uninstall ' + (m.title || 'package') + '?'));
        setTxt('cf-p', esc(m.confirm || 'This removes everything this package installed.'));
        if (m.installed && m.upd && m.status) { pill(UPD_PILL[m.upd], m.status); }
        else { pill(m.installed ? 'green' : '', (m.installed ? 'Installed' : 'Not installed') + (m.version ? ' - ' + vv(m.version) : '')); }
    }
    // Update markers (f.upd from the shell: '' not installed | update | current | older; f.iver = installed version, m.version = USB version).
    var UPD_PILL = { update: 'yellow', current: 'green', older: '' };
    function vv(x) { return /^[0-9]/.test(x || '') ? 'v' + x : (x || ''); }   /* display only */
    function updTitle(m) {
        return m.upd === 'current' ? 'Reinstall' : (m.upd === 'older' ? 'Install older' : (m.installed ? 'Update' : 'Install'));
    }
    function updDesc(m) {
        var v = m.version, iv = m.iver;
        if (m.upd === 'update') { return !iv ? 'Update to ' + (v ? vv(v) : 'the version on this USB drive') : (iv === v ? 'Update ' + vv(v) + ' (new build)' : 'Update ' + vv(iv) + ' to ' + vv(v)); }
        if (m.upd === 'current') { return 'Already up to date' + (v ? ' (' + vv(v) + ')' : ''); }
        if (m.upd === 'older') { return 'Replace ' + vv(iv) + ' with older ' + vv(v); }
        return m.installed ? 'Update to the version on this USB drive' : (m.install_desc || 'Install this package');
    }
    function drawHome() {
        setTxt('iu-name', 'Mazda Installer'); setTxt('iu-sub', 'Features');
        var i, nu = 0, ni = 0;
        for (i = 0; i < feats.length; i++) { if (feats[i].ok !== false && feats[i].on) { ni++; if (feats[i].upd === 'update') { nu++; } } }
        if (rbp) { pill('yellow', 'Reboot required'); }
        else if (nu) { pill('yellow', nu + (nu === 1 ? ' update available' : ' updates available')); }
        else if (ni) { pill('green', 'All up to date'); }
        else { pill('', feats.length + (feats.length === 1 ? ' feature' : ' features')); }
    }
    function rebootFor(a) {
        var r = st && st.pkg && st.pkg.reboot, i;
        a = (a === 'update') ? 'install' : a;
        if (!r) { return a === 'install' || a === 'uninstall'; }
        for (i = 0; i < r.length; i++) { if (r[i] === a) { return true; } }
        return false;
    }
    // Home: PAGE fixed slots; slot k shows feature hoff+k. Only changed slots are rewritten (signature cache).
    function renderHome() {
        var k, i, f, on, sig, cls, d = $('h-0');
        for (k = 0; k < PAGE; k++) {
            i = hoff + k; f = feats[i];
            if (!hrow[k]) { hrow[k] = { el: $('h-' + k), sig: null, cls: null }; }
            sig = f ? f.title + '\u0001' + f.desc + '\u0001' + f.status : '';
            cls = 'iu-row' + (f ? (f.ok === false ? ' off' : (f.on ? ' on' : '') + (f.on && f.upd ? ' u-' + f.upd : '') + (i === hf ? ' focus' : '')) : ' hide');
            if (hrow[k].sig !== sig) {
                hrow[k].sig = sig;
                hrow[k].el.innerHTML = f ? '<span class="rd"></span><span class="rt">' + esc(f.title) + '</span><span class="rc">' + esc(f.desc) + '</span><span class="rs">' + esc(f.status) + '</span>' : '';
            }
            if (hrow[k].cls !== cls) { hrow[k].cls = cls; hrow[k].el.className = cls; }
            if (f && hrow[k].i !== i) { hrow[k].i = i; hrow[k].el.setAttribute('data-i', String(i)); hrow[k].el.setAttribute('data-act', 'open'); }
        }
        d = feats.length > PAGE ? ' - ' + (hoff + 1) + '-' + Math.min(hoff + PAGE, feats.length) + ' of ' + feats.length : '';
        setTxt('h-hint', esc(rbp ? 'Reboot required to apply changes' + d : 'Knob or tap to choose' + d));
        setCls('b-logs-h', 'iu-btn' + (lg ? '' : ' hide') + (lg && hf === feats.length + rbp ? ' focus' : ''));
        setCls('b-exit-h', 'iu-btn' + (hf === feats.length + rbp + lg ? ' focus' : ''));
        setCls('b-reboot-h', 'iu-btn ok' + (lg ? ' r2' : '') + (rbp ? '' : ' hide') + (rbp && hf === feats.length ? ' focus' : ''));
    }
    function homeFocus(n) {
        var cnt = feats.length + lg + 1 + rbp, d = n >= hf ? 1 : -1, g = 0;
        n = ((n % cnt) + cnt) % cnt;
        while (g < cnt && n < feats.length && feats[n].ok === false) { n = (n + d + cnt) % cnt; g++; }   // disabled rows are never focused
        hf = n; fi = hf;
        if (hf < feats.length) { hoff = Math.floor(hf / PAGE) * PAGE; }
        renderHome();
    }
    function setFocus(n) {
        var i, c;
        if (screen === 'home') { homeFocus(n); return; }
        items = focusables();
        if (!items.length) { return; }
        fi = (n + items.length) % items.length;
        for (i = 0; i < items.length; i++) {   // only the two items whose focus changed are written
            c = items[i].className.replace(/ ?focus/g, '') + (i === fi ? ' focus' : '');
            if (items[i].className !== c) { items[i].className = c; }
        }
    }
    function show(name, focus) {
        var k, was = screen;
        if (screen === name) { return; }
        screen = name;
        for (k in SCR) { if (SCR.hasOwnProperty(k)) { setCls(SCR[k], 'iu-scr' + (k === name ? ' on' : '')); } }
        setFocus(focus || 0);
        if ((was === 'prog' || was === 'wait' || was === '') && name !== 'prog' && name !== 'wait') { setTimeout(inputLoop, 0); }   // the knob is not read on prog/wait
    }
    function pill(cls, txt) { setCls('iu-pill', 'iu-pill ' + cls); setTxt('iu-pilltxt', esc(txt)); }

    function act(a) {
        if (a.indexOf('open-') === 0) {
            // instant: the whole menu (cards, labels, pill, header) comes from the row's data; the shell catches up behind it
            pendTo = 'menu'; pendingAt = new Date().getTime(); sel = a.substr(5); held = '';
            var f = featBy(sel);
            drawMenu(menuOf(f, null, f && f.on, f && f.version));
            show('menu', 0);
            send(a); kick();
            return;
        }
        if (a === 'back') {
            pendTo = 'home'; pendingAt = new Date().getTime();
            drawHome();
            show('home', hf); held = '';
            send('back'); kick();
            return;
        }
        if (a === 'confirm') { show('confirm', 0); return; }
        if (a === 'cancel') { show('menu', 1); return; }
        if (a === 'install' || a === 'uninstall' || a === 'logs') {
            lastAct = a; pending = 1; errHold = false; started = false; runAt = new Date().getTime(); pendingAt = new Date().getTime();
            target = 0; shown = 0;
            show('prog');
            renderProg({ state: 'running', action: a, pct: 0, step: 'Starting...', msg: '', steps: [], stepi: 0, log_tail: [] });
            // the shell only accepts menu actions once it is IN this package's menu: hold the action until the status says so
            if (st && st.state === 'menu' && st.feature === sel) { send(a); } else { held = a; }
            kick();
            return;
        }
        if (a === 'logs-all') {
            // one request saves the logs of every package: show progress at once; the shell takes it from the home page
            lastAct = 'logs'; pending = 1; errHold = false; started = false; runAt = new Date().getTime(); pendingAt = new Date().getTime();
            target = 0; shown = 0; sel = ''; pendTo = '';
            show('prog');
            renderProg({ state: 'running', action: 'logs', pct: 0, step: 'Starting...', msg: '', steps: [], stepi: 0, log_tail: [] });
            if (st && st.state === 'home') { send(a); } else { held = a; }
            kick();
            return;
        }
        if (a === 'later') {
            // "Reboot later": the shell answers with home at once (before its slow cleanup); draw home NOW from the last status
            // and ignore the stale Done status until home arrives. One request only.
            if (laterAt && new Date().getTime() - laterAt < PEND_MS) { return; }
            laterAt = new Date().getTime(); guardAt = laterAt;
            pendTo = 'home'; pendingAt = laterAt; pending = 0; errHold = false; started = false; held = '';
            if (st) { feats = st.features || feats; lg = st.logs_all ? 1 : 0; }
            rbp = 1; hf = 0;
            drawHome(); setHeader({ state: 'home' });
            show('home', 0); renderHome();
            send('later'); kick();
            return;
        }
        if (a === 'yes' && screen === 'ask' && askKind === 'reboot') { startReboot('yes'); return; }
        if (a === 'no' && screen === 'ask' && askKind === 'reboot') {
            // declined at the local reboot question: straight back to home, ignore the stale ask status for a moment
            if (guardAt && new Date().getTime() - guardAt < 400) { return; }
            guardAt = new Date().getTime(); noUntil = guardAt + 4000; askKind = '';
            pendTo = 'home'; pendingAt = guardAt;
            drawHome(); show('home', hf); renderHome();
            send('no'); kick();
            return;
        }
        if (a === 'yes' || a === 'no') { send(a); kick(); return; }
        if (a === 'reboot' && screen === 'done') { startReboot(); return; }
        if (a === 'reboot' && screen === 'home') {
            // same question the shell asks, drawn at once; the shell's own ask status then replaces it with identical text
            if (guardAt && new Date().getTime() - guardAt < 400) { return; }
            guardAt = new Date().getTime();
            askKind = 'reboot'; noUntil = 0;
            pill('yellow', 'Question'); setTxt('ask-p', esc(ASK_MSG)); setTxt('ask-h', 'Reboot now?'); setTxt('b-yes', 'Reboot'); setTxt('b-no', 'Not now');
            pendTo = 'ask'; pendingAt = guardAt;
            show('ask', 0);
            send('reboot'); kick();
            return;
        }
        if (a === 'reboot' || a === 'exit') { send(a); kick(); }
    }
    var ASK_MSG = 'The car restarts and the installed changes take effect. Save anything you need first.';
    // "Reboot now" (Done page, or yes at the reboot question): the wait screen at once; the shell answers with state=rebooting
    // and keeps that page up until the car goes down. A double tap sends nothing twice.
    function drawRebooting() {
        pending = 0; pendTo = ''; held = ''; errHold = false;
        setTxt('wait-h', 'Rebooting&hellip;'); setTxt('wait-sub', 'Please wait, the screen will restart.');
        pill('yellow', 'Rebooting'); show('wait');
    }
    function startReboot(req) {
        if (rbAt) { return; }
        rbAt = new Date().getTime(); rbSeen = 0;
        drawRebooting();
        send(req || 'reboot'); kick();
    }
    function pick() {
        if (screen === 'home') { if (hf < feats.length) { if (feats[hf].ok !== false) { act('open-' + feats[hf].id); } } else if (rbp && hf === feats.length) { act('reboot'); } else if (lg && hf === feats.length + rbp) { act('logs-all'); } else { act('exit'); } return; }
        if (items[fi]) { act(items[fi].getAttribute('data-act')); }
    }

    function elapsed() {
        var t = Math.floor((new Date().getTime() - runAt) / 1000), m = Math.floor(t / 60), r = t % 60;
        return m + ':' + (r < 10 ? '0' : '') + r;
    }
    var TITLES = { install: 'Installing', update: 'Updating', uninstall: 'Uninstalling', logs: 'Saving logs' };
    // DOM is built once per step list; updates touch only nodes whose value changed (software-rendered Opera).
    var C = {}, listKey = '', rows = [], rowCache = [];
    function setTxt(id, v) { if (C[id] !== v) { C[id] = v; $(id).innerHTML = v; } }
    function setCls(id, v) { if (C['c' + id] !== v) { C['c' + id] = v; $(id).className = v; } }
    // Step list: <=6 steps comfortable rows, 7..9 compact rows, more -> 9 fixed slots scrolling around the current step.
    var MAXROWS = 9;
    function winOff(n, cur) {
        var o = cur - 4;
        if (o > n - MAXROWS) { o = n - MAXROWS; }
        if (o < 0) { o = 0; }
        return o;
    }
    function buildList(steps) {
        var i, h = '', n = steps.length > MAXROWS ? MAXROWS : steps.length;
        setCls('p-list', 'iu-lst' + (steps.length > 6 ? ' cmp' : ''));
        for (i = 0; i < n; i++) { h += '<div class="iu-li"><span class="m"></span><span class="t"></span></div>'; }
        $('p-list').innerHTML = h;
        var d = $('p-list').getElementsByTagName('div'); rows = []; rowCache = [];
        for (i = 0; i < d.length; i++) {
            rows.push({ li: d[i], m: d[i].firstChild, t: d[i].lastChild });
            rowCache.push({ cls: null, mark: null, txt: null });
        }
    }
    function renderProg(s) {
        var i, steps = s.steps || [], cls, mark, txt, dur, rc, r, key = steps.join('|'), now = new Date().getTime();
        target = s.pct;
        setTxt('p-step', esc(s.step || 'Working...'));
        setTxt('p-msg', esc(s.msg || ''));
        setTxt('p-time', esc(runAt ? (s.started ? 'Started ' + s.started + ' - ' : '') + elapsed() + ' elapsed' : ''));
        setTxt('p-title', esc(TITLES[s.action] || 'Progress'));
        if (key !== listKey) { listKey = key; buildList(steps); }
        var tt = s.stept || [];
        // seconds the shell has spent in the current step = stepup (at status time) + time since we received it
        var cur = (s.stepup >= 0) ? s.stepup + Math.floor((now - (s.rxAt || now)) / 1000) : -1;
        var off = winOff(steps.length, s.stepi);
        for (var k = 0; k < rows.length; k++) {
            i = off + k;
            if (s.state === 'error' && i === s.stepi) { cls = 'err'; mark = 'x'; }
            else if (i < s.stepi || s.state === 'done') { cls = 'done'; mark = 'v'; }
            else if (i === s.stepi) { cls = 'cur'; mark = '<span class="iu-spin"></span>'; }
            else { cls = ''; mark = ''; }
            dur = '';
            if (cls === 'done' && tt[i] !== undefined) { dur = ' - ' + tt[i] + 's'; }
            else if (cls === 'cur' && s.state === 'running' && cur >= 0) { dur = ' - ' + cur + 's'; }
            txt = esc(steps[i] + dur);
            rc = rowCache[k]; r = rows[k];
            if (rc.cls !== cls) { rc.cls = cls; r.li.className = 'iu-li ' + cls; }
            if (rc.mark !== mark) { rc.mark = mark; r.m.innerHTML = mark; }
            if (rc.txt !== txt) { rc.txt = txt; r.t.innerHTML = txt; }
        }
        setTxt('p-log', esc((s.log_tail || []).join('\n')).replace(/\n/g, '<br>'));
        setCls('p-fill', 'iu-fill' + (s.state === 'error' ? ' err' : ''));
    }
    function renderDone(s) {
        var ok = s.state === 'done', b = $('b-reboot'), e = $('b-exit2'), rb = ok && rebootFor(s.action);
        var lbl = { install: 'Install', update: 'Update', uninstall: 'Uninstall', logs: 'Save Logs' }[s.action] || 'Operation';
        $('d-ic').className = 'iu-bigic ' + (ok ? 'ok' : 'err');
        $('d-ic').innerHTML = '<span class="iu-g-' + (ok ? 'ok' : 'err') + '"></span>';
        $('d-h').innerHTML = esc(ok ? lbl + ' complete' : lbl + ' failed');
        $('d-p').innerHTML = esc(s.msg || (ok ? 'You can remove the USB drive.' : 'Check logs/ on the USB drive. Nothing was rebooted.'));
        if (s.started && s.total >= 0 && s.action) { $('d-p').innerHTML = esc((s.msg || '') + '  Started ' + s.started + ' - took ' + Math.floor(s.total / 60) + ':' + ((s.total % 60) < 10 ? '0' : '') + (s.total % 60)); }
        setTxt('d-cd', rb ? 'Changes take effect only after a reboot.' : '');
        b.className = 'iu-btn ok' + (rb ? '' : ' hide');
        e.className = 'iu-btn';
        e.innerHTML = rb ? 'Reboot later' : 'Exit';
        e.setAttribute('data-act', rb ? 'later' : 'exit');
        setFocus(fi);
    }

    // An action was sent but the shell never moved on (no running/done/error): never fall back to the menu silently.
    function pendTimeout() {
        if (!pending || new Date().getTime() - pendingAt < PEND_MS) { return false; }
        pending = 0; errHold = true;
        pill('red', 'Error');
        show('done', 0);
        renderDone({ state: 'error', action: lastAct, msg: 'The installer did not respond. Check logs/ on the USB drive, then remove and reinsert it to try again.', countdown: 0 });
        return true;
    }
    function pkTitle(s) { var i, fs = s.features || []; for (i = 0; i < fs.length; i++) { if (fs[i].id === s.feature) { return fs[i].title; } } return ''; }
    function setHeader(s) {
        var i, f = null, fs = s.features || [];
        if (s.state === 'home') { setTxt('iu-name', 'Mazda Installer'); setTxt('iu-sub', 'Features'); return; }
        for (i = 0; i < fs.length; i++) { if (fs[i].id === s.feature) { f = fs[i]; } }
        if (f) { setTxt('iu-name', esc(f.title)); setTxt('iu-sub', esc(f.desc)); }
    }
    function apply(s) {
        var f0, i0;
        var nowT = new Date().getTime();
        st = s; s.rxAt = nowT;
        if (s.state === 'rebooting') { rbAt = rbAt || nowT; rbSeen = 1; drawRebooting(); return; }   // stays until the car goes down, polls failing or not
        if (rbAt) {
            if (rbSeen || s.state === 'error' || nowT - rbAt >= PEND_MS) { rbAt = 0; rbSeen = 0; }   // never reached "rebooting": show what the shell says, the user can retry
            else { return; }   // stale done/ask/home/menu before the shell got there
        }
        if (laterAt) {
            if (s.state === 'done' && nowT - laterAt < PEND_MS) { return; }   // stale Done of the finished action
            laterAt = 0;
        }
        if (noUntil) { if (s.state === 'ask' && nowT < noUntil) { return; } if (s.state !== 'ask') { noUntil = 0; } }
        if (pendTimeout()) { return; }
        if (pendTo === 'menu' && s.state === 'home') {
            // the shell refused to open the package (it is back at home with the row disabled): do not wait PEND_MS
            for (i0 = 0, f0 = s.features || []; i0 < f0.length; i0++) {
                if (f0[i0].id === sel && f0[i0].ok === false) { pendTo = ''; held = ''; pending = 0; outq = []; }
            }
        }
        if (pendTo) {
            if ((s.state === 'home' || s.state === 'menu') && s.state !== pendTo && new Date().getTime() - pendingAt < PEND_MS) { return; }
            if (pendTo === 'home' && s.state === 'done' && screen === 'done' && nowT - pendingAt < PEND_MS) { return; }
            pendTo = '';
        }
        if (s.state === 'wait') { if (!pending && !errHold) { setTxt('wait-h', 'Starting installer&hellip;'); setTxt('wait-sub', ''); show('wait'); pill('', 'Starting'); } return; }
        // loading: static screen, no controls; requests/keys are ignored here (the wait screen has no focusables). The next
        // status (home) replaces it. Only shown while nothing else is on screen (a stale 'loading' never overrides a later screen).
        if (s.state === 'loading') { if (!pending && !errHold && (screen === '' || screen === 'wait')) { setTxt('wait-h', 'Loading&hellip;'); setTxt('wait-sub', esc(s.msg || 'Checking packages&hellip;')); show('wait'); pill('', 'Loading'); } return; }
        if (pending && (s.state === 'menu' || s.state === 'home')) {
            if (held && s.state === 'menu' && s.feature === sel) { send(held); held = ''; }
            else if (held === 'logs-all' && s.state === 'home') { send(held); held = ''; }
            return;
        }
        if ((errHold || started) && (s.state === 'menu' || s.state === 'home')) { return; }
        if (s.state !== 'menu' && s.state !== 'home') { errHold = false; }
        if (s.state === 'running') { started = true; }
        pending = 0;
        feats = s.features || [];
        rbp = s.reboot_pending ? 1 : 0;
        lg = s.logs_all ? 1 : 0;
        if (hf > feats.length + lg + rbp) { hf = 0; }
        setHeader(s);
        if (s.state === 'home') {
            drawHome();
            if (hf > feats.length + lg + rbp) { hf = 0; }
            if (screen !== 'home') { show('home', screen === '' || screen === 'wait' ? 0 : hf); } else { renderHome(); }
        } else if (s.state === 'menu') {
            sel = s.feature || sel;
            drawMenu(menuOf(featBy(s.feature) || { title: pkTitle(s) }, s.pkg || {}, s.installed, s.version));   // the shell's word is final
            if (screen !== 'confirm') { show('menu', screen === '' || screen === 'wait' ? 0 : fi); }
        } else if (s.state === 'ask') {
            askKind = s.ask_h === 'Reboot now?' ? 'reboot' : '';
            pill('yellow', 'Question'); setTxt('ask-p', esc(s.msg || '')); setTxt('ask-h', esc(s.ask_h || 'Delete logs from the car?')); setTxt('b-yes', esc(s.ask_yes || 'Yes, delete')); setTxt('b-no', esc(s.ask_no || 'No, keep')); show('ask', 0);
        } else if (s.state === 'running') {
            pill('yellow', TITLES[s.action] || 'Working');
            show('prog'); renderProg(s);
        } else if (s.state === 'done' || s.state === 'error') {
            if (s.state === 'done') { target = 100; }
            pill(s.state === 'done' ? 'green' : 'red', s.state === 'done' ? 'Done' : 'Error');
            if (screen === 'prog' && s.state === 'done') { renderProg(s); }
            show('done', 0); renderDone(s);
        }
    }
    // /status: 200 ms while something is in flight (a request queued/held, a screen change awaited), 1 s when idle.
    function busy() { return pendTo || pending || held || outq.length || (rbAt && !rbSeen); }
    function pollAt(ms) { var g = ++pgen; setTimeout(function () { if (g === pgen) { poll(); } }, ms); }
    function kick() { if (!pbusy) { pollAt(60); } }   // right after a click: do not wait out the idle second
    function poll() {
        if (pbusy) { return; }
        pbusy = true;
        xhr('GET', '/status', null, function (ok, text) {
            var s = null;
            pbusy = false;
            if (ok) { try { s = JSON.parse(text); } catch (e) { s = null; } }
            try {
                if (s) {
                    apply(s);
                    if (!ready) { ready = true; post('ready'); }
                } else { pendTimeout(); }
            } catch (e) { try { $('p-msg').innerHTML = esc('UI error: ' + e); } catch (e2) { /* ignore */ } }
            pollAt(busy() ? 200 : 1000);
        });
    }
    var lastNum = -1;
    function tick() {
        var d = target - shown, n;
        if (d > 0.05) { shown += Math.max(0.05, d * 0.12); if (shown > target) { shown = target; } }
        else if (d < 0) { shown = target; }
        n = Math.round(shown);
        if (n === lastNum) { return; }
        lastNum = n; $('p-num').innerHTML = n;
        $('p-fill').style.width = Math.round(n * 4.4) + 'px';   // bar is 440 px wide: whole-pixel steps, only when % changes
    }

    var KEYS = { 37: 'prev', 38: 'prev', 78: 'prev', 39: 'next', 40: 'next', 77: 'next', 13: 'select', 27: 'back', 8: 'back' };
    function eat(e) { e.preventDefault(); if (e.stopImmediatePropagation) { e.stopImmediatePropagation(); } else { e.stopPropagation(); } }
    // One action (prev|next|select|back) from ANY source: DOM key or evdev event relayed by the helper.
    function keyAct(a) {
        if (screen === 'prog' || screen === 'wait') { return; }
        if (a === 'prev') { setFocus(fi - 1); } else if (a === 'next') { setFocus(fi + 1); } else if (a === 'select') { pick(); }
        else if (a === 'back' && screen === 'confirm') { act('cancel'); }
        else if (a === 'back' && screen === 'menu') { act('back'); }
        else if (a === 'back' && screen === 'ask') { act('no'); }
    }
    var probed = 0;
    window.addEventListener('keydown', function (e) {
        var kc = e.keyCode || e.which, a = KEYS[kc];
        if (probed < 60) { probed++; xhr('POST', '/probe', 'k=' + (kc | 0), null); }   // diagnostics: which DOM keys does this Opera see?
        if (!a) { return; }
        eat(e);
        keyAct(a);
    }, true);
    // evdev relay (helper reads /dev/input read-only), LONG-POLL: the helper holds the request until a turn/press arrives
    // (or 8 s pass), so an action reaches the page at once and nothing is polled 5x a second. One request at a time; applied
    // once per seq; not asked on the progress/wait screens (show() restarts the loop when they are left).
    var iseq = -1, ibusy = false;
    function inputLoop() {
        if (ibusy || screen === 'prog' || screen === 'wait') { return; }
        ibusy = true;
        xhr('GET', '/input?since=' + (iseq < 0 ? 0 : iseq) + (iseq < 0 ? '' : '&wait=8'), null, function (ok, text) {
            var r = null, i, first = iseq < 0;
            ibusy = false;
            if (ok) { try { r = JSON.parse(text); } catch (e) { r = null; } }
            if (!r || typeof r.seq !== 'number' || !r.ev) { setTimeout(inputLoop, 500); return; }   // error: back off
            if (first || r.seq < iseq) { iseq = r.seq; }   // first contact / helper restart: resync, never replay old turns
            else {
                iseq = r.seq;
                for (i = 0; i < r.ev.length; i++) { try { keyAct(r.ev[i]); } catch (e2) { /* ignore */ } }
            }
            setTimeout(inputLoop, 0);
        }, 12000);
    }
    window.addEventListener('keyup', function (e) { if (KEYS[e.keyCode || e.which]) { eat(e); } }, true);
    function onTap(e) {
        var n = e.target, i;
        if (guardAt && new Date().getTime() - guardAt < 400) { return; }   // double tap: the 2nd tap would land on whatever the redraw put under the finger
        while (n && n !== root) {
            if (n.getAttribute && n.getAttribute('data-act')) {
                if (screen === 'home' && n.getAttribute('data-act') === 'open') {
                    i = parseInt(n.getAttribute('data-i'), 10);
                    if (feats[i] && feats[i].ok !== false) { homeFocus(i); act('open-' + feats[i].id); }
                    return;
                }
                if (screen === 'home') { i = n.getAttribute('data-act'); homeFocus(feats.length + (i === 'reboot' ? 0 : rbp + (i === 'logs-all' ? 0 : lg))); act(i); return; }
                items = focusables();
                for (i = 0; i < items.length; i++) { if (items[i] === n) { setFocus(i); } }
                act(n.getAttribute('data-act'));
                return;
            }
            n = n.parentNode;
        }
    }
    root.addEventListener('click', onTap, false);

    show('wait');
    poll();
    setInterval(tick, 150);
    var alt = 0;
    setInterval(function () {
        try {
            if (screen === 'wait') { alt = 1 - alt; setCls('wait-spin', 'iu-spin big' + (alt ? ' alt' : '')); }
            else if (pending && screen === 'prog' && runAt) { setTxt('p-time', esc(elapsed() + ' elapsed')); }
            else if (screen === 'prog' && runAt && st && st.state === 'running') { renderProg(st); }
        } catch (e) { /* ignore */ }
    }, 1000);
}());
