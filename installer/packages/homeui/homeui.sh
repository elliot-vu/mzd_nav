#!/bin/sh
# homeui patcher: Mazda Connect 2 style home menu (MainMenu control of the stock UI, firmware 74.00.324A).
#   sh homeui.sh install | uninstall | check | current
# Appends a marker block (/*HOMEUI-BEGIN ... /*HOMEUI-END*/) to the stock MainMenuCtrl.js and MainMenuCtrl.css, both locked on
# their stock md5. Anything that is neither stock nor stock+our block is refused and left untouched.
# Environment (tests): HOMEUI_ROOT (prefix of the car file system, default empty), HOMEUI_PAYLOAD (dir with js.block, css.block, images/),
# HOMEUI_STATE (default /data_persist/homeui), HOMEUI_NOLOCK=1 (skip the version.ini lock).
# Exit codes: 0 ok / yes, 1 error, 2 refused (unsupported or modified file; nothing changed), 3 `current`: not current.
# The root file system must already be writable (the package remounts it). BusyBox 1.19 compatible: head/tail/grep/cmp/md5sum only.
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=${HOMEUI_ROOT:-}
PAYLOAD=${HOMEUI_PAYLOAD:-$HERE/app}
STATE=${HOMEUI_STATE:-/data_persist/homeui}
FIRMWARE=74.00.324
JS_MD5=40ccb293b8c6f80960f0b953dd2e173e
CSS_MD5=84071812f5641ca8c51ae366bd6da674
MM="$ROOT/jci/gui/apps/system/controls/MainMenu"
JS="$MM/js/MainMenuCtrl.js"
CSS="$MM/css/MainMenuCtrl.css"
IMG="$MM/images/homeui"
TMPS=

say() { printf '%s\n' "$*"; }
die() { printf 'homeui: %s\n' "$1" >&2; exit "${2:-1}"; }
cleanup() { [ -z "$TMPS" ] || rm -rf $TMPS 2>/dev/null; }
trap cleanup EXIT
md5f() { set -- $(md5sum "$1" 2>/dev/null) && printf '%s' "$1"; }
md5s() { set -- $(md5sum 2>/dev/null) && printf '%s' "$1"; }

# classify <file> <stock md5> <block>  -> CLS = stock | current | stale | foreign | missing ; CLS_N = line of our marker (stale/current)
classify() {
    CLS=foreign; CLS_N=
    [ -f "$1" ] && [ ! -L "$1" ] || { CLS=missing; return 0; }
    [ "$(md5f "$1")" = "$2" ] && { CLS=stock; return 0; }
    _n=$(grep -n '^/\*HOMEUI-BEGIN' "$1" 2>/dev/null | head -n 1 | cut -d: -f1)
    case "$_n" in ''|*[!0-9]*) return 0 ;; esac
    [ "$_n" -gt 1 ] || return 0
    [ "$(head -n $((_n - 1)) "$1" | md5s)" = "$2" ] || return 0
    CLS_N=$_n
    if tail -n +"$_n" "$1" | cmp -s - "$3"; then CLS=current; else CLS=stale; fi
    return 0
}

fw_lock() {
    [ "${HOMEUI_NOLOCK:-}" = 1 ] && return 0
    grep -q "$FIRMWARE" "$ROOT/jci/version.ini" 2>/dev/null || die "firmware $FIRMWARE required (/jci/version.ini)" 2
}

payload_ok() {
    for _p in js.block css.block; do
        [ -f "$PAYLOAD/$_p" ] && [ -s "$PAYLOAD/$_p" ] || die "payload $_p missing" 1
        [ "$(head -n 1 "$PAYLOAD/$_p" | cut -c1-16)" = "/*HOMEUI-BEGIN v" ] || die "payload $_p: bad first line" 1
        [ "$(tail -n 1 "$PAYLOAD/$_p")" = "/*HOMEUI-END*/" ] || die "payload $_p: bad last line" 1
    done
    ls "$PAYLOAD"/images/*.png >/dev/null 2>&1 || die "payload images missing" 1
}

classify_all() {
    classify "$JS" "$JS_MD5" "$PAYLOAD/js.block"; JS_CLS=$CLS; JS_N=$CLS_N
    classify "$CSS" "$CSS_MD5" "$PAYLOAD/css.block"; CSS_CLS=$CLS; CSS_N=$CLS_N
}

# images_same: IMG holds exactly the payload images
images_same() {
    [ -d "$IMG" ] && [ ! -L "$IMG" ] || return 1
    for _f in "$PAYLOAD"/images/*.png; do cmp -s "$_f" "$IMG/${_f##*/}" || return 1; done
    [ "$(ls "$IMG" | wc -l | tr -d ' ')" = "$(ls "$PAYLOAD"/images/*.png | wc -l | tr -d ' ')" ] || return 1
}

# put_file <tmp> <dest>: sync + atomic replace
put_file() {
    sync
    mv -f "$1" "$2" || { rm -f "$1"; return 1; }
    sync
}

# backup_stock <file> <stock md5> <name> <n>: keep a verified stock copy once (n = our marker line or empty)
backup_stock() {
    [ -f "$STATE/orig/$3" ] && [ "$(md5f "$STATE/orig/$3")" = "$2" ] && return 0
    mkdir -p "$STATE/orig" || return 1
    _b="$STATE/orig/$3.tmp"
    if [ -n "$4" ]; then head -n $(($4 - 1)) "$1" > "$_b"; else cp "$1" "$_b"; fi
    [ "$(md5f "$_b")" = "$2" ] || { rm -f "$_b"; return 1; }
    mv -f "$_b" "$STATE/orig/$3"
}

# apply <file> <block> <stock md5> <n>: stock part (+ our block) -> verified tmp -> mv
apply() {
    _t=$(mktemp "$1.homeui.XXXXXX") || return 1
    TMPS="$TMPS $_t"
    cp -p "$1" "$_t" || return 1
    { if [ -n "$4" ]; then head -n $(($4 - 1)) "$1"; else cat "$1"; fi; cat "$2"; } > "$_t" || return 1
    classify "$_t" "$3" "$2"
    [ "$CLS" = current ] || { rm -f "$_t"; return 1; }
    put_file "$_t" "$1"
}

# strip <file> <stock md5> <n>
strip() {
    _t=$(mktemp "$1.homeui.XXXXXX") || return 1
    TMPS="$TMPS $_t"
    cp -p "$1" "$_t" || return 1
    head -n $(($3 - 1)) "$1" > "$_t" || return 1
    [ "$(md5f "$_t")" = "$2" ] || { rm -f "$_t"; return 1; }
    put_file "$_t" "$1"
}

install_images() {
    _new="$MM/images/.homeui.new"; _old="$MM/images/.homeui.old"
    TMPS="$TMPS $_new $_old"
    rm -rf "$_new" "$_old"
    mkdir "$_new" || return 1
    for _f in "$PAYLOAD"/images/*.png; do
        cp "$_f" "$_new/${_f##*/}" && cmp -s "$_f" "$_new/${_f##*/}" || return 1
    done
    sync
    if [ -e "$IMG" ]; then mv "$IMG" "$_old" || return 1; fi
    mv "$_new" "$IMG" || { [ -e "$_old" ] && mv "$_old" "$IMG"; return 1; }
    rm -rf "$_old"
    sync
}

cmd_check() {
    fw_lock; payload_ok; classify_all
    say "js=$JS_CLS css=$CSS_CLS"
    case "$JS_CLS:$CSS_CLS" in *missing*|*foreign*) die "unsupported or modified MainMenu files (js=$JS_CLS css=$CSS_CLS); nothing changed" 2 ;; esac
    return 0
}

cmd_current() {
    fw_lock; payload_ok; classify_all
    [ "$JS_CLS" = current ] && [ "$CSS_CLS" = current ] && images_same || exit 3
    say "current"
}

cmd_install() {
    cmd_check
    if [ "$JS_CLS" = current ] && [ "$CSS_CLS" = current ] && images_same; then
        mkdir -p "$STATE" && : > "$STATE/active" || die "cannot write $STATE/active"
        say "already current"; return 0
    fi
    backup_stock "$CSS" "$CSS_MD5" MainMenuCtrl.css "$CSS_N" || die "cannot back up stock MainMenuCtrl.css"
    backup_stock "$JS" "$JS_MD5" MainMenuCtrl.js "$JS_N" || die "cannot back up stock MainMenuCtrl.js"
    install_images || die "cannot install images"
    # CSS first: all its rules are scoped under .HmuiOn (added by the JS block), so a half install changes nothing visible
    [ "$CSS_CLS" = current ] || apply "$CSS" "$PAYLOAD/css.block" "$CSS_MD5" "$CSS_N" || die "cannot patch MainMenuCtrl.css"
    if [ "$JS_CLS" != current ]; then
        apply "$JS" "$PAYLOAD/js.block" "$JS_MD5" "$JS_N" || die "cannot patch MainMenuCtrl.js"
    fi
    classify_all
    [ "$JS_CLS" = current ] && [ "$CSS_CLS" = current ] && images_same || die "verification after install failed"
    mkdir -p "$STATE" && : > "$STATE/active" || die "cannot write $STATE/active"
    say "installed"
}

# restore_one <file> <stock md5> <name> <class> <n>
restore_one() {
    case "$4" in
        stock|missing) return 0 ;;
        current|stale) strip "$1" "$2" "$5" && return 0 ;;
    esac
    # foreign / failed strip: put back the verified backup
    if [ -f "$STATE/orig/$3" ] && [ "$(md5f "$STATE/orig/$3")" = "$2" ]; then
        _t=$(mktemp "$1.homeui.XXXXXX") || return 1
        TMPS="$TMPS $_t"
        cp -p "$1" "$_t" 2>/dev/null; cp "$STATE/orig/$3" "$_t" || return 1
        [ "$(md5f "$_t")" = "$2" ] || return 1
        put_file "$_t" "$1" && return 0
    fi
    return 1
}

cmd_uninstall() {
    payload_ok; classify_all
    _bad=0
    restore_one "$JS" "$JS_MD5" MainMenuCtrl.js "$JS_CLS" "$JS_N" || _bad=1
    restore_one "$CSS" "$CSS_MD5" MainMenuCtrl.css "$CSS_CLS" "$CSS_N" || _bad=1
    [ "$_bad" = 0 ] || die "cannot restore the stock MainMenu files (modified, no verified backup); images kept" 2
    classify_all
    [ "$JS_CLS" = stock ] && [ "$CSS_CLS" = stock ] || die "verification after uninstall failed"
    rm -rf "$IMG" "$MM/images/.homeui.new" "$MM/images/.homeui.old"
    rm -rf "$STATE"
    sync
    say "uninstalled"
}

case "${1:-}" in
    install) cmd_install ;;
    uninstall) cmd_uninstall ;;
    check) cmd_check ;;
    current) cmd_current ;;
    *) die "usage: homeui.sh install|uninstall|check|current" 1 ;;
esac
