#!/bin/sh
# Sandbox test cho scripts/apps-menu.sh (can ban systemApp.js goc: SYSAPP_ORG hoac mac dinh duong dan mzd-tweaks 1.0.1)
cd "$(dirname "$0")/.." || exit 1
ORG="${SYSAPP_ORG:-$HOME/Downloads/mzd-v74-tweaks-1.0.1/jci-org/systemApp.js.org}"
if [ ! -f "$ORG" ]; then echo "SKIP apps_menu test: khong co systemApp.js goc ($ORG)"; exit 0; fi
SB=$(mktemp -d) || exit 1; trap 'rm -rf "$SB"' EXIT
F="$SB/systemApp.js"; cp "$ORG" "$F"
printf 'JCI_SW_VER="cmu150_ADR_74.00.324"\nJCI_SW_VER_PATCH="A"\n' > "$SB/version.ini"
export SYSHEALTH_VER_INI="$SB/version.ini"
S=scripts/apps-menu.sh; fail=0
ck() { if [ "$1" = 0 ]; then :; else echo "FAIL: $2"; fail=$((fail+1)); fi; }
M0=$(md5sum "$F" | awk '{print $1}')
[ "$M0" = 383d7e688256e09b825ced9e3eb69ee9 ] || { echo "SKIP: systemApp.js goc md5 khac"; exit 0; }
sh $S check "$F" >/dev/null; ck $? "check goc"
sh $S current "$F"; [ $? -ne 0 ]; ck $? "current truoc khi cai phai fail"
sh $S install "$F" >/dev/null; ck $? "install"
sh $S current "$F"; ck $? "current sau cai"
M1=$(md5sum "$F" | awk '{print $1}')
sh $S install "$F" >/dev/null; ck $? "install lan 2"
[ "$M1" = "$(md5sum "$F" | awk '{print $1}')" ]; ck $? "idempotent"
[ "$(grep -c 'syshealth-begin' "$F")" = 1 ]; ck $? "1 khoi"
[ -f "$F.syshealth.org" ]; ck $? "co backup"
sed 's/syshealth-begin v2/syshealth-begin v1/' "$F" > "$SB/v1.js"
cp "$SB/v1.js" "$F"
sh $S current "$F"; [ $? -ne 0 ]; ck $? "v1 can upgrade"
sh $S install "$F" >/dev/null; ck $? "upgrade v1 -> v2"
[ "$M1" = "$(md5sum "$F" | awk '{print $1}')" ]; ck $? "upgrade produces current block"
grep -n 'syshealth-end' "$F" | head -1 >/dev/null; ck $? "co marker end"
sh $S uninstall "$F" >/dev/null; ck $? "uninstall"
[ "$(md5sum "$F" | awk '{print $1}')" = "$M0" ]; ck $? "uninstall khoi phuc dung md5 goc"
[ ! -f "$F.syshealth.org" ]; ck $? "backup da xoa"
sh $S uninstall "$F" >/dev/null; ck $? "uninstall khi chua cai = ok"
# file bi mod khac sua -> fail-closed
echo "/*foreign*/" >> "$F"; M2=$(md5sum "$F" | awk '{print $1}')
sh $S install "$F" >/dev/null 2>&1; [ $? -ne 0 ]; ck $? "foreign-patched bi tu choi"
[ "$M2" = "$(md5sum "$F" | awk '{print $1}')" ]; ck $? "foreign: khong doi file"
cp "$ORG" "$F"
# sai firmware
printf 'JCI_SW_VER="cmu150_ADR_75.00.100"\n' > "$SB/version.ini"
sh $S install "$F" >/dev/null 2>&1; [ $? -ne 0 ]; ck $? "sai firmware bi tu choi"
[ "$M0" = "$(md5sum "$F" | awk '{print $1}')" ]; ck $? "sai firmware: khong doi file"
# uninstall khi file sau-cai bi sua them -> khoi phuc tu backup
printf 'JCI_SW_VER="cmu150_ADR_74.00.324"\nJCI_SW_VER_PATCH="A"\n' > "$SB/version.ini"
sh $S install "$F" >/dev/null; echo "/*extra*/" >> "$F"
sh $S uninstall "$F" >/dev/null; ck $? "uninstall sau khi bi sua them"
[ "$M0" = "$(md5sum "$F" | awk '{print $1}')" ]; ck $? "uninstall -> goc"
# --- mzd-tweaks coexistence: variantes de systemApp.js (danh sach md5 biet) ---
printf 'JCI_SW_VER="cmu150_ADR_74.00.324"\nJCI_SW_VER_PATCH="A"\n' > "$SB/version.ini"
variant() { # $1=file bien the, $2=ten
    [ -f "$1" ] || { echo "SKIP variant $2: khong co $1"; return; }
    cp "$1" "$F"; MV=$(md5sum "$F" | awk '{print $1}')
    sh $S install "$F" >/dev/null; ck $? "$2: install"
    sh $S current "$F"; ck $? "$2: current"
    [ "$(grep -c 'syshealth-begin' "$F")" = 1 ]; ck $? "$2: 1 khoi"
    sh $S install "$F" >/dev/null; ck $? "$2: install lan 2 idempotent"
    sh $S uninstall "$F" >/dev/null; ck $? "$2: uninstall"
    [ "$MV" = "$(md5sum "$F" | awk '{print $1}')" ]; ck $? "$2: uninstall tra dung md5 truoc khi chen"
    [ ! -f "$F.syshealth.org" ]; ck $? "$2: backup da xoa"
    sh $S uninstall "$F" >/dev/null; ck $? "$2: uninstall lan 2 = ok"
}
RSWP="${MZD2_RSW_PATCH:-$HOME/Downloads/mzd-v74-tweaks-2.0.0/tweaks/remove-safety-warnings/assets/change.patch}"
if [ -f "$RSWP" ] && command -v patch >/dev/null 2>&1; then
    cp "$ORG" "$SB/rsw.data" && ( cd "$SB" && patch -s rsw.data < "$RSWP" >/dev/null 2>&1 )
    [ "$(md5sum "$SB/rsw.data" | awk '{print $1}')" = f683cb5aceac11b9318c6ed17967e2ec ]; ck $? "Remove Safety Warnings 2.0.0: md5 file vá = f683cb5a..."
    variant "$SB/rsw.data" "remove-safety-warnings 2.0.0"
else echo "SKIP RSW variant"; fi
variant "$(dirname "$ORG")/../jci-mods/systemApp.js" "mzd-tweaks 1.0.1 no-more-disclaimer"
# RSW go bo SAU khi ta cai (file bi tra ve goc, khoi cua ta mat) -> check/current fail, install lai OK
cp "$ORG" "$F"; sh $S install "$F" >/dev/null; cp "$ORG" "$F"
sh $S current "$F"; [ $? -ne 0 ]; ck $? "file bi tra ve goc: current fail"
sh $S install "$F" >/dev/null; ck $? "cai lai sau khi file bi tra ve goc"; sh $S uninstall "$F" >/dev/null
[ "$M0" = "$(md5sum "$F" | awk '{print $1}')" ]; ck $? "cuoi: ve goc"
rm -f "$F.syshealth.org"
# --- GUI render/scroll test ---
if command -v node >/dev/null 2>&1; then node tests/syshealth_ui_test.js || fail=$((fail+1)); else echo "SKIP syshealth_ui: khong co node"; fi
# --- JS coexistence (node, sandbox vm) ---
if command -v node >/dev/null 2>&1; then node tests/apps_coexist_test.js || fail=$((fail+1)); else echo "SKIP apps_coexist: khong co node"; fi
[ $fail = 0 ] && echo "apps_menu test: OK" || { echo "apps_menu test: $fail FAIL"; exit 1; }
