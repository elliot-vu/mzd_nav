/* System Health GUI (ES5, 800x480). Nap boi khoi chen trong systemApp.js; noi chuyen voi health_svc 127.0.0.1:47670.
 * Phim: mui ten/nui xoay di chuyen, Enter/chon = mo/bam, Back (27/8) = lui. Cam ung: cham. Hinh ve = SVG noi tuyen (khong anh/font ngoai). */
(function () {
    'use strict';
    var BASE = 'http://127.0.0.1:47670', POLL_MS = 2000, LOG_MS = 4000, PAGE = 4, STEP = 195;
    var shownPx = 0, root = null, state = null, view = 'list', focus = 0, off = 0, dfocus = 0, confirmRestart = false, showRaw = false, dscroll = 0, drow = -1;
    var pollT = null, logT = null, logText = '', logSvc = '', showLog = false, logScroll = 0, msg = '', failed = 0;
    var COL = { green: '#4cd27a', yellow: '#f0b43c', red: '#ff6b6b', grey: '#6b7076' };
    var UNIT = { 1: 'm', 2: 'mi', 3: 'km', 4: 'yd', 5: 'ft' };
    var LDEG = [0, -90, 90, -45, 45, 180, -135, 135];

    function el(tag, cls, text) { var e = document.createElement(tag); if (cls) { e.className = cls; } if (text !== undefined) { e.appendChild(document.createTextNode(text)); } return e; }
    function esc(t) { return String(t === undefined || t === null ? '' : t).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;'); }
    function xhr(method, path, body, cb) {
        var x = new XMLHttpRequest(), done = false;
        function fin(ok, t, c) { if (done) { return; } done = true; cb(ok, t, c); }
        try {
            x.open(method, BASE + path, true); x.timeout = 4000;
            if (body) { x.setRequestHeader('Content-Type', 'application/x-www-form-urlencoded'); }
            x.onreadystatechange = function () { if (x.readyState === 4) { fin(x.status >= 200 && x.status < 300, x.responseText, x.status); } };
            x.ontimeout = function () { fin(false, '', 0); }; x.onerror = function () { fin(false, '', 0); };
            x.send(body || null);
        } catch (e) { fin(false, '', 0); }
    }
    function services() { return (state && state.services) || []; }
    function cur() { return services()[focus]; }
    function fmtUp(s) { s = Number(s) || 0; return s >= 3600 ? Math.floor(s / 3600) + 'h' + Math.floor((s % 3600) / 60) + 'm' : s >= 60 ? Math.floor(s / 60) + 'm' + (s % 60) + 's' : s + 's'; }
    function num(v) { var n = Number(v); return (v === undefined || v === '' || isNaN(n)) ? 0 : n; }
    function has(v) { return v !== undefined && v !== ''; }

    /* ---------- SVG ---------- */
    function svg(w, h, vb, inner) { return '<svg xmlns="http://www.w3.org/2000/svg" width="' + Math.round(w) + '" height="' + Math.round(h) + '" viewBox="' + vb + '">' + inner + '</svg>'; }
    var P = {
        nav: '<path d="M12 3L19 20L12 16L5 20Z" fill="@"/>',
        road: '<path d="M7 22L10 2M17 22L14 2M12 4V7M12 11V14M12 18V21"/>',
        bt: '<path d="M7 7L17 17L12 22V2L17 7L7 17"/>',
        phone: '<rect x="6.5" y="2" width="11" height="20" rx="2.5"/><path d="M12 17.2C9.8 14.6 9.2 13.4 9.2 12.2A2.8 2.8 0 0 1 14.8 12.2C14.8 13.4 14.2 14.6 12 17.2Z"/><circle cx="12" cy="12" r=".9" fill="@"/>',
        chip: '<rect x="7" y="7" width="10" height="10" rx="1.5"/><path d="M10 3V7M14 3V7M10 17V21M14 17V21M3 10H7M3 14H7M17 10H21M17 14H21"/>',
        heart: '<path d="M2 12H7L9.5 6L13 18L15.5 12H22"/>',
        logs: '<path d="M5 6H19M5 11H19M5 16H14"/>',
        restart: '<path d="M19 12A7 7 0 1 1 16.5 6.7M19 3V8H14"/>',
        ack: '<path d="M4 13L9.5 18.5L20 6.5"/>',
        back: '<path d="M10 5L3.5 12L10 19M4 12H21"/>',
        raw: '<path d="M8 6L3 12L8 18M16 6L21 12L16 18"/>',
        tiles: '<rect x="4" y="4" width="7" height="7"/><rect x="13" y="4" width="7" height="7"/><rect x="4" y="13" width="7" height="7"/><rect x="13" y="13" width="7" height="7"/>',
        gps: '<path d="M12 22C6 15 5 12 5 9.5A7 7 0 0 1 19 9.5C19 12 18 15 12 22Z"/><circle cx="12" cy="9.5" r="2.5"/>',
        lane: '<path d="M12 21V8M7 12L12 6L17 12"/>',
        sw: '<path d="M4 8H20M4 16H20"/>',
        car: '<path d="M3 15V11L5.5 6H18.5L21 11V15M3 15H21M3 15V18H6V15M18 15V18H21V15"/><circle cx="7.5" cy="12" r="1" fill="@"/><circle cx="16.5" cy="12" r="1" fill="@"/>'
    };
    (function () { var g = '<circle cx="12" cy="12" r="3.2"/><circle cx="12" cy="12" r="6.6"/>', i; for (i = 0; i < 8; i++) { g += '<path d="M12 2.5V5.4" transform="rotate(' + (i * 45) + ' 12 12)"/>'; } P.gear = g; P.clock = '<circle cx="12" cy="12" r="9"/><path d="M12 7V12L15.5 14"/>'; }());
    function icon(name, size, c, sw) {
        var b = (P[name] || '').split('@').join(c);
        return svg(size, size, '0 0 24 24', '<g fill="none" stroke="' + c + '" stroke-width="' + (sw || 2) + '" stroke-linecap="round" stroke-linejoin="round">' + b + '</g>');
    }
    function sign(limit, size) {
        var n = num(limit);
        if (n < 5 || n > 200) { return svg(size, size, '0 0 100 100', '<circle cx="50" cy="50" r="44" fill="none" stroke="rgba(255,255,255,.2)" stroke-width="6" stroke-dasharray="10 7"/><text x="50" y="62" text-anchor="middle" font-family="Arial" font-weight="bold" font-size="34" fill="#6b7076">--</text>'); }
        return svg(size, size, '0 0 100 100', '<circle cx="50" cy="50" r="47" fill="none" stroke="rgba(198,40,40,.28)" stroke-width="5"/><circle cx="50" cy="50" r="42" fill="#f4f4f4"/><circle cx="50" cy="50" r="36" fill="none" stroke="#c62828" stroke-width="11"/><text x="50" y="' + (n > 99 ? 61 : 63) + '" text-anchor="middle" font-family="Arial" font-weight="bold" font-size="' + (n > 99 ? 31 : 38) + '" fill="#222">' + n + '</text>');
    }
    /* mui ten re: ev=turn_event (3 slight, 4 turn, 5 sharp, 6 U, 13 roundabout, 14 straight, 19 dest), side 1=L 2=R, ang=turn_angle */
    function arrow(ev, side, ang, size, c) {
        var st = 'fill="none" stroke="' + c + '" stroke-width="10" stroke-linecap="round" stroke-linejoin="round"', a = Math.abs(num(ang)), sd = (side === 1 ? -1 : 1), g, str, fit, rot;
        str = '<path d="M50 88V22M32 40L50 22L68 40" ' + st + '/>';
        fit = function (inner, cx, cy, s) { return '<g transform="translate(50 50) scale(' + s + ') translate(-' + cx + ' -' + cy + ')">' + inner + '</g>'; };
        rot = function (r) { return fit('<g transform="rotate(' + r + ' 50 55)">' + str + '</g>', 50, 55, 0.7); };
        if (!ev) { g = '<path d="M30 50H70" ' + st + '/>'; }
        else if (ev === 19) { g = fit('<path d="M50 88C24 58 28 16 50 16C72 16 76 58 50 88Z" fill="' + c + '"/><circle cx="50" cy="44" r="9" fill="#1a1c20"/>', 50, 52, 0.66); }
        else if (ev === 13) { g = fit('<circle cx="50" cy="64" r="21" fill="none" stroke="rgba(255,255,255,.3)" stroke-width="8"/><path d="M50 96V85" ' + st + '/><g transform="rotate(' + num(ang) + ' 50 64)"><path d="M50 44V12M36 26L50 10L64 26" ' + st + '/></g>', 50, 50, 0.6); }
        else if (ev === 6) { g = fit('<g' + (side === 2 ? ' transform="translate(100 0) scale(-1 1)"' : '') + '><path d="M30 90V44Q30 18 50 18Q70 18 70 44V64M56 52L70 68L84 52" ' + st + '/></g>', 57, 54, 0.6); }
        else if (side !== 1 && side !== 2) { g = fit(str, 50, 55, 0.7); }
        else if (ev === 5) { g = rot(sd * (a > 100 ? a : 125)); }
        else if (ev === 3) { g = rot(sd * (a >= 15 && a <= 70 ? a : 40)); }
        else if (ev === 14 || ev === 1 || ev === 9 || ev === 10) { g = rot(sd * 22); }
        else { g = fit('<g' + (side === 1 ? ' transform="translate(100 0) scale(-1 1)"' : '') + '><path d="M34 90V58Q34 38 54 38H76M62 22L80 38L62 54" ' + st + '/></g>', side === 1 ? 43 : 57, 56, 0.66); }
        return svg(size, size, '0 0 100 100', '<rect x="2" y="2" width="96" height="96" rx="20" fill="rgba(255,255,255,.06)"/>' + g);
    }
    function laneDecode(hex, count) { var out = [], i; hex = String(hex || ''); for (i = 0; i + 1 < hex.length && out.length < (count || 0) && out.length < 12; i += 2) { out.push(parseInt(hex.substr(i, 2), 16) || 0); } return out; }
    function laneStrip(dirs, rec, w, h) {
        var n = dirs.length, i, k, o = '', on, c, ar;
        if (!n) { return svg(w, h, '0 0 40 64', ''); }
        for (i = 0; i < n; i++) {
            on = (rec & (1 << i)) !== 0; c = on ? '#fff' : '#8b9097'; ar = '';
            for (k = 0; k < 8; k++) { if (dirs[i] & (1 << k)) { ar += '<g transform="rotate(' + LDEG[k] + ' 20 33.5)"><path d="M20 48V19M11 29L20 19L29 29" fill="none" stroke="' + c + '" stroke-width="5" stroke-linecap="round" stroke-linejoin="round"/></g>'; } }
            o += '<g transform="translate(' + (i * 40) + ' 0)"><rect x="3" y="2" width="34" height="60" rx="5" fill="' + (on ? 'rgba(76,150,255,.6)' : 'rgba(255,255,255,.07)') + '"/><g transform="translate(20 32) scale(.5) translate(-20 -33.5)">' + ar + '</g></g>';
        }
        return svg(w, h, '0 0 ' + (n * 40) + ' 64', o);
    }
    function laneRow(dirs, rec) {
        var n = dirs.length, i, k, o = '', on, c, ar, w = n * 26 - 2;
        for (i = 0; i < n; i++) {
            on = (rec & (1 << i)) !== 0; c = on ? '#fff' : '#8b9097'; ar = '';
            for (k = 0; k < 8; k++) { if (dirs[i] & (1 << k)) { ar += '<g transform="rotate(' + LDEG[k] + ' 20 33.5)"><path d="M20 48V19M11 29L20 19L29 29" fill="none" stroke="' + c + '" stroke-width="5" stroke-linecap="round" stroke-linejoin="round"/></g>'; } }
            o += '<g transform="translate(' + (i * 26) + ' 0)"><rect x="0" y="0" width="24" height="24" rx="5" fill="' + (on ? 'rgba(76,150,255,.6)' : 'rgba(255,255,255,.07)') + '"/><g transform="translate(12 12) scale(.46) translate(-20 -33.5)">' + ar + '</g></g>';
        }
        return svg(w, 24, '0 0 ' + w + ' 24', o);
    }
    function navLanes(m) {
        var hex = String(m.lanes || ''), marks = [], i, b, da = null, l = services(), dirs = [], rec = 0, d;
        for (i = 0; i + 1 < hex.length && marks.length < 8; i += 2) { b = parseInt(hex.substr(i, 2), 16) || 0; if (!b) { break; } marks.push(b); }
        if (!marks.length) { return null; }
        if (m.lanes_owner === 'lane') { for (i = 0; i < l.length; i++) { if (l[i].name === 'drive_assist_svc') { da = l[i].mode || null; } } }
        if (da && num(da.lane_count) === marks.length) { dirs = laneDecode(da.lane_dirs, marks.length); }
        for (i = 0; i < marks.length; i++) { d = dirs[i] || 1; dirs[i] = d; if (marks[i] === 1) { rec |= (1 << i); } }
        return laneRow(dirs, rec);
    }
    function chev(left) { return svg(30, 30, '0 0 30 30', '<path d="' + (left ? 'M19 5L9 15L19 25' : 'M11 5L21 15L11 25') + '" fill="none" stroke="#e6e6e6" stroke-width="3" stroke-linecap="round" stroke-linejoin="round"/>'); }
    function laneBar(hex, w, h) {
        var n = [], i, b, o = '';
        hex = String(hex || '');
        for (i = 0; i + 1 < hex.length && n.length < 12; i += 2) { b = parseInt(hex.substr(i, 2), 16) || 0; if (!b) { break; } n.push(b); }
        if (!n.length) { return svg(w, h, '0 0 100 20', '<path d="M10 10H90" stroke="rgba(255,255,255,.15)" stroke-width="3" stroke-dasharray="6 6"/>'); }
        for (i = 0; i < n.length; i++) { o += '<rect x="' + (i * 18 + 2) + '" y="2" width="14" height="16" rx="3" fill="' + (n[i] === 1 ? '#5aa2ff' : 'rgba(255,255,255,.14)') + '"/>'; }
        return svg(w, h, '0 0 ' + (n.length * 18 + 2) + ' 20', o);
    }

    /* ---------- tinh toan gia tri ---------- */
    function unitName(u) { if (u === undefined || u === '') { return ''; } if (/^\d+$/.test(String(u))) { return UNIT[Number(u)] || ''; } return String(u); }
    function fmtMs(v) { v = Number(v); if (isNaN(v) || v < 0) { return '-'; } return v >= 1000 ? (Math.round(v / 100) / 10) + ' s' : v + ' ms'; }
    function fmtS(v) { v = Number(v); return (isNaN(v) || v < 0) ? '-' : v + ' s'; }
    function fmtM(v) { v = Number(v); if (isNaN(v) || v < 0) { return '-'; } return v >= 1000 ? (Math.round(v / 100) / 10) + ' km' : v + ' m'; }
    function fmtKb(v) { v = Number(v) || 0; return v >= 1024 ? (Math.round(v / 102.4) / 10) + ' MB' : v + ' KB'; }
    function yn(v) { return (v === 1 || v === '1' || v === true) ? 'Yes' : 'No'; }
    function rr(h, inner) { return '<div class="sh-r" style="height:' + Math.round(h) + 'px;line-height:' + Math.round(h) + 'px">' + inner + '</div>'; }

    /* mo hinh the: icon, vis(big), num/unit, status, sub */
    function model(s, big) {
        var m = s.mode || {}, n = s.name, k = big ? 1.12 : 1, H = big ? 190 : 118, o = { icon: 'heart', num: '', unit: '', status: '', sub: '', vis: '' }, c = COL[s.color] || COL.grey, ev, sd, an, d, du, lanes, rec, up, pk;
        if (!s.running) {
            o.icon = n === 'btle_svc' ? 'bt' : n === 'carplay' ? 'phone' : n === 'btle_shim' ? 'chip' : n === 'usercfg' ? 'gear' : n === 'drive_assist_svc' ? 'road' : n === 'navigation_hud_svc' ? 'nav' : 'heart';
            o.vis = rr(H, icon(o.icon, 70 * k, '#484f58', 1.6)); o.num = '--'; o.status = 'Not running'; o.sub = s.note || ''; return o;
        }
        if (n === 'navigation_hud_svc') {
            o.icon = 'nav'; ev = num(m.turn_event); sd = num(m.turn_side); an = m.turn_angle;
            o.vis = rr(H - 28 * k, arrow(ev, sd, an, 78 * k, '#e6edf3') + '<span style="display:inline-block;width:' + (6 * k) + 'px"></span>' + sign(m.limit, 62 * k)) + rr(28 * k, (navLanes(m) || laneBar(m.lanes, 130 * k, 20 * k)));
            du = unitName(m.unit); o.num = has(m.dist) ? String(m.dist) : '--'; o.unit = du;
            o.status = m.nav_owner ? 'Nav: ' + m.nav_owner : 'No route'; o.sub = m.street || '';
        } else if (n === 'drive_assist_svc') {
            o.icon = 'road'; lanes = laneDecode(m.lane_dirs, num(m.lane_count)); rec = has(m.lane_rec) ? num(m.lane_rec) : 0;
            pk = num(m.fix_age_s);
            o.vis = rr(H * 0.58, lanes.length ? laneStrip(lanes, rec, Math.min(lanes.length * 36 * k, 160 * k), H * 0.52) : icon('road', 44 * k, '#484f58', 1.6))
                + rr(H * 0.42, sign(has(m.limit) ? m.limit : m.match_val, 44 * k) + '<span class="sh-chip' + (m.fix_age_s >= 0 && pk < 3 ? ' on' : '') + '">' + icon('gps', 14, m.fix_age_s >= 0 && pk < 3 ? '#3fb950' : '#8b949e', 2.4) + (m.fix_age_s >= 0 ? pk + 's' : 'No fix') + '</span>');
            if (num(m.lane_count) > 0) { o.num = String(num(m.lane_dist_m)); o.unit = 'm'; o.status = 'Lane ahead'; } else { o.num = '--'; o.status = 'No lane'; }
            o.sub = (m.source ? String(m.source).toUpperCase() : '') + (has(m.speed_kmh) ? ' · ' + m.speed_kmh + ' km/h' : '');
        } else if (n === 'btle_svc') {
            o.icon = 'bt'; up = num(m.link) ? 1 : 0; ev = num(m.icon);
            o.vis = rr(H, icon('bt', 38 * k, up ? '#58a6ff' : '#6e7681', 2.2) + '<span style="display:inline-block;width:' + (3 * k) + 'px"></span>' + arrow(ev > 0 && ev < 250 ? 14 : 0, 0, 0, 50 * k, '#e6edf3') + '<span style="display:inline-block;width:' + (3 * k) + 'px"></span>' + sign(m.lim, 48 * k));
            d = num(m.ndist); if (m.ndist === undefined || d >= 4294967295) { o.num = '--'; } else if (d >= 1000) { o.num = String(Math.round(d / 100) / 10); o.unit = 'km'; } else { o.num = String(d); o.unit = 'm'; }
            o.status = up ? 'Link up' : 'Link down'; o.sub = m.street ? m.street : (has(m.nav_age_s) ? 'Packet ' + m.nav_age_s + ' s ago' : '');
        } else if (n === 'carplay') {
            o.icon = 'phone'; up = num(m.so_session) || num(m.so_up);
            o.vis = rr(H, arrow(num(m.so_have_nav) ? num(m.so_turn_event) : 0, num(m.so_turn_side), m.so_turn_angle, 100 * k, '#e6edf3'));
            if (num(m.so_have_nav)) { o.num = has(m.so_disp_dist) ? String(m.so_disp_dist) : '--'; o.unit = unitName(m.so_disp_unit); } else { o.num = '--'; }
            o.status = num(m.so_session) ? 'Session on' : (num(m.so_up) ? 'Idle' : 'Not loaded');
            o.sub = (m.so_road || '') || (has(m.so_nav_age_ms) ? 'Data ' + fmtMs(m.so_nav_age_ms) : '');
        } else if (n === 'usercfg') {
            o.icon = 'gear'; var src = num(m.enabled) ? String(m.source || '-').toLowerCase() : 'off', bc = { waze: ['#5ac8fa', 'rgba(90,200,250,.16)'], vietmap: ['#6ea8ff', 'rgba(110,168,255,.16)'], hkt: ['#b39ddb', 'rgba(179,157,219,.18)'], off: ['#9aa0a6', 'rgba(255,255,255,.08)'] };
            o.vis = rr(H * 0.5, '<span class="sh-badge" style="background:' + (bc[src] || bc.off)[1] + ';color:' + (bc[src] || bc.off)[0] + ';font-size:' + (src === 'vietmap' ? 20 * k : 26 * k) + 'px;height:' + (44 * k) + 'px;line-height:' + (44 * k) + 'px">' + esc(src.toUpperCase()) + '</span>')
                + rr(H * 0.25, '<span class="sh-chip' + (num(m.lanes) ? ' on' : '') + '">' + icon('road', 14, num(m.lanes) ? '#3fb950' : '#8b949e', 2.4) + 'Lanes</span>')
                + rr(H * 0.25, '<span class="sh-chip' + (num(m.alertdemo) ? ' on' : '') + '">' + icon('ack', 14, num(m.alertdemo) ? '#3fb950' : '#8b949e', 2.6) + 'Alert demo</span>');
            o.num = num(m.enabled) ? 'ON' : 'OFF'; o.status = 'Speed data'; o.sub = num(m.autostreet) ? 'Auto street ' + m.autostreet : 'Auto street off';
        } else if (n === 'btle_shim') {
            o.icon = 'chip'; up = num(s.lib_loaded);
            o.vis = rr(H, icon('chip', 82 * k, up ? '#3fb950' : '#f85149', 1.7));
            o.num = String(num(s.crash)); o.unit = num(s.crash) === 1 ? 'crash' : 'crashes'; o.status = up ? 'Loaded' : 'Not loaded'; o.sub = up ? 'Preload in bds' : (s.note || ''); o.keep = 1;
        } else {
            o.icon = 'heart'; o.vis = rr(H, icon('heart', 110 * k, c, 1.8)); o.num = fmtUp(s.uptime_s); o.status = 'Healthy'; o.sub = 'Uptime';
        }
        if (s.note && n !== 'btle_shim' && s.color !== 'green') { o.status = s.note; }
        if (s.color === 'red' && !o.keep && o.status === '') { o.status = 'Error'; }
        return o;
    }

    /* ---------- the ---------- */
    function pillHtml() {
        var l = services(), c = { green: 0, yellow: 0, red: 0 }, i, k, o = '';
        if (!state) { return '<span class="sh-dot"></span>' + (failed ? 'Offline' : '...'); }
        for (i = 0; i < l.length; i++) { c[l[i].color === 'green' ? 'green' : l[i].color === 'yellow' ? 'yellow' : 'red']++; }
        for (k in c) { if (c.hasOwnProperty(k)) { o += '<span class="sh-cn' + (c[k] ? '' : ' z') + '"><span class="sh-dot ' + k + '"></span>' + c[k] + '</span>'; } }
        return o;
    }
    function pillTone() { var l = services(), i, w = 'green'; if (!state) { return ''; } for (i = 0; i < l.length; i++) { if (l[i].color === 'red') { return 'red'; } if (l[i].color === 'yellow') { w = 'yellow'; } } return w; }
    function short(l) { return String(l).replace(/^Navigation /, 'Nav ').replace(/ shim.*$/, ' shim').replace(/\s*\(.*$/, ''); }
    function headHtml() {
        var s = view === 'detail' ? cur() : null;
        return (s ? '<span class="sh-btn sh-hb" data-a="back">' + icon('back', 22, '#e6e6e6', 2.6) + '</span>' : '') + '<span class="sh-tile sh-ht' + (s ? '' : ' nb') + '">' + (s ? icon(model(s, false).icon, 20, COL[s.color] || '#9aa0a6', 2) : icon('heart', 20, '#4cd27a', 2)) + '</span><span class="sh-tx' + (s ? '' : ' nb') + '"><span class="sh-hero">' + (s ? esc(s.label) + '<span class="sh-sd in ' + s.color + '"></span>' : 'System Health') + '</span></span>' + (s ? '<span class="sh-cp big ' + s.color + ' sh-hc">' + esc(model(s, false).status || s.state) + '</span>' : '');
    }
    function cardHtml(s, i) {
        var o = model(s, true), h = '<div class="sh-card ' + s.color + (i === focus ? ' focus' : '') + '" data-i="' + i + '" style="left:' + (i * STEP + 4) + 'px">';
        h += '<span class="sh-sd ' + s.color + '"></span><div class="sh-ch"><span class="sh-tile">' + icon(o.icon, 18, COL[s.color] || '#9aa0a6', 2) + '</span><span class="sh-ct">' + esc(short(s.label)) + '</span></div>';
        h += '<div class="sh-vis">' + o.vis + '</div><div class="sh-num"><b>' + esc(o.num) + '</b>' + (o.unit ? '<i>' + esc(o.unit) + '</i>' : '') + '</div>';
        return h + '<div class="sh-stat">' + esc(o.status) + '</div><div class="sh-sub">' + esc(o.sub) + '</div></div>';
    }
    function listHtml() {
        var l = services(), n = l.length, i, h, d = '';
        if (!state) { return '<div class="sh-err">' + (failed ? 'health_svc not reachable (127.0.0.1:47670)' : 'Loading...') + '</div>'; }
        h = '<div class="sh-view"><div class="sh-track">';
        for (i = 0; i < n; i++) { h += cardHtml(l[i], i); }
        h += '</div></div>';
        if (off > 0) { h += '<div class="sh-fade-l"></div>'; }
        if (off + PAGE < n) { h += '<div class="sh-fade-r"></div>'; }
        for (i = 0; i < n; i++) { d += '<span' + (i === focus ? ' class="on"' : '') + '></span>'; }
        h += '<div class="sh-dots">' + d + '</div>';
        return h;
    }

    /* ---------- chi tiet: danh sach dong ---------- */
    var SEV = { 1: 'Depart', 3: 'Slight', 4: 'Turn', 5: 'Sharp', 6: 'U-turn', 9: 'Fork', 10: 'Merge', 13: 'Roundabout', 14: 'Straight', 19: 'Arrive' };
    function turnName(ev, side) {
        if (!ev) { return 'None'; }
        if (ev === 14 || ev === 19) { return SEV[ev]; }
        return (SEV[ev] || 'Turn') + (side === 1 ? ' left' : side === 2 ? ' right' : '');
    }
    function chip(t, tone) { return '<span class="sh-cp ' + (tone || '') + '">' + esc(t) + '</span>'; }
    function srcName(v) { var t = String(v || '').toLowerCase(); return t === 'hkt' ? 'HKT' : t === 'waze' ? 'Waze' : t === 'vietmap' ? 'Vietmap' : t ? t.charAt(0).toUpperCase() + t.substr(1) : '-'; }
    function ownerName(v) { return v ? srcName(v) : 'None'; }
    function ago(ms) { var t = fmtMs(ms); return t === '-' ? '-' : t + ' ago'; }
    function agoS(v) { var t = fmtS(v); return t === '-' ? '-' : t + ' ago'; }
    function rowsFor(s) {
        var m = s.mode || {}, n = s.name, R = [], used = {}, k, ev, sd, lanes, raw = [];
        function sec(t) { R.push({ sec: t }); }
        function row(ic, label, val, keys) { var i; R.push({ ic: ic, l: label, v: val }); if (keys) { for (i = 0; i < keys.length; i++) { used[keys[i]] = 1; } } }
        function def(key) { return has(m[key]); }
        sec('Status');
        if (!s.running) { row('heart', 'State', chip('Not running', 'red')); }
        else if (n === 'navigation_hud_svc') {
            ev = num(m.turn_event); sd = num(m.turn_side);
            row('nav', 'Next turn', arrow(ev, sd, m.turn_angle, 34, '#e6edf3') + '<span style="display:inline-block;width:8px"></span>' + esc(turnName(ev, sd)), ['turn_event', 'turn_side', 'turn_angle']);
            if (def('dist')) { row('gps', 'Distance', esc(m.dist + ' ' + unitName(m.unit)), ['dist', 'unit']); }
            row('road', 'Street', esc(m.street || '-'), ['street']);
            row('car', 'Speed limit', sign(m.limit, 32), ['limit']);
            row('lane', 'Lanes', (navLanes(m) || laneBar(m.lanes, 110, 20)), ['lanes']);
            sec('Sources');
            row('nav', 'Navigation from', esc(ownerName(m.nav_owner)), ['nav_owner']);
            row('car', 'Limit from', esc(ownerName(m.limit_owner)), ['limit_owner']);
            row('lane', 'Lanes from', esc(ownerName(m.lanes_owner)), ['lanes_owner']);
            row('sw', 'Active links', esc(m.active ? String(m.active).split(',').map(srcName).join(', ') : 'None'), ['active']);
            sec('Data age');
            if (def('carplay_age_ms')) { row('clock', 'CarPlay', esc(ago(m.carplay_age_ms)), ['carplay_age_ms']); }
            if (def('splim_age_ms')) { row('clock', 'Speed limit', esc(ago(m.splim_age_ms)), ['splim_age_ms']); }
            if (def('lane_age_ms')) { row('clock', 'Lane guide', esc(ago(m.lane_age_ms)), ['lane_age_ms']); }
        } else if (n === 'drive_assist_svc') {
            row('car', 'Matched limit', sign(has(m.limit) ? m.limit : m.match_val, 32), ['limit', 'match_val']);
            if (def('speed_kmh')) { row('car', 'Speed', esc(m.speed_kmh + ' km/h'), ['speed_kmh']); }
            if (def('heading')) { row('nav', 'Heading', esc(m.heading + '°'), ['heading']); }
            row('gps', 'GPS fix', num(m.fix_age_s) < 3 && num(m.fix_age_s) >= 0 ? chip('Fix ' + m.fix_age_s + ' s', 'green') : chip(num(m.fix_age_s) < 0 ? 'No fix' : 'Stale ' + m.fix_age_s + ' s', 'red'), ['fix_age_s']);
            lanes = laneDecode(m.lane_dirs, num(m.lane_count));
            sec('Lane guide');
            row('lane', 'Lanes ahead', lanes.length ? laneRow(lanes, def('lane_rec') ? num(m.lane_rec) : 0) : esc('None'), ['lane_dirs', 'lane_count', 'lane_rec']);
            if (lanes.length) { row('gps', 'Lane node in', esc(fmtM(m.lane_dist_m)), ['lane_dist_m']); }
            if (def('autostreet')) { row('sw', 'HUD layout', esc(m.autostreet), ['autostreet']); }
            sec('Data');
            row('sw', 'Speed data', esc(srcName(m.source)), ['source']);
            if (def('idx')) { row('chip', 'Map file', esc(m.idx), ['idx']); }
        } else if (n === 'btle_svc') {
            row('bt', 'Link', num(m.link) ? chip('Connected', 'green') : chip('Down', 'red'), ['link']);
            if (def('nav_age_s')) { row('clock', 'Last packet', esc(agoS(m.nav_age_s)), ['nav_age_s']); }
            row('car', 'Speed limit', sign(m.lim, 32), ['lim']);
            ev = num(m.icon); row('nav', 'Next turn', arrow(ev > 0 && ev < 250 ? 14 : 0, 0, 0, 34, '#e6edf3') + ' ' + esc(ev > 0 && ev < 250 ? 'Guidance' : 'None'), ['icon']);
            if (def('ndist')) { row('gps', 'Distance', esc(num(m.ndist) >= 4294967295 ? '-' : fmtM(m.ndist)), ['ndist']); }
            row('road', 'Street', esc(m.street || '-'), ['street']);
            if (def('vietmap_active')) { row('sw', 'Sending to HUD', chip(yn(m.vietmap_active), num(m.vietmap_active) ? 'green' : ''), ['vietmap_active']); }
        } else if (n === 'carplay') {
            row('phone', 'Session', num(m.so_session) ? chip('Active', 'green') : chip('Idle', ''), ['so_session']);
            row('chip', 'Library', num(m.so_up) ? chip('Loaded', 'green') : chip('Not loaded', 'red'), ['so_up']);
            ev = num(m.so_turn_event); sd = num(m.so_turn_side);
            row('nav', 'Next turn', arrow(num(m.so_have_nav) ? ev : 0, sd, m.so_turn_angle, 34, '#e6edf3') + ' ' + esc(num(m.so_have_nav) ? turnName(ev, sd) : 'None'), ['so_turn_event', 'so_turn_side', 'so_turn_angle', 'so_have_nav']);
            if (def('so_disp_dist')) { row('gps', 'Distance', esc(m.so_disp_dist + ' ' + unitName(m.so_disp_unit)), ['so_disp_dist', 'so_disp_unit']); }
            row('road', 'Road', esc(m.so_road || '-'), ['so_road']);
            sec('Link');
            if (def('so_nav_age_ms')) { row('clock', 'Data age', esc(ago(m.so_nav_age_ms)), ['so_nav_age_ms']); }
            if (def('so_puts_ok')) { row('ack', 'Frames sent', esc(String(m.so_puts_ok)), ['so_puts_ok']); }
            if (def('so_puts_fail')) { row('restart', 'Send failures', num(m.so_puts_fail) ? chip(String(m.so_puts_fail), 'red') : chip('0', 'green'), ['so_puts_fail']); }
        } else if (n === 'usercfg') {
            row('sw', 'Speed data', num(m.enabled) ? chip(srcName(m.source), 'green') : chip('Off', ''), ['enabled', 'source']);
            row('road', 'Lane guide', num(m.lanes) ? chip('On', 'green') : chip('Off', ''), ['lanes']);
            row('sw', 'Auto street', num(m.autostreet) ? chip('Mode ' + m.autostreet, 'green') : chip('Off', ''), ['autostreet']);
            row('ack', 'Alert demo', num(m.alertdemo) ? chip('On', 'green') : chip('Off', ''), ['alertdemo']);
        } else if (n === 'btle_shim') {
            row('chip', 'Preload in bds', num(s.lib_loaded) ? chip('Loaded', 'green') : chip('Not loaded', 'red'));
            row('restart', 'Crashes', num(s.crash) ? chip(String(num(s.crash)), 'yellow') : chip('0', 'green'));
            if (def('btle_off')) { row('sw', 'Kill switch', chip(num(m.btle_off) ? 'Off (disabled)' : 'Armed', num(m.btle_off) ? 'yellow' : ''), ['btle_off']); }
        } else { row('heart', 'Health', chip('Running', 'green')); }
        if (s.note) { row('logs', 'Note', esc(s.note)); }
        sec('Process');
        row('clock', 'Uptime', esc(s.running ? fmtUp(s.uptime_s) : '-'));
        row('chip', 'Memory', esc(s.running ? fmtKb(s.rss_kb) : '-'));
        row('restart', 'Restarts', s.restarts ? chip(s.restarts + (s.since_restart_s !== undefined ? ' · ' + fmtUp(s.since_restart_s) + ' ago' : ''), s.color === 'green' ? '' : 'yellow') : chip('0', 'green'));
        row('heart', 'Probe', esc(s.probe || '-'));
        row('sw', 'Process ID', esc(s.running ? String(s.pid) : '-'));
        if (s.instances > 1) { row('sw', 'Instances', chip(String(s.instances), 'yellow')); }
        for (k in m) { if (m.hasOwnProperty(k) && !used[k]) { raw.push(k + ' = ' + m[k]); } }
        raw.sort();
        return { rows: R, raw: raw };
    }
    var ROWH = 48, SECH = 30, AVAIL = 338;
    function rh(r) { return r.sec ? SECH : ROWH; }
    function sumH(rows, a, b) { var i, s = 0; for (i = a; i <= b && i < rows.length; i++) { s += rh(rows[i]); } return s; }
    function maxScroll(rows) { var s = 0; while (s < rows.length - 1 && sumH(rows, s, rows.length - 1) > AVAIL) { s++; } return s; }
    function firstRow(rows) { var i; for (i = 0; i < rows.length; i++) { if (!rows[i].sec) { return i; } } return 0; }
    function fitRow(rows) {
        if (drow < 0 || drow >= rows.length || rows[drow].sec) { drow = firstRow(rows); }
        if (drow < dscroll) { dscroll = drow; if (dscroll > 0 && rows[dscroll - 1].sec) { dscroll--; } }
        while (dscroll < drow && sumH(rows, dscroll, drow) > AVAIL) { dscroll++; }
        if (dscroll > maxScroll(rows)) { dscroll = maxScroll(rows); }
        if (dscroll < 0) { dscroll = 0; }
    }
    function moveRow(d) {
        var rows = rowsFor(cur()).rows, i = drow < 0 ? firstRow(rows) : drow;
        i += d; while (i >= 0 && i < rows.length && rows[i].sec) { i += d; }
        if (i >= 0 && i < rows.length) { drow = i; } else if (drow < 0) { drow = firstRow(rows); }
        fitRow(rows);
    }
    function rowHtml(r, sel) {
        if (r.sec) { return '<div class="sh-sec">' + esc(r.sec) + '</div>'; }
        return '<div class="sh-row' + (sel ? ' sel' : '') + '"><span class="ri">' + icon(r.ic, 20, '#8b949e', 2) + '</span><span class="rl">' + esc(r.l) + '</span><span class="rv">' + r.v + '</span></div>';
    }
    function btnHtml(a, label, ic, cls, focusOn) { return '<span class="sh-btn' + (cls ? ' ' + cls : '') + (focusOn ? ' focus' : '') + '" data-a="' + a + '">' + icon(ic, 22, '#e6edf3', 2.2) + esc(label) + '</span>'; }
    function detailHtml() {
        var s = cur(), o, h, dt, a, i, lab, ic, cls, st, mx;
        if (!s) { return ''; }
        o = model(s, false);
        h = '';
        if (showLog) {
            h += '<div class="sh-logw"><div class="sh-log" id="sh-logbox">' + esc(logText || 'Loading log...') + '</div></div>';
        } else {
            dt = rowsFor(s);
            if (showRaw) { h += '<div class="sh-raw">' + esc(dt.raw.length ? dt.raw.join('\n') : '(no other fields)') + '</div>'; }
            else {
                fitRow(dt.rows); mx = sumH(dt.rows, dscroll, dt.rows.length - 1) > AVAIL;
                st = '';
                for (i = dscroll; i < dt.rows.length; i++) { st += rowHtml(dt.rows[i], i === drow); }
                h += '<div class="sh-rows">' + st + '</div><div class="sh-fade"></div>';
                if (dscroll > 0) { h += '<div class="sh-more up">▲</div>'; }
                h += '<div class="sh-more dn">' + (mx ? '▼' : '') + '</div>';
            }
        }
        a = actions(); h += '<div class="sh-bar">';
        for (i = 0; i < a.length; i++) {
            ic = a[i]; lab = ic === 'logs' ? 'Logs' : ic === 'restart' ? 'Restart' : ic === 'ack' ? 'Ack' : ic === 'raw' ? 'Advanced' : ''; cls = '';
            if (ic === 'restart') { cls = 'warn'; if (confirmRestart) { lab = 'Confirm?'; } } else if (ic === 'ack') { cls = 'ok'; }
            if (ic === 'logs' && showLog) { lab = 'Status'; ic = 'tiles'; } else if (ic === 'raw' && showRaw) { lab = 'Status'; ic = 'tiles'; }
            h += btnHtml(a[i], lab, ic, cls, i === dfocus);
        }
        return h + (msg ? '<span class="sh-msg">' + esc(msg) + '</span>' : '') + '</div>';
    }
    function actions() { var s = cur(), a = ['logs']; if (s && s.restartable) { a.push('restart'); } if (s && s.color === 'yellow') { a.push('ack'); } if (!showLog) { a.push('raw'); } return a; }
    function slide(body) {
        var tr = body.getElementsByClassName('sh-track')[0], tgt = -off * STEP, f;
        if (!tr || !tr.style) { return; }
        f = function (px) { return 'translateX(' + px + 'px)'; };
        tr.style.webkitTransition = 'none'; tr.style.webkitTransform = f(shownPx); tr.style.transform = f(shownPx);
        if (shownPx !== tgt) {
            void tr.offsetWidth;
            tr.style.webkitTransition = '-webkit-transform .28s ease-out'; tr.style.transition = 'transform .28s ease-out';
            tr.style.webkitTransform = f(tgt); tr.style.transform = f(tgt);
        }
        shownPx = tgt;
    }
    function render() {
        if (!root) { return; }
        var hd = root.firstChild, body = hd.nextSibling, a = actions();
        if (dfocus >= a.length) { dfocus = a.length - 1; }
        hd.innerHTML = headHtml();
        body.innerHTML = view === 'list' ? listHtml() : detailHtml();
        if (view === 'list') { slide(body); }
        if (view === 'detail' && showLog) {
            window.setTimeout(function () { var q = document.getElementById('sh-logbox'); if (q) { q.scrollTop = q.scrollHeight - logScroll * 54; } }, 0);
        }
    }
    function poll() {
        xhr('GET', '/services', null, function (ok, t) {
            if (!root) { return; }
            if (ok) { try { state = JSON.parse(t); failed = 0; } catch (e) { failed = 1; } } else { failed = 1; }
            if (state && focus >= services().length) { focus = 0; off = 0; }
            render();
        });
    }
    function fetchLog() {
        var s = cur(); if (!s) { return; }
        logSvc = s.name;
        xhr('GET', '/logs?svc=' + s.name + '&lines=60', null, function (ok, t) {
            if (!root || !showLog || logSvc !== s.name) { return; }
            if (ok) { try { var j = JSON.parse(t); logText = j.exists ? j.lines.join('\n') : '(no log file)'; } catch (e) { logText = '(bad reply)'; } } else { logText = '(log unavailable)'; }
            render();
        });
    }
    function act(a) {
        var s = cur();
        if (a === 'back') { if (view === 'list') { close(); } else if (showLog) { act('logs'); } else { goList(); } return; }
        if (a === 'raw') { showRaw = !showRaw; dscroll = 0; drow = -1; render(); return; }
        if (a === 'logs') { showLog = !showLog; logText = ''; msg = ''; logScroll = 0; if (logT) { window.clearInterval(logT); logT = null; } if (showLog) { fetchLog(); logT = window.setInterval(fetchLog, LOG_MS); } render(); return; }
        if (a === 'ack') { xhr('POST', '/ack', 'svc=' + s.name, function (ok) { msg = ok ? 'Acknowledged' : 'Ack failed'; poll(); }); return; }
        if (a === 'restart') {
            if (!confirmRestart) { confirmRestart = true; msg = 'Press Restart again to confirm'; render(); return; }
            confirmRestart = false; msg = 'Restarting...';
            xhr('POST', '/restart', 'svc=' + s.name, function (ok, t, c) { msg = ok ? 'Restart requested' : (c === 409 ? 'Busy, try later' : c === 429 ? 'Too soon, wait' : 'Restart failed'); poll(); });
            render();
        }
    }
    function goList() { view = 'list'; showLog = false; showRaw = false; confirmRestart = false; msg = ''; if (logT) { window.clearInterval(logT); logT = null; } render(); }
    function goDetail() { if (!cur()) { return; } view = 'detail'; dfocus = 0; dscroll = 0; drow = -1; showLog = false; showRaw = false; confirmRestart = false; msg = ''; render(); }
    function moveFocus(f) {
        var n = services().length;
        if (!n) { return; }
        focus = f;
        if (focus < off) { off = focus; } if (focus > off + PAGE - 1) { off = focus - PAGE + 1; }
        if (off > n - PAGE) { off = n - PAGE; } if (off < 0) { off = 0; }
    }

    function key(action) {
        var n = services().length;
        if (view === 'list') {
            if (action === 'back') { close(); return; }
            if (action === 'select') { goDetail(); return; }
            if (!n) { return; }
            if (action === 'rotateRight') { moveFocus((focus + 1) % n); }
            else if (action === 'rotateLeft') { moveFocus((focus - 1 + n) % n); }
            else if (action === 'right' || action === 'down') { if (focus + 1 < n) { moveFocus(focus + 1); } }
            else if (action === 'left' || action === 'up') { if (focus > 0) { moveFocus(focus - 1); } }
            render(); return;
        }
        var a = actions();
        if (action === 'back') { if (showLog) { act('logs'); } else { goList(); } return; }
        if (action === 'select') { act(a[dfocus]); return; }
        confirmRestart = false; if (msg === 'Press Restart again to confirm') { msg = ''; }
        if (action === 'right' || action === 'rotateRight') { dfocus = (dfocus + 1) % a.length; }
        else if (action === 'left' || action === 'rotateLeft') { dfocus = (dfocus - 1 + a.length) % a.length; }
        else if (showLog && (action === 'up' || action === 'down')) { logScroll += action === 'up' ? 1 : -1; if (logScroll < 0) { logScroll = 0; } }
        else if (!showRaw && (action === 'up' || action === 'down')) { moveRow(action === 'down' ? 1 : -1); }
        render();
    }

    var KEYS = { 37: 'left', 39: 'right', 38: 'up', 40: 'down', 13: 'select', 77: 'rotateRight', 78: 'rotateLeft', 27: 'back' };
    /* Khi overlay mo ta nuot phim (stopImmediatePropagation: ca listener khac tren window, vd. mzd-tweaks, lan handler goc); dong thi ta go listener. */
    function eat(e) { e.preventDefault(); if (e.stopImmediatePropagation) { e.stopImmediatePropagation(); } else { e.stopPropagation(); } }
    function onDown(e) {
        if (!root) { return; }
        var c = e.keyCode || e.which, a = KEYS[c];
        if (c === 8) { eat(e); return; }   /* Back thuc su xu ly khi nha phim */
        if (!a) { return; }
        eat(e);
        if (a !== 'back') { key(a); }
    }
    function onUp(e) {
        if (!root) { return; }
        var c = e.keyCode || e.which;
        if (c === 8 || c === 27) { eat(e); key('back'); } else if (KEYS[c]) { eat(e); }   /* keyup cua phim da nuot o keydown cung bi nuot */
    }
    var ty = null, tx = null;
    function onTS(e) { var t = e.touches && e.touches[0]; ty = t ? t.clientY : null; tx = t ? t.clientX : null; }
    function onTM(e) {
        var t = e.touches && e.touches[0], dy, rows, st = 0;
        if (t && tx !== null && view === 'list' && services().length) {
            if (tx - t.clientX > 60) { tx = t.clientX; if (focus + 1 < services().length) { moveFocus(focus + 1); render(); } e.preventDefault(); }
            else if (t.clientX - tx > 60) { tx = t.clientX; if (focus > 0) { moveFocus(focus - 1); render(); } e.preventDefault(); }
            return;
        }
        if (!t || ty === null || view !== 'detail' || showLog || showRaw || !cur()) { return; }
        dy = ty - t.clientY; rows = rowsFor(cur()).rows;
        while (dy >= ROWH / 2 && dscroll < maxScroll(rows)) { dscroll++; dy -= ROWH; ty -= ROWH; st = 1; }
        while (dy <= -ROWH / 2 && dscroll > 0) { dscroll--; dy += ROWH; ty += ROWH; st = 1; }
        if (st) { if (drow < dscroll) { drow = dscroll; } e.preventDefault(); render(); }
    }
    function onClick(e) {
        var t = e.target, d, n = services().length;
        while (t && t !== root) {
            d = t.getAttribute && t.getAttribute('data-i');
            if (d !== null && d !== undefined && d !== '') { focus = Number(d); moveFocus(focus); goDetail(); return; }
            d = t.getAttribute && t.getAttribute('data-n');
            if (d) { if (d === 'exit') { close(); } else if (n) { moveFocus(d === 'next' ? Math.min(n - 1, focus + 1) : Math.max(0, focus - 1)); render(); } return; }
            d = t.getAttribute && t.getAttribute('data-a');
            if (d) { var a = actions(), i; for (i = 0; i < a.length; i++) { if (a[i] === d) { dfocus = i; } } act(d); return; }
            t = t.parentNode;
        }
    }

    function open() {
        if (root) { return; }
        if (!document.getElementById('syshealth-css')) {
            var l = document.createElement('link'); l.id = 'syshealth-css'; l.rel = 'stylesheet'; l.type = 'text/css'; l.href = 'apps/syshealth/syshealth.css';
            (document.head || document.documentElement).appendChild(l);
        }
        root = el('div'); root.id = 'syshealth';
        root.appendChild(el('div', 'sh-title')); root.appendChild(el('div', 'sh-body'));
        document.body.appendChild(root);
        root.addEventListener('click', onClick, false);
        root.addEventListener('touchstart', onTS, false); root.addEventListener('touchmove', onTM, false);
        window.addEventListener('keydown', onDown, true); window.addEventListener('keyup', onUp, true);
        view = 'list'; focus = 0; off = 0; shownPx = 0; failed = 0; render(); poll();
        pollT = window.setInterval(poll, POLL_MS);
    }
    function close() {
        if (!root) { return; }
        if (pollT) { window.clearInterval(pollT); pollT = null; }
        if (logT) { window.clearInterval(logT); logT = null; }
        window.removeEventListener('keydown', onDown, true); window.removeEventListener('keyup', onUp, true);
        if (root.parentNode) { root.parentNode.removeChild(root); }
        root = null; showLog = false;
    }
    window.SysHealth = { open: open, close: close };
}());
