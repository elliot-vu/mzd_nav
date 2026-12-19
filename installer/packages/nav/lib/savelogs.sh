#!/bin/sh
# Save Logs: diagnostics helpers and run_logs.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
# ==============================================================================
# Diagnostics helper (Save Logs & post-install snapshot)
# ==============================================================================
# Run a command with a hard time limit (busybox may lack `timeout`); returns as
# soon as the command finishes.
run_to() {
    _t=$1; shift
    "$@" 2>&1 &
    _p=$!
    ( sleep "$_t"; kill $_p 2>/dev/null ) >/dev/null 2>&1 &
    _k=$!
    wait $_p 2>/dev/null
    kill $_k 2>/dev/null
    return 0
}

# One D-Bus call, reply squeezed onto one line: dq <label> <bus> <dest> <path> <method> [args]
dq() {
    _l=$1 _b=$2 _d=$3 _o=$4 _m=$5; shift 5
    printf '%s = %s\n' "$_l" "$(run_to 2 dbus-send --print-reply --reply-timeout=1500 \
        --address=unix:path="$_b" --type=method_call --dest="$_d" "$_o" "$_m" "$@" \
        | grep -v '^method return' | tr -s ' \n' ' ')"
}

# Parallel dq (diag only): dqp <same args as dq>; results collected in call order by dqp_flush.
# Max 8 concurrent dbus-send chains (Cortex-A9); every probe keeps its own hard timeout (run_to).
DQP_DIR=""; DQP_N=0; DQP_PIDS=""   # NEVER bare `wait`: UI helper/guard are background children
dqp_begin() { DQP_DIR=$(mktemp -d /tmp/dqp.XXXXXX 2>/dev/null) || DQP_DIR=""; DQP_N=0; DQP_PIDS=""; }
dqp() {
    [ -n "$DQP_DIR" ] || { dq "$@"; return 0; }
    DQP_N=$((DQP_N + 1))
    dq "$@" > "$DQP_DIR/$(printf '%05d' "$DQP_N")" 2>&1 &
    DQP_PIDS="$DQP_PIDS $!"
    [ $((DQP_N % 8)) -ne 0 ] || { wait $DQP_PIDS 2>/dev/null; DQP_PIDS=""; }
    return 0
}
dqp_flush() {
    [ -n "$DQP_DIR" ] || return 0
    [ -z "$DQP_PIDS" ] || wait $DQP_PIDS 2>/dev/null
    cat "$DQP_DIR"/* 2>/dev/null
    rm -rf "$DQP_DIR"; DQP_DIR=""; DQP_N=0; DQP_PIDS=""
}
# diag timing: dtime <section> logs "diag: <section> took=Ns" (uptime seconds)
dtime() { upt; log "diag: $1 took=$((UPT - ${_DT0:-$UPT}))s"; _DT0=$UPT; }

# Bus that currently owns a D-Bus name (prints socket path, empty if none).
bus_of() {
    for _s in /tmp/dbus_service_socket /tmp/dbus_hmi_socket; do
        [ -S "$_s" ] || continue
        run_to 2 dbus-send --print-reply --reply-timeout=1500 --address=unix:path="$_s" \
            --dest=org.freedesktop.DBus / org.freedesktop.DBus.ListNames \
            | grep -q "\"$1\"" && { echo "$_s"; return 0; }
    done
    return 0
}

# These are the Mazda Settings keys exercised by the on-car HUD test.
# Set may reply 236 (sent to VBS), so confirm the registry value separately.
mazda_alert_read() (
    dq "Mazda/$2" "$1" com.jci.settings /com/jci/settings com.jci.settings.Get_Settings_S16 \
        string:com/jci/blm/settings string:SpeedLimitInformation "string:$2" uint32:0 "uint32:$3" |
        awk '/int16 [1-3] uint32 0 uint32 100([[:space:]]|$)/ {
            for (i=1; i<NF; i++) if ($i=="int16") { print $(i+1); exit }
        }'
)

mazda_alert_set() (
    bus=$1 key=$2 actions=$3 want=$4
    [ "$(mazda_alert_read "$bus" "$key" "$actions")" != "$want" ] || exit 0
    reply=$(dq "Mazda/$key" "$bus" com.jci.settings /com/jci/settings com.jci.settings.Set_Settings_S16 \
        string:com/jci/blm/settings string:SpeedLimitInformation "string:$key" "int16:$want" uint32:0 "uint32:$actions")
    log "$reply"
    case "$reply" in
        *"uint32 0 uint32 100"|*"uint32 0 uint32 100 "|*"uint32 0 uint32 236"|*"uint32 0 uint32 236 ") ;;
        *) exit 1 ;;
    esac
    tries=0
    while [ "$tries" -lt 5 ]; do
        [ "$(mazda_alert_read "$bus" "$key" "$actions")" != "$want" ] || exit 0
        tries=$((tries + 1))
        sleep 1
    done
    log "Mazda/$key did not read back as $want"
    exit 1
)

mazda_alert_restore() (
    [ -f "$ALERT_BACKUP" ] || exit 0
    bus=${1:-$(bus_of com.jci.settings)}
    [ -n "$bus" ] || exit 1
    read -r old_alert old_threshold < "$ALERT_BACKUP" || exit 1
    case "$old_alert:$old_threshold" in [123]:[123]) ;; *) exit 1 ;; esac
    alert=$(mazda_alert_read "$bus" SpeedLimitCaution "$((0x00690204))")
    threshold=$(mazda_alert_read "$bus" CautionSpeed "$((0x006a0204))")
    [ -n "$alert" ] && [ -n "$threshold" ] || exit 1
    # Preserve preferences changed since installation.
    restored=1
    if [ "$alert" = 3 ]; then
        mazda_alert_set "$bus" SpeedLimitCaution "$((0x00690204))" "$old_alert" || restored=0
    fi
    if [ "$threshold" = 1 ]; then
        mazda_alert_set "$bus" CautionSpeed "$((0x006a0204))" "$old_threshold" || restored=0
    fi
    [ "$restored" = 1 ] && rm -f "$ALERT_BACKUP"
)

mazda_alert_install() (
    # The backup is created during initial setup. Later updates preserve the vehicle preference.
    if [ -f "$ALERT_BACKUP" ]; then
        read -r old_alert old_threshold < "$ALERT_BACKUP" || exit 1
        case "$old_alert:$old_threshold" in [123]:[123]) ;; *) exit 1 ;; esac
        log "Mazda speed limit alert already initialized; preserving vehicle settings"
        exit 0
    fi
    bus=$(bus_of com.jci.settings)
    [ -n "$bus" ] || exit 1
    alert=$(mazda_alert_read "$bus" SpeedLimitCaution "$((0x00690204))")
    threshold=$(mazda_alert_read "$bus" CautionSpeed "$((0x006a0204))")
    [ -n "$alert" ] && [ -n "$threshold" ] || exit 1
    backup=$(mktemp "${ALERT_BACKUP}.XXXXXX") || exit 1
    if ! printf '%s %s\n' "$alert" "$threshold" > "$backup" || ! mv -f "$backup" "$ALERT_BACKUP"; then
        rm -f "$backup"
        exit 1
    fi
    sync
    if mazda_alert_set "$bus" CautionSpeed "$((0x006a0204))" 1 &&
       mazda_alert_set "$bus" SpeedLimitCaution "$((0x00690204))" 3; then
        log "Mazda speed limit alert: Audio & Visual / +0 verified"
        exit 0
    fi
    restored=1
    mazda_alert_set "$bus" SpeedLimitCaution "$((0x00690204))" "$alert" || restored=0
    mazda_alert_set "$bus" CautionSpeed "$((0x006a0204))" "$threshold" || restored=0
    if [ "$restored" = 1 ]; then
        rm -f "$ALERT_BACKUP"
    else
        log "WARN: Mazda alert rollback incomplete; saved $ALERT_BACKUP"
    fi
    exit 1
)

# READ-ONLY dump of everything HUD-related (nothing is ever Set/Reset here).
# Registry  com/jci/blm/settings/{HUD,SpeedLimitInformation}/<key>  (defaults in
#           /jci/settings/configurations/blm_settings-system.xml). Decoding:
#   Hud_Type 0=CHUD_mono 1=CHUD_color 2=WHUD_color
#   CHudNavigation 1=Off 2=Adaptive 3=Lane+TBT 4=Street+TBT   (CHUD, Mazda 2)
#   StreetInformation 1=Off 2=At Maneuver 3=Always (WHUD only); NavigationSignal 1=Off 2=On
# VBS       com.jci.vbs.settings: what the HUD/HEC ECU reports back (tilt, rotation,
#           calibration, TSR, HEC customize status by type id, illumination).
HUD_S16_KEYS="NavigationSignal StreetInformation Tachometer GearShiftIndicator CHudNavigation"
HUD_U8_KEYS="Hud_Type TSR_Feature_Status TSR_Feature_Mode VehiclePathLine FrontView"
SLI_S16_KEYS="SpeedSignHUD SpeedSignCentralDisplay SpeedLimitCaution CautionSpeed SpeedSignCentralDisplayCHUD SpeedLimitCautionCHUD"
dump_hud_settings() {
    echo "--- HUD settings (read-only) ---"
    echo "# persisted registry files mentioning HUD keys:"
    for d in /data /data_persist /tmp; do
        find "$d" -xdev -type f -size -2048k 2>/dev/null | grep -v -e "^$MOD_DIR/" -e "^$MYDIR/" \
            | { if command -v xargs >/dev/null 2>&1; then xargs grep -l -a -s -e 'CHudNavigation' -e 'Hud_Type' 2>/dev/null
                else while read -r f; do grep -l -a -s -e 'CHudNavigation' -e 'Hud_Type' "$f" 2>/dev/null; done; fi; } | head -n 10
    done | while read -r f; do
        echo "## $f ($(ls -la "$f" 2>/dev/null))"
        grep -a -o -E ".{0,60}($(echo $HUD_S16_KEYS $HUD_U8_KEYS $SLI_S16_KEYS | tr ' ' '|')).{0,60}" "$f" 2>/dev/null \
            | tr -c '[:print:]\n' '.' | head -n 60
    done
    command -v dbus-send >/dev/null 2>&1 || { echo "(no dbus-send)"; return 0; }
    for s in /tmp/dbus_service_socket /tmp/dbus_hmi_socket; do
        [ -S "$s" ] || continue
        echo "# names on $s matching settings|hud|vbs:"
        run_to 2 dbus-send --print-reply --reply-timeout=1500 --address=unix:path="$s" \
            --dest=org.freedesktop.DBus / org.freedesktop.DBus.ListNames \
            | grep -i -E 'setting|hud|vbs' | tr -s ' \n' ' '; echo
    done

    _bt=$(mktemp -d /tmp/busof.XXXXXX 2>/dev/null) || _bt=""
    if [ -n "$_bt" ]; then
        bus_of com.jci.settings > "$_bt/s" 2>/dev/null &
        _bp1=$!
        bus_of com.jci.vbs.settings > "$_bt/v" 2>/dev/null &
        wait $_bp1 $!
        SB=$(cat "$_bt/s" 2>/dev/null); VB=$(cat "$_bt/v" 2>/dev/null); rm -rf "$_bt"
    else
        SB=$(bus_of com.jci.settings); VB=$(bus_of com.jci.vbs.settings)
    fi
    dqp_begin
    echo "# registry via com.jci.settings (bus: ${SB:-not found}); reply = val user_fun_out status"
    if [ -n "$SB" ]; then
        RP=com/jci/blm/settings
        for k in $HUD_S16_KEYS; do
            dqp "HUD/$k" "$SB" com.jci.settings /com/jci/settings com.jci.settings.Get_Settings_S16 \
                string:$RP string:HUD string:$k uint32:0 uint32:516
        done
        for k in $HUD_U8_KEYS; do
            dqp "HUD/$k" "$SB" com.jci.settings /com/jci/settings com.jci.settings.Get_Settings_U8 \
                string:$RP string:HUD string:$k uint32:0 uint32:516
        done
        for k in $SLI_S16_KEYS; do
            dqp "SpeedLimitInformation/$k" "$SB" com.jci.settings /com/jci/settings com.jci.settings.Get_Settings_S16 \
                string:$RP string:SpeedLimitInformation string:$k uint32:0 uint32:516
        done
    fi

    dqp_flush; dqp_begin
    echo "# ECU state via com.jci.vbs.settings (bus: ${VB:-not found})"
    if [ -n "$VB" ]; then
        V="$VB com.jci.vbs.settings /com/jci/vbs/settings"
        for m in GetVehicleType GetHUDTiltLvlReqVal GetHUDRotatLvlReqVal GetCalReq_DISP GetTSRStatus GetTSRMode; do
            dqp "$m" $V com.jci.vbs.settings.$m
        done
        # reply = userInfoOut val type [contents status]
        i=0; while [ $i -le 47 ]; do
            dqp "GetHECCustomizeStatus1[$i]" $V com.jci.vbs.settings.GetHECCustomizeStatus1 byte:$i uint32:0
            dqp "GetHECCustomizeStatus2[$i]" $V com.jci.vbs.settings.GetHECCustomizeStatus2 byte:$i uint32:0
            i=$((i+1))
        done
        i=0; while [ $i -le 15 ]; do
            dqp "GetHECIlluminationStatus[$i]" $V com.jci.vbs.settings.GetHECIlluminationStatus byte:$i uint32:0
            i=$((i+1))
        done
    fi
    dqp_flush
    echo "# log lines about HUD type / navigation:"
    grep -h -a -i -E 'hud.?type|CHudNav|HUDNavigation|StreetInformation' /tmp/*.log /var/log/* 2>/dev/null | tail -n 30 || :
}

dump_runtime_diag() {
    upt; _DT0=$UPT
    # Slow D-Bus probes (GPS + HUD settings) run in the background while the file dumps proceed.
    _dg=$(mktemp -d /tmp/diagbg.XXXXXX 2>/dev/null) || _dg=""
    _dgp=""
    if [ -n "$_dg" ]; then
        ( if command -v dbus-send >/dev/null 2>&1 && [ -S /tmp/dbus_service_socket ]; then
              run_to 2 dbus-send --print-reply --reply-timeout=1500 --address=unix:path=/tmp/dbus_service_socket \
                  --type=method_call --dest=com.jci.lds.data /com/jci/lds/data com.jci.lds.data.GetPosition
          fi ) > "$_dg/gps" 2>&1 &
        _dgp="$!"
        dump_hud_settings > "$_dg/hud" 2>&1 &
        _dgp="$_dgp $!"
    fi
    PSOUT=$(ps 2>&1)
    echo "=== RUNTIME DIAG ($(date 2>/dev/null)) ==="
    echo "--- uname / version ---"
    uname -a 2>&1 || :
    cat /jci/version.ini 2>/dev/null || :
    echo "--- ps ---"
    echo "$PSOUT"
    echo "--- ls $MOD_DIR ---"
    ls -la "$MOD_DIR" 2>&1 || :
    echo "--- usercfg: $UCDIR ---"
    ls -la "$UCDIR" "$UCBAK" 2>&1 || :
    echo "--- usercfg config (user settings; owner = usercfg program) ---"
    cat "$UCDIR/config" 2>/dev/null || echo "(no config)"
    echo "--- legacy $MOD_DIR/config (migration source, untouched) ---"
    cat "$MOD_DIR/config" 2>/dev/null || echo "(none)"
    echo "--- usercfg process & sm.conf entry ---"
    echo "$PSOUT" | grep '[u]sercfg' || echo "(usercfg not running)"
    grep -n -B1 -A3 'name="usercfg"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no usercfg entry in sm*.conf)"
    echo "--- navigation_hud_svc: $NHDIR ---"
    ls -la "$NHDIR" "$NHBAK" 2>&1 || :
    echo "$PSOUT" | grep '[n]avigation_hud_svc' || echo "(navigation_hud_svc not running)"
    grep -n -B1 -A3 'name="navigation_hud_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no navigation_hud_svc entry in sm*.conf)"
    echo "--- hudlogs navigation_hud_svc (newest file, tail 200) ---"
    hl_tail navigation_hud_svc 200
    echo "--- drive_assist_svc: $DADIR ---"
    ls -la "$DADIR" "$DABAK" 2>&1 || :
    echo "$PSOUT" | grep '[d]rive_assist_svc' || echo "(drive_assist_svc not running)"
    grep -n -B1 -A3 'name="drive_assist_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no drive_assist_svc entry in sm*.conf)"
    echo "--- hudlogs drive_assist_svc (newest file, tail 200) ---"
    hl_tail drive_assist_svc 200
    echo "--- btle_svc: $BSDIR ---"
    ls -la "$BSDIR" "$BSBAK" 2>&1 || :
    echo "$PSOUT" | grep '[b]tle_svc' || echo "(btle_svc not running)"
    grep -n -B1 -A3 'name="btle_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no btle_svc entry in sm*.conf)"
    echo "--- hudlogs btle_svc (newest file, tail 200) ---"
    hl_tail btle_svc 200
    echo "--- hudlogs usercfg (newest file, tail 200) ---"
    hl_tail usercfg 200
    echo "--- autostreet.state (exists only while the HUD layout is auto-switched to Lane+TBT) ---"
    cat "$MOD_DIR/autostreet.state" 2>/dev/null || echo "(none)"
    echo "--- autorun (legacy splimd lines must be gone) ---"
    ls -la "$AUTORUN" /data_persist/dev/bin/ 2>&1 || :
    cat "$AUTORUN" 2>/dev/null || echo "(no $AUTORUN)"
    echo "--- legacy leftovers: /data_persist/splim, boot.log ---"
    ls -la "$OUTFILE" 2>&1 || :
    tail -n 100 "$MOD_DIR/boot.log" 2>/dev/null || echo "(no boot.log)"
    echo "--- cp-hud-mod & sm.conf ---"
    ls -la "$CPHUD_DIR" /data_persist/*.bak_pre* 2>&1 || :
    grep -n -C 8 'jciCARPLAY' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || :
    grep -n -C 6 'name="bds"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || :
    grep -n 'NaviSupported' "$MASTER" 2>/dev/null || :
    echo "--- LDS D-Bus GPS socket & probe ---"
    ls -la /tmp/dbus_service_socket /tmp/dbus_hmi_socket 2>&1 || :
    dtime "files+logs"
    if [ -n "$_dg" ]; then
        wait $_dgp 2>/dev/null
        cat "$_dg/gps" 2>/dev/null
        cat "$_dg/hud" 2>/dev/null
        rm -rf "$_dg"
    else
        dump_hud_settings
    fi
    dtime "gps+hud_settings(wait)"
    echo "--- splimd.log (legacy installs only, tail 200) ---"
    tail -n 200 "$MOD_DIR/splimd.log" 2>/dev/null || echo "(no splimd.log)"
    echo "--- hudlogs carplay_bridge (HUD + speed-limit engine, tail 200) ---"
    hl_tail carplay_bridge 200
    echo "--- btle_shim & bds ---"
    ls -la "$BDIR" "$BBAK" 2>&1 || :
    echo "crash counter: $(cat "$BDIR/btle_crash" 2>/dev/null || echo none)"
    [ -e "$BDIR/btle_off" ] && echo "btle_off: PRESENT" || echo "btle_off: absent"
    [ -e "$BDIR/btle_snoop" ] && echo "btle_snoop flag: PRESENT" || echo "btle_snoop flag: absent"
    [ -f /tmp/btle_snoop.btsnoop ] && echo "btsnoop file: $(fsize /tmp/btle_snoop.btsnoop) bytes" || echo "btsnoop file: none"
    BPID=$(pidof bds 2>/dev/null | awk '{print $1}')
    [ -n "$BPID" ] || BPID=$(ps 2>/dev/null | awk '$0 !~ /awk/ && $0 ~ /(^|[ \/])bds( |$)/ {print $1; exit}')
    echo "bds pid: ${BPID:-none}"
    if [ -n "$BPID" ]; then
        if grep -q libbtle_shim "/proc/$BPID/maps" 2>/dev/null; then echo "shim mapped into bds: YES"; else echo "shim mapped into bds: NO"; fi
        echo "bds environ LD_PRELOAD:"
        tr '\0' '\n' < "/proc/$BPID/environ" 2>/dev/null | grep LD_PRELOAD || :
    fi
    hl_tail btle_shim 100
    echo "--- hudlogs dir ---"
    ls -la "$HLDIR" 2>&1 || :
    dtime "btle_shim+tail"
    echo "=== END DIAG ==="
}

# ---- persistent logs: /data_persist/hudlogs (survive reboot; deleted ONLY after copy+verify+user confirmation) ----
hl_tail() { # hl_tail <prefix> [lines]: tail of the newest <prefix>_*.log
    _hf=$(ls -1t "$HLDIR"/"$1"_*.log 2>/dev/null | head -n 1)
    if [ -n "$_hf" ]; then tail -n "${2:-200}" "$_hf" 2>/dev/null; else echo "(no $1 log in $HLDIR)"; fi
}
hl_collect() { # copy every file of $HLDIR to USB logs/hudlogs/, verify size; verified "name size" -> hudlogs_verified.lst
    HL_LST="$MYDIR/logs/hudlogs_verified.lst"; : > "$HL_LST" 2>/dev/null || :
    HL_OK=0; HL_BAD=0
    [ -d "$HLDIR" ] || { log "hudlogs: $HLDIR absent"; return 0; }
    mkdir -p "$MYDIR/logs/hudlogs" 2>/dev/null || { log "hudlogs: cannot create USB dir"; return 0; }
    for f in "$HLDIR"/*; do
        [ -f "$f" ] || continue
        _hb=${f##*/}; _hd="$MYDIR/logs/hudlogs/$_hb"; _hs=$(fsize "$f")
        if cp -f "$f" "$_hd" 2>/dev/null && [ "$(fsize "$_hd")" = "$_hs" ]; then
            echo "$_hb $_hs" >> "$HL_LST"; HL_OK=$((HL_OK + 1))
        else
            HL_BAD=$((HL_BAD + 1)); log "hudlogs: copy of $_hb failed or size mismatch: kept"
        fi
    done
    log "hudlogs: copied+verified $HL_OK file(s), $HL_BAD failed"
}
hl_delete_verified() { # delete only files whose copy was verified AND that did not grow since (writers append live)
    _hdel=0; _hkeep=0
    [ -f "$HL_LST" ] || return 0
    while read -r _hn _hs; do
        case "$_hn" in ''|*/*) continue ;; esac
        [ -f "$HLDIR/$_hn" ] || continue
        if [ "$(fsize "$HLDIR/$_hn")" = "$_hs" ]; then rm -f "$HLDIR/$_hn" 2>/dev/null && _hdel=$((_hdel + 1))
        else _hkeep=$((_hkeep + 1)); fi
    done < "$HL_LST"
    log "hudlogs: deleted $_hdel file(s), kept $_hkeep (grew since copy)"
}
# ask_yes_no <title> <text> <timeout s>: 0 = Yes. Timeout/No/error = 1 (default keeps). Page state "ask", else jci-dialog, else terminal.
ask_yes_no() {
    case "${HUD_ASK_ANSWER:-}" in yes) return 0 ;; no) return 1 ;; esac
    _ay=1
    if [ "$UI_MODE" = 1 ]; then
        UI_STATE=ask; UI_MSG=$(ui_clean "$2"); UI_COUNT=0; ui_write
        _aw=$(date +%s)
        while :; do
            if ui_req_take; then
                case "$REQ" in yes) _ay=0; break ;; no) break ;; esac
            fi
            kill -0 "$UI_HELPER" 2>/dev/null || break
            [ $(( $(date +%s) - _aw )) -lt "$3" ] || break
            ui_sleep
        done
        UI_STATE=running; UI_MSG=""; ui_write
    elif [ -x /jci/tools/jci-dialog ]; then
        killall -q jci-dialog 2>/dev/null || :
        /jci/tools/jci-dialog --question --title="$1" --text="$2" --ok-label="Yes" --cancel-label="No" &
        _dp=$!
        ( sleep "$3"; kill "$_dp" ) >/dev/null 2>&1 &
        _dk=$!
        wait "$_dp" 2>/dev/null && _ay=0
        kill "$_dk" 2>/dev/null || :
        killall -q jci-dialog 2>/dev/null || :
    else
        printf '%s [y/N]: ' "$2"; _ans=""; read -r _ans || :
        case "$_ans" in y|Y|yes|YES) _ay=0 ;; esac
    fi
    return "$_ay"
}

# Small I/O benchmark for Save Logs (USB read, /data_persist write); each dd has a hard 20 s limit.
cs_now() { # uptime in centiseconds (/proc/uptime has 2 decimals); 0 if unreadable
    _ca=""; read -r _ca _cb < /proc/uptime 2>/dev/null || :
    case "$_ca" in *.[0-9][0-9]) ;; *) echo 0; return 0 ;; esac
    echo $(( ${_ca%%.*} * 100 + 1${_ca##*.} - 100 ))
}
io_rate() { # io_rate <label> <MB> <t0cs> <t1cs>
    _dt=$(( $4 - $3 )); [ "$_dt" -gt 0 ] || _dt=1
    echo "$1: $2 MB in ${_dt} cs -> $(( $2 * 100 * 10 / _dt ))e-1 MB/s"
}
io_bench() {
    echo "=== IO BENCH ($(date 2>/dev/null)) ==="
    echo "--- df ---"; df 2>&1 || :
    echo "--- hudlogs: free space on /data_persist and hudlogs size (caps: 10 MB/prefix, 60 MB total) ---"
    df -k /data_persist 2>&1 || :
    ls -ln "$HLDIR" 2>/dev/null | awk 'NR>1 && $1 ~ /^-/ {n++; t+=$5} END{printf "hudlogs: %d files, %d bytes\n", n, t}'
    echo "--- mounts (/, /data_persist, /tmp/mnt/sd*) ---"
    awk '$2=="/" || $2=="/data_persist" || $2 ~ /^\/tmp\/mnt\/sd/' /proc/mounts 2>/dev/null || mount 2>&1 | grep -E ' on (/|/data_persist|/tmp/mnt/sd[^ ]*) ' || :
    _bsrc=""
    for _bf in vn_speed_hkt.idx vn_speed_waze.idx; do [ -f "$APP/data/$_bf" ] && { _bsrc="$APP/data/$_bf"; break; }; done
    if [ -n "$_bsrc" ] && command -v dd >/dev/null 2>&1; then
        ( echo 3 > /proc/sys/vm/drop_caches ) 2>/dev/null || :
        _t0=$(cs_now)
        run_to 20 dd if="$_bsrc" of=/dev/null bs=1048576 count=16 >/dev/null 2>&1
        _t1=$(cs_now)
        io_rate "USB read ($_bsrc, 16 MB, caches dropped if writable)" 16 "$_t0" "$_t1"
    else
        echo "USB read: skipped (no payload idx or no dd)"
    fi
    _bfree=$(df -k /data_persist 2>/dev/null | awk 'END{print $(NF-2)}')
    case "$_bfree" in ''|*[!0-9]*) _bfree=0 ;; esac
    if [ "$_bfree" -lt 65536 ] || ! command -v dd >/dev/null 2>&1; then
        echo "/data_persist write: skipped (free ${_bfree} KB < 64 MB or no dd)"
    else
        _bt="/data_persist/.iobench.$$"
        _t0=$(cs_now)
        if run_to 20 dd if=/dev/zero of="$_bt" bs=1048576 count=16 conv=fsync >/dev/null 2>&1 && [ -s "$_bt" ]; then :
        else rm -f "$_bt"; run_to 20 dd if=/dev/zero of="$_bt" bs=1048576 count=16 >/dev/null 2>&1; sync; fi
        _t1=$(cs_now)
        rm -f "$_bt"
        io_rate "/data_persist write (16 MB, fsync)" 16 "$_t0" "$_t1"
    fi
    echo "=== END IO BENCH ==="
}

run_logs() { # Save Logs (MODE=logs); ends with exit 0. LOGS_ALL=1 (combined run, own subshell): same work, but the step list,
    # Done screen, END marker and exit belong to run_logs_all; the hudlogs question is still asked (once, here).
    [ "$LOGS_ALL" = 1 ] || { UI_ACTION=logs; UI_STATE=running; UI_STEPS="Collecting diagnostics|Copying logs"; UI_STEPI=0; }
    progress 4 "Collecting diagnostics"
    message "Collecting logs to USB...\nDo not remove the USB drive."
    dump_runtime_diag > "$MYDIR/logs/diag.log" 2>&1
    io_bench > "$MYDIR/logs/io_bench.txt" 2>&1 || :
    upt; log "diag: io_bench done"
    UI_STEPI=1; progress 70 "Copying logs"
    [ -f "$MOD_DIR/splimd.log" ] && cp -f "$MOD_DIR/splimd.log" "$MYDIR/logs/splimd.log" 2>/dev/null || :
    [ -f "$MOD_DIR/boot.log" ] && cp -f "$MOD_DIR/boot.log" "$MYDIR/logs/boot.log" 2>/dev/null || :
    [ -f "$MOD_DIR/config" ] && cp -f "$MOD_DIR/config" "$MYDIR/logs/splimd_config.txt" 2>/dev/null || :
    [ -f "$UCDIR/config" ] && cp -f "$UCDIR/config" "$MYDIR/logs/usercfg_config.txt" 2>/dev/null || :
    # CMU Service Optimizer state (read only)
    [ -f /data_persist/cmu-service-trim/update.log ] && cp -f /data_persist/cmu-service-trim/update.log "$MYDIR/logs/optimizer_update.log" 2>/dev/null || :
    { echo "state: $(smconf_state)"; ls -la /data_persist/cmu-service-trim /data_persist/cmu-service-trim/active /data_persist/installer-layers /data_persist/installer-layers/* 2>&1
      cat /data_persist/cmu-service-trim/active/checksums.md5 2>&1; } > "$MYDIR/logs/optimizer_state.txt" 2>&1 || :
    ls -la "$UCDIR" "$UCBAK" > "$MYDIR/logs/usercfg_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="usercfg"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/usercfg_sm_entry.txt" 2>&1 || :
    ls -la "$NHDIR" "$NHBAK" > "$MYDIR/logs/navigation_hud_svc_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="navigation_hud_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/navigation_hud_svc_sm_entry.txt" 2>&1 || :
    ls -la "$DADIR" "$DABAK" > "$MYDIR/logs/drive_assist_svc_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="drive_assist_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/drive_assist_svc_sm_entry.txt" 2>&1 || :
    ls -la "$BSDIR" "$BSBAK" > "$MYDIR/logs/btle_svc_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="btle_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/btle_svc_sm_entry.txt" 2>&1 || :
    ls -la "$HSDIR" "$HSBAK" "$GUIDIR" > "$MYDIR/logs/health_svc_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="health_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/health_svc_sm_entry.txt" 2>&1 || :
    # Chan doan chung song voi MZD Tweaks (CHI DOC, khong sua gi): systemApp.js md5 + marker cua ta, hook developer-mode, thu muc mzd-tweaks
    {
        echo "systemApp.js md5: $(md5sum "$SYSAPP" 2>/dev/null | awk '{print $1}')"
        if grep -qF 'syshealth-begin' "$SYSAPP" 2>/dev/null; then echo "syshealth marker: present"; else echo "syshealth marker: absent"; fi
        echo "syshealth begin-marker count: $(grep -cF 'syshealth-begin' "$SYSAPP" 2>/dev/null)"
        echo "foreign systemApp.js markers (non-syshealth patch hints): $(grep -c 'No More Disclaimer' "$SYSAPP" 2>/dev/null)"
        for p in /tmp/mnt/data/integration/developer_mode_GuiConfig.js /tmp/mnt/data/integration /data_persist/mzd-tweaks "$SYSAPP.syshealth.org"; do
            if [ -e "$p" ]; then echo "present: $p"; ls -ld "$p" 2>&1; else echo "absent:  $p"; fi
        done
        [ -f /tmp/mnt/data/integration/developer_mode_GuiConfig.js ] && echo "developer_mode_GuiConfig.js md5: $(md5sum /tmp/mnt/data/integration/developer_mode_GuiConfig.js 2>/dev/null | awk '{print $1}')"
    } > "$MYDIR/logs/mzd_tweaks_coexist.txt" 2>&1 || :
    [ -f "$MOD_DIR/autostreet.state" ] && cp -f "$MOD_DIR/autostreet.state" "$MYDIR/logs/autostreet_state.txt" 2>/dev/null || :
    ls -la "$MOD_DIR" > "$MYDIR/logs/splimd_dir.txt" 2>&1 || :
    # All persistent logs (services, .so, shim, lane logs, crash logs, BLE capture) live in $HLDIR: copied+verified below.
    [ ! -f /tmp/btle_snoop.btsnoop ] || cp -f /tmp/btle_snoop.btsnoop "$MYDIR/logs/btle_snoop.btsnoop" 2>/dev/null || :
    hl_collect
    [ -f "$OUTFILE" ] && cp -f "$OUTFILE" "$MYDIR/logs/splim.txt" 2>/dev/null || :  # legacy file
    # Probe extras (only if probe data exists): logs/probe/ on USB, total capped ~150 MB, missing files skipped
    PRB="$MOD_DIR/probe"
    if [ -d "$PRB" ] || [ -f "$MOD_DIR/probe_on" ]; then
        PD="$MYDIR/logs/probe"
        mkdir -p "$PD" 2>/dev/null || :
        PCAP=153600   # KB
        PUSED=0
        probe_cp() {   # probe_cp <src> [dest-name]
            [ -f "$1" ] || return 0
            _n="${2:-${1##*/}}"
            _k=$(( $(fsize "$1") / 1024 + 1 ))
            [ $((PUSED + _k)) -gt "$PCAP" ] && { log "probe: skip $1 (cap)"; return 0; }
            cp -f "$1" "$PD/$_n" 2>/dev/null && PUSED=$((PUSED + _k))
            return 0
        }
        for f in "$PRB"/*; do probe_cp "$f"; done
        for f in "$HLDIR"/carplay_bridge_*.log; do probe_cp "$f"; done
        # jciCARPLAY binary: running process first, else path from sm.conf
        CPPID=$(pidof jciCARPLAY 2>/dev/null | awk '{print $1}')
        CPEXE=""
        [ -n "$CPPID" ] && CPEXE=$(readlink "/proc/$CPPID/exe" 2>/dev/null)
        if [ -z "$CPEXE" ] || [ ! -f "$CPEXE" ]; then
            CPEXE=$(grep -h -A8 'jciCARPLAY' /jci/sm/sm.conf 2>/dev/null | grep -o 'path="[^"]*"' | head -n 1 | sed 's/path="//;s/"$//')
        fi
        [ -n "$CPEXE" ] && probe_cp "$CPEXE" "jciCARPLAY.bin"
        # libs from maps snapshot: skip /lib and /usr/lib/libc*, keep jci*/carplay/airplay/iap/gst/vpu/ipu/mfw/imx/h264/video/avc/screen (case-insens.)
        for M in "$PRB"/maps_*.txt; do
            [ -f "$M" ] || continue
            grep '^/' "$M" 2>/dev/null
        done | sort -u | while read -r L; do
            case "$L" in /lib/*|/usr/lib/libc*) continue ;; esac
            LB=$(echo "${L##*/}" | tr 'A-Z' 'a-z')
            case "$LB" in jci*|*carplay*|*airplay*|*iap*|*gst*|*vpu*|*ipu*|*mfw*|*imx*|*h264*|*video*|*avc*|*screen*|*blmjci*) echo "$L" ;; esac
        done > "$PD/.libs.lst" 2>/dev/null
        while read -r L; do probe_cp "$L"; done < "$PD/.libs.lst"
        rm -f "$PD/.libs.lst"
        log "probe: copied ~${PUSED} KB to $PD"
    fi
    log "Saved diag.log and logs to $MYDIR/logs/"
    sync
    # Ask before deleting anything from the car (default keep). Only verified copies that did not grow are removed.
    if [ "${HL_OK:-0}" -gt 0 ]; then
        UI_STEPI=1; progress 92 "Waiting for your answer"
        if ask_yes_no "$MOD_NAME" "Logs saved to the USB drive (${HL_OK} files). Delete the collected logs from the car?" 120; then
            hl_delete_verified
            HL_NOTE=" Collected logs were deleted from the car."
        else
            log "hudlogs: user kept logs on the car"
            HL_NOTE=" Logs were kept on the car."
        fi
    fi
    if [ "$LOGS_ALL" = 1 ]; then
        [ -z "$LOGS_NOTE_FILE" ] || printf '%s\n' "${HL_NOTE# }" > "$LOGS_NOTE_FILE" 2>/dev/null || :
        return 0
    fi
    message "Logs saved to logs/ on USB!\nYou can remove the USB drive (no reboot needed)."
    run_end ok
    UI_STATE=done; UI_STEPI=2; UI_MSG="Logs saved to logs/ on the USB drive.${HL_NOTE} You can remove it now (no reboot needed)."
    progress 100 "Done"
    if [ "$UI_MODE" = 1 ]; then
        ui_wait_req exit 120 || :
    else
        sleep 5
    fi
    killall -q jci-dialog 2>/dev/null || :
    exit 0
}
