#!/bin/sh
# Framework: shared state variables and logging/progress helpers (nav-specific paths live in packages/nav/lib/paths.sh).
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.

APP=""   # payload dir of the OPEN package ($PKG_DIR/app, set by pkg_open)
DONE_NOTE=""
LOCK=/tmp/mazda-hud-installer.lock
TMP=""
ROOT_WAS_RO=0
ROOT_CHANGED=0
LOCKED=0
MOD_NAME="Installer"   # a package may override it (jci-dialog title)

# --- Full-screen UI / progress state (see "Full-screen UI" section below) ---
UI_MODE=0; UI_DIR=""; UI_STATUS="${HUD_PROGRESS_FILE:-}"; UI_KEEP="$UI_STATUS"; UI_REQ=""; UI_LOG=""
UI_OPERA=""; UI_HELPER=""; UI_GUARD=""; UI_PCT=0; UI_STATE=menu; UI_ACTION=""; UI_STEP=""; UI_MSG=""
UI_FEATS=""; UI_STEPS=""; UI_STEPI=0; UI_COUNT=0; UI_INSTALLED=0; UI_VERSION=""
UI_DONE=0; UI_TOTAL=1; UI_FIX=1
UI_STARTED=""; UI_TOTALSEC=""; START_UP=""; END_LOGGED=0
MODE=""
RB_FLAG=/tmp/hud-installer-reboot-pending   # set when a reboot-needing action finished OK; cleared only by a real reboot (/tmp is tmpfs)
KEEP_UI=0; UI_ASKH=""; UI_ASKY=""; UI_ASKN=""
LOGS_ALL=0; UI_LOGSALL=0; LA_IDS=""; LOGS_NOTE_FILE=""   # combined "Save Logs for every package" (lib/packages.sh run_logs_all)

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
    [ -f "$RB_FLAG" ] && _rbp=1 || _rbp=0
    printf 'logs_all=%s\nreboot_pending=%s\nask_h=%s\nask_yes=%s\nask_no=%s\nstate=%s\naction=%s\npct=%s\nstep=%s\nmsg=%s\ninstalled=%s\nversion=%s\nstepi=%s\ncountdown=%s\nsteps=%s\nstarted=%s\ntotal=%s\nstept=%s\nstepup=%s\nfeature=%s\nfeats=%s\n%s' \
        "$UI_LOGSALL" "$_rbp" "$UI_ASKH" "$UI_ASKY" "$UI_ASKN" "$UI_STATE" "$UI_ACTION" "$UI_PCT" "$UI_STEP" "$UI_MSG" "$UI_INSTALLED" "$UI_VERSION" "$UI_STEPI" "$UI_COUNT" "$UI_STEPS" "$UI_STARTED" "$UI_TOTALSEC" "$UI_STEPT" "$_sup" "$FEATURE" "$UI_FEATS" "$FEAT_LINES$PK_LINES" \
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
    UI_MSG=""          # a message belongs to the step that set it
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
ui_wait() { # ui_wait [file] [ms]: wait for a page request. ONE spawn that returns the moment the file appears (default: the
    # request file, 1000 ms) instead of a `sleep 0.2` loop: the request is picked up within ~20 ms and the idle loop no
    # longer forks several times a second next to the software-rendered page. Any problem -> plain ui_sleep.
    if [ -n "$UI_DIR" ] && [ -n "$UI_REQ" ] && [ -x "$UI_DIR/installer_ui" ]; then
        "$UI_DIR/installer_ui" --wait "${1:-$UI_REQ}" --ms "${2:-1000}" >/dev/null 2>&1 && return 0
    fi
    ui_sleep
}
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
    smconf_undo            # half-done layer resume (e.g. optimizer): put the confs back first
    [ "$KEEP_UI" = 1 ] || ui_stop   # ALWAYS give the GUI back (surface 9) and kill opera/helper, except when handing over to the next action
    [ -z "$TMP" ] || rm -f "$TMP" 2>/dev/null
    if [ "$ROOT_CHANGED" = 1 ] && [ "$ROOT_WAS_RO" = 1 ]; then
        sync
        mount -o remount,ro / 2>/dev/null || :
    fi
    ROOT_CHANGED=0   # safe to call twice (Reboot now cleans up, then the EXIT trap runs it again)
    if [ "$LOCKED" = 1 ]; then rm -f "$LOCK/pid" 2>/dev/null; rmdir "$LOCK" 2>/dev/null || :; fi
    LOCKED=0
    :
}
fail() {
    log "ERROR: $*" >&2
    [ "$LOGS_ALL" != 1 ] || exit 1   # one package of the combined Save Logs (runs in a subshell): it just fails, run_logs_all reports and goes on
    run_end fail
    message "Operation FAILED: $*\nCheck logs/ on the USB drive. No reboot requested."
    UI_STATE=error; ui_write
    [ "$UI_MODE" != 1 ] || ui_wait_req exit 120
    sync
    exit 1
}
reboot_now() { # THE "Reboot now" path (Done page and home question). With the page up it shows "Rebooting" at once and keeps it
    # up through cleanup + reboot (the Mazda screen never appears with nothing happening). A failed reboot -> error page. If reboot
    # returns OK we wait up to ~30 s to be killed by the shutdown, then give the GUI back: the page can never stay stuck forever.
    log "Reboot now"
    if [ "$UI_MODE" = 1 ]; then
        UI_STATE=rebooting; UI_ACTION=""; UI_ASKH=""; UI_ASKY=""; UI_ASKN=""; UI_COUNT=0
        UI_MSG="Please wait, the screen will restart."; ui_write
        KEEP_UI=1
    fi
    cleanup
    sync
    if ! reboot; then KEEP_UI=0; fail "Reboot failed"; fi
    rm -f "$RB_FLAG" 2>/dev/null
    if [ "$UI_MODE" = 1 ]; then
        _rw=0
        while [ "$_rw" -lt "${HUD_REBOOT_WAIT:-30}" ]; do sleep 1; _rw=$((_rw + 1)); done   # a TERM ends the loop within a second (trap -> exit)
        KEEP_UI=0
    fi
    exit 0
}
