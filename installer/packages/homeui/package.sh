#!/bin/sh
# Home Screen Style: restyles the stock MainMenu control (home menu) like Mazda Connect 2 (left list, thin icons, Soul Red).
# Edits ONLY /jci/gui/apps/system/controls/MainMenu/{js/MainMenuCtrl.js,css/MainMenuCtrl.css} (marker block appended, stock md5 locked)
# + images/homeui/, via homeui.sh. It does NOT touch sm.conf / sm_WCP.conf, so the smconf layer protocol does not apply here.
# Definitions only; PKG_ID / PKG_DIR / APP are set by the framework before use.
HOMEUI_FILES="js.block css.block images/cpg.png images/ic_app.png images/ic_com.png images/ic_ent.png images/ic_nav.png images/ic_set.png images/icf_app.png images/icf_com.png images/icf_ent.png images/icf_nav.png images/icf_set.png"
HOMEUI_MM=/jci/gui/apps/system/controls/MainMenu
HOMEUI_STATE=/data_persist/homeui

homeui_run() { # homeui_run <cmd>: HOMEUI_OUT = output, returns the script's exit code
    HOMEUI_OUT=$(HOMEUI_PAYLOAD="$APP" sh "$PKG_DIR/homeui.sh" "$1" 2>&1)
    _hr=$?
    [ -z "$HOMEUI_OUT" ] || log "homeui $1: $HOMEUI_OUT"
    return $_hr
}

homeui_verify_payload() {
    pkg_check_dir "$PKG_DIR" homeui.sh || fail "Home Screen Style script verification failed: $PKG_ERR"
    pkg_check_dir "$APP" $HOMEUI_FILES || fail "Home Screen Style payload verification failed: $PKG_ERR"
}

pkg_homeui_preflight() {
    homeui_verify_payload
    if [ "$MODE" = uninstall ]; then
        homeui_run check >/dev/null 2>&1 || :   # informational only; uninstall also repairs files we cannot classify via the verified backup
    else
        homeui_run check || fail "Home Screen Style cannot be installed: ${HOMEUI_OUT:-check failed}"
    fi
    if awk '$2=="/" && $4 ~ /(^|,)ro(,|$)/ {f=1} END {exit !f}' /proc/mounts; then
        ROOT_WAS_RO=1
    fi
    mount -o remount,rw / || fail "Cannot remount root read-write"
    ROOT_CHANGED=1
    UI_STATE=running
    progress 25 "Preparing Home Screen Style"
}

pkg_homeui_install() {
    progress 40 "Installing Home Screen Style"
    homeui_run install || fail "Home Screen Style install failed: $HOMEUI_OUT"
    sync
    log "Installed Home Screen Style"
    progress 100 "Home Screen Style installed"
}

pkg_homeui_uninstall() {
    progress 40 "Restoring the original home screen"
    homeui_run uninstall || fail "Home Screen Style uninstall failed: $HOMEUI_OUT"
    sync
    log "Removed Home Screen Style"
    progress 100 "Home Screen Style removed"
}

# Save Logs: state.txt (stock/patched md5s, block markers, images, backups, check result) -> USB logs/homeui/. Reads only.
pkg_homeui_logs() {
    local dst
    dst="$MYDIR/logs/homeui"
    progress 10 "Preparing"
    mkdir -p "$dst" 2>/dev/null || fail "Cannot create logs/homeui on the USB drive"
    APP="$PKG_DIR/app"
    progress 40 "Collecting Home Screen Style state"
    ts7
    {
        echo "Home Screen Style state $TS7"
        if [ -e "$HOMEUI_STATE/active" ]; then echo "active: yes"; else echo "active: no"; fi
        echo "--- md5 (stock js 40ccb293b8c6f80960f0b953dd2e173e, css 84071812f5641ca8c51ae366bd6da674) ---"
        md5sum "$HOMEUI_MM/js/MainMenuCtrl.js" "$HOMEUI_MM/css/MainMenuCtrl.css" 2>&1
        echo "--- marker lines (file:line) ---"
        grep -n '^/\*HOMEUI-' "$HOMEUI_MM/js/MainMenuCtrl.js" "$HOMEUI_MM/css/MainMenuCtrl.css" 2>&1 || echo "(none)"
        echo "--- images ---"
        ls -la "$HOMEUI_MM/images/homeui" 2>&1
        echo "--- backups ---"
        ls -la "$HOMEUI_STATE/orig" 2>&1
        md5sum "$HOMEUI_STATE/orig"/* 2>&1
        echo "--- version.ini ---"
        grep -E 'JCI_SW_VER|JCI_SW_FLAVOR' /jci/version.ini 2>&1
        echo "--- check ---"
        HOMEUI_PAYLOAD="$APP" sh "$PKG_DIR/homeui.sh" check 2>&1
        echo "(exit $?)"
    } > "$dst/state.txt" 2>&1 || :
    [ -s "$dst/state.txt" ] || fail "Cannot write logs/homeui/state.txt"
    [ -z "$LOGS_NOTE_FILE" ] || printf 'Home Screen Style: state saved.\n' > "$LOGS_NOTE_FILE" 2>/dev/null || :
    sync
    progress 100 "Home Screen Style state saved"
    if [ "$LOGS_ALL" != 1 ]; then
        run_end ok
        UI_STATE=done; UI_STEPI=1; UI_MSG="Home Screen Style state saved to logs/homeui/ on the USB drive. You can remove it now (no reboot needed)."
        progress 100 "Done"
        if [ "$UI_MODE" = 1 ]; then ui_wait_req exit 120 || :; else sleep 3; fi
        killall -q jci-dialog 2>/dev/null || :
    fi
}
