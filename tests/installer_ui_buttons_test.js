// The button row of every installer screen must stay inside the 800x480 display whatever the message length.
// Part 1 (always): arithmetic on ui.css (fixed geometry). Part 2 (when a Chrome/Chromium binary is already on this machine):
// real layout in a headless 800x480 window with the longest real messages of each package and absurdly long ones.
// Chrome is NOT the car's Opera: part 2 proves the CSS logic, not that engine. Run: node tests/installer_ui_buttons_test.js
var fs = require('fs'), os = require('os'), path = require('path'), cp = require('child_process');
var W = process.env.IU_WWW || (__dirname + '/../src/installer_ui/www/');   // IU_WWW: check another copy (e.g. the shipped one)
var css = fs.readFileSync(W + 'ui.css', 'utf8'), html = fs.readFileSync(W + 'index.html', 'utf8');
var fails = 0;
function ok(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }
function rule(sel) { var i = css.indexOf('\n' + sel + '{'); if (i < 0) { return ''; } return css.slice(i + 1, css.indexOf('}', i)); }
function num(r, p) { var m = new RegExp('(?:^|[{;])' + p + ':(\\d+)px').exec(r); return m ? parseInt(m[1], 10) : NaN; }
function mtop(r) { var m = /margin(?:-top)?:(\d+)px/.exec(r); return m ? parseInt(m[1], 10) : 0; }

// ---- part 1: static
var scr = rule('.iu-scr'), SH = num(scr, 'height'), ST = num(scr, 'top');
var btns = rule('.iu-btns'), cd = rule('.iu-cd2'), p = rule('.iu-p'), h1 = rule('.iu-h1'), ic = rule('.iu-bigic'), foot = rule('.iu-foot'), btn = rule('.iu-btn');
ok(ST + SH <= 480, 'screen ends inside the display');
ok(/position:absolute/.test(btns) && num(btns, 'bottom') >= 0, '.iu-btns is pinned to the bottom, not in the text flow');
ok(num(btns, 'height') >= num(btn, 'height'), 'button row as high as a button');
var btnTop = SH - num(btns, 'bottom') - num(btns, 'height');
ok(ST + btnTop + num(btn, 'height') <= 480, 'buttons bottom ' + (ST + btnTop + num(btn, 'height')) + ' <= 480');
ok(/position:absolute/.test(cd) && /overflow:hidden/.test(cd), 'note line pinned + clipped');
var cdTop = SH - num(cd, 'bottom') - num(cd, 'height');
ok(cdTop + num(cd, 'height') <= btnTop, 'note ends above the buttons');
ok(/max-height:\d+px/.test(p) && /overflow:hidden/.test(p), 'message has a max height and is clipped');
ok(/height:\d+px/.test(h1) && /overflow:hidden/.test(h1) && /white-space:nowrap/.test(h1), 'title is one clipped line');
var textEnd = mtop(ic) + num(ic, 'height') + mtop(h1) + num(h1, 'height') + mtop(p) + num(p, 'max-height');
ok(textEnd <= cdTop, 'icon + title + longest message end at ' + textEnd + ' <= note top ' + cdTop);
ok(!/#s-(done|ask|confirm) \.iu-bigic\{[^}]*margin/.test(css), 'no per-screen icon margin (the sum above holds for all three)');
ok(/position:absolute/.test(foot) && num(foot, 'bottom') >= 0 && num(foot, 'bottom') + num(foot, 'height') <= SH, 'home/menu footer pinned inside the screen');

// ---- part 2: real layout
var CAND = [process.env.CHROME_BIN, '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome', '/Applications/Chromium.app/Contents/MacOS/Chromium',
    '/usr/bin/chromium', '/usr/bin/chromium-browser', '/usr/bin/google-chrome'], bin = null, i;
for (i = 0; i < CAND.length; i++) { if (CAND[i] && fs.existsSync(CAND[i])) { bin = CAND[i]; break; } }
var LONG = new Array(60).join('A very long message that keeps going and going. ');
var TOOK = '  Started 23:59 \u00b7 took 12:34';
function cut(s) { return s.substr(0, 200); }   // ui_clean cuts at 200
var MSGS = [   // DONE_NOTE of each package + the run.sh suffix, as the page receives them
    cut(' A reboot is required to load the new HUD library. Set Mazda Speed Limit Alert to Audio & Visual and Alert Threshold to +0 if needed. Service Optimizer was re-applied to the new configuration. Changes take effect only after a reboot.') + TOOK,
    cut(' CarPlay HUD and speed limit were removed. Mazda alert settings could not be restored. Check Settings. Saved logs were kept in /data_persist/hudlogs. Changes take effect only after a reboot.') + TOOK,
    cut(' 14 unused services disabled at startup. A reboot is required. Changes take effect only after a reboot.') + TOOK,
    cut(' All services run again. Service Optimizer was turned off (all services run again). Changes take effect only after a reboot.') + TOOK,
    cut(' CarPlay Boot Timing will record the next boot. Changes take effect only after a reboot.') + TOOK,
    cut('CarPlay startup timings saved to logs/cptime-20261219-235959/ on the USB drive.') + TOOK,
    cut('Logs saved to logs/ on the USB drive. Collected logs were deleted from the car. You can remove it now (no reboot needed).') + TOOK,
    'The installer did not respond. Check logs/ on the USB drive, then remove and reinsert it to try again.',
    cut(LONG) + TOOK, LONG, new Array(400).join('W')
];
var CONF = ['This removes the HUD library, all services, the Settings rows and the System Health app. The car reboots afterwards.',
    'This turns the 14 disabled services back on. The car reboots afterwards.', 'Restore the original Mazda radio behavior?', LONG];
if (!bin) { console.log('installer_ui_buttons_test: no Chrome/Chromium on this machine -> real-layout part SKIPPED (static part only)'); }
else {
    var dir = fs.mkdtempSync(path.join(os.tmpdir(), 'iubtn-'));
    var probe = '<script>(function(){var $=function(i){return document.getElementById(i);},out=[],M=' + JSON.stringify(MSGS) + ',C=' + JSON.stringify(CONF) + ',L=' + JSON.stringify(LONG) + ';' +
        'function scr(n){var a=["wait","home","menu","confirm","ask","prog","done"],k;for(k=0;k<a.length;k++){$("s-"+a[k]).className="iu-scr"+(a[k]===n?" on":"");}}' +
        'function chk(tag,ids){var k,r,e;for(k=0;k<ids.length;k++){e=$(ids[k]);r=e.getBoundingClientRect();' +
        'out.push(tag+" "+ids[k]+" "+Math.round(r.top)+" "+Math.round(r.bottom)+" "+Math.round(r.left)+" "+Math.round(r.right)+" "+(function(){var t=document.elementFromPoint((r.left+r.right)/2,r.bottom-3);return t===e&&window.innerHeight>=480&&window.innerWidth===800?1:(t?(t.id||t.className||t.tagName):"null")+"@"+window.innerWidth+"x"+window.innerHeight;}()));}}' +
        'var i;for(i=0;i<M.length;i++){scr("done");$("d-ic").className="iu-bigic ok";$("d-h").innerHTML=i%2?"Uninstall complete":"Save Logs failed";$("d-p").innerHTML=M[i];' +
        '$("d-cd").innerHTML="Changes take effect only after a reboot.";$("b-exit2").innerHTML="Reboot later";chk("done"+i,["b-reboot","b-exit2"]);}' +
        'for(i=0;i<C.length;i++){scr("confirm");$("cf-h").innerHTML=i===3?"Uninstall "+L+"?":"Uninstall CarPlay Boot Timing?";$("cf-p").innerHTML=C[i];chk("confirm"+i,["b-cancel","b-doun"]);}' +
        'for(i=0;i<M.length;i++){scr("ask");$("ask-h").innerHTML=i>8?L:"Delete logs from the car?";$("ask-p").innerHTML=M[i];$("b-yes").innerHTML="Yes, delete";chk("ask"+i,["b-no","b-yes"]);}' +
        'scr("home");$("b-reboot-h").className="iu-btn ok";$("h-hint").innerHTML=L;chk("home",["b-reboot-h","b-exit-h"]);scr("home");$("b-logs-h").className="iu-btn";$("b-reboot-h").className="iu-btn ok r2";$("h-hint").innerHTML="Reboot required to apply changes";chk("homeall",["b-logs-h","b-reboot-h","b-exit-h","h-hint"]);' +
        'scr("menu");$("d-install").innerHTML=L;$("d-logs").innerHTML=L;chk("menu",["b-back","b-exit"]);' +
        'var pre=document.createElement("pre");pre.id="iu-probe";pre.appendChild(document.createTextNode(out.join("\\n")));document.body.appendChild(pre);}());</script>';
    var page = html.replace(/<link[^>]*ui\.css[^>]*>/, '<style>' + css + '</style>').replace(/<script src="ui\.js[^>]*><\/script>/, probe);
    ok(page.indexOf('<style>') > 0 && page.indexOf('iu-probe') > 0, 'test page assembled (css inlined, probe injected)');
    fs.writeFileSync(path.join(dir, 'p.html'), page);
    var res = cp.spawnSync(bin, ['--headless', '--disable-gpu', '--no-first-run', '--hide-scrollbars', '--user-data-dir=' + path.join(dir, 'prof'),
        '--window-size=800,700', '--dump-dom', 'file://' + path.join(dir, 'p.html')], { encoding: 'utf8', timeout: 60000 });
    var m = /<pre id="iu-probe">([\s\S]*?)<\/pre>/.exec(res.stdout || ''), lines = m ? m[1].split('\n') : [], n = 0;
    ok(lines.length >= 2 * (2 * MSGS.length + CONF.length) + 4, 'headless layout produced measurements (' + lines.length + '): ' + String(res.stderr || res.error || '').substr(0, 200));
    // the window is taller than 480 (this headless mode takes its own chrome out of the height); the page is a fixed 800x480 box, so
    // positions do not depend on it, and the viewport must cover the box for the hit test below
    lines.forEach(function (l) {
        var f = l.split(' '), top = +f[2], bot = +f[3], left = +f[4], right = +f[5];
        n++;
        ok(bot <= 480 && top >= 57 && bot - top >= 36, f[0] + ' ' + f[1] + ': top ' + top + ' bottom ' + bot + ' must be inside 57..480');
        ok(left >= 0 && right <= 800 && right - left >= 80, f[0] + ' ' + f[1] + ': left ' + left + ' right ' + right + ' must be inside 0..800');
        ok(f[6] === '1', f[0] + ' ' + f[1] + ': covered by another element (not tappable): ' + f.slice(6).join(' '));
    });
    console.log('installer_ui_buttons_test: headless layout checked ' + n + ' buttons at 800x480');
    try { fs.rmSync(dir, { recursive: true, force: true }); } catch (e) { /* ignore */ }
}
console.log(fails ? 'installer_ui_buttons_test: ' + fails + ' FAIL' : 'installer_ui_buttons_test: all ok');
process.exit(fails ? 1 : 0);
