/* System Health GUI (ES5, 800x480). Nap boi khoi chen trong systemApp.js; noi chuyen voi health_svc 127.0.0.1:47670.
 * Phim: mui ten/nui xoay di chuyen, Enter/chon = mo/bam, Back (27/8) = lui. Cam ung: cham. Hinh ve = PNG sprite dac (khong SVG, khong alpha, khong scale). */
(function () {
    'use strict';
    var BASE = 'http://127.0.0.1:47670', POLL_MS = 2000, LOG_MS = 4000, PAGE = 4, STEP = 195;
    var shownPx = 0, root = null, state = null, view = 'list', focus = 0, off = 0, dfocus = 0, confirmRestart = false, showRaw = false, drow = -1;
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

    /* ---------- hinh: PNG sprite DAC (RGB, khong alpha), sinh boi scripts/gen_icon_png.py ----------
       Moi nen (card c / card focus f / the t / trang p / nut b,bf,bw,bwf,bo / chip ch) co 1 bien the; JS chon theo nen hien tai.
       Khong SVG, khong scale, khong border-radius (nhu GUI goc Mazda). */
    /*SPR-BEGIN*/
    var IMGS = {icons:{'123|green|c':'heart','123|green|f':'heart','123|grey|c':'heart','123|grey|f':'heart','123|red|c':'heart','123|red|f':'heart','123|yellow|c':'heart','123|yellow|f':'heart','14|dim|ch':'road gps ack','14|ok|bo':'road gps ack','20|dim|f':'nav road bt phone chip heart logs restart ack gps lane sw car clock','20|dim|p':'nav road bt phone chip heart logs restart ack gps lane sw car clock','20|green|t':'nav road bt phone chip heart gear','20|grey|t':'nav road bt phone chip heart gear','20|red|t':'nav road bt phone chip heart gear','20|yellow|t':'nav road bt phone chip heart gear','22|btn|b':'back logs raw tiles','22|btn|bf':'logs raw tiles','22|btn|bo':'ack','22|btn|bw':'restart','22|btn|bwf':'restart','43|blue|c':'bt','43|blue|f':'bt','43|gblue|c':'bt','43|gblue|f':'bt','49|off|c':'road','49|off|f':'road','78|off|c':'nav road bt phone chip gear heart','78|off|f':'nav road bt phone chip gear heart','92|bad|c':'chip','92|bad|f':'chip','92|ok|c':'chip','92|ok|f':'chip'},arrows:{'34|f':'none dest uL uR tL tR r-150 r-120 r-90 r-60 r-30 r0 r30 r60 r90 r120 r150 o0 o30 o60 o90 o120 o150 o180 o210 o240 o270 o300 o330','34|p':'none dest uL uR tL tR r-150 r-120 r-90 r-60 r-30 r0 r30 r60 r90 r120 r150 o0 o30 o60 o90 o120 o150 o180 o210 o240 o270 o300 o330','56|c':'none r0','56|f':'none r0','88|c':'none dest uL uR tL tR r-150 r-120 r-90 r-60 r-30 r0 r30 r60 r90 r120 r150 o0 o30 o60 o90 o120 o150 o180 o210 o240 o270 o300 o330','88|f':'none dest uL uR tL tR r-150 r-120 r-90 r-60 r-30 r0 r30 r60 r90 r120 r150 o0 o30 o60 o90 o120 o150 o180 o210 o240 o270 o300 o330'},lanes:{'24|off':'00 01 02 04 08 10 20 40 80 03 05 06 07 09 11 21 22 23','24|on':'00 01 02 04 08 10 20 40 80 03 05 06 07 09 11 21 22 23','28|off':'00 01 02 04 08 10 20 40 80 03 05 06 07 09 11 21 22 23','28|on':'00 01 02 04 08 10 20 40 80 03 05 06 07 09 11 21 22 23'},signs:{'32':'r_f r_p n_f n_p','56':'r_c r_f n_c n_f'}};
/*SPR-END*/
    var IMGDIR = 'apps/syshealth/img/';
    /* moi anh = 1 file PNG rieng, hien o kich thuoc nguyen (background-position 0 0); IMGS liet ke file nao co that (bang sinh boi scripts/gen_icon_png.py) */
    function imgFile(sh, key, name) {
        var p = key.split('|');
        return sh === 'icons' ? 'sign_ic_' + name + '_' + p[0] + '_' + p[1] + '_' + p[2] : sh === 'arrows' ? 'sign_ar_' + name + '_' + p[0] + '_' + p[1]
            : sh === 'lanes' ? 'sign_ln_' + p[0] + '_' + p[1] + '_' + name : 'sign_sg_' + name + '_' + key;
    }
    function spr(sh, key, name, extra, inner) {
        var T = IMGS[sh], z, size;
        if (!T || !T[key] || (' ' + T[key] + ' ').indexOf(' ' + name + ' ') < 0) { return ''; }
        z = Number(key.split('|')[0]);
        size = extra && extra.size ? extra.size : z;
        return '<span class="sh-i' + (extra && extra.cls ? ' ' + extra.cls : '') + '" style="width:' + size + 'px;height:' + size + 'px;background:url(' + IMGDIR + imgFile(sh, key, name) + '.png) no-repeat 0 0' + (size !== z ? ';background-size:' + size + 'px ' + size + 'px' : '') + (extra && extra.css ? ';' + extra.css : '') + '">' + (inner || '') + '</span>';
    }
    /* nen hien tai khi dung HTML (c card, f card focus, t tile, p trang, b/bf/bw/bwf/bo nut, ch chip); icon/bien toc do chon bien the theo nen */
    var BGC = 'c', IXD = null;
    var FGMAP = { '#4cd27a': ['green'], '#f0b43c': ['yellow'], '#ff6b6b': ['red'], '#6b7076': ['grey'], '#9aa0a6': ['grey'], '#3fb950': ['ok', 'green'], '#f85149': ['bad', 'red'], '#8b949e': ['dim'], '#6e7681': ['gblue', 'dim'], '#58a6ff': ['blue'], '#484f58': ['off'], '#e6e6e6': ['btn'], '#e6edf3': ['btn'] };
    function iconIndex() {
        var k, p, o = {};
        if (IXD) { return IXD; }
        for (k in IMGS.icons) { if (IMGS.icons.hasOwnProperty(k)) { p = k.split('|'); (o[p[1] + '|' + p[2]] = o[p[1] + '|' + p[2]] || []).push({ k: k, z: Number(p[0]), n: ' ' + IMGS.icons[k] + ' ' }); } }
        IXD = o; return o;
    }
    function icon(name, size, fg) {
        var f = FGMAP[fg] || ['grey', 'dim'], i, j, l, best = null, ix = iconIndex();
        for (i = 0; i < f.length && !best; i++) {
            l = ix[f[i] + '|' + BGC] || [];
            for (j = 0; j < l.length; j++) { if (l[j].n.indexOf(' ' + name + ' ') >= 0 && (!best || Math.abs(l[j].z - size) < Math.abs(best.z - size))) { best = l[j]; } }
        }
        return best ? spr('icons', best.k, name) : '';
    }
    function chipIcon(name, on) { var o = BGC, r; BGC = on ? 'bo' : 'ch'; r = icon(name, 14, on ? '#3fb950' : '#8b949e'); BGC = o; return r; }
    function nearest(list, z) { var i, best = list[0]; z = Math.round(z); for (i = 0; i < list.length; i++) { if (Math.abs(list[i] - z) < Math.abs(best - z)) { best = list[i]; } } return best; }
    /* bien toc do: sprite nen phang (bg = c|f|p) + so la text HTML */
    var SIGN_Z = 56, SIGN_ROW_Z = 32;   /* 56 cho the (nen c/f); 32 cho hang chi tiet (nen p/f) */
    function sign(limit, size) {
        var n = num(limit), row = size !== undefined && size <= SIGN_ROW_Z, z = row ? SIGN_ROW_Z : SIGN_Z, none = (n < 5 || n > 200), fs, css, bg = BGC === 'f' ? 'f' : (row ? 'p' : 'c');
        fs = Math.round(z * (none ? 0.34 : (n > 99 ? 0.31 : 0.38)));
        css = 'line-height:' + z + 'px;text-align:center;overflow:hidden;font-family:Tipperary,Arial,sans-serif;font-weight:bold;font-size:' + fs + 'px;color:' + (none ? '#6b7076' : '#222');
        return spr('signs', String(z), (none ? 'n_' : 'r_') + bg, { cls: 'sh-sign', css: css }, none ? '--' : String(n));
    }
    function qrot(r) { r = Math.round(r / 30) * 30; return r < -150 ? -150 : r > 150 ? 150 : r; }
    /* mui ten re (o vuong dac): ev=turn_event (3 slight, 4 turn, 5 sharp, 6 U, 13 roundabout, 14 straight, 19 dest), side 1=L 2=R, ang=turn_angle */
    function arrow(ev, side, ang, size) {
        var a = Math.abs(num(ang)), sd = (side === 1 ? -1 : 1), nm, z;
        if (!ev) { nm = 'none'; }
        else if (ev === 19) { nm = 'dest'; }
        else if (ev === 13) { nm = 'o' + ((((Math.round(num(ang) / 30) * 30) % 360) + 360) % 360); }
        else if (ev === 6) { nm = side === 2 ? 'uR' : 'uL'; }
        else if (side !== 1 && side !== 2) { nm = 'r0'; }
        else if (ev === 5) { nm = 'r' + qrot(sd * (a > 100 ? a : 125)); }
        else if (ev === 3) { nm = 'r' + qrot(sd * (a >= 15 && a <= 70 ? a : 40)); }
        else if (ev === 14 || ev === 1 || ev === 9 || ev === 10) { nm = 'r' + qrot(sd * 22); }
        else { nm = side === 1 ? 'tL' : 'tR'; }
        z = nearest([34, 56, 88], size);
        return spr('arrows', z + '|' + (BGC === 'f' ? 'f' : (z === 34 ? 'p' : 'c')), nm);
    }
    function laneDecode(hex, count) { var out = [], i; hex = String(hex || ''); for (i = 0; i + 1 < hex.length && out.length < (count || 0) && out.length < 12; i += 2) { out.push(parseInt(hex.substr(i, 2), 16) || 0); } return out; }
    /* bitmask huong lan (bit0 thang,1 trai,2 phai,3 chech trai,4 chech phai,5 quay dau,6 gat trai,7 gat phai) -> khoa mui ten co san.
     * Bo dan: gat->trai/phai, chech->trai/phai, roi bo quay dau; con lai chi la tap con {thang,trai,phai} (deu co san). */
    var LANE_OK = ' 00 01 02 04 08 10 20 40 80 03 05 06 07 09 11 21 22 23 ';
    function laneKey(m) { return (m < 16 ? '0' : '') + m.toString(16); }
    function laneGlyph(mask) {
        var m = Number(mask) & 255, k = laneKey(m);
        if (LANE_OK.indexOf(' ' + k + ' ') >= 0) { return k; }
        if (m & 0xC0) { m = (m & 0x3F) | ((m & 0x40) ? 2 : 0) | ((m & 0x80) ? 4 : 0); k = laneKey(m); if (LANE_OK.indexOf(' ' + k + ' ') >= 0) { return k; } }
        if (m & 0x18) { m = (m & 0xE7) | ((m & 0x08) ? 2 : 0) | ((m & 0x10) ? 4 : 0); k = laneKey(m); if (LANE_OK.indexOf(' ' + k + ' ') >= 0) { return k; } }
        return laneKey(m & 0xDF);
    }
    /* o lan = 1 PNG dac (nen xanh neu duoc chon + cac mui ten theo bitmask); z=28 hoac 20 */
    function laneCells(dirs, rec, z, size) {
        var i, o = '';
        for (i = 0; i < dirs.length; i++) { o += spr('lanes', z + '|' + ((rec & (1 << i)) !== 0 ? 'on' : 'off'), laneGlyph(dirs[i]), { css: 'margin-right:2px', size: size }); }
        return o;
    }
    function laneStrip(dirs, rec) { return laneCells(dirs, rec, dirs.length <= 5 ? 28 : 24); }
    function laneRow(dirs, rec) { return laneCells(dirs, rec, 24); }
    function vietmapLanes(m) {
        var hex = String(m.lane_dirs || '');
        return num(m.link) && /^0x(?:[0-9a-f]{2}){1,9}$/i.test(hex) ? laneDecode(hex.substr(2), 9) : [];
    }
    function navLanes(m) {
        var hex = String(m.lanes || ''), marks = [], i, b, da = null, l = services(), dirs = [], rec = 0, d;
        for (i = 0; i + 1 < hex.length && marks.length < 8; i += 2) { b = parseInt(hex.substr(i, 2), 16) || 0; if (!b) { break; } marks.push(b); }
        if (!marks.length) { return null; }
        if (m.lanes_owner === 'lane') { for (i = 0; i < l.length; i++) { if (l[i].name === 'drive_assist_svc') { da = l[i].mode || null; } } }
        if (da && num(da.lane_count) === marks.length) { dirs = laneDecode(da.lane_dirs, marks.length); }
        if (m.lanes_owner === 'vietmap') {
            for (i = 0; i < l.length; i++) { if (l[i].name === 'btle_svc') { da = vietmapLanes(l[i].mode || {}); if (da.length === marks.length) { dirs = da; } } }
        }
        for (i = 0; i < marks.length; i++) { d = dirs[i] || 1; dirs[i] = d; if (marks[i] === 1) { rec |= (1 << i); } }
        return laneRow(dirs, rec);
    }
    /* thanh lan khi khong co huong: o phang bang CSS (khong anh) */
    function laneBar(hex) {
        var n = [], i, b, o = '';
        hex = String(hex || '');
        for (i = 0; i + 1 < hex.length && n.length < 12; i += 2) { b = parseInt(hex.substr(i, 2), 16) || 0; if (!b) { break; } n.push(b); }
        if (!n.length) { return '<span style="display:inline-block;width:80px;height:3px;background:#3a3e44"></span>'; }
        for (i = 0; i < n.length; i++) { o += '<span style="display:inline-block;width:12px;height:16px;margin-right:4px;background:' + (n[i] === 1 ? '#5aa2ff' : '#2e3237') + '"></span>'; }
        return o;
    }

    /* ---------- tinh toan gia tri ---------- */
    function unitName(u) { if (u === undefined || u === '') { return ''; } if (/^\d+$/.test(String(u))) { return UNIT[Number(u)] || ''; } return String(u); }
    /* /hud/snapshot dist = gia tri*10 (don vi Mazda 1 m,2 mi,3 km,4 yd,5 ft); so_disp_dist = gia tri*1000 (don vi proto 1 m,2/3 km,4/5 mi,6 ft) */
    function tenths(t) { return t % 10 === 0 ? String(t / 10) : (t / 10).toFixed(1); }
    function navDist(d, u) { var n = Number(d), k = Number(u); if (d === undefined || d === '' || isNaN(n)) { return { num: '--', unit: '' }; } return { num: tenths(Math.round(n)), unit: unitName(u === undefined ? '' : (k === 1 || k === 2 || k === 3 || k === 4 || k === 5 ? k : '')) }; }
    function cpDist(d, u) { var n = Number(d), k = Number(u), P = { 1: 'm', 2: 'km', 3: 'km', 4: 'mi', 5: 'mi', 6: 'ft' }; if (d === undefined || d === '' || isNaN(n)) { return { num: '--', unit: '' }; } return { num: tenths(Math.round(n / 100)), unit: P[k] || '' }; }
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
            o.vis = rr(H - 28 * k, arrow(ev, sd, an, 88, '#e6edf3') + '<span style="display:inline-block;width:6px"></span>' + sign(m.limit)) + rr(28 * k, (navLanes(m) || laneBar(m.lanes, 130 * k, 20 * k)));
            du = navDist(m.dist, m.unit); o.num = du.num; o.unit = du.unit;
            o.status = m.nav_owner ? 'Nav: ' + m.nav_owner : 'No route'; o.sub = m.street || '';
        } else if (n === 'drive_assist_svc') {
            o.icon = 'road'; lanes = laneDecode(m.lane_dirs, num(m.lane_count)); rec = has(m.lane_rec) ? num(m.lane_rec) : 0;
            pk = num(m.fix_age_s);
            o.vis = rr(H * 0.58, lanes.length ? laneStrip(lanes, rec, Math.min(lanes.length * 36 * k, 160 * k), H * 0.52) : icon('road', 44 * k, '#484f58', 1.6))
                + rr(H * 0.42, sign(has(m.limit) ? m.limit : m.match_val) + '<span class="sh-chip' + (m.fix_age_s >= 0 && pk < 3 ? ' on' : '') + '">' + chipIcon('gps', m.fix_age_s >= 0 && pk < 3) + (m.fix_age_s >= 0 ? pk + 's' : 'No fix') + '</span>');
            if (num(m.lane_count) > 0) { o.num = String(num(m.lane_dist_m)); o.unit = 'm'; o.status = 'Lane ahead'; } else { o.num = '--'; o.status = 'No lane'; }
            o.sub = (m.source ? String(m.source).toUpperCase() : '') + (has(m.speed_kmh) ? ' \u00b7 ' + m.speed_kmh + ' km/h' : '');
        } else if (n === 'btle_svc') {
            o.icon = 'bt'; up = num(m.link) ? 1 : 0;
            lanes = vietmapLanes(m);
            o.vis = rr(100, arrow(num(m.turn_event), num(m.turn_side), m.turn_angle, 88, '#e6edf3')) + rr(lanes.length ? 62 : 66, icon('bt', 43, up ? '#58a6ff' : '#6e7681', 2.2) + '<span style="display:inline-block;width:10px"></span>' + sign(m.limit));
            if (lanes.length) { o.vis += rr(28, laneCells(lanes, 0, 24, lanes.length > 6 ? 16 : 24)); }
            d = num(m.ndist); if (m.ndist === undefined || isNaN(d) || d < 0 || d >= 4294967295) { o.num = ''; o.hideNum = 1; } else if (d >= 1000) { o.num = String(Math.round(d / 100) / 10); o.unit = 'km'; } else { o.num = String(d); o.unit = 'm'; }
            o.status = up ? 'Link up' : 'Link down'; o.sub = m.street ? m.street : (has(m.nav_age_s) ? 'Packet ' + m.nav_age_s + ' s ago' : '');
        } else if (n === 'carplay') {
            o.icon = 'phone'; up = num(m.so_session) || num(m.so_up);
            o.vis = rr(H, arrow(num(m.so_have_nav) ? num(m.so_turn_event) : 0, num(m.so_turn_side), m.so_turn_angle, 100 * k, '#e6edf3'));
            if (num(m.so_have_nav)) { du = cpDist(m.so_disp_dist, m.so_disp_unit); o.num = du.num; o.unit = du.unit; } else { o.num = '--'; }
            o.status = num(m.so_session) ? 'Session on' : (num(m.so_up) ? 'Idle' : 'Not loaded');
            o.sub = (m.so_road || '') || (has(m.so_nav_age_ms) ? 'Data ' + fmtMs(m.so_nav_age_ms) : '');
        } else if (n === 'usercfg') {
            o.icon = 'gear'; var src = String(m.source || '-').toLowerCase(), bc = { waze: ['#5ac8fa', '#17323d'], hkt: ['#b39ddb', '#2a2438'] }, bs = bc[src] || ['#9aa0a6', '#25282c'];
            o.vis = rr(H * 0.4, '<span class="sh-badge" style="background:' + bs[1] + ';color:' + bs[0] + ';font-size:' + (26 * k) + 'px;height:' + (44 * k) + 'px;line-height:' + (44 * k) + 'px">' + esc(src.toUpperCase()) + '</span>')
                + rr(H * 0.2, '<span class="sh-chip' + (num(m.fallback) ? ' on' : '') + '">' + chipIcon('road', num(m.fallback)) + 'Secondary: ' + yn(m.fallback) + '</span>')
                + rr(H * 0.2, '<span class="sh-chip' + (num(m.alert) > 1 ? ' on' : '') + '">' + chipIcon('ack', num(m.alert) > 1) + 'Alert: ' + esc(alertLabel(m)) + (num(m.alertfailed) ? ' (unchanged)' : '') + '</span>');
            o.num = srcName(m.source).toUpperCase(); o.status = 'Secondary source'; o.sub = num(m.autostreet) ? 'Auto street on' : 'Auto street off';
        } else if (n === 'btle_shim') {
            o.icon = 'chip'; up = num(s.lib_loaded);
            o.vis = rr(H, icon('chip', 82 * k, up ? '#3fb950' : '#f85149', 1.7));
            o.num = String(num(s.crash)); o.unit = num(s.crash) === 1 ? 'crash' : 'crashes'; o.status = up ? 'Loaded' : 'Not loaded'; o.sub = up ? (num((s.mode || {}).shim_starting) ? 'Starting (health check)' : 'Preload in bds') : (s.note || ''); o.keep = 1;
        } else {
            o.icon = 'heart'; o.vis = rr(H, icon('heart', 110 * k, c, 1.8)); o.num = fmtUp(s.uptime_s); o.status = 'Healthy'; o.sub = 'Uptime';
        }
        if (s.note && n !== 'btle_shim' && s.color !== 'green') { o.status = s.note; }
        if (s.color === 'red' && !o.keep && o.status === '') { o.status = 'Error'; }
        return o;
    }

    /* ---------- the (DOM dung 1 lan, chi cap nhat node thay doi) ---------- */
    var DASH = '\u2014';
    function short(l) { return String(l).replace(/^Navigation /, 'Nav ').replace(/ shim.*$/, ' shim').replace(/\s*\(.*$/, ''); }
    function safeModel(s, big) {
        try { return model(s, big); } catch (e) { return { icon: 'heart', num: DASH, unit: '', status: String(s && s.state || DASH), sub: '', vis: '' }; }
    }
    function headHtml() {
        var s = view === 'detail' ? cur() : null, o = s ? safeModel(s, false) : null, col = s ? (s.color || 'grey') : 'green';
        return (s ? '<span class="sh-btn sh-hb" data-a="back">' + (BGC = 'b', icon('back', 22, '#e6e6e6')) + '</span>' : '') + '<span class="sh-tile sh-ht' + (s ? '' : ' nb') + '">' + (BGC = 't', (s ? icon(o.icon, 20, COL[col] || '#9aa0a6') : icon('heart', 20, '#4cd27a'))) + '</span><span class="sh-tx' + (s ? '' : ' nb') + '"><span class="sh-hero">' + (s ? esc(s.label || s.name) + '<span class="sh-sd in ' + col + '"></span>' : 'System Health') + '</span></span>' + (s ? '<span class="sh-cp big ' + col + ' sh-hc">' + esc(o.status || s.state || DASH) + '</span>' : '');
    }
    var failName = null, ERRS = [];
    function cardInner(s, foc) {
        if (failName !== null && s && s.name === failName) { throw new Error('injected'); }
        var o, col = s.color || 'grey', tile;
        BGC = foc ? 'f' : 'c'; o = safeModel(s, true); BGC = 't'; tile = icon(o.icon, 20, COL[col] || '#9aa0a6'); BGC = 'c';
        return '<span class="sh-sd ' + col + '"></span><div class="sh-ch"><span class="sh-tile">' + tile + '</span><span class="sh-ct">' + esc(short(s.label || s.name || DASH)) + '</span></div>'
            + '<div class="sh-vis">' + o.vis + '</div><div class="sh-num">' + (o.hideNum ? '' : '<b>' + esc(o.num === '' || o.num === undefined || o.num === '--' ? DASH : o.num) + '</b>' + (o.unit ? '<i>' + esc(o.unit) + '</i>' : '')) + '</div>'
            + '<div class="sh-stat">' + esc(o.status || DASH) + '</div><div class="sh-sub">' + esc(o.sub) + '</div>';
    }
    function cardCls(s, i) { return 'sh-card ' + (s ? (s.color || 'grey') : 'hide') + (s && i === focus ? ' focus' : ''); }
    function byCls(p, c) { var r = [], k, q = p.getElementsByClassName(c); for (k = 0; k < q.length; k++) { r.push(q[k]); } return r; }
    var L = null;   /* tham chieu node cua man list */
    /* PAGE o (slot) co dinh, KHONG BAO GIO dich chuyen/ra ngoai view; slot k hien service off+k. */
    function buildList(body) {
        var l = services(), i, h = '<div class="sh-view">', d = '';
        for (i = 0; i < PAGE; i++) { h += '<div class="sh-card hide" data-i="" style="left:' + (i * STEP + 4) + 'px"></div>'; }
        for (i = 0; i < l.length; i++) { d += '<span></span>'; }
        h += '</div><div class="sh-fade-l"></div><div class="sh-fade-r"></div><div class="sh-dots">' + d + '</div>';
        body.innerHTML = h;
        L = { cards: byCls(body, 'sh-card'), dots: byCls(body, 'sh-dots')[0].getElementsByTagName('span'), fl: byCls(body, 'sh-fade-l')[0], fr: byCls(body, 'sh-fade-r')[0], sig: [], idx: [], cls: [], names: names() };
    }
    function names() { var l = services(), i, a = []; for (i = 0; i < l.length; i++) { a.push(l[i].name); } return a.join(','); }
    function updateList() {
        var l = services(), n = l.length, i, k, sg, cl, si, sv;
        for (k = 0; k < PAGE; k++) {
            i = off + k; sv = i < n ? l[i] : null; sg = '';
            if (sv) {
                try { sg = cardInner(sv, i === focus); } catch (e) {
                    sg = '<div class="sh-ch"><span class="sh-ct">' + esc(String(sv.label || sv.name || DASH)) + '</span></div><div class="sh-stat">' + esc(String(sv.state || sv.note || DASH)) + '</div><div class="sh-sub">render error: ' + esc(String(e && e.message)) + '</div>';
                    if (ERRS.length < 10) { ERRS.push(String(e && e.message)); }
                }
            }
            si = sv ? String(i) : '';
            if (L.idx[k] !== si) { L.idx[k] = si; L.cards[k].setAttribute('data-i', si); }
            if (L.sig[k] !== sg) { L.sig[k] = sg; L.cards[k].innerHTML = sg; }
            cl = cardCls(sv, i);
            if (L.cls[k] !== cl) { L.cls[k] = cl; L.cards[k].className = cl; }
        }
        for (i = 0; i < n; i++) {
            cl = i === focus ? 'on' : '';
            if (L.dots[i].className !== cl) { L.dots[i].className = cl; }
        }
        cl = off > 0 ? 'block' : 'none'; if (L.fls !== cl) { L.fls = cl; L.fl.style.display = cl; }
        cl = off + PAGE < n ? 'block' : 'none'; if (L.frs !== cl) { L.frs = cl; L.fr.style.display = cl; }
    }

    /* ---------- chi tiet ---------- */
    var SEV = { 1: 'Depart', 3: 'Slight', 4: 'Turn', 5: 'Sharp', 6: 'U-turn', 9: 'Fork', 10: 'Merge', 13: 'Roundabout', 14: 'Straight', 19: 'Arrive' };
    function turnName(ev, side) {
        if (!ev) { return 'None'; }
        if (ev === 14 || ev === 19) { return SEV[ev]; }
        return (SEV[ev] || 'Turn') + (side === 1 ? ' left' : side === 2 ? ' right' : '');
    }
    function alertLabel(m) {
        var a = num(m.alert), L = { 1: 'Off', 2: 'Visual', 3: 'Audio & Visual' };
        return L[a] || '\u2014';
    }
    function chip(t, tone) { return '<span class="sh-cp ' + (tone || '') + '">' + esc(t) + '</span>'; }
    function srcName(v) { var t = String(v || '').toLowerCase(); return t === 'hkt' ? 'HKT' : t === 'waze' ? 'Waze' : t ? t.charAt(0).toUpperCase() + t.substr(1) : '-'; }
    function ownerName(v) { return v ? srcName(v) : 'None'; }
    /* Secondary (splim) limit: matched value is always live; shown only when navhud picked it */
    function secState(m) {
        var l = services(), i, ow = '';
        for (i = 0; i < l.length; i++) { if (l[i].name === 'navigation_hud_svc' && l[i].mode) { ow = String(l[i].mode.limit_owner || ''); } }
        if (!(num(has(m.limit) ? m.limit : m.match_val) > 0)) { return 'no data'; }
        if (has(m.fallback) && !num(m.fallback)) { return 'secondary source disabled'; }
        if (ow === 'vietmap') { return 'hidden by Vietmap'; }
        if (ow === 'splim') { return 'shown'; }
        return 'no data';
    }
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
            if (def('dist')) { row('gps', 'Distance', esc(navDist(m.dist, m.unit).num + ' ' + navDist(m.dist, m.unit).unit), ['dist', 'unit']); }
            row('road', 'Street', esc(m.street || '-'), ['street']);
            row('car', 'Speed limit', function () { return sign(m.limit, 32); }, ['limit']);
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
            row('car', 'Matched limit', function () { return sign(has(m.limit) ? m.limit : m.match_val, 32); }, ['limit', 'match_val']);
            row('sw', 'Secondary limit', esc(secState(m)), []);
            if (def('way') && num(m.way) > 0) { row('road', 'Matched way', esc(String(m.way)), ['way']); }
            if (def('speed_kmh')) { row('car', 'Speed', esc(m.speed_kmh + ' km/h'), ['speed_kmh']); }
            if (def('heading')) { row('nav', 'Heading', esc(m.heading + '\u00b0'), ['heading']); }
            row('gps', 'GPS fix', num(m.fix_age_s) < 3 && num(m.fix_age_s) >= 0 ? chip('Fix ' + m.fix_age_s + ' s', 'green') : chip(num(m.fix_age_s) < 0 ? 'No fix' : 'Stale ' + m.fix_age_s + ' s', 'red'), ['fix_age_s']);
            lanes = laneDecode(m.lane_dirs, num(m.lane_count));
            sec('Lane guide');
            row('lane', 'Lanes ahead', lanes.length ? laneRow(lanes, def('lane_rec') ? num(m.lane_rec) : 0) : esc('None'), ['lane_dirs', 'lane_count', 'lane_rec']);
            if (lanes.length) { row('gps', 'Lane node in', esc(fmtM(m.lane_dist_m)), ['lane_dist_m']); }
            if (def('autostreet')) { row('sw', 'HUD layout', esc(m.autostreet), ['autostreet']); }
            sec('Data');
            row('sw', 'Secondary source', esc(srcName(m.source)), ['source']);
            if (def('fallback')) { row('sw', 'Secondary source enabled', chip(yn(m.fallback), num(m.fallback) ? 'green' : ''), ['fallback']); }
            if (def('idx')) { row('chip', 'Map file', esc(m.idx), ['idx']); }
        } else if (n === 'btle_svc') {
            row('bt', 'Link', num(m.link) ? chip('Connected', 'green') : chip('Down', 'red'), ['link']);
            if (def('nav_age_s')) { row('clock', 'Last packet', esc(agoS(m.nav_age_s)), ['nav_age_s']); }
            row('car', 'Speed limit', function () { return sign(m.limit, 32); }, ['limit']);
            ev = num(m.turn_event); sd = num(m.turn_side); row('nav', 'Next turn', arrow(ev, sd, m.turn_angle, 34, '#e6edf3') + '<span style="display:inline-block;width:8px"></span>' + esc(ev ? turnName(ev, sd) : 'None'), ['turn_event', 'turn_side', 'turn_angle', 'icon']);
            lanes = vietmapLanes(m);
            if (def('lane_dirs')) { row('lane', 'Lane guidance', lanes.length ? laneRow(lanes, 0) : esc('None'), ['lane_dirs']); }
            if (def('ndist')) { row('gps', 'Distance', esc(!(num(m.ndist) >= 0) || num(m.ndist) >= 4294967295 ? '-' : fmtM(m.ndist)), ['ndist']); }
            row('road', 'Street', esc(m.street || '-'), ['street']);
            if (def('vietmap_active')) { row('sw', 'Sending to HUD', chip(yn(m.vietmap_active), num(m.vietmap_active) ? 'green' : ''), ['vietmap_active']); }
        } else if (n === 'carplay') {
            row('phone', 'Session', num(m.so_session) ? chip('Active', 'green') : chip('Idle', ''), ['so_session']);
            row('chip', 'Library', num(m.so_up) ? chip('Loaded', 'green') : chip('Not loaded', 'red'), ['so_up']);
            ev = num(m.so_turn_event); sd = num(m.so_turn_side);
            row('nav', 'Next turn', arrow(num(m.so_have_nav) ? ev : 0, sd, m.so_turn_angle, 34, '#e6edf3') + ' ' + esc(num(m.so_have_nav) ? turnName(ev, sd) : 'None'), ['so_turn_event', 'so_turn_side', 'so_turn_angle', 'so_have_nav']);
            if (def('so_disp_dist')) { row('gps', 'Distance', esc(cpDist(m.so_disp_dist, m.so_disp_unit).num + ' ' + cpDist(m.so_disp_dist, m.so_disp_unit).unit), ['so_disp_dist', 'so_disp_unit']); }
            row('road', 'Road', esc(m.so_road || '-'), ['so_road']);
            sec('Link');
            if (def('so_nav_age_ms')) { row('clock', 'Data age', esc(ago(m.so_nav_age_ms)), ['so_nav_age_ms']); }
            if (def('so_puts_ok')) { row('ack', 'Frames sent', esc(String(m.so_puts_ok)), ['so_puts_ok']); }
            if (def('so_puts_fail')) { row('restart', 'Send failures', num(m.so_puts_fail) ? chip(String(m.so_puts_fail), 'red') : chip('0', 'green'), ['so_puts_fail']); }
        } else if (n === 'usercfg') {
            row('sw', 'Secondary source', chip(srcName(m.source), 'green'), ['source']);
            row('sw', 'Secondary source enabled', chip(yn(m.fallback), num(m.fallback) ? 'green' : ''), ['fallback']);
            row('sw', 'Auto street', num(m.autostreet) ? chip('On', 'green') : chip('Off', ''), ['autostreet']);
            row('ack', 'Speed alert', num(m.alert) >= 1 && num(m.alert) <= 3 ? chip(alertLabel(m), num(m.alert) > 1 ? 'green' : '') : chip('\u2014', ''), ['alert']);
            if (num(m.alertfailed)) { row('logs', 'Alert read', chip('unchanged', 'yellow'), ['alertfailed']); }
        } else if (n === 'btle_shim') {
            row('chip', 'Preload in bds', num(s.lib_loaded) ? chip('Loaded', 'green') : chip('Not loaded', 'red'));
            if (num(m.shim_starting)) { row('restart', 'Health check', chip('Starting', '')); }
            row('restart', 'Crashes', num(s.crash) ? chip(String(num(s.crash)), 'yellow') : chip('0', 'green'));
            if (def('btle_off')) { row('sw', 'Kill switch', chip(num(m.btle_off) ? 'Off (disabled)' : 'Armed', num(m.btle_off) ? 'yellow' : ''), ['btle_off']); }
        } else { row('heart', 'Health', chip('Running', 'green')); }
        if (s.note) { row('logs', 'Note', esc(s.note)); }
        sec('Process');
        row('clock', 'Uptime', esc(s.running ? fmtUp(s.uptime_s) : '-'));
        row('chip', 'Memory', esc(s.running ? fmtKb(s.rss_kb) : '-'));
        row('restart', 'Restarts', s.restarts ? chip(s.restarts + (s.since_restart_s !== undefined ? ' \u00b7 ' + fmtUp(s.since_restart_s) + ' ago' : ''), s.color === 'green' ? '' : 'yellow') : chip('0', 'green'));
        row('heart', 'Probe', esc(s.probe || '-'));
        row('sw', 'Process ID', esc(s.running ? String(s.pid) : '-'));
        if (s.instances > 1) { row('sw', 'Instances', chip(String(s.instances), 'yellow')); }
        for (k in m) { if (m.hasOwnProperty(k) && !used[k]) { raw.push(k + ' = ' + m[k]); } }
        raw.sort();
        return { rows: R, raw: raw };
    }
    var ROWH = 48, SECH = 30, AVAIL = 338, LOGSTEP = 54;
    function rh(r) { return r.sec ? SECH : ROWH; }
    /* logic cuon thuan (test bang node): layout cac dong, kep px, cuon de lo dong */
    function layout(rows) { var t = [], y = 0, i; for (i = 0; i < rows.length; i++) { t.push(y); y += rh(rows[i]); } return { tops: t, total: y }; }
    function clampPx(px, total) { var mx = total > AVAIL ? total - AVAIL : 0; return px < 0 ? 0 : px > mx ? mx : px; }
    function reveal(px, top, h, total) { if (top < px) { px = top; } else if (top + h > px + AVAIL) { px = top + h - AVAIL; } return clampPx(px, total); }
    function firstRow(rows) { var i; for (i = 0; i < rows.length; i++) { if (!rows[i].sec) { return i; } } return 0; }
    var POOL = 14;   /* so node dong toi da trong DOM (chi dong nhin thay moi duoc ghi); 14 > ceil(AVAIL/SECH)+1 */
    function rowInner(r, sel) {
        var v;
        if (r.sec) { return esc(r.sec); }
        BGC = sel ? 'f' : 'p';
        v = typeof r.v === 'function' ? r.v() : r.v;
        v = (v === undefined || v === null || v === '') ? DASH : v;
        v = '<span class="ri">' + icon(r.ic, 20, '#8b949e') + '</span><span class="rl">' + esc(r.l) + '</span><span class="rv">' + v + '</span>';
        BGC = 'c';
        return v;
    }
    function safeRows(s) {
        try { return rowsFor(s); } catch (e) { return { rows: [{ sec: 'Status' }, { ic: 'heart', l: 'Error', v: esc(String(e && e.message || e)) }], raw: [] }; }
    }
    function btnHtml(a, label, ic, cls, foc) {
        var o;
        BGC = cls === 'warn' ? (foc ? 'bwf' : 'bw') : cls === 'ok' ? 'bo' : (foc ? 'bf' : 'b');
        o = '<span class="sh-btn' + (cls ? ' ' + cls : '') + (foc ? ' focus' : '') + '" data-a="' + a + '">' + icon(ic, 22, '#e6edf3') + esc(label) + '</span>';
        BGC = 'c';
        return o;
    }
    function actions() { var s = cur(), a = ['logs']; if (s && s.restartable) { a.push('restart'); } if (s && s.color === 'yellow') { a.push('ack'); } if (!showLog) { a.push('raw'); } return a; }

    var D = null, headSig = '', bodyKind = '', errSig = '', dzone = 'rows', dpx = 0;
    function poolHtml() { var i, h = ''; for (i = 0; i < POOL; i++) { h += '<div class="sh-row hide"></div>'; } return h; }
    function setErr(body, t) { if (bodyKind !== 'err' || errSig !== t) { body.innerHTML = '<div class="sh-err">' + esc(t) + '</div>'; bodyKind = 'err'; errSig = t; } }
    /* ao hoa nhu List2Ctrl: chi cac dong nhin thay duoc gan vao POOL node co dinh (slot = i % POOL) va chi ghi khi chu ky doi */
    function applyRows() {
        var rows, tops, i, k, f, r, sel, sg, cl, st, nd, mx, z;
        if (!D || D.mode !== 'S') { return; }
        rows = D.rows; tops = D.tops; mx = D.total > AVAIL ? D.total - AVAIL : 0; D.pass++;
        for (f = 0; f < rows.length; f++) { if (tops[f] + rh(rows[f]) > dpx) { break; } }
        for (i = f; i < rows.length && tops[i] < dpx + AVAIL && i - f < POOL; i++) {
            k = i % POOL; r = rows[i]; st = D.st[k]; nd = D.pool[k];
            sel = (!r.sec && i === drow && dzone === 'rows');
            sg = rowInner(r, sel); cl = r.sec ? 'sh-sec' : 'sh-row' + (sel ? ' sel' : '');
            st.p = D.pass;
            if (st.sg !== sg) { st.sg = sg; nd.innerHTML = sg; }
            if (st.cl !== cl) { st.cl = cl; nd.className = cl; }
            if (st.t !== tops[i]) { st.t = tops[i]; nd.style.top = tops[i] + 'px'; }
        }
        for (k = 0; k < POOL; k++) { st = D.st[k]; if (st.p !== D.pass && st.cl !== 'sh-row hide') { st.cl = 'sh-row hide'; st.sg = null; D.pool[k].className = st.cl; D.pool[k].innerHTML = ''; } }
        if (D.rt !== -dpx) { D.rt = -dpx; D.rin.style.top = (-dpx) + 'px'; }
        z = dpx > 0 ? 'block' : 'none'; if (D.up.style.display !== z) { D.up.style.display = z; }
        z = dpx < mx ? 'block' : 'none'; if (D.dn.style.display !== z) { D.dn.style.display = z; }
    }
    function applyLog() {
        var b = D.box, mx = b.scrollHeight - b.clientHeight;
        if (mx < 0) { mx = 0; }
        if (logScroll * LOGSTEP > mx) { logScroll = Math.floor(mx / LOGSTEP); }
        if (logScroll < 0) { logScroll = 0; }
        b.scrollTop = mx - logScroll * LOGSTEP;
    }
    function updateDetail(body) {
        var s = cur(), mode = showLog ? 'L' : showRaw ? 'R' : 'S', key, dt, sg, i, a, ic, lab, cls, bs, nodes;
        if (!s) { setErr(body, 'No service'); return; }
        key = s.name + '|' + mode;
        if (bodyKind !== 'detail' || !D || D.key !== key) {
            body.innerHTML = (mode === 'S' ? '<div class="sh-rows"><div class="sh-rin">' + poolHtml() + '</div></div><div class="sh-more up">\u25b2</div><div class="sh-more dn">\u25bc</div>' : mode === 'R' ? '<div class="sh-raw"></div>' : '<div class="sh-logw"><div class="sh-log"></div></div>') + '<div class="sh-bar"></div>';
            D = { key: key, mode: mode, mainSig: null, barSig: null, rows: [], tops: [], total: 0, pool: [], st: [], pass: 0, rt: null, bar: body.lastChild };
            if (mode === 'S') { D.rin = byCls(body, 'sh-rin')[0]; D.pool = D.rin.childNodes; for (i = 0; i < POOL; i++) { D.st.push({ sg: null, cl: 'sh-row hide', t: null, p: -1 }); } nodes = byCls(body, 'sh-more'); D.up = nodes[0]; D.dn = nodes[1]; D.up.style.display = 'none'; D.dn.style.display = 'none'; }
            else { D.box = mode === 'R' ? byCls(body, 'sh-raw')[0] : byCls(body, 'sh-log')[0]; }
            bodyKind = 'detail';
        }
        if (mode === 'S') {
            dt = safeRows(s); D.rows = dt.rows; i = layout(dt.rows); D.tops = i.tops; D.total = i.total;
            if (drow < 0 || drow >= D.rows.length || D.rows[drow].sec) { drow = firstRow(D.rows); }
            dpx = clampPx(dpx, D.total);
            applyRows();
        } else if (mode === 'R') {
            dt = safeRows(s); sg = dt.raw.length ? dt.raw.join('\n') : '(no other fields)';
            if (sg !== D.mainSig) { D.mainSig = sg; D.box.innerHTML = esc(sg); }
        } else {
            sg = logText || 'Loading log...';
            if (sg !== D.mainSig) { D.mainSig = sg; D.box.innerHTML = esc(sg); applyLog(); }
        }
        a = actions(); bs = '';
        for (i = 0; i < a.length; i++) {
            ic = a[i]; lab = ic === 'logs' ? 'Logs' : ic === 'restart' ? 'Restart' : ic === 'ack' ? 'Ack' : ic === 'raw' ? 'Advanced' : ''; cls = '';
            if (ic === 'restart') { cls = 'warn'; if (confirmRestart) { lab = 'Confirm?'; } } else if (ic === 'ack') { cls = 'ok'; }
            if (ic === 'logs' && showLog) { lab = 'Status'; ic = 'tiles'; } else if (ic === 'raw' && showRaw) { lab = 'Status'; ic = 'tiles'; }
            bs += btnHtml(a[i], lab, ic, cls, dzone === 'bar' && i === dfocus);
        }
        if (msg) { bs += '<span class="sh-msg">' + esc(msg) + '</span>'; }
        if (bs !== D.barSig) { D.barSig = bs; D.bar.innerHTML = bs; }
    }
    var suspended = false;
    function isHidden() { return !!(document.hidden || document.webkitHidden); }
    function live() { return !!root && !suspended && !isHidden(); }
    function render() {
        if (!live()) { return; }
        try {
            var hd = root.firstChild, body = hd.nextSibling, a = actions(), hs;
            if (dfocus >= a.length) { dfocus = a.length - 1; }
            if (dfocus < 0) { dfocus = 0; }
            hs = headHtml(); if (hs !== headSig) { headSig = hs; hd.innerHTML = hs; }
            if (view === 'list') {
                if (!state) { setErr(body, failed ? 'health_svc not reachable (127.0.0.1:47670)' : 'Loading...'); }
                else {
                    if (bodyKind !== 'list' || !L || L.names !== names()) { buildList(body); bodyKind = 'list'; }
                    updateList();
                }
            } else { updateDetail(body); }
        } catch (e) {
            bodyKind = ''; D = null; L = null;
            try { root.firstChild.nextSibling.innerHTML = '<div class="sh-err">Render error: ' + esc(String(e && e.message || e)) + '</div>'; } catch (e2) { }
        }
    }
    function poll() {
        if (!live()) { return; }
        xhr('GET', '/services', null, function (ok, t) {
            if (!root) { return; }
            if (ok) { try { var j = JSON.parse(t); if (j && j.services && j.services.length !== undefined) { state = j; failed = 0; } else { failed = 1; } } catch (e) { failed = 1; } } else { failed = 1; }
            if (state && focus >= services().length) { focus = 0; off = 0; }
            render();
        });
    }
    function fetchLog() {
        var s = cur(); if (!s || !live()) { return; }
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
        if (a === 'raw') { showRaw = !showRaw; dpx = 0; drow = -1; dzone = 'bar'; render(); return; }
        if (a === 'logs') { showLog = !showLog; logText = ''; msg = ''; logScroll = 0; dzone = 'bar'; if (logT) { window.clearInterval(logT); logT = null; } if (showLog) { fetchLog(); logT = window.setInterval(fetchLog, LOG_MS); } render(); return; }
        if (a === 'ack') { xhr('POST', '/ack', 'svc=' + s.name, function (ok) { msg = ok ? 'Acknowledged' : 'Ack failed'; poll(); }); return; }
        if (a === 'restart') {
            if (!confirmRestart) { confirmRestart = true; msg = 'Press Restart again to confirm'; render(); return; }
            confirmRestart = false; msg = 'Restarting...';
            xhr('POST', '/restart', 'svc=' + s.name, function (ok, t, c) { msg = ok ? 'Restart requested' : (c === 409 ? 'Busy, try later' : c === 429 ? 'Too soon, wait' : 'Restart failed'); poll(); });
            render();
        }
    }
    /* an/bi che (document hidden / khong con la app dang hien): ngung poll + khong ghi DOM; quay lai: bo cache va ve day du 1 lan */
    function setActive(a) {
        if (!root || a === !suspended) { return; }
        suspended = !a;
        if (suspended) { if (pollT) { window.clearInterval(pollT); pollT = null; } if (logT) { window.clearInterval(logT); logT = null; } return; }
        headSig = ''; bodyKind = ''; L = null; D = null;
        render(); poll(); pollT = window.setInterval(poll, POLL_MS);
        if (showLog) { fetchLog(); logT = window.setInterval(fetchLog, LOG_MS); }
    }
    function onVis() { setActive(!isHidden()); }
    function resetDetail() { D = null; bodyKind = ''; dpx = 0; drow = -1; dzone = 'rows'; }
    function goList() { view = 'list'; showLog = false; showRaw = false; confirmRestart = false; msg = ''; L = null; bodyKind = ''; if (logT) { window.clearInterval(logT); logT = null; } render(); }
    function goDetail() { if (!cur()) { return; } view = 'detail'; dfocus = 0; showLog = false; showRaw = false; confirmRestart = false; msg = ''; resetDetail(); render(); }
    function moveFocus(f) {
        var n = services().length;
        if (!n) { return; }
        focus = f;
        if (focus < off) { off = focus; } if (focus > off + PAGE - 1) { off = focus - PAGE + 1; }
        if (off > n - PAGE) { off = n - PAGE; } if (off < 0) { off = 0; }
    }
    function stepRow(d) {
        var rows, i, top, h;
        if (!D || D.mode !== 'S') { return false; }
        rows = D.rows; i = drow < 0 ? firstRow(rows) - d : drow; i += d;
        while (i >= 0 && i < rows.length && rows[i].sec) { i += d; }
        if (i < 0 || i >= rows.length) { return false; }
        drow = i; top = D.tops[i]; h = rh(rows[i]);
        if (i === firstRow(rows)) { h += top; top = 0; }
        dpx = reveal(dpx, top, h, D.total);
        return true;
    }
    function scrollBy(px) {
        if (!D) { return; }
        if (D.mode === 'S') { dpx = clampPx(dpx + px, D.total); } else if (D.mode === 'L') { logScroll -= px > 0 ? 1 : -1; if (logScroll < 0) { logScroll = 0; } }
    }

    function key(action) {
        var n = services().length, a, hasRows;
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
        a = actions(); hasRows = !showLog && !showRaw && D && D.mode === 'S';
        if (!hasRows) { dzone = 'bar'; }
        if (action === 'back') { if (showLog) { act('logs'); } else { goList(); } return; }
        if (action === 'select') { if (dzone === 'bar') { act(a[dfocus]); } return; }
        confirmRestart = false; if (msg === 'Press Restart again to confirm') { msg = ''; }
        if (dzone === 'rows') {
            if (action === 'down' || action === 'rotateRight') { if (!stepRow(1)) { dzone = 'bar'; dfocus = 0; } }
            else if (action === 'up' || action === 'rotateLeft') { stepRow(-1); }
        } else {
            if (action === 'right' || action === 'rotateRight') { dfocus = (dfocus + 1) % a.length; }
            else if (action === 'left') { dfocus = (dfocus - 1 + a.length) % a.length; }
            else if (action === 'rotateLeft') { if (dfocus > 0) { dfocus--; } else if (hasRows) { dzone = 'rows'; } else { dfocus = a.length - 1; } }
            else if (action === 'up') { if (hasRows) { dzone = 'rows'; } else if (showLog) { scrollBy(-1); } }
            else if (action === 'down') { if (showLog) { scrollBy(1); } }
        }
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

    /* keo/cuon: cam ung (touch*) va chuot (mouse*) dung chung 1 may trang thai; Opera cua xe co the chi gui mouse */
    var dr = null, lastTouch = 0, swallowUntil = 0;
    function pStart(x, y) { dr = { x: x, y: y, lx: x, px: dpx, ls: logScroll, moved: false }; }
    function pMove(x, y) {
        var dx, dy;
        if (!dr) { return false; }
        dx = x - dr.x; dy = y - dr.y;
        if (!dr.moved && Math.abs(dx) < 8 && Math.abs(dy) < 8) { return false; }
        if (view === 'list') {
            if (!services().length) { return false; }
            if (dr.lx - x > 60) { dr.lx = x; if (focus + 1 < services().length) { moveFocus(focus + 1); render(); } }
            else if (x - dr.lx > 60) { dr.lx = x; if (focus > 0) { moveFocus(focus - 1); render(); } }
        } else if (D && D.mode === 'S') {
            dpx = clampPx(dr.px - dy, D.total);
            if (drow >= 0 && D.tops[drow] + rh(D.rows[drow]) <= dpx) { stepRow(1); dpx = clampPx(dr.px - dy, D.total); }
            applyRows();
        } else if (D && D.mode === 'L') {
            logScroll = dr.ls + Math.round(dy / LOGSTEP); if (logScroll < 0) { logScroll = 0; }
            applyLog();
        }
        dr.moved = true;
        return true;
    }
    function pEnd() { if (dr && dr.moved) { swallowUntil = nowMs() + 400; } dr = null; }
    function nowMs() { return new Date().getTime(); }
    function onTS(e) { var t = e.touches && e.touches[0]; lastTouch = nowMs(); if (t) { pStart(t.clientX, t.clientY); } }
    function onTM(e) { var t = e.touches && e.touches[0]; lastTouch = nowMs(); if (t && pMove(t.clientX, t.clientY)) { e.preventDefault(); } }
    function onTE() { lastTouch = nowMs(); pEnd(); }
    function onMD(e) { if (nowMs() - lastTouch < 700 || (e.button !== undefined && e.button > 0)) { return; } pStart(e.clientX, e.clientY); }
    function onMM(e) { if (dr && nowMs() - lastTouch >= 700 && pMove(e.clientX, e.clientY)) { e.preventDefault(); } }
    function onMU() { if (nowMs() - lastTouch >= 700) { pEnd(); } }
    function onWheel(e) {
        var d = e.wheelDelta ? -e.wheelDelta : (e.deltaY ? e.deltaY : (e.detail ? e.detail * 40 : 0)), n = services().length;
        if (!d) { return; }
        e.preventDefault();
        if (view === 'list') { if (n) { moveFocus(Math.max(0, Math.min(n - 1, focus + (d > 0 ? 1 : -1)))); render(); } return; }
        scrollBy(d > 0 ? ROWH : -ROWH); if (D && D.mode === 'S') { applyRows(); } else if (D && D.mode === 'L') { applyLog(); }
    }
    function onClick(e) {
        var t = e.target, d, n = services().length, a, i;
        if (nowMs() < swallowUntil) { return; }
        while (t && t !== root) {
            d = t.getAttribute && t.getAttribute('data-i');
            if (d !== null && d !== undefined && d !== '') { focus = Number(d); moveFocus(focus); goDetail(); return; }
            d = t.getAttribute && t.getAttribute('data-a');
            if (d) { a = actions(); for (i = 0; i < a.length; i++) { if (a[i] === d) { dfocus = i; dzone = 'bar'; } } act(d); return; }
            t = t.parentNode;
        }
    }

    /* MMUI doi context (Home, camera lui, cuoc goi) ma khong dong overlay -> tu dong dong khi app/context/seqNo doi (nhu MZD Tweaks) */
    var ctxT = null, ctxApp, ctxId, ctxSeq;
    function fwv(n) { var f = window.framework; return f && typeof f[n] === 'function' ? f[n]() : null; }
    function ctxCheck() {
        if (fwv('getCurrentApp') !== ctxApp || fwv('getCurrCtxtId') !== ctxId || fwv('getCurrCtxtSeqNo') !== ctxSeq) { close(); }
    }
    function open() {
        ctxApp = fwv('getCurrentApp'); ctxId = fwv('getCurrCtxtId'); ctxSeq = fwv('getCurrCtxtSeqNo');
        if (root) { return; }
        if (!document.getElementById('syshealth-css')) {
            var l = document.createElement('link'); l.id = 'syshealth-css'; l.rel = 'stylesheet'; l.type = 'text/css'; l.href = 'apps/syshealth/syshealth.css';
            (document.head || document.documentElement).appendChild(l);
        }
        root = el('div'); root.id = 'syshealth';
        root.style.cssText = 'position:fixed;left:0;top:0;width:100%;height:100%;z-index:99999;background:#0e1013;overflow:hidden';   /* du CSS chua nap van phu kin man */
        root.appendChild(el('div', 'sh-title')); root.appendChild(el('div', 'sh-body'));
        document.body.appendChild(root);
        root.addEventListener('click', onClick, false);
        root.addEventListener('touchstart', onTS, false); root.addEventListener('touchmove', onTM, false);
        root.addEventListener('touchend', onTE, false); root.addEventListener('touchcancel', onTE, false);
        root.addEventListener('mousedown', onMD, false); window.addEventListener('mousemove', onMM, false); window.addEventListener('mouseup', onMU, false);
        root.addEventListener('mousewheel', onWheel, false); root.addEventListener('DOMMouseScroll', onWheel, false);
        window.addEventListener('keydown', onDown, true); window.addEventListener('keyup', onUp, true);
        suspended = false; if (document.addEventListener) { document.addEventListener('visibilitychange', onVis, false); document.addEventListener('webkitvisibilitychange', onVis, false); }
        view = 'list'; focus = 0; off = 0; failed = 0; headSig = ''; bodyKind = ''; L = null; D = null; dr = null; render(); poll();
        pollT = window.setInterval(poll, POLL_MS);
        if (window.framework) { ctxT = window.setInterval(ctxCheck, 280); }
    }
    function close() {
        if (!root) { return; }
        if (document.removeEventListener) { document.removeEventListener('visibilitychange', onVis, false); document.removeEventListener('webkitvisibilitychange', onVis, false); }
        if (pollT) { window.clearInterval(pollT); pollT = null; }
        if (ctxT) { window.clearInterval(ctxT); ctxT = null; }
        if (logT) { window.clearInterval(logT); logT = null; }
        window.removeEventListener('keydown', onDown, true); window.removeEventListener('keyup', onUp, true);
        window.removeEventListener('mousemove', onMM, false); window.removeEventListener('mouseup', onMU, false);
        if (root.parentNode) { root.parentNode.removeChild(root); }
        root = null; showLog = false;
    }
    window.SysHealth = { open: open, close: close, _errs: ERRS, _t: { rowsFor: rowsFor, model: model, alertLabel: alertLabel, navDist: navDist, cpDist: cpDist, setActive: setActive, fail: function (n) { failName = n; },  laneGlyph: laneGlyph, sign: sign, layout: layout, clampPx: clampPx, reveal: reveal, key: key, pStart: pStart, pMove: pMove, pEnd: pEnd, st: function () { return { view: view, focus: focus, off: off, drow: drow, dpx: dpx, dzone: dzone, dfocus: dfocus, total: D ? D.total : 0 }; } } };
}());
