// Layout invariants of the installer progress screen (static CSS + ui.js window logic). Run: node tests/installer_ui_layout_test.js
var fs = require('fs'), vm = require('vm');
var css = fs.readFileSync(__dirname + '/../src/installer_ui/www/ui.css', 'utf8');
var js = fs.readFileSync(__dirname + '/../src/installer_ui/www/ui.js', 'utf8');
var fails = 0;
function ok(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }
function rule(sel) { var i = css.indexOf(sel + '{'); if (i < 0) { return ''; } return css.slice(i, css.indexOf('}', i)); }
function num(r, p) { var m = new RegExp('(?:^|[{;])' + p + ':(\\d+)px').exec(r); return m ? parseInt(m[1], 10) : NaN; }
var pr = rule('.iu-pr'), sec = rule('.iu-sec'), lst = rule('.iu-lst'), li = rule('.iu-li'), cli = rule('.iu-lst.cmp .iu-li'), log = rule('.iu-log'), pl = rule('.iu-pl');
var content = num(pr, 'height') - 4 - 2 * parseInt(/padding:(\d+)px/.exec(pr)[1], 10);
ok(/box-sizing:border-box/.test(css), 'border-box');
ok(num(pr, 'top') + num(pr, 'height') <= num(log, 'top'), 'frame must end above .iu-log');
ok(/overflow:hidden/.test(pr) && /overflow:hidden/.test(lst), 'frame + list overflow hidden');
ok(/white-space:nowrap/.test(li), 'row nowrap');
ok(num(sec, 'height') + num(lst, 'height') <= content, 'sec + list fit the frame content (' + content + ')');
var MAX = parseInt(/var MAXROWS = (\d+)/.exec(js)[1], 10);
ok(MAX * num(cli, 'height') <= num(lst, 'height'), 'MAXROWS compact rows fit the list');
ok(6 * num(li, 'height') <= num(lst, 'height'), '6 comfortable rows fit the list');
ok(/steps\.length > 6 \? ' cmp'/.test(js), 'compact class above 6 steps');
// left column: pct + bar + step + msg + time
var h = 124 + 4 + 14 + 18 + 30 + 4 + 20 + 4 + 20;
ok(h <= num(pl, 'height'), 'left column (' + h + ') fits .iu-pl (' + num(pl, 'height') + ')');
ok(num(rule('.iu-ptime'), 'height') === 20 && /white-space:nowrap/.test(rule('.iu-ptime')), '.iu-ptime fixed height nowrap');
var ctx = {}; vm.runInNewContext(/var MAXROWS[\s\S]*?function winOff[\s\S]*?\n    }\n/.exec(js)[0], ctx);
[6, 9, 14, 30].forEach(function (n) {
    var rows = Math.min(n, MAX), rh = n > 6 ? num(cli, 'height') : num(li, 'height');
    ok(rows * rh <= num(lst, 'height'), n + ' steps: total height ' + rows * rh + ' <= list');
    for (var cur = 0; cur < n; cur++) {
        var o = ctx.winOff(n, cur);
        ok(o >= 0 && o + rows <= n && cur >= o && cur < o + rows, n + ' steps: current ' + cur + ' visible (off ' + o + ')');
    }
});
console.log(fails ? 'installer_ui_layout_test: ' + fails + ' FAIL' : 'installer_ui_layout_test: all ok');
process.exit(fails ? 1 : 0);
