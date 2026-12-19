#!/bin/sh
# run_uninstall.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
run_uninstall() {
    nav_layer_legacy       # old standalone/integrated optimizer state without a registered layer -> register or refuse
    smconf_preflight       # unrecognised layer state / damaged layer -> refuse before anything changes
    ui_stage 0 "Removing services"
    smconf_begin           # layers (e.g. optimizer) ON -> original confs back BEFORE our first sm*.conf edit (rebuilt on the clean conf after)
    legacy_cleanup
    ui_fix
    for c in $CONFS; do
        [ -f "$c" ] && [ ! -L "$c" ] || continue
        if [ "$(uc_count "$c")" != 0 ]; then
            uc_apply_edit "$c" del
            log "Removed usercfg service from $c"
        fi
    done
    for c in $CONFS; do
        [ -f "$c" ] || continue
        grep -qF 'name="usercfg"' "$c" 2>/dev/null && fail "usercfg reference remains in $c"
    done
    pkill -x usercfg 2>/dev/null || :
    rm -rf "$UCDIR" || fail "Cannot remove $UCDIR"
    ui_fix
    for c in $CONFS; do
        [ -f "$c" ] && [ ! -L "$c" ] || continue
        if [ "$(bs_count "$c")" != 0 ]; then
            bs_apply_edit "$c" del
            log "Removed btle_svc service from $c"
        fi
        grep -qF 'name="btle_svc"' "$c" 2>/dev/null && fail "btle_svc reference remains in $c"
    done
    pkill -x btle_svc 2>/dev/null || :
    rm -rf "$BSDIR" || fail "Cannot remove $BSDIR"
    ui_fix
    for c in $CONFS; do
        [ -f "$c" ] && [ ! -L "$c" ] || continue
        if [ "$(da_count "$c")" != 0 ]; then
            da_apply_edit "$c" del
            log "Removed drive_assist_svc service from $c"
        fi
        grep -qF 'name="drive_assist_svc"' "$c" 2>/dev/null && fail "drive_assist_svc reference remains in $c"
    done
    pkill -x drive_assist_svc 2>/dev/null || :
    rm -rf "$DADIR" || fail "Cannot remove $DADIR"
    ui_fix
    for c in $CONFS; do
        [ -f "$c" ] && [ ! -L "$c" ] || continue
        if [ "$(nh_count "$c")" != 0 ]; then
            nh_apply_edit "$c" del
            log "Removed navigation_hud_svc service from $c"
        fi
        grep -qF 'name="navigation_hud_svc"' "$c" 2>/dev/null && fail "navigation_hud_svc reference remains in $c"
    done
    pkill -x navigation_hud_svc 2>/dev/null || :
    rm -rf "$NHDIR" || fail "Cannot remove $NHDIR"
    ui_fix
    ui_stage 1 "Removing Applications menu entry"
    apps_menu_uninstall
    ui_fix
    for c in $CONFS; do
        [ -f "$c" ] && [ ! -L "$c" ] || continue
        if [ "$(hs_count "$c")" != 0 ]; then
            hs_apply_edit "$c" del
            log "Removed health_svc service from $c"
        fi
        grep -qF 'name="health_svc"' "$c" 2>/dev/null && fail "health_svc reference remains in $c"
    done
    pkill -x health_svc 2>/dev/null || :
    rm -rf "$HSDIR" || fail "Cannot remove $HSDIR"
    ui_fix
    ui_stage 1 "Restoring Settings"
    settings_row_uninstall
    ui_fix
    ui_stage 2 "Removing HUD library"
    cphud_apply            # MODE=uninstall: un-hook jciCARPLAY, restore NaviSupported
    ui_fix
    for c in $CONFS; do
        [ -f "$c" ] && [ ! -L "$c" ] || continue
        grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$c" 2>/dev/null || continue
        S=$(bds_state "$c")
        if [ "$(st_get "$S" ours)" != 0 ] || [ "$(st_get "$S" legacy)" != 0 ]; then
            btle_apply_edit "$c" del
            log "Removed btle_shim hook from $c"
        fi
    done
    for c in $CONFS; do
        [ -f "$c" ] || continue
        if grep -q 'libbtle_shim' "$c" 2>/dev/null; then
            fail "Reference to libbtle_shim remains in $c"
        fi
    done
    if [ -f "$BTLE_LEGACY" ]; then
        rm -f "$BTLE_LEGACY"
        log "Removed legacy $BTLE_LEGACY"
    fi
    ui_fix
    smconf_commit          # after the last sm*.conf edit: layers were ON -> rebuilt on the clean (nav-free) confs
    ui_stage 3 "Cleaning up"
    rm -rf "$BDIR" || fail "Cannot remove $BDIR"
    rm -f "$CPHUD_HOOK" "$CPHUD_BAK" || fail "Cannot remove HUD library"
    rmdir "$CPHUD_DIR" 2>/dev/null || :
    # autostreet.state lives in MOD_DIR (removed below). NOTE: the shell cannot restore CHudNavigation
    # (needs the settings client API inside jciCARPLAY); if the car was left on Lane+TBT (3) the user
    # sets it back via Settings > Display Information > Navigation.
    [ -d "$MOD_DIR" ] && rm -rf "$MOD_DIR"
    DONE_NOTE="\nCarPlay HUD and speed limit were removed."
    if ! mazda_alert_restore; then
        log "WARN: Mazda alert restore incomplete; saved $ALERT_BACKUP"
        DONE_NOTE="$DONE_NOTE\nMazda alert settings could not be restored. Check Settings."
    fi
    DONE_NOTE="$DONE_NOTE$SMCONF_NOTE"
    # Persistent logs are the user's data: keep by default, delete only on explicit confirmation.
    if [ -d "$HLDIR" ]; then
        if ask_yes_no "$MOD_NAME" "Also delete the saved logs from the car? Choose No to keep them." 60; then
            rm -rf "$HLDIR" 2>/dev/null || log "WARN: cannot remove $HLDIR"
            log "hudlogs: deleted on user confirmation"
            DONE_NOTE="$DONE_NOTE\nSaved logs were deleted."
        else
            log "hudlogs: kept (default)"
            DONE_NOTE="$DONE_NOTE\nSaved logs were kept in $HLDIR."
        fi
    fi
    ui_fix
    log "uninstall finished"
}
