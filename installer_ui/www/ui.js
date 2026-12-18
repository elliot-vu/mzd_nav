/* Installer page logic. ES5, no libraries. Polls GET /status every second, posts POST /action. */
(function () {
    'use strict';
    var root = document.getElementById('iu');
    var T = root.getAttribute('data-t');
    var $ = function (id) { return document.getElementById(id); };
    var screen = '', st = null, pending = 0, pendingAt = 0, fi = 0, items = [], shown = 0, target = 0, lastAct = '';
    var lastStepi = -1, lastStepAct = '', stepSince = 0;
    var ready = false, errHold = false, started = false, runAt = 0, PEND_MS = 20000;

    function esc(t) { return String(t === undefined || t === null ? '' : t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;'); }
    function xhr(method, path, body, cb) {
        var x = new XMLHttpRequest(), done = false;
        function fin(ok, text, code) { if (done) { return; } done = true; if (cb) { cb(ok, text, code); } }
        try {
            x.open(method, path + (path.indexOf('?') < 0 ? '?' : '&') + 't=' + T, true); x.timeout = 4000;
            if (body) { x.setRequestHeader('Content-Type', 'application/x-www-form-urlencoded'); }
            x.onreadystatechange = function () { if (x.readyState === 4) { fin(x.status >= 200 && x.status < 300, x.responseText, x.status); } };
            x.ontimeout = function () { fin(false, '', 0); }; x.onerror = function () { fin(false, '', 0); };
            x.send(body || null);
        } catch (e) { fin(false, '', 0); }
    }
    function post(a, cb) { xhr('POST', '/action', 'a=' + a, cb); }

    var SCR = { wait: 's-wait', menu: 's-menu', confirm: 's-confirm', ask: 's-ask', prog: 's-prog', done: 's-done' };
    function focusables() {
        if (screen === 'menu') { return [$('c-install'), $('c-uninstall'), $('c-logs'), $('c-optimizer'), $('b-exit')]; }
        if (screen === 'confirm') { return [$('b-cancel'), $('b-doun')]; }
        if (screen === 'ask') { return [$('b-no'), $('b-yes')]; }
        if (screen === 'done') { var r = [], b = $('b-reboot'), e = $('b-exit2'); if (b.className.indexOf('hide') < 0) { r.push(b); } r.push(e); return r; }
        return [];
    }
    function setFocus(n) {
        var i;
        items = focusables();
        if (!items.length) { return; }
        fi = (n + items.length) % items.length;
        for (i = 0; i < items.length; i++) { items[i].className = items[i].className.replace(/ ?focus/g, '') + (i === fi ? ' focus' : ''); }
    }
    function show(name, focus) {
        var k;
        if (screen === name) { return; }
        screen = name;
        for (k in SCR) { if (SCR.hasOwnProperty(k)) { $(SCR[k]).className = 'iu-scr' + (k === name ? ' on' : ''); } }
        setFocus(focus || 0);
    }
    function pill(cls, txt) { setCls('iu-pill', 'iu-pill ' + cls); setTxt('iu-pilltxt', esc(txt)); }

    function act(a) {
        if (a === 'confirm') { show('confirm', 0); return; }
        if (a === 'cancel') { show('menu', 1); return; }
        if (a === 'install' || a === 'uninstall' || a === 'logs' || a === 'optimizer') {
            lastAct = a; pending = 1; errHold = false; started = false; runAt = new Date().getTime(); pendingAt = new Date().getTime();
            target = 0; shown = 0;
            show('prog');
            renderProg({ state: 'running', action: a, pct: 0, step: 'Starting…', msg: '', steps: [], stepi: 0, log_tail: [] });
            post(a);
            return;
        }
        if (a === 'yes' || a === 'no') { post(a); return; }
        if (a === 'reboot' || a === 'exit') { post(a); }
    }
    function pick() { if (items[fi]) { act(items[fi].getAttribute('data-act')); } }

    function elapsed() {
        var t = Math.floor((new Date().getTime() - runAt) / 1000), m = Math.floor(t / 60), r = t % 60;
        return m + ':' + (r < 10 ? '0' : '') + r;
    }
    var TITLES = { install: 'Installing', update: 'Updating', uninstall: 'Uninstalling', logs: 'Saving logs', optimizer: 'Optimizing' };
    // DOM is built once per step list; updates touch only nodes whose value changed (software-rendered Opera).
    var C = {}, listKey = '', rows = [], rowCache = [];
    function setTxt(id, v) { if (C[id] !== v) { C[id] = v; $(id).innerHTML = v; } }
    function setCls(id, v) { if (C['c' + id] !== v) { C['c' + id] = v; $(id).className = v; } }
    function buildList(steps) {
        var i, h = '';
        for (i = 0; i < steps.length; i++) { h += '<div class="iu-li"><span class="m"></span><span class="t"></span></div>'; }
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
        setTxt('p-step', esc(s.step || 'Working…'));
        setTxt('p-msg', esc((s.msg || '') + (runAt ? (s.msg ? '  ' : '') + (s.started ? 'Started ' + s.started + ' \u00b7 ' : '') + elapsed() + ' elapsed' : '')));
        setTxt('p-title', esc(TITLES[s.action] || 'Progress'));
        if (key !== listKey) { listKey = key; buildList(steps); }
        var tt = s.stept || [];
        // seconds the shell has spent in the current step = stepup (at status time) + time since we received it
        var cur = (s.stepup >= 0) ? s.stepup + Math.floor((now - (s.rxAt || now)) / 1000) : -1;
        for (i = 0; i < steps.length; i++) {
            if (s.state === 'error' && i === s.stepi) { cls = 'err'; mark = '\u2715'; }
            else if (i < s.stepi || s.state === 'done') { cls = 'done'; mark = '\u2713'; }
            else if (i === s.stepi) { cls = 'cur'; mark = '<span class="iu-spin"></span>'; }
            else { cls = ''; mark = ''; }
            dur = '';
            if (cls === 'done' && tt[i] !== undefined) { dur = ' \u00b7 ' + tt[i] + 's'; }
            else if (cls === 'cur' && s.state === 'running' && cur >= 0) { dur = ' \u00b7 ' + cur + 's'; }
            txt = esc(steps[i] + dur);
            rc = rowCache[i]; r = rows[i];
            if (rc.cls !== cls) { rc.cls = cls; r.li.className = 'iu-li ' + cls; }
            if (rc.mark !== mark) { rc.mark = mark; r.m.innerHTML = mark; }
            if (rc.txt !== txt) { rc.txt = txt; r.t.innerHTML = txt; }
        }
        setTxt('p-log', esc((s.log_tail || []).join('\n')).replace(/\n/g, '<br>'));
        setCls('p-fill', 'iu-fill' + (s.state === 'error' ? ' err' : ''));
    }
    function renderDone(s) {
        var ok = s.state === 'done', b = $('b-reboot'), e = $('b-exit2'), rb = ok && (s.action === 'install' || s.action === 'update' || s.action === 'uninstall' || s.action === 'optimizer');
        var lbl = { install: 'Install', update: 'Update', uninstall: 'Uninstall', logs: 'Save Logs', optimizer: 'Optimizer' }[s.action] || 'Operation';
        $('d-ic').className = 'iu-bigic ' + (ok ? 'ok' : 'err');
        $('d-ic').innerHTML = '<span class="iu-g-' + (ok ? 'ok' : 'err') + '"></span>';
        $('d-h').innerHTML = esc(ok ? lbl + ' complete' : lbl + ' failed');
        $('d-p').innerHTML = esc(s.msg || (ok ? 'You can remove the USB drive.' : 'Check logs/ on the USB drive. Nothing was rebooted.'));
        if (s.started && s.total >= 0 && s.action) { $('d-p').innerHTML = esc((s.msg || '') + '  Started ' + s.started + ' \u00b7 took ' + Math.floor(s.total / 60) + ':' + ((s.total % 60) < 10 ? '0' : '') + (s.total % 60)); }
        $('d-cd').innerHTML = rb && s.countdown > 0 ? 'Rebooting in ' + s.countdown + ' s' : '';
        b.className = 'iu-btn ok' + (rb ? '' : ' hide');
        e.className = 'iu-btn' + (rb ? ' hide' : '');
        e.innerHTML = 'Exit';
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
    function apply(s) {
        st = s; s.rxAt = new Date().getTime();
        if (pendTimeout()) { return; }
        if (s.state === 'wait') { if (!pending && !errHold) { show('wait'); pill('', 'Starting'); } return; }
        if (pending && s.state === 'menu') { return; }
        if ((errHold || started) && s.state === 'menu') { return; }
        if (s.state !== 'menu') { errHold = false; }
        if (s.state === 'running') { started = true; }
        pending = 0;
        $('t-install').innerHTML = s.installed ? 'Update' : 'Install';
        $('d-install').innerHTML = s.installed ? 'Update to the version on this USB drive' : 'Install the HUD and Speed Limit mod';
        var oOn = s.optimizer === 'on' || s.optimizer === 'foreign';
        setTxt('t-optimizer', oOn ? 'Optimizer: Disable' : 'Optimizer: Enable');
        setTxt('d-optimizer', oOn ? 'Restore the 14 services at startup' : 'Stop 14 unused services at startup');
        if (s.state === 'menu') {
            pill(s.installed ? 'green' : '', (s.installed ? 'Installed' : 'Not installed') + (s.version ? ' · ' + s.version : ''));
            if (screen !== 'confirm') { show('menu', screen === '' || screen === 'wait' ? 0 : fi); }
        } else if (s.state === 'ask') {
            pill('yellow', 'Question'); setTxt('ask-p', esc(s.msg || '')); show('ask', 0);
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
    function poll() {
        xhr('GET', '/status', null, function (ok, text) {
            var s = null;
            if (ok) { try { s = JSON.parse(text); } catch (e) { s = null; } }
            try {
                if (s) {
                    apply(s);
                    if (!ready) { ready = true; post('ready'); }
                } else { pendTimeout(); }
            } catch (e) { try { $('p-msg').innerHTML = esc('UI error: ' + e); } catch (e2) { /* ignore */ } }
            setTimeout(poll, 1000);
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
    window.addEventListener('keydown', function (e) {
        var a = KEYS[e.keyCode || e.which];
        if (!a) { return; }
        eat(e);
        if (a === 'prev') { setFocus(fi - 1); } else if (a === 'next') { setFocus(fi + 1); } else if (a === 'select') { pick(); }
        else if (a === 'back' && screen === 'confirm') { act('cancel'); }
    }, true);
    window.addEventListener('keyup', function (e) { if (KEYS[e.keyCode || e.which]) { eat(e); } }, true);
    function onTap(e) {
        var n = e.target, i;
        while (n && n !== root) {
            if (n.getAttribute && n.getAttribute('data-act')) {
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
            else if (pending && screen === 'prog' && runAt) { setTxt('p-msg', esc(elapsed() + ' elapsed')); }
            else if (screen === 'prog' && runAt && st && st.state === 'running') { renderProg(st); }
        } catch (e) { /* ignore */ }
    }, 1000);
}());
