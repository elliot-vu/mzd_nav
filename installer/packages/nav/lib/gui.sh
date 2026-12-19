#!/bin/sh
# Settings row (vehsettingsApp.js) and System Health menu (systemApp.js).
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
settings_row_install() {
    [ -f "$VEHJS" ] || { log "Missing $VEHJS -> skip Settings row"; return 0; }
    if grep -q "SplimdSource" "$VEHJS" 2>/dev/null; then
        if sh "$SETROW" current "$VEHJS" >/dev/null 2>&1; then
            log "Settings row already installed -> kept"
            return 0
        fi
        # Ban va cu (row nam sai list, khong hien) -> nang cap, khong hoi lai
        OUT=$(sh "$SETROW" install "$VEHJS" 2>&1)
        log "settings-row (upgrade): $OUT"
        return 0
    fi
    if [ -x /jci/tools/jci-dialog ] && [ "$UI_MODE" != 1 ]; then
        killall -q jci-dialog 2>/dev/null || :
        /jci/tools/jci-dialog --question --title="$MOD_NAME" \
            --text="Add HUD options, including Speed Limit Alert, to\nSettings > AD-Disp?\nRequires firmware 74.00.324A. Uninstall restores the original menu." \
            --ok-label="Add" --cancel-label="Skip" || return 0
    fi
    if ! sh "$SETROW" check "$VEHJS" >/dev/null 2>&1; then
        log "settings-row check failed -> skipped: $(sh "$SETROW" check "$VEHJS" 2>&1 | tr '\n' ' ')"
        message "Settings row needs firmware 74.00.324A.\nSkipped Settings row; speed limit still works (default config)."
        sleep 3
        return 0
    fi
    OUT=$(sh "$SETROW" install "$VEHJS" 2>&1)
    log "settings-row: $OUT"
}
gui_tar_install() { # GUI files from ONE archive (syshealth/syshealth.tar): verify md5 -> list check -> extract to staging -> move in. rc 1 = archive unusable (caller skips the menu)
    _gt="$APP/syshealth/syshealth.tar"
    [ -f "$_gt" ] && [ "$HAVE_MD5" = 1 ] && command -v tar >/dev/null 2>&1 || { log "GUI archive unavailable -> skip System Health"; return 1; }
    _gs=$(lookup_sum syshealth/syshealth.tar 2>/dev/null || :)
    [ -n "$_gs" ] && [ "$_gs" != "${_gs#* }" ] || { log "GUI archive has no checksum -> skip System Health"; return 1; }
    _gm=${_gs%% *}; _gz=${_gs#* }
    _gsig="$GUIDIR/.tar.sig"
    if [ "$(cat "$_gsig" 2>/dev/null)" = "$_gm:$_gz" ] && [ -f "$GUIDIR/syshealth.js" ] && [ -f "$GUIDIR/syshealth.css" ] && [ -f "$GUIDIR/syshealth.html" ] && [ -d "$GUIDIR/img" ]; then
        log "Skip unchanged GUI archive"; ui_add $(( _gz / 1024 )); return 0
    fi
    [ -z "$UI_STATUS" ] || UI_MSG="Installing System Health files"
    [ "$(fsize "$_gt")" = "$_gz" ] && [ "$(md5f "$_gt")" = "$_gm" ] || { log "GUI archive size/md5 mismatch -> skip System Health"; return 1; }
    _gl=$(tar -tf "$_gt" 2>/dev/null) || { log "GUI archive unreadable -> skip System Health"; return 1; }
    [ -n "$_gl" ] || return 1
    # only expected, relative, flat names (no absolute/.. paths, no links to elsewhere)
    if printf '%s\n' "$_gl" | grep -v -E '^(syshealth\.(js|css|html)|img/|img/sign_[A-Za-z0-9_.-]+\.png)$' | grep -q .; then
        log "GUI archive has unexpected members -> skip System Health"; return 1
    fi
    _gst="$GUIDIR/.stage"
    rm -rf "$_gst" 2>/dev/null; mkdir "$_gst" || return 1
    upt; _gt0=$UPT
    if ! tar -xf "$_gt" -C "$_gst" 2>/dev/null || [ ! -s "$_gst/syshealth.js" ] || [ ! -s "$_gst/syshealth.css" ] || [ ! -s "$_gst/syshealth.html" ] || [ ! -d "$_gst/img" ]; then
        log "GUI archive extract failed -> skip System Health"; rm -rf "$_gst"; return 1
    fi
    rm -rf "$GUIDIR/.img.old" 2>/dev/null
    if [ -d "$GUIDIR/img" ]; then mv "$GUIDIR/img" "$GUIDIR/.img.old" || { rm -rf "$_gst"; return 1; }; fi
    if ! mv "$_gst/img" "$GUIDIR/img"; then
        [ ! -d "$GUIDIR/.img.old" ] || mv "$GUIDIR/.img.old" "$GUIDIR/img" 2>/dev/null || :
        rm -rf "$_gst"; return 1
    fi
    rm -rf "$GUIDIR/.img.old" 2>/dev/null
    for _gf in syshealth.js syshealth.css syshealth.html; do
        mv -f "$_gst/$_gf" "$GUIDIR/$_gf" || { rm -rf "$_gst"; return 1; }
    done
    rm -rf "$_gst" 2>/dev/null
    printf '%s:%s\n' "$_gm" "$_gz" > "$_gsig" 2>/dev/null || :
    [ -z "$UI_STATUS" ] || UI_MSG=""
    ui_add $(( _gz / 1024 ))
    upt; log "GUI archive installed ($(printf '%s\n' "$_gl" | wc -l) members) in $((UPT - _gt0)) s"
    return 0
}
apps_menu_install() { # System Health entry in Applications menu (fail-soft: skipped on any mismatch, services still work)
    [ -f "$SYSAPP" ] || { log "Missing $SYSAPP -> skip System Health menu"; return 0; }
    chmod +x "$APPSMENU" 2>/dev/null || :
    if sh "$APPSMENU" current "$SYSAPP" >/dev/null 2>&1; then
        mkdir -p "$GUIDIR" 2>/dev/null || :
    elif ! sh "$APPSMENU" check "$SYSAPP" >/dev/null 2>&1; then
        log "apps-menu check failed -> skipped: $(sh "$APPSMENU" check "$SYSAPP" 2>&1 | tr '\n' ' ')"
        return 0
    fi
    mkdir -p "$GUIDIR" || { log "Cannot create $GUIDIR -> skip System Health menu"; return 0; }
    # no loose-file fallback: missing/bad archive -> skip the menu (services still work)
    if ! gui_tar_install; then
        [ -z "$UI_STATUS" ] || UI_MSG=""
        log "System Health GUI archive unusable -> skip System Health menu"
        return 0
    fi
    OUT=$(sh "$APPSMENU" install "$SYSAPP" 2>&1)
    log "apps-menu: $OUT"
    if sh "$APPSMENU" current "$SYSAPP" >/dev/null 2>&1; then
        favorite_install
    elif ! grep -qF '/*syshealth-begin' "$SYSAPP"; then
        rm -rf "$GUIDIR"
    fi
}
apps_menu_uninstall() {
    favorite_edit_confs uninstall || fail "Cannot remove Favorite shortcut from jciMMUI"
    AM="$APPSMENU"; [ -f "$AM" ] || AM="$APP/scripts/apps-menu.sh"
    if [ -f "$AM" ] && [ -f "$SYSAPP" ]; then
        sh "$AM" uninstall "$SYSAPP" >/dev/null 2>&1 || log "WARN: apps-menu uninstall reported an error"
    fi
    rm -rf "$GUIDIR" 2>/dev/null || :
    log "apps-menu: removed System Health menu entry (if previously added)"
}

favorite_edit_confs() (
    hook="$HSDIR/libsyshealth_favorite.so"
    for conf in $CONFS; do
        [ -f "$conf" ] || continue
        if [ "$1" = uninstall ] && ! grep -qF "$hook" "$conf"; then continue; fi
        [ ! -L "$conf" ] || return 1
        stage=$(mktemp "${conf}.favorite.XXXXXX") || return 1
        if ! cp -p "$conf" "$stage" ||
            ! MODE="$1" patch_sm "$conf" "" jciMMUI "$hook" > "$stage" ||
            { [ "$1" = install ] && ! grep -qF "$hook" "$stage"; } ||
            { [ "$1" = uninstall ] && grep -qF "$hook" "$stage"; }; then
            rm -f "$stage"
            return 1
        fi
        if cmp -s "$conf" "$stage"; then
            rm -f "$stage"
        elif ! mv -f "$stage" "$conf"; then
            rm -f "$stage"
            return 1
        fi
    done
)

favorite_install() {
    if [ "$(md5f /jci/mmui/uia/libjciuiacommon.so)" != e802f0b4bde78770fdcb6d65c372f0b7 ] ||
        [ "$(md5f /jci/lib/libjciuiamgr.so)" != e92589fa4ed91a2f5dffe27eb17b6056 ] ||
        [ ! -f "$APP/bin/libsyshealth_favorite.so" ] ||
        [ -z "$(lookup_sum bin/libsyshealth_favorite.so)" ]; then
        log "Favorite shortcut skipped: unsupported MMUI or missing shortcut library"
        return 0
    fi
    install_file bin/libsyshealth_favorite.so "$HSDIR/libsyshealth_favorite.so" ""
    chmod 0644 "$HSDIR/libsyshealth_favorite.so" || fail "Cannot set Favorite library permissions"
    if favorite_edit_confs install; then
        log "Favorite shortcut installed for jciMMUI"
    else
        favorite_edit_confs uninstall || fail "Cannot restore jciMMUI config after Favorite setup"
        log "Favorite shortcut skipped: cannot update jciMMUI config"
    fi
}
settings_row_uninstall() {
    SR="$SETROW"; [ -f "$SR" ] || SR="$APP/scripts/settings-row.sh"
    [ -f "$SR" ] && [ -f "$VEHJS" ] || return 0
    sh "$SR" uninstall "$VEHJS" >/dev/null 2>&1 || :
    log "settings-row: restored vehsettingsApp.js (if previously patched)"
}

