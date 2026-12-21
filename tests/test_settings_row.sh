#!/bin/sh
# Test scripts/settings-row.sh bang fixture TONG HOP (file that khong co trong repo).
# - Cac test khoa firmware chay voi script goc (SPLIMD_VER_INI tro toi version.ini gia).
# - Cac test va/go chay voi BAN SAO script da thay LOCK_MD5 bang md5 cua fixture.
#   => KHONG kiem duoc: md5 that c7efc082..., va tren vehsettingsApp.js that cua firmware.
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(dirname "$HERE")
SRC="$ROOT/scripts/settings-row.sh"
T=$(mktemp -d "${TMPDIR:-/tmp}/srtest.XXXXXX") || exit 1
trap 'rm -rf "$T"' EXIT INT TERM
PASS=0; FAIL=0
ok()  { PASS=$((PASS+1)); }
bad() { FAIL=$((FAIL+1)); echo "FAIL: $1"; }
t()   { # t "ten" cmd... ; chay lenh dang test, pass neu exit 0
    _n="$1"; shift; if "$@" >/dev/null 2>&1; then ok; else bad "$_n"; fi; }
tn()  { _n="$1"; shift; if "$@" >/dev/null 2>&1; then bad "$_n (phai that bai)"; else ok; fi; }
eq()  { [ "$2" = "$3" ] && ok || bad "$1: got '$2' want '$3'"; }

# md5sum shim neu may (macOS) khong co
mkdir -p "$T/bin"
if ! command -v md5sum >/dev/null 2>&1; then
    printf '#!/bin/sh\nfor f; do printf "%%s  %%s\\n" "$(md5 -q "$f")" "$f"; done\n' > "$T/bin/md5sum"
    chmod +x "$T/bin/md5sum"
fi
PATH="$T/bin:$PATH"; export PATH

# --- syntax
t "sh -n" sh -n "$SRC"
if command -v dash >/dev/null 2>&1; then t "dash -n" dash -n "$SRC"; fi

# --- fixture
mklist() { # $1 = ten bien
cat <<L
$1 = {
    itemCount : 2,
    items : [
        { appData : 'A', text1 : 'a', hasCaret : false, itemStyle : 'style01' },
        { appData : 'B', text1 : 'b', hasCaret : false, itemStyle : 'style01' }
    ]
};
L
}
mkfix() {
    {
        echo "var vehsettingsApp = {};"
        mklist "vehsettingsApp.prototype._HUDTabCtxtDataListBrightnessControlOn"
        mklist "vehsettingsApp.prototype._HUDJ78TabCtxtDataListBrightnessControlOn"
        mklist "vehsettingsApp.prototype._CHUDJ36CtxtDataListBrightnessControlOn"
        for n in _HUDTabCtxtIn _HUDJ78TabCtxtIn _CHUDJ36CtxtIn; do
            printf 'vehsettingsApp.prototype.%s = function()\n{\n    this._HudInstalledStatusHandler();\n};\n' "$n"
        done
        cat <<'J'
vehsettingsApp.prototype._menuItemSelectCallback = function(a, appData)
{
    switch(appData)
    {
        case "Other":
            break;
        case "HUDDisplayInformationJ36":
            if (this._sd) {
                this._CHUDDispInfoJ36List.items[0].disabled = false;
            } else {
                this._CHUDDispInfoJ36List.items[0].disabled = true;
                this._CHUDDispInfoJ36List.items[0].hasCaret = false;
            }
            break;
    }
};
J
    } > "$1"
}
VER="$T/version.ini"
printf 'JCI_SW_VER="cmu150_ADR_74.00.324"\nJCI_SW_VER_PATCH="A"\n' > "$VER"
BADVER="$T/version_bad.ini"
printf 'JCI_SW_VER="cmu150_ADR_70.00.100"\nJCI_SW_VER_PATCH="A"\n' > "$BADVER"

# ban sao script voi LOCK_MD5 = md5 fixture
mkfix "$T/orig.js"
MD5=$(md5sum "$T/orig.js" | awk '{print $1}')
sed "s/^LOCK_MD5=.*/LOCK_MD5=\"$MD5\"/" "$SRC" > "$T/sr.sh"
grep -q "^LOCK_MD5=\"$MD5\"" "$T/sr.sh" && ok || bad "sed LOCK_MD5"
SR() { SPLIMD_VER_INI="$VER" sh "$T/sr.sh" "$@"; }

# ================= Khoa firmware (script GOC) =================
cp "$T/orig.js" "$T/w.js"
SPLIMD_VER_INI="$VER" sh "$SRC" install "$T/w.js" >/dev/null 2>&1; rc=$?
[ "$rc" -ne 0 ] && ok || bad "md5 sai phai tu choi"
cmp -s "$T/orig.js" "$T/w.js" && ok || bad "md5 sai: file bi doi"
[ ! -e "$T/w.js.splimd.org" ] && ok || bad "md5 sai: sinh backup"
SPLIMD_VER_INI="$VER" sh "$SRC" check "$T/w.js" >/dev/null 2>&1 && bad "check md5 sai phai fail" || ok

SPLIMD_VER_INI="$BADVER" sh "$T/sr.sh" install "$T/w.js" >/dev/null 2>&1; rc=$?
[ "$rc" -ne 0 ] && ok || bad "version sai phai tu choi"
cmp -s "$T/orig.js" "$T/w.js" && ok || bad "version sai: file bi doi"
SPLIMD_VER_INI="$T/khong_co.ini" sh "$T/sr.sh" install "$T/w.js" >/dev/null 2>&1 && bad "thieu version.ini phai fail" || ok
cmp -s "$T/orig.js" "$T/w.js" && ok || bad "thieu version.ini: file bi doi"

# ================= Loi tham so =================
sh "$SRC" install "$T/khong_co.js" >/dev/null 2>&1; eq "file thieu rc" "$?" 2
sh "$SRC" check "$T/khong_co.js" >/dev/null 2>&1; eq "check file thieu rc" "$?" 2
sh "$SRC" uninstall "$T/khong_co.js" >/dev/null 2>&1; eq "uninstall file thieu rc" "$?" 2
sh "$SRC" >/dev/null 2>&1; eq "khong tham so rc" "$?" 2
sh "$SRC" bogus "$T/w.js" >/dev/null 2>&1; eq "action la rc" "$?" 2

# ================= Va / go (fixture + md5 da thay) =================
cp "$T/orig.js" "$T/p.js"
t "check truoc va" SR check "$T/p.js"
tn "current truoc va" SR current "$T/p.js"
t "install" SR install "$T/p.js"
[ -f "$T/p.js.splimd.org" ] && ok || bad "khong co backup"
# cu phap JS cua helper (fixture khong phai JS hop le toan file -> chi trich khoi helper)
[ -z "$(command -v node)" ] || { awk '/^\/\/splimd-v20/ {f=1} f {print} f && /^vehsettingsApp.prototype._splimdApply/ {g=1} g && /^};/ {exit}' "$T/p.js" > "$T/helpers.js"; node --check "$T/helpers.js" >/dev/null 2>&1 && ok || bad "node --check helpers"; }
cmp -s "$T/orig.js" "$T/p.js.splimd.org" && ok || bad "backup khac goc"
# hanh vi that cua helper (node): tick tu sync, cham gui gia tri doi dien, loi -> Unavailable, du 3 list
if [ -n "$(command -v node)" ]; then
cat > "$T/behave.js" <<'NODEJS'
var fs = require('fs'), vm = require('vm');
var src = fs.readFileSync(process.argv[2], 'utf8'), fails = 0;
function ck(c, m) { if (!c) { fails++; console.log('FAIL: ' + m); } }
var a = src.indexOf('//splimd-v22'), b = src.indexOf('vehsettingsApp.prototype._splimdApply');
var e = src.indexOf('\n};', b) + 3, helpers = src.slice(a, e);
function mkItems() { return [{ appData: 'SplimdSource', text1: 'Secondary source: HKT' }, { appData: 'SplimdFallback', text1: 'Secondary source enabled', itemStyle: 'styleOnOff', value: 1 }, { appData: 'SplimdAutoStreet', text1: 'Auto Street/Lane: Off' }, { appData: 'SplimdSpeedAlert', label1: 'Unavailable' }]; }
function run(reply) {   /* reply: function(url) -> {status, text} */
    var urls = [], upd = [];
    function XHR() { var x = this; x.open = function (m, u) { x.u = u; }; x.send = function () { urls.push(x.u); var r = reply(x.u); x.readyState = 4; x.status = r.status; x.responseText = r.text; x.onreadystatechange(); }; }
    var ctx = { XMLHttpRequest: XHR, Date: Date, setTimeout: function () {}, clearTimeout: function () {}, parseInt: parseInt, String: String };
    vm.createContext(ctx);
    vm.runInContext('function vehsettingsApp() {}\n' + helpers, ctx);
    var o = new ctx.vehsettingsApp();
    o._HUDTabCtxtDataListBrightnessControlOn = { items: mkItems() };
    o._HUDJ78TabCtxtDataListBrightnessControlOn = { items: mkItems() };
    o._CHUDJ36CtxtDataListBrightnessControlOn = { items: mkItems() };
    var cur = { items: mkItems() };
    o._currentContextTemplate = { list2Ctrl: { dataList: cur, updateItems: function (i, j) { upd.push(i); } } };
    return { o: o, urls: urls, upd: upd, cur: cur };
}
function lists(o) { return [o._HUDTabCtxtDataListBrightnessControlOn, o._HUDJ78TabCtxtDataListBrightnessControlOn, o._CHUDJ36CtxtDataListBrightnessControlOn]; }
function fb(l) { return l.items[1]; }
/* sync fallback=0 -> bo tick; fallback=1 -> tick; ca 3 list */
var st = { v: 'source=waze;fallback=0;autostreet=0' };
var r = run(function (u) { return { status: 200, text: st.v }; });
r.o._splimdStatus(0, function () {});
lists(r.o).forEach(function (l) { ck(fb(l).value === 2 && fb(l).text1 === 'Secondary source enabled', 'sync fb=0 -> no tick, fixed label'); ck(l.items[0].text1 === 'Secondary source: Waze', 'sync source waze'); });
ck(fb(r.cur).value === 2 && r.upd.length > 0, 'open list updated');
st.v = 'source=hkt;fallback=1;autostreet=0'; r.o._splimdStatus(0, function () {});
lists(r.o).forEach(function (l) { ck(fb(l).value === 1 && l.items[0].text1 === 'Secondary source: HKT', 'sync fb=1 -> tick'); });
/* tap: gui valor opuesto, tick segun respuesta */
r.urls.length = 0; st.v = 'source=hkt;fallback=0;autostreet=0';
r.o._splimdCycle('SplimdFallback');
ck(r.urls.length === 1 && /set=1&fallback=0&/.test(r.urls[0]), 'tap with tick on sends fallback=0: ' + r.urls[0]);
lists(r.o).forEach(function (l) { ck(fb(l).value === 2, 'tick drawn from reply (off)'); });
r.urls.length = 0; st.v = 'source=hkt;fallback=1;autostreet=0';
r.o._splimdCycle('SplimdFallback');
ck(/set=1&fallback=1&/.test(r.urls[0]), 'tap with tick off sends fallback=1');
lists(r.o).forEach(function (l) { ck(fb(l).value === 1, 'tick drawn from reply (on)'); });
/* reply does not change (usercfg kept old) -> tick follows the reply, not the request */
r.urls.length = 0; st.v = 'source=hkt;fallback=1;autostreet=0';
r.o._splimdCycle('SplimdFallback');
lists(r.o).forEach(function (l) { ck(fb(l).value === 1, 'tick follows reply even if unchanged'); });
/* source cycles HKT <-> Waze with explicit value */
var r2 = run(function (u) { var m = /[?&]source=(\w+)/.exec(u); if (m) { st.v = st.v.replace(/source=\w+/, 'source=' + m[1]); } return { status: 200, text: st.v }; }); r2.o._splimdStatus(0, function () {}); r = r2;
r.urls.length = 0; r.o._splimdCycle('SplimdSource');
ck(/source=waze&/.test(r.urls[0]) && lists(r.o)[0].items[0].text1 === 'Secondary source: Waze', 'source hkt -> waze');
r.urls.length = 0; r.o._splimdCycle('SplimdSource');
ck(/source=hkt&/.test(r.urls[0]), 'source waze -> hkt');
/* failure path: usercfg unreachable */
var down = run(function () { return { status: 0, text: '' }; });
down.o._splimdCycle('SplimdFallback');
lists(down.o).forEach(function (l) { ck(fb(l).value === 2 && /Unavailable/.test(fb(l).text1), 'unreachable -> no tick + Unavailable (never writes a guess)'); });
ck(down.urls.every(function (u) { return u.indexOf('fallback=') < 0; }), 'no fallback write while state unknown');
/* confirmed state then PUT fails */
var ok1 = run(function (u) { return u.indexOf('set=1') >= 0 ? { status: 500, text: '' } : { status: 200, text: 'source=hkt;fallback=1;autostreet=0' }; });
ok1.o._splimdStatus(0, function () {});
ok1.o._splimdCycle('SplimdFallback');
lists(ok1.o).forEach(function (l) { ck(fb(l).value === 2 && /Unavailable/.test(fb(l).text1), 'PUT failure -> Unavailable, no false tick'); });
/* usercfg answers again -> normal label restored */
var back = run(function () { return { status: 200, text: 'source=hkt;fallback=1;autostreet=0' }; });
lists(back.o).forEach(function (l) { fb(l).text1 = 'Secondary source enabled: Unavailable'; fb(l).value = 2; });
back.o._splimdStatus(0, function () {});
lists(back.o).forEach(function (l) { ck(fb(l).value === 1 && fb(l).text1 === 'Secondary source enabled', 'answers again -> label + tick restored'); });
console.log(fails ? fails + ' FAILED' : 'behave ok'); process.exit(fails ? 1 : 0);
NODEJS
node "$T/behave.js" "$T/p.js" > "$T/behave.out" 2>&1 && ok || { bad "node behave helpers"; cat "$T/behave.out"; }
fi
eq "3 row Source" "$(grep -c "SplimdSource', text1" "$T/p.js")" 3
eq "3 row Fallback" "$(grep -c "SplimdFallback', text1" "$T/p.js")" 3
eq "1 case Fallback" "$(grep -c "case 'SplimdFallback'" "$T/p.js")" 1
eq "3 row Fallback la checkbox (styleOnOff, value 1)" "$(grep -cF "SplimdFallback', text1 : 'Secondary source enabled', hasCaret : false, itemStyle : 'styleOnOff', value : 1" "$T/p.js")" 3
eq "fallback gui gia tri doi dien da xac nhan" "$(grep -cF "'fallback=' + (t._splimdFb ? 0 : 1)" "$T/p.js")" 1
eq "apply khong doi enabled/lanes" "$(grep -cE "m\.(enabled|lanes) " "$T/p.js")" 0
eq "apply doi fallback" "$(grep -cF "m.fallback === undefined" "$T/p.js")" 1
eq "khong con Vietmap" "$(grep -ci "vietmap" "$T/p.js")" 0
eq "Source xoay 2 trang thai" "$(grep -cF "t._splimdSrc = 1 - t._splimdSrc;" "$T/p.js")" 1
eq "nhan Secondary source" "$(grep -c "SplimdSource', text1 : 'Secondary source: HKT'" "$T/p.js")" 3
eq "khong con Speed data / Speed fallback / Lane guide / OFF" "$(grep -cE "Speed data|Speed fallback|Lane guide|SplimdLanes|enabled=0|% 3\)" "$T/p.js")" 0
eq "3 row Auto" "$(grep -c "SplimdAutoStreet', text1" "$T/p.js")" 3
eq "3 row Speed Limit Alert" "$(grep -c "SplimdSpeedAlert', text1" "$T/p.js")" 3
eq "1 case Speed Limit Alert" "$(grep -c "case 'SplimdSpeedAlert'" "$T/p.js")" 1
eq "itemCount +4 (3 lan 6)" "$(grep -c 'itemCount : 6' "$T/p.js")" 3
eq "0 itemCount cu" "$(grep -c 'itemCount : 2' "$T/p.js")" 0
eq "3 sync hook" "$(grep -c 'this._splimdSync(); /\*splimd-sync\*/' "$T/p.js")" 3
eq "navunlock x2" "$(grep -c 'splimd-navunlock' "$T/p.js")" 2
grep -q 'items\[0\]\.disabled = false; /\*splimd-navunlock\*/' "$T/p.js" && ok || bad "navunlock disabled"
grep -q 'hasCaret = true; /\*splimd-navunlock\*/' "$T/p.js" && ok || bad "navunlock caret"
eq "1 URL listener" "$(grep -c '127.0.0.1:47650/' "$T/p.js")" 1
eq "chu ky v22" "$(grep -cF 'splimd-v22-onoff' "$T/p.js")" 1
eq "retry sync" "$(grep -cF "_splimdRetryTimer = setTimeout" "$T/p.js")" 1
eq "cycle chi sau khi biet trang thai" "$(grep -cF "if (t._splimdKnown) { go(); return; }" "$T/p.js")" 1
eq "khong con nhan Demo" "$(grep -cF "Demo" "$T/p.js")" 0
eq "bang nhan alert chi 1..3" "$(grep -cF "var modes = {1: 'Off', 2: 'Visual', 3: 'Audio & Visual'};" "$T/p.js")" 1
eq "alert doc qua GET speedalert" "$(grep -cF "next ? 'PUT' : 'GET', 'speedalert'" "$T/p.js")" 1
eq "alert ghi body alert=N tuong minh" "$(grep -cF "'alert=' + next" "$T/p.js")" 1
eq "khong con toggle=1" "$(grep -cF 'toggle=1' "$T/p.js")" 0
eq "alert click tinh next tu trang thai biet" "$(grep -cF "(c >= 1 && c <= 3) ? (c === 3 ? 1 : c + 1) : 0" "$T/p.js")" 1
eq "alert doc sau khi sync settings" "$(grep -cF "t._splimdStatus(0, function() { t._splimdSpeedAlert(0); });" "$T/p.js")" 1
eq "alert re-poll 1 lan" "$(grep -cF "setTimeout(function() { t._splimdSpeedAlert(0); }, 2500)" "$T/p.js")" 1
eq "settings PUT khong mang alert" "$(grep -cF "q = 'alert" "$T/p.js")" 0
eq "can ngoac" "$(tr -cd '{' < "$T/p.js" | wc -c | tr -d ' ')" "$(tr -cd '}' < "$T/p.js" | wc -c | tr -d ' ')"
# row nam o CUOI list: dong truoc "]" la Speed Limit Alert
awk '/SplimdSpeedAlert.*text1/ {getline n; if (n ~ /^[ \t]*\]/) c++} END {exit c==3?0:1}' "$T/p.js" && ok || bad "row khong o cuoi list"
t "current sau va" SR current "$T/p.js"
t "check sau va" SR check "$T/p.js"

# idempotent
cp "$T/p.js" "$T/p1.js"
t "install lai" SR install "$T/p.js"
cmp -s "$T/p1.js" "$T/p.js" && ok || bad "install lai doi file"
cmp -s "$T/orig.js" "$T/p.js.splimd.org" && ok || bad "backup bi doi sau install lai"

# uninstall khoi phuc byte-identical
t "uninstall" SR uninstall "$T/p.js"
cmp -s "$T/orig.js" "$T/p.js" && ok || bad "uninstall khong khoi phuc"
[ ! -e "$T/p.js.splimd.org" ] && ok || bad "backup con sot"
t "uninstall lan 2 (khong co gi)" SR uninstall "$T/p.js"
cmp -s "$T/orig.js" "$T/p.js" && ok || bad "uninstall lan 2 doi file"

# nang cap tu ban cu (chu ky cu) -> khoi phuc tu backup + va lai
t "install (chuan bi nang cap)" SR install "$T/p.js"
sed 's/splimd-v22-onoff/splimd-v14-usercfg/' "$T/p.js" > "$T/p_old.js" && cp "$T/p_old.js" "$T/p.js"
tn "current ban cu" SR current "$T/p.js"
t "nang cap" SR install "$T/p.js"
t "current sau nang cap" SR current "$T/p.js"
eq "nang cap: van 3 row" "$(grep -c "SplimdSource', text1" "$T/p.js")" 3
eq "nang cap: itemCount khong cong don" "$(grep -c 'itemCount : 6' "$T/p.js")" 3
# nang cap tu v17 that (chu ky v17) cung duoc va lai
sed 's/splimd-v22-onoff/splimd-v17-fallback/' "$T/p.js" > "$T/p_v17.js" && cp "$T/p_v17.js" "$T/p.js"
tn "current ban v17" SR current "$T/p.js"
t "nang cap tu v17" SR install "$T/p.js"
t "current sau nang cap v17" SR current "$T/p.js"

# nang cap tu v21 that (checkbox style03) cung duoc va lai
sed 's/splimd-v22-onoff/splimd-v21-checkbox/' "$T/p.js" > "$T/p_v21.js" && cp "$T/p_v21.js" "$T/p.js"
tn "current ban v21" SR current "$T/p.js"
t "nang cap tu v21" SR install "$T/p.js"
t "current sau nang cap v21" SR current "$T/p.js"

# nang cap tu v19 that (con Demo) cung duoc va lai
sed 's/splimd-v22-onoff/splimd-v19-tick/' "$T/p.js" > "$T/p_v19.js" && cp "$T/p_v19.js" "$T/p.js"
tn "current ban v19" SR current "$T/p.js"
t "nang cap tu v19" SR install "$T/p.js"
t "current sau nang cap v19" SR current "$T/p.js"
# row Speed Limit Alert xoay Off -> Visual -> Audio & Visual -> Off (khong con Demo); trang thai la/4 -> chi doc (0)
if [ -n "$(command -v node)" ]; then
cat > "$T/wrap.js" <<'NODEJS'
var fs = require('fs'), src = fs.readFileSync(process.argv[2], 'utf8');
var i = src.indexOf('vehsettingsApp.prototype._splimdAlertClick'), j = src.indexOf('\n};', i) + 3;
var vehsettingsApp = function () {}; eval(src.slice(i, j));
var seen = [], o = { _splimdAlertCur: 0, _splimdSpeedAlert: function (n) { seen.push(n); } }, fails = 0;
[1, 2, 3, 4, 0].forEach(function (c) { o._splimdAlertCur = c; vehsettingsApp.prototype._splimdAlertClick.call(o); });
if (seen.join(',') !== '2,3,1,0,0') { fails++; console.log('FAIL wrap: ' + seen.join(',')); }
process.exit(fails ? 1 : 0);
NODEJS
node "$T/wrap.js" "$T/p.js" && ok || bad "alert xoay Audio & Visual -> Off"
fi

# da va nhung mat backup -> install + uninstall tu choi, khong doi file
cp "$T/p.js" "$T/keep.js"; rm -f "$T/p.js.splimd.org"
sed 's/splimd-v22-onoff/splimd-v14-usercfg/' "$T/keep.js" > "$T/p.js"; cp "$T/p.js" "$T/keep.js"
tn "install ban cu mat backup" SR install "$T/p.js"
cmp -s "$T/keep.js" "$T/p.js" && ok || bad "mat backup: file bi doi"
tn "uninstall mat backup" SR uninstall "$T/p.js"
cmp -s "$T/keep.js" "$T/p.js" && ok || bad "uninstall mat backup: file bi doi"

# ================= Thieu anchor -> fail-closed =================
anchor_case() { # $1 ten, $2 sed expr xoa/doi anchor
    sed "$2" "$T/orig.js" > "$T/a.js"
    am=$(md5sum "$T/a.js" | awk '{print $1}')
    sed "s/^LOCK_MD5=.*/LOCK_MD5=\"$am\"/" "$SRC" > "$T/sra.sh"
    cp "$T/a.js" "$T/a0.js"; rm -f "$T/a.js.splimd.org"
    SPLIMD_VER_INI="$VER" sh "$T/sra.sh" install "$T/a.js" >/dev/null 2>&1 && bad "$1: phai fail"
    cmp -s "$T/a0.js" "$T/a.js" && ok || bad "$1: file bi doi"
    # $3=late: anchor chi bi awk phat hien luc va -> script da cp backup truoc (bug nho: backup mo coi,
    # noi dung = file goc, vo hai) va `check` khong kiem anchor navunlock.
    if [ "$3" = late ]; then
        { [ ! -e "$T/a.js.splimd.org" ] || cmp -s "$T/a0.js" "$T/a.js.splimd.org"; } && ok || bad "$1: backup mo coi khac goc"
    else
        [ ! -e "$T/a.js.splimd.org" ] && ok || bad "$1: sinh backup"
        SPLIMD_VER_INI="$VER" sh "$T/sra.sh" check "$T/a.js" >/dev/null 2>&1 && bad "$1: check phai fail"
    fi
}
anchor_case "thieu list J36" 's/_CHUDJ36CtxtDataListBrightnessControlOn =/_RENAMED =/'
anchor_case "thieu ContextIn J78" 's/_HUDJ78TabCtxtIn = function/_x = function/'
anchor_case "thieu case J36" 's/case "HUDDisplayInformationJ36"/case "Zzz"/'
anchor_case "thieu switch" 's/switch(appData)/switch(zz)/'
anchor_case "thieu callback" 's/_menuItemSelectCallback = function/_other = function/'
anchor_case "thieu hasCaret navunlock" 's/items\[0\]\.hasCaret = false;/items[0].hasCaret = 0;/' late

echo "settings-row: $PASS pass, $FAIL fail"
[ "$FAIL" -eq 0 ]
