#!/bin/sh
# run_install.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
run_install() {
    ui_stage 0 "Checking files"
    # Preflight: everything is verified BEFORE the first change (fail-closed).
    preflight_payload
    [ -f "$MASTER" ] || fail "Missing $MASTER"
    HOOKABLE=""
    for c in $CONFS; do
        [ -f "$c" ] || continue
        [ ! -L "$c" ] || fail "Config is a symbolic link: $c"
        grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$c" 2>/dev/null || continue
        S=$(bds_state "$c")
        [ "$(st_get "$S" targets)" = 1 ] && [ "$(st_get "$S" bad)" = 0 ] || fail "Cannot parse bds in $c ($S)"
        [ "$(st_get "$S" foreign)" = 0 ] || fail "bds in $c already has a foreign LD_PRELOAD; refusing (nothing changed)"
        HOOKABLE="$HOOKABLE $c"
    done

    UCHOOK=""
    for c in $HOOKABLE; do
        _n=$(grep -cF 'name="usercfg"' "$c" 2>/dev/null || :)
        _k=$(uc_count "$c")
        if [ "$_k" = 0 ] && [ "$_n" != 0 ]; then fail "A foreign usercfg service exists in $c; refusing (nothing changed)"; fi
        [ "$_k" = 2 ] || [ "$_k" = 0 ] || fail "Unexpected usercfg markers in $c ($_k)"
        UCHOOK="$UCHOOK $c"
    done
    [ -n "$UCHOOK" ] || fail "No sm.conf with a bds entry found for the usercfg service"
    NHHOOK=""
    for c in $HOOKABLE; do
        _n=$(grep -cF 'name="navigation_hud_svc"' "$c" 2>/dev/null || :)
        _k=$(nh_count "$c")
        if [ "$_k" = 0 ] && [ "$_n" != 0 ]; then fail "A foreign navigation_hud_svc service exists in $c; refusing (nothing changed)"; fi
        [ "$_k" = 2 ] || [ "$_k" = 0 ] || fail "Unexpected navigation_hud_svc markers in $c ($_k)"
        NHHOOK="$NHHOOK $c"
    done
    [ -n "$NHHOOK" ] || fail "No sm.conf with a bds entry found for the navigation_hud_svc service"
    DAHOOK=""
    for c in $HOOKABLE; do
        _n=$(grep -cF 'name="drive_assist_svc"' "$c" 2>/dev/null || :)
        _k=$(da_count "$c")
        if [ "$_k" = 0 ] && [ "$_n" != 0 ]; then fail "A foreign drive_assist_svc service exists in $c; refusing (nothing changed)"; fi
        [ "$_k" = 2 ] || [ "$_k" = 0 ] || fail "Unexpected drive_assist_svc markers in $c ($_k)"
        DAHOOK="$DAHOOK $c"
    done
    [ -n "$DAHOOK" ] || fail "No sm.conf with a bds entry found for the drive_assist_svc service"
    BSHOOK=""
    for c in $HOOKABLE; do
        _n=$(grep -cF 'name="btle_svc"' "$c" 2>/dev/null || :)
        _k=$(bs_count "$c")
        if [ "$_k" = 0 ] && [ "$_n" != 0 ]; then fail "A foreign btle_svc service exists in $c; refusing (nothing changed)"; fi
        [ "$_k" = 2 ] || [ "$_k" = 0 ] || fail "Unexpected btle_svc markers in $c ($_k)"
        BSHOOK="$BSHOOK $c"
    done
    [ -n "$BSHOOK" ] || fail "No sm.conf with a bds entry found for the btle_svc service"
    HSHOOK=""
    for c in $HOOKABLE; do
        _n=$(grep -cF 'name="health_svc"' "$c" 2>/dev/null || :)
        _k=$(hs_count "$c")
        if [ "$_k" = 0 ] && [ "$_n" != 0 ]; then fail "A foreign health_svc service exists in $c; refusing (nothing changed)"; fi
        [ "$_k" = 2 ] || [ "$_k" = 0 ] || fail "Unexpected health_svc markers in $c ($_k)"
        HSHOOK="$HSHOOK $c"
    done
    [ -n "$HSHOOK" ] || fail "No sm.conf with a bds entry found for the health_svc service"

    nav_layer_legacy       # old standalone/integrated optimizer state without a registered layer -> register or refuse
    smconf_preflight       # unrecognised layer state / damaged layer -> refuse before anything changes
    ui_fix "Checking files"
    smconf_begin           # layers (e.g. optimizer) ON -> original confs back BEFORE our first sm*.conf edit (rebuilt at the end)
    ui_stage 1 "Installing HUD library"
    legacy_cleanup
    ui_fix
    cphud_apply            # install/update the .so + hook jciCARPLAY + NaviSupported
    ui_fix
    ui_stage 2 "Installing services"

    # usercfg: stop a running copy, install atomically, config, then the sm entries (last).
    mkdir -p "$UCDIR" "$UCBAK" || fail "Cannot create $UCDIR"
    pkill -x usercfg 2>/dev/null || :
    install_file "bin/usercfg" "$UCBIN" "$UCDIR/.usercfg.sig"
    chmod 0755 "$UCBIN" 2>/dev/null || :
    uc_config_install
    for c in $UCHOOK; do
        uc_backup_conf "$c"
        if [ "$(uc_count "$c")" = 2 ]; then
            log "usercfg entry already present in $c (kept)"
        else
            uc_apply_edit "$c" add
            log "Added usercfg service to $c"
        fi
    done

    ui_fix
    # navigation_hud_svc: sole owner of the HUD wire (Msg1/Msg2/lanes); stop a running copy, atomic install, then sm entries.
    mkdir -p "$NHDIR" "$NHBAK" || fail "Cannot create $NHDIR"
    pkill -x navigation_hud_svc 2>/dev/null || :
    install_file "bin/navigation_hud_svc" "$NHBIN" "$NHDIR/.navigation_hud_svc.sig"
    chmod 0755 "$NHBIN" 2>/dev/null || :
    for c in $NHHOOK; do
        nh_backup_conf "$c"
        if [ "$(nh_count "$c")" = 2 ]; then
            log "navigation_hud_svc entry already present in $c (kept)"
        else
            nh_apply_edit "$c" add
            log "Added navigation_hud_svc service to $c"
        fi
    done

    ui_fix
    # drive_assist_svc: speed-limit engine + lane guide (publishes to navigation_hud_svc); same atomic install + entry rigor.
    mkdir -p "$DADIR" "$DABAK" || fail "Cannot create $DADIR"
    pkill -x drive_assist_svc 2>/dev/null || :
    install_file "bin/drive_assist_svc" "$DABIN" "$DADIR/.drive_assist_svc.sig"
    chmod 0755 "$DABIN" 2>/dev/null || :
    for c in $DAHOOK; do
        da_backup_conf "$c"
        if [ "$(da_count "$c")" = 2 ]; then
            log "drive_assist_svc entry already present in $c (kept)"
        else
            da_apply_edit "$c" add
            log "Added drive_assist_svc service to $c"
        fi
    done

    ui_fix
    # btle_svc: Vietmap BLE logic (UDP from libbtle_shim.so -> navigation_hud_svc source `vietmap`); same atomic install + entry rigor.
    mkdir -p "$BSDIR" "$BSBAK" || fail "Cannot create $BSDIR"
    pkill -x btle_svc 2>/dev/null || :
    install_file "bin/btle_svc" "$BSBIN" "$BSDIR/.btle_svc.sig"
    chmod 0755 "$BSBIN" 2>/dev/null || :
    for c in $BSHOOK; do
        bs_backup_conf "$c"
        if [ "$(bs_count "$c")" = 2 ]; then
            log "btle_svc entry already present in $c (kept)"
        else
            bs_apply_edit "$c" add
            log "Added btle_svc service to $c"
        fi
    done

    ui_fix
    # health_svc: System Health collector (HTTP 127.0.0.1:47670, read-only except restart/ack); same atomic install + entry rigor.
    mkdir -p "$HSDIR" "$HSBAK" || fail "Cannot create $HSDIR"
    pkill -x health_svc 2>/dev/null || :
    install_file "bin/health_svc" "$HSBIN" "$HSDIR/.health_svc.sig"
    chmod 0755 "$HSBIN" 2>/dev/null || :
    for c in $HSHOOK; do
        hs_backup_conf "$c"
        if [ "$(hs_count "$c")" = 2 ]; then
            log "health_svc entry already present in $c (kept)"
        else
            hs_apply_edit "$c" add
            log "Added health_svc service to $c"
        fi
    done

    ui_fix
    ui_stage 3 "Hooking Bluetooth service"
    mkdir -p "$BBAK" || fail "Cannot create $BBAK"
    install_file "bin/libbtle_shim.so" "$BLIB" ""
    chmod 0644 "$BLIB" 2>/dev/null || :
    for c in $HOOKABLE; do
        _n=$(basename "$c")
        btle_backup_conf "$c"
        S=$(bds_state "$c")
        if [ "$(st_get "$S" ours)" = 1 ] && [ "$(st_get "$S" legacy)" = 0 ]; then
            log "bds hook already present in $c (kept)"
            [ -f "$BBAK/$_n.written.md5" ] || md5f "$c" > "$BBAK/$_n.written.md5"
            continue
        fi
        btle_apply_edit "$c" add
        md5f "$c" > "$BBAK/$_n.written.md5"
        log "Hooked bds in $c"
    done
    # fresh start for the shim's crash strikes (a car locked at 3 recovers by reinstalling)
    if [ -e "$BDIR/btle_crash" ] || [ -e "$BDIR/btle_crash.tmp" ]; then
        rm -f "$BDIR/btle_crash" "$BDIR/btle_crash.tmp" 2>/dev/null && log "btle shim crash counter cleared" || log "WARN: cannot clear btle_crash"
    fi
    if [ -f "$APP/enable_snoop" ]; then
        : > "$BDIR/btle_snoop" && log "HCI snoop enabled (btle_snoop created)" || log "WARN: cannot create btle_snoop"
    else
        if [ -e "$BDIR/btle_snoop" ]; then
            rm -f "$BDIR/btle_snoop"
            log "HCI snoop disabled (btle_snoop removed)"
        fi
        rm -f /tmp/btle_snoop.btsnoop 2>/dev/null || :
    fi
    if [ -f "$APP/btle_addr.txt" ]; then
        _addr=$(head -n1 "$APP/btle_addr.txt" 2>/dev/null | tr -d ' \t\r\n')
        if [ -n "$_addr" ]; then
            printf '%s\n' "$_addr" > "$BDIR/addr" && log "BLE address set from payload: $_addr" || log "WARN: cannot write $BDIR/addr"
        fi
    fi
    if [ -f "$BTLE_LEGACY" ]; then
        rm -f "$BTLE_LEGACY"
        log "Removed legacy $BTLE_LEGACY"
    fi

    ui_fix
    ui_stage 4 "Installing speed & lane data"
    data_install

    ui_stage 5 "Settings row & Applications menu"
    settings_row_install
    ui_fix
    apps_menu_install
    ui_fix
    DONE_NOTE="\nA reboot is required to load the new HUD library."
    if ! mazda_alert_install; then
        log "WARN: Mazda speed limit alert setup could not be verified"
        DONE_NOTE="$DONE_NOTE\nSet Mazda Speed Limit Alert to Audio & Visual and Alert Threshold to +0 if needed."
    fi
    ui_fix
    smconf_commit          # after the last sm*.conf edit: layers were ON -> rebuild it on the NEW confs (no-op otherwise)
    DONE_NOTE="$DONE_NOTE$SMCONF_NOTE"
    ui_fix
    log "$MODE finished"
    # One-line service state (cheap; the full dump_runtime_diag is Save Logs only)
    log "post-install: $(ps 2>/dev/null | grep -c -E '[u]sercfg|[n]avigation_hud_svc|[d]rive_assist_svc|[b]tle_svc|[h]ealth_svc') of 5 services running (may start after reboot)"
}
