#!/bin/sh
# apps-menu.sh - them muc "System Health" vao menu Applications cua MZD (systemApp.js).
#
#   sh apps-menu.sh install   <systemApp.js>
#   sh apps-menu.sh uninstall <systemApp.js>
#   sh apps-menu.sh check     <systemApp.js>   # chi kiem, khong sua
#   sh apps-menu.sh current   <systemApp.js>   # exit 0 neu da va ban hien tai
#
# Khoa firmware 74.00.324A: /jci/version.ini + md5 systemApp.js thuoc DANH SACH BIET (goc, hoac goc da qua
# tweak "Remove Safety Warnings" 2.0.0, hoac systemApp.js cua mzd-tweaks 1.0.1 / no-more-disclaimer: cac ban nay chi
# doi khoi Disclaimer, anchor ben duoi van dung 1 lan). Lech ngoai danh sach -> KHONG sua gi (fail-closed). MOT khoi chen duy nhat, bao boi marker, ngay truoc dong
# framework.registerAppLoaded("system", ...) -> go = xoa dung khoi do; kiem lai md5 = goc.
# Backup 1 lan: <file>.syshealth.org. Ma ES5, khong dung thu vien/runtime cua mzd-tweaks.
# Chi tiet co che: docs/apps-menu.md.

LOCK_VER="74.00.324A"
LOCK_MD5="383d7e688256e09b825ced9e3eb69ee9"   # systemApp.js goc 74.00.324A
# Cac md5 duoc chap nhan (file TRUOC khi chen khoi cua ta): goc | goc+Remove Safety Warnings 2.0.0 | mzd-tweaks 1.0.1 no-more-disclaimer
KNOWN_MD5="$LOCK_MD5 f683cb5aceac11b9318c6ed17967e2ec 79f011431b0fdfd746c9fa214be45671"
VER_INI="${SYSHEALTH_VER_INI:-/jci/version.ini}"
BEGIN='/*syshealth-begin v1*/'
END='/*syshealth-end*/'
ANCHOR='framework.registerAppLoaded("system", null, true);'

ACTION="$1"; F="$2"
[ -n "$ACTION" ] && [ -n "$F" ] || { echo "dung: $0 install|uninstall|check|current <systemApp.js>"; exit 2; }
[ -f "$F" ] || { echo "LOI: khong thay file $F"; exit 2; }
BAK="$F.syshealth.org"

fw_version() {
    [ -f "$VER_INI" ] || { echo "?"; return; }
    _v=$(tr -d '\r' < "$VER_INI" | sed -n 's/^JCI_SW_VER=".*_\([0-9][0-9.]*\)".*/\1/p' | head -n 1)
    _p=$(tr -d '\r' < "$VER_INI" | sed -n 's/^JCI_SW_VER_PATCH="\([^"]*\)".*/\1/p' | head -n 1)
    echo "$_v$_p"
}
md5_of() { md5sum "$1" 2>/dev/null | awk '{print $1}'; }
known_md5() { for _k in $KNOWN_MD5; do [ "$1" = "$_k" ] && return 0; done; return 1; }
# $1 = file goc can kiem
locked_ok() {
    command -v md5sum >/dev/null 2>&1 || { echo "  [khoa] khong co md5sum"; return 1; }
    _fv=$(fw_version)
    [ "$_fv" = "$LOCK_VER" ] || { echo "  [khoa] firmware=$_fv, chi ho tro $LOCK_VER"; return 1; }
    _m=$(md5_of "$1")
    known_md5 "$_m" || { echo "  [khoa] md5 systemApp.js=$_m khong thuoc danh sach biet (goc/Remove Safety Warnings/mzd-tweaks 1.0.1)"; return 1; }
    return 0
}
anchors_ok() {
    [ "$(grep -cF "$ANCHOR" "$1")" = 1 ] || { echo "  [thieu] dong $ANCHOR (dung 1)"; return 1; }
    for _a in "_initApplicationsDataList = function" "_updateApplicationStructure = function" "_menuItemSelectCallback = function"; do
        [ "$(grep -cF "$_a" "$1")" = 1 ] || { echo "  [thieu] $_a (dung 1)"; return 1; }
    done
    return 0
}
has_block() { grep -qF "$BEGIN" "$F"; }
nblocks() { grep -cF 'syshealth-begin' "$F"; }

write_block() {
cat <<'JS'
/*syshealth-begin v1*/
(function () { try {
    var P = systemApp.prototype, oi = P._initApplicationsDataList, ou = P._updateApplicationStructure, oc = P._menuItemSelectCallback;
    if (typeof oi !== 'function' || typeof ou !== 'function' || typeof oc !== 'function') { return; }
    function add(self) {
        var l = self._masterApplicationDataList, n = self._applicationsCtxtWiseAppNames, i;
        if (l && l.items) {
            for (i = 0; i < l.items.length; i++) { if (l.items[i].appData && l.items[i].appData.appName === 'syshealth') { break; } }
            if (i === l.items.length) { l.items.push({ appData: { appName: 'syshealth', isVisible: true, audioSourceId: 'None', mmuiEvent: 'SelectSysHealth' }, text1Id: null, text1: 'System Health', disabled: false, itemStyle: 'style01', hasCaret: false }); }
        }
        if (n && n.Applications) {
            for (i = 0; i < n.Applications.length; i++) { if (n.Applications[i] === 'syshealth') { return; } }
            n.Applications.push('syshealth');
        }
    }
    function openApp() {
        if (window.SysHealth && window.SysHealth.open) { window.SysHealth.open(); return; }
        var s = document.createElement('script'); s.type = 'text/javascript'; s.src = 'apps/syshealth/syshealth.js';
        s.onload = function () { if (window.SysHealth) { window.SysHealth.open(); } };
        (document.head || document.documentElement).appendChild(s);
    }
    P._updateApplicationStructure = function () { var r = ou.apply(this, arguments); try { add(this); } catch (e) {} return r; };
    P._initApplicationsDataList = function () { var r = oi.apply(this, arguments); try { add(this); } catch (e) {} return r; };
    P._menuItemSelectCallback = function (lc, ad) {
        if (ad && ad.appName === 'syshealth') { try { openApp(); } catch (e) {} return; }
        return oc.apply(this, arguments);
    };
} catch (e) {} }());
/*syshealth-end*/
JS
}

do_check() {
    echo "Kiem tra: $F"
    _o="$F"; has_block && [ -f "$BAK" ] && _o="$BAK"
    if has_block; then echo "  (da co khoi System Health)"; else locked_ok "$_o" || { echo "  => KHONG va (an toan)."; return 1; }; fi
    anchors_ok "$_o" || { echo "  => thieu anchor, KHONG va."; return 1; }
    echo "  => OK."; return 0
}

do_install() {
    if has_block; then
        [ "$(nblocks)" = 1 ] && grep -qF "$END" "$F" || { echo "LOI: khoi System Health bat thuong -> KHONG sua gi."; return 1; }
        echo "Da cai roi (idempotent), bo qua."; return 0
    fi
    locked_ok "$F" || { echo "LOI: khong sua gi (file/firmware khong phai ban goc $LOCK_VER)."; return 1; }
    anchors_ok "$F" || { echo "LOI: thieu anchor, KHONG sua gi."; return 1; }
    cp "$F" "$BAK" || { echo "LOI: khong backup duoc"; return 1; }   # luon lam moi: file hien tai da qua khoa = ban "truoc khi chen"
    TMP="$F.syshealth.tmp"; BLK="$F.syshealth.blk"
    write_block > "$BLK"
    awk -v blk="$BLK" -v anc="$ANCHOR" '
        index($0, anc) && !d { while ((getline l < blk) > 0) print l; close(blk); d=1 }
        { print }' "$F" > "$TMP" || { rm -f "$TMP" "$BLK"; echo "LOI: awk"; return 1; }
    rm -f "$BLK"
    grep -qF "$BEGIN" "$TMP" && grep -qF "$END" "$TMP" || { rm -f "$TMP"; echo "LOI: khoi chen khong day du"; return 1; }
    cat "$TMP" > "$F" || { rm -f "$TMP"; echo "LOI: ghi that bai"; return 1; }
    rm -f "$TMP"
    echo "Da them System Health vao menu Applications."
}

do_uninstall() {
    has_block || { echo "Khong co khoi System Health, khong lam gi."; return 0; }
    TMP="$F.syshealth.tmp"
    awk -v b="$BEGIN" -v e="$END" '
        index($0, b) { skip=1 }
        !skip { print }
        skip && index($0, e) { skip=0 }' "$F" > "$TMP"
    if known_md5 "$(md5_of "$TMP")"; then
        cat "$TMP" > "$F"; rm -f "$TMP"; rm -f "$BAK"; echo "Da go (khoi phuc dung ban truoc khi chen)."; return 0
    fi
    rm -f "$TMP"
    if [ -f "$BAK" ] && known_md5 "$(md5_of "$BAK")"; then
        cat "$BAK" > "$F"; rm -f "$BAK"; echo "Da khoi phuc tu backup."; return 0
    fi
    echo "LOI: khong khoi phuc duoc ban goc (khong sua gi)."; return 1
}

case "$ACTION" in
    install) do_install ;;
    uninstall) do_uninstall ;;
    check) do_check ;;
    current) has_block && [ "$(nblocks)" = 1 ] && grep -qF "$END" "$F" ;;
    *) echo "dung: $0 install|uninstall|check|current <file>"; exit 2 ;;
esac
