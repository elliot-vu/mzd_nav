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
    for f in syshealth.js syshealth.css syshealth.html; do
        install_file "syshealth/$f" "$GUIDIR/$f" "" || { log "install $f failed -> skip System Health menu"; return 0; }
    done
    mkdir -p "$GUIDIR/img" 2>/dev/null || :
    for f in "$APP"/syshealth/img/sign_*.png; do  # bien toc do (fail-soft: thieu anh chi mat nen bien)
        [ -f "$f" ] || continue
        install_file "syshealth/img/$(basename "$f")" "$GUIDIR/img/$(basename "$f")" "" || log "install $(basename "$f") failed (ignored)"
    done
    OUT=$(sh "$APPSMENU" install "$SYSAPP" 2>&1)
    log "apps-menu: $OUT"
    sh "$APPSMENU" current "$SYSAPP" >/dev/null 2>&1 || rm -rf "$GUIDIR"
}
apps_menu_uninstall() {
    AM="$APPSMENU"; [ -f "$AM" ] || AM="$APP/scripts/apps-menu.sh"
    if [ -f "$AM" ] && [ -f "$SYSAPP" ]; then
        sh "$AM" uninstall "$SYSAPP" >/dev/null 2>&1 || log "WARN: apps-menu uninstall reported an error"
    fi
    rm -rf "$GUIDIR" 2>/dev/null || :
    log "apps-menu: removed System Health menu entry (if previously added)"
}
settings_row_uninstall() {
    SR="$SETROW"; [ -f "$SR" ] || SR="$APP/scripts/settings-row.sh"
    [ -f "$SR" ] && [ -f "$VEHJS" ] || return 0
    sh "$SR" uninstall "$VEHJS" >/dev/null 2>&1 || :
    log "settings-row: restored vehsettingsApp.js (if previously patched)"
}

