#!/bin/sh
# Shared paths, state variables and logging/progress helpers.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.

# --- Paths on Mazda CMU ---
CPHUD_DIR=/data_persist/cp-hud-mod
CPHUD_HOOK="$CPHUD_DIR/libpatch-blmjcicarplay.so"
CPHUD_SRC="$APP/bin/libpatch-blmjcicarplay.so"
MASTER=/etc/devmgr_config_master.xml

BDIR=/data_persist/btle_shim
HLDIR=/data_persist/hudlogs   # persistent logs of every component (kept until the user confirms deletion)
BLIB="$BDIR/libbtle_shim.so"
BBAK="$BDIR/backup"
BTLE_LEGACY=/data_persist/cp-hud-mod/libbtle_shim.so
BTLE_MARK='<!--btle_shim-->'
CONFS="/jci/sm/sm.conf /jci/sm/sm_WCP.conf"

UCDIR=/data_persist/usercfg
UCBIN="$UCDIR/usercfg"
UCBAK="$UCDIR/backup"
UC_MARK='<!--usercfg-->'
NHDIR=/data_persist/navigation_hud_svc
NHBIN="$NHDIR/navigation_hud_svc"
NHBAK="$NHDIR/backup"
NH_MARK='<!--navigation_hud_svc-->'
DADIR=/data_persist/drive_assist_svc
DABIN="$DADIR/drive_assist_svc"
DABAK="$DADIR/backup"
DA_MARK='<!--drive_assist_svc-->'
BSDIR=/data_persist/btle_svc
BSBIN="$BSDIR/btle_svc"
BSBAK="$BSDIR/backup"
BS_MARK='<!--btle_svc-->'
HSDIR=/data_persist/health_svc
HSBIN="$HSDIR/health_svc"
HSBAK="$HSDIR/backup"
HS_MARK='<!--health_svc-->'
GUIDIR=/jci/gui/apps/syshealth
SYSAPP=/jci/gui/apps/system/js/systemApp.js
MOD_DIR=/data_persist/splimd
SETROW="$MOD_DIR/settings-row.sh"
APPSMENU="$MOD_DIR/apps-menu.sh"
ALERT_BACKUP=/data_persist/mazda-hud-speed-alert.backup
AUTORUN_DIR=/data_persist/dev/bin
AUTORUN="$AUTORUN_DIR/autorun"
VEHJS=/jci/gui/apps/vehsettings/js/vehsettingsApp.js
OUTFILE=/data_persist/splim
CPHUD_BAK=/data_persist/libpatch-blmjcicarplay.so.bak_presplimd
DONE_NOTE=""

REQUIRED="data/vn_speed_waze.idx scripts/settings-row.sh bin/libpatch-blmjcicarplay.so bin/libbtle_shim.so bin/usercfg bin/navigation_hud_svc bin/drive_assist_svc bin/btle_svc bin/health_svc scripts/apps-menu.sh"
OPTIONAL="syshealth/syshealth.tar data/vn_lanes_waze.idx data/vn_speed_hkt.idx data/vn_lanes_hkt.idx"

LOCK=/tmp/mazda-hud-installer.lock
TMP=""
ROOT_WAS_RO=0
ROOT_CHANGED=0
LOCKED=0
MOD_NAME="Mazda HUD (CarPlay + Speed Limit)"

# --- Full-screen UI / progress state (see "Full-screen UI" section below) ---
UI_MODE=0; UI_DIR=""; UI_STATUS="${HUD_PROGRESS_FILE:-}"; UI_KEEP="$UI_STATUS"; UI_REQ=""; UI_LOG=""
UI_OPERA=""; UI_HELPER=""; UI_GUARD=""; UI_PCT=0; UI_STATE=menu; UI_ACTION=""; UI_STEP=""; UI_MSG=""
UI_FEATS=""; UI_STEPS=""; UI_STEPI=0; UI_COUNT=0; UI_INSTALLED=0; UI_VERSION=""
UI_DONE=0; UI_TOTAL=1; UI_FIX=1
UI_STARTED=""; UI_TOTALSEC=""; START_UP=""; END_LOGGED=0
MODE=""

NICE=""; command -v nice >/dev/null 2>&1 && nice -n 19 true 2>/dev/null && NICE="nice -n 19"
fsize() { _fs=$(ls -ln "$1" 2>/dev/null | awk '{print $5; exit}'); echo "${_fs:-0}"; }  # busybox `wc -c <` reads the whole file; ls does not
upt() { UPT=0; read -r _u1 _u2 < /proc/uptime 2>/dev/null && UPT=${_u1%%.*}; case "$UPT" in ''|*[!0-9]*) UPT=0 ;; esac; }
ts7() { # TS7 = "YYYY-MM-DD HH:MM:SS+07" regardless of TZ (one `date -u +%s` fork, pure shell arithmetic; no `date -d`, busybox-safe)
    _tse=$(date -u +%s 2>/dev/null)
    case "$_tse" in ''|*[!0-9]*) _tse=0 ;; esac
    if [ "$_tse" -lt 1704067200 ]; then TS7='????-??-?? ??:??:??+07'; return 0; fi   # clock not set (< 2024-01-01)
    _tst=$((_tse + 25200)); _tsz=$((_tst / 86400 + 719468)); _tsr=$((_tst % 86400))
    _tsera=$((_tsz / 146097)); _tsdoe=$((_tsz - _tsera * 146097))
    _tsyoe=$(((_tsdoe - _tsdoe / 1460 + _tsdoe / 36524 - _tsdoe / 146096) / 365))
    _tsdoy=$((_tsdoe - (365 * _tsyoe + _tsyoe / 4 - _tsyoe / 100))); _tsmp=$(((5 * _tsdoy + 2) / 153))
    _tsd=$((_tsdoy - (153 * _tsmp + 2) / 5 + 1))
    if [ "$_tsmp" -lt 10 ]; then _tsm=$((_tsmp + 3)); else _tsm=$((_tsmp - 9)); fi
    _tsy=$((_tsyoe + _tsera * 400)); [ "$_tsm" -gt 2 ] || _tsy=$((_tsy + 1))
    TS7=$(printf '%04d-%02d-%02d %02d:%02d:%02d+07' "$_tsy" "$_tsm" "$_tsd" $((_tsr / 3600)) $((_tsr % 3600 / 60)) $((_tsr % 60)))
}
log() { # +07 timestamp (car clock may be wrong) + uptime seconds; one `date` fork per call: never log in tight loops
    upt
    ts7; _lg=$TS7
    printf '[hud-installer] %s up=%ss %s\n' "$_lg" "$UPT" "$*"
    [ -z "$UI_LOG" ] || printf '[hud-installer] %s up=%ss %s\n' "$_lg" "$UPT" "$*" >> "$UI_LOG" 2>/dev/null || :
}
ui_clean() { printf '%s' "$1" | sed 's/\\n/ /g' | tr '\n\r' '  ' | cut -c1-200; }
ui_write() { # atomic status file (tmp + mv); no-op when neither UI nor progress file is active
    [ -n "$UI_STATUS" ] || return 0
    _sup=""
    if [ -n "$STEP_N" ]; then upt; _sup=$((UPT - STEP_T0)); [ "$_sup" -ge 0 ] || _sup=0; fi
    printf 'state=%s\naction=%s\npct=%s\nstep=%s\nmsg=%s\ninstalled=%s\nversion=%s\nstepi=%s\ncountdown=%s\nsteps=%s\nstarted=%s\ntotal=%s\nstept=%s\nstepup=%s\nfeature=%s\nfeats=%s\n%s' \
        "$UI_STATE" "$UI_ACTION" "$UI_PCT" "$UI_STEP" "$UI_MSG" "$UI_INSTALLED" "$UI_VERSION" "$UI_STEPI" "$UI_COUNT" "$UI_STEPS" "$UI_STARTED" "$UI_TOTALSEC" "$UI_STEPT" "$_sup" "$FEATURE" "$UI_FEATS" "$FEAT_LINES$PK_LINES" \
        > "$UI_STATUS.tmp" 2>/dev/null && mv -f "$UI_STATUS.tmp" "$UI_STATUS" 2>/dev/null || :
    [ -z "$HUD_PROGRESS_HIST" ] || echo "$UI_PCT" >> "$HUD_PROGRESS_HIST" 2>/dev/null || :
}
progress() { # progress PCT "step text": monotonic, clamped 0..100
    _pp=$1
    case "$_pp" in ''|*[!0-9]*) _pp=$UI_PCT ;; esac
    [ "$_pp" -le 100 ] || _pp=100
    [ "$_pp" -ge "$UI_PCT" ] || _pp=$UI_PCT
    UI_PCT=$_pp
    [ -z "$2" ] || UI_STEP=$(ui_clean "$2")
    ui_write
}
STEP_N=""; STEP_NAME=""; STEP_T0=0; UI_STEPT=""
step_end() { # close the open step: log its duration, add it to the |-list at its index (same index twice -> summed)
    [ -n "$STEP_N" ] || return 0
    upt; _sd=$((UPT - STEP_T0)); [ "$_sd" -ge 0 ] || _sd=0
    log "--- step $STEP_N \"$STEP_NAME\" END took=${_sd}s"
    _si=0; _so=""; _sdone=0
    _sOIFS=$IFS; IFS='|'
    for _sv in $UI_STEPT; do
        if [ "$_si" = "$STEP_N" ]; then _sv=$((_sv + _sd)); _sdone=1; fi
        _so="${_so:+$_so|}$_sv"; _si=$((_si + 1))
    done
    IFS=$_sOIFS
    while [ "$_sdone" = 0 ]; do
        if [ "$_si" = "$STEP_N" ]; then _so="${_so:+$_so|}$_sd"; _sdone=1; else _so="${_so:+$_so|}0"; fi
        _si=$((_si + 1))
    done
    UI_STEPT=$_so; STEP_N=""
}
ui_stage() {
    step_end
    UI_STEPI=$1; STEP_N=$1; STEP_NAME=$2; upt; STEP_T0=$UPT
    progress "$UI_PCT" "$2"; log "--- step $1 \"$2\" START (${UI_PCT}%)"
}
ui_add() { # work done (KB of payload copied, or fixed units); never reports 100 before the end
    UI_DONE=$((UI_DONE + $1))
    _pa=$((UI_DONE * 100 / UI_TOTAL))
    [ "$_pa" -le 99 ] || _pa=99
    progress "$_pa" "$2"
}
ui_fix() { ui_add "$UI_FIX" "$1"; }
ui_partial() { # KB of the file being copied right now
    _pq=$(( (UI_DONE + $1) * 100 / UI_TOTAL ))
    [ "$_pq" -le 99 ] || _pq=99
    [ "$_pq" -le "$UI_PCT" ] || progress "$_pq"
}
ui_sleep() { sleep 0.2 2>/dev/null || sleep 1; }
message() {
    UI_MSG=$(ui_clean "$1"); ui_write
    [ "$UI_MODE" != 1 ] || return 0
    if [ -x /jci/tools/jci-dialog ]; then
        killall -q jci-dialog 2>/dev/null || :
        /jci/tools/jci-dialog --info --title="$MOD_NAME" \
            --text="$1" --no-cancel 2>/dev/null &
    else
        printf '[INFO] %s\n' "$1"
    fi
}
MAINPID=$$
run_end() { # run_end ok|fail: single "=== END ===" marker with total elapsed (uptime based)
    [ -n "$START_UP" ] && [ "$END_LOGGED" != 1 ] || return 0
    step_end; END_LOGGED=1; upt; UI_TOTALSEC=$((UPT - START_UP))
    log "=== $MODE END $1 total=${UI_TOTALSEC}s ==="
}
cleanup() {
    # Some busybox ash builds run the EXIT trap in $(...)/( ) subshells too; that would tear the UI down (surface 9,
    # kill opera/helper, rm UI_DIR) in the middle of the install. Only the main shell may clean up.
    _cf="/tmp/.hudcl.$MAINPID"; _cq=""
    sh -c 'echo $PPID' > "$_cf" 2>/dev/null && read -r _cq < "$_cf" 2>/dev/null; rm -f "$_cf" 2>/dev/null
    [ -z "$_cq" ] || [ "$_cq" = "$MAINPID" ] || return 0
    [ -z "$OPT_ROLLBACK$OPT_STAGING$OPT_PREPARE" ] || opt_undo   # half-done optimizer commit: put the confs back first
    ui_stop            # ALWAYS give the GUI back (surface 9) and kill opera/helper
    [ -z "$TMP" ] || rm -f "$TMP" 2>/dev/null
    if [ "$ROOT_CHANGED" = 1 ] && [ "$ROOT_WAS_RO" = 1 ]; then
        sync
        mount -o remount,ro / 2>/dev/null || :
    fi
    if [ "$LOCKED" = 1 ]; then rm -f "$LOCK/pid" 2>/dev/null; rmdir "$LOCK" 2>/dev/null || :; fi
    :
}
fail() {
    log "ERROR: $*" >&2
    run_end fail
    message "Operation FAILED: $*\nCheck logs/ on the USB drive. No reboot requested."
    UI_STATE=error; ui_write
    [ "$UI_MODE" != 1 ] || ui_wait_req exit 120
    sync
    exit 1
}
