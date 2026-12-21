#!/bin/sh
# homeui.sh against a sandbox copy of the REAL stock MainMenu files (HOMEUI_STOCK_ROOT, default: the extracted 74.00.324A rootfs).
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
STOCK=${HOMEUI_STOCK_ROOT:-$HOME/workspace/retrofit/extracted/rootfs1upd/rootfs}
MMREL=jci/gui/apps/system/controls/MainMenu
[ -f "$STOCK/$MMREL/js/MainMenuCtrl.js" ] || { echo "SKIP test_homeui: stock rootfs not found ($STOCK)"; exit 0; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
SH=${TEST_SH:-sh}
R="$T/root"; S="$T/state"
mkdir -p "$R/$MMREL/js" "$R/$MMREL/css" "$R/$MMREL/images" "$R/jci"
cp "$STOCK/$MMREL/js/MainMenuCtrl.js" "$R/$MMREL/js/"; cp "$STOCK/$MMREL/css/MainMenuCtrl.css" "$R/$MMREL/css/"
cp "$STOCK/jci/version.ini" "$R/jci/"
JS="$R/$MMREL/js/MainMenuCtrl.js"; CSS="$R/$MMREL/css/MainMenuCtrl.css"
JSM=40ccb293b8c6f80960f0b953dd2e173e; CSSM=84071812f5641ca8c51ae366bd6da674
m() { set -- $(md5sum "$1"); echo "$1"; }
run() { HOMEUI_ROOT="$R" HOMEUI_STATE="$S" $SH "$ROOT/installer/packages/homeui/homeui.sh" "$@"; }
n=0; bad=0
ok() { n=$((n+1)); if [ "$1" = 0 ]; then :; else bad=$((bad+1)); echo "FAIL: $2"; fi; }
t() { _d=$1; shift; "$@" >/dev/null 2>&1; ok $? "$_d"; }
f() { _d=$1; shift; "$@" >/dev/null 2>&1; [ $? != 0 ]; ok $? "$_d"; }
eqm() { [ "$(m "$1")" = "$2" ]; }

[ "$(m "$JS")" = $JSM ] && [ "$(m "$CSS")" = $CSSM ] || { echo "SKIP test_homeui: rootfs files are not the 74.00.324A stock"; exit 0; }
f "current before install" run current
t "check stock" run check
t "install" run install
f "stock js changed" eqm "$JS" $JSM
t "current after install" run current
cp "$JS" "$T/js1"; cp "$CSS" "$T/css1"
t "reinstall idempotent" run install
cmp -s "$JS" "$T/js1" && cmp -s "$CSS" "$T/css1"; ok $? "reinstall leaves bytes"
[ -f "$S/active" ] && [ -f "$S/orig/MainMenuCtrl.js" ]; ok $? "state + backup"
# stale older block of ours is stripped and re-applied
n0=$(grep -n '^/\*HOMEUI-BEGIN' "$JS" | head -1 | cut -d: -f1)
{ head -n $((n0-1)) "$JS"; echo "/*HOMEUI-BEGIN v0*/"; echo "old();"; } > "$T/stale"; cp "$T/stale" "$JS"
f "stale not current" run current
t "stale reapplied" run install
cmp -s "$JS" "$T/js1"; ok $? "stale -> same bytes"
t "uninstall" run uninstall
eqm "$JS" $JSM && eqm "$CSS" $CSSM; ok $? "uninstall restores stock md5"
[ ! -e "$R/$MMREL/images/homeui" ] && [ ! -e "$S" ]; ok $? "uninstall removes images/state"
t "uninstall again is a no-op" run uninstall
# foreign file: refused, unchanged
echo "// someone else" >> "$JS"; h=$(m "$JS")
f "foreign refused (install)" run install
[ "$(m "$JS")" = "$h" ] && eqm "$CSS" $CSSM && [ ! -e "$R/$MMREL/images/homeui" ]; ok $? "foreign: nothing changed"
f "foreign uninstall without backup refused" run uninstall
[ "$(m "$JS")" = "$h" ]; ok $? "foreign uninstall unchanged"
# foreign after install: uninstall restores from the verified backup
cp "$STOCK/$MMREL/js/MainMenuCtrl.js" "$JS"; t "install again" run install
echo "// tamper" >> "$JS"
t "uninstall restores via backup" run uninstall
eqm "$JS" $JSM && eqm "$CSS" $CSSM; ok $? "backup restore md5"
# wrong firmware refused
sed 's/74\.00\.324/75.00.000/' "$STOCK/jci/version.ini" > "$R/jci/version.ini"
f "other firmware refused" run install
eqm "$JS" $JSM; ok $? "other firmware unchanged"
[ $bad = 0 ] && echo "test_homeui ($SH): $n checks OK" || { echo "test_homeui: $bad of $n FAILED"; exit 1; }
