#!/bin/sh
# Mazda HUD USB installer: CarPlay HUD + Speed Limit as ONE product.
#
# The speed-limit engine (GPS via LDS D-Bus, map matching on vn_speed_waze.idx) lives INSIDE
# libpatch-blmjcicarplay.so. User settings belong to the separate early-started program `usercfg`
# (/data_persist/usercfg, HTTP 127.0.0.1:47650, launched by an sm.conf process entry); the .so
# no longer has a settings client (Vietmap BLE lives in btle_svc).
# Single menu: Install/Update | Uninstall | Save Logs.
# UI: when /jci/opera/opera + installer_ui + ui files are present and verified, a full-screen page
#   (secondary Opera, loopback bridge `installer_ui`) shows the menu and a progress percentage; any failure
#   falls back to the jci-dialog flow. Progress state is a key=value status file written atomically.
#   Install/Update: preflight (fail-closed) -> clean legacy splimd/splimctl/autorun
#                   -> install/update the .so + hook jciCARPLAY / NaviSupported
#                   -> usercfg program + sm.conf entry (<!--usercfg-->), config migrated/kept
#                   -> idx data + settings-row.sh
#                   -> Settings row -> reboot.
#   Uninstall:      remove everything (hook, .so, backups, MOD_DIR, Settings row) -> reboot.
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH

SELF=$(readlink -f "$0" 2>/dev/null) || exit 1
MYDIR=$(dirname "$SELF")
APP="$MYDIR/app"

# --- Paths on Mazda CMU ---
CPHUD_DIR=/data_persist/cp-hud-mod
CPHUD_HOOK="$CPHUD_DIR/libpatch-blmjcicarplay.so"
CPHUD_SRC="$APP/libpatch-blmjcicarplay.so"
MASTER=/etc/devmgr_config_master.xml

BDIR=/data_persist/btle_shim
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

REQUIRED="vn_speed_waze.idx settings-row.sh libpatch-blmjcicarplay.so libbtle_shim.so usercfg navigation_hud_svc drive_assist_svc btle_svc health_svc apps-menu.sh syshealth.js syshealth.css syshealth.html"
OPTIONAL="vn_lanes_waze.idx vn_speed_hkt.idx vn_lanes_hkt.idx"

LOCK=/tmp/mazda-hud-installer.lock
TMP=""
ROOT_WAS_RO=0
ROOT_CHANGED=0
LOCKED=0
MOD_NAME="Mazda HUD (CarPlay + Speed Limit)"

# --- Full-screen UI / progress state (see "Full-screen UI" section below) ---
UI_MODE=0; UI_DIR=""; UI_STATUS="${HUD_PROGRESS_FILE:-}"; UI_KEEP="$UI_STATUS"; UI_REQ=""; UI_LOG=""
UI_OPERA=""; UI_HELPER=""; UI_GUARD=""; UI_PCT=0; UI_STATE=menu; UI_ACTION=""; UI_STEP=""; UI_MSG=""
UI_STEPS=""; UI_STEPI=0; UI_COUNT=0; UI_INSTALLED=0; UI_VERSION=""
UI_DONE=0; UI_TOTAL=1; UI_FIX=1
UI_STARTED=""; UI_TOTALSEC=""; START_UP=""; END_LOGGED=0
MODE=""

NICE=""; command -v nice >/dev/null 2>&1 && nice -n 19 true 2>/dev/null && NICE="nice -n 19"
upt() { UPT=0; read -r _u1 _u2 < /proc/uptime 2>/dev/null && UPT=${_u1%%.*}; case "$UPT" in ''|*[!0-9]*) UPT=0 ;; esac; }
log() { # timestamp (car clock may be wrong) + uptime seconds; one `date` fork per call: never log in tight loops
    upt
    _lg=$(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null)
    printf '[hud-installer] %s up=%ss %s\n' "$_lg" "$UPT" "$*"
    [ -z "$UI_LOG" ] || printf '[hud-installer] %s up=%ss %s\n' "$_lg" "$UPT" "$*" >> "$UI_LOG" 2>/dev/null || :
}
ui_clean() { printf '%s' "$1" | sed 's/\\n/ /g' | tr '\n\r' '  ' | cut -c1-200; }
ui_write() { # atomic status file (tmp + mv); no-op when neither UI nor progress file is active
    [ -n "$UI_STATUS" ] || return 0
    _sup=""
    if [ -n "$STEP_N" ]; then upt; _sup=$((UPT - STEP_T0)); [ "$_sup" -ge 0 ] || _sup=0; fi
    printf 'state=%s\naction=%s\npct=%s\nstep=%s\nmsg=%s\ninstalled=%s\nversion=%s\nstepi=%s\ncountdown=%s\nsteps=%s\nstarted=%s\ntotal=%s\nstept=%s\nstepup=%s\n' \
        "$UI_STATE" "$UI_ACTION" "$UI_PCT" "$UI_STEP" "$UI_MSG" "$UI_INSTALLED" "$UI_VERSION" "$UI_STEPI" "$UI_COUNT" "$UI_STEPS" "$UI_STARTED" "$UI_TOTALSEC" "$UI_STEPT" "$_sup" \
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
trap cleanup 0
trap 'exit 1' 1 2 15

# Single instance (MZD auto-update may run the .up command twice). The lock is taken BEFORE any UI starts and holds
# our pid; a live owner -> this instance exits quietly (touches neither the owner's UI nor its lock), a dead/unreadable
# owner (crashed run) -> stale lock is removed and taken over.
acquire_lock() {
    _lt=0
    while :; do
        if mkdir "$LOCK" 2>/dev/null; then
            echo "$$" > "$LOCK/pid" 2>/dev/null || :
            LOCKED=1; return 0
        fi
        _lp=$(cat "$LOCK/pid" 2>/dev/null)
        case "$_lp" in
            ''|*[!0-9]*)  # owner may still be writing its pid; give it ~3 s, then treat as stale
                _lt=$((_lt + 1))
                [ "$_lt" -le 15 ] || { rm -rf "$LOCK" 2>/dev/null; _lt=0; }
                sleep 0.2 2>/dev/null || sleep 1 ;;
            *)
                if kill -0 "$_lp" 2>/dev/null && [ "$_lp" != "$$" ]; then
                    # pid reuse guard: when /proc is readable the owner must still be a run.sh
                    if [ -r "/proc/$_lp/cmdline" ] && ! tr '\0' ' ' < "/proc/$_lp/cmdline" 2>/dev/null | grep -q 'run\.sh'; then
                        rm -rf "$LOCK" 2>/dev/null
                    else
                        return 1
                    fi
                else
                    rm -rf "$LOCK" 2>/dev/null
                fi ;;
        esac
    done
}
if ! acquire_lock; then
    echo "[hud-installer] another installer instance (pid $(cat "$LOCK/pid" 2>/dev/null)) is running; exiting"
    exit 0
fi

hwclock --hctosys 2>/dev/null || :

# Remount the filesystem containing the USB folder read-write for logs.
MP="$MYDIR"
while [ "$MP" != / ] && ! awk -v p="$MP" '$2==p {f=1} END {exit !f}' /proc/mounts; do
    MP=$(dirname "$MP")
done
[ "$MP" = / ] || mount -o remount,rw "$MP" 2>/dev/null || :
mkdir -p "$MYDIR/logs" 2>/dev/null || :

# ==============================================================================
# Full-screen UI: secondary Opera (own RAM profile) over the car GUI + loopback bridge installer_ui.
# Pattern only; nothing from MZD Tweaks is touched. Every failure -> UI_MODE stays 0 -> jci-dialog flow.
# ==============================================================================
native_surface() { # 9 = normal GUI, 10 = secondary (our page)
    [ -z "$UI_DIR" ] || [ ! -d "$UI_DIR" ] || date +%s > "$UI_DIR/own" 2>/dev/null
    /usr/bin/dbus-send --address=unix:path=/tmp/dbus_hmi_socket --type=method_call --print-reply \
        --reply-timeout=2000 --dest=com.jci.nativeguictrl /com/jci/nativeguictrl \
        com.jci.nativeguictrl.SetRequiredSurfaces "string:$1" int16:0
}
ui_sum_ok() { # $1 = file in $APP: must have a checksums.txt entry and match it
    _us=$(awk -v f="$1" '$3==f {print $1, $2; exit}' "$APP/checksums.txt" 2>/dev/null)
    [ -n "$_us" ] || return 1
    [ "$(wc -c < "$APP/$1" 2>/dev/null | tr -d ' ')" = "${_us#* }" ] || return 1
    if command -v md5sum >/dev/null 2>&1; then
        [ "$($NICE md5sum "$APP/$1" 2>/dev/null | awk '{print $1}')" = "${_us%% *}" ] || return 1
    fi
    return 0
}
ui_guard_stop() { # FIRST thing in ui_stop: kill guard subshell + its dbus-monitor (no orphans)
    [ -z "$UI_GUARD" ] || kill "$UI_GUARD" 2>/dev/null || :
    if [ -n "$UI_DIR" ] && [ -f "$UI_DIR/mon.pid" ]; then
        read -r _gm < "$UI_DIR/mon.pid" 2>/dev/null
        case "$_gm" in ''|*[!0-9]*) ;; *) kill "$_gm" 2>/dev/null || : ;; esac
    fi
    UI_GUARD=""
    ui_popup_kill
}
ui_popup_kill() { # close the fallback popup (dialog process + native dialog), idempotent
    [ -n "$UI_DIR" ] && [ -f "$UI_DIR/popup.pid" ] || return 0
    read -r _pk < "$UI_DIR/popup.pid" 2>/dev/null
    case "$_pk" in ''|*[!0-9]*) ;; *) kill "$_pk" 2>/dev/null || : ;; esac
    killall -q jci-dialog 2>/dev/null || :
    rm -f "$UI_DIR/popup.pid" "$UI_DIR/popup.res" 2>/dev/null || :
}
ui_popup_text() { # current state from the UI status file -> kind|text (kind: menu, run, done)
    _ps=""; _pp=""; _pst=""; _pa=""
    [ -f "$UI_STATUS" ] || return 1
    _ps=$(sed -n 's/^state=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    _pp=$(sed -n 's/^pct=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    _pst=$(sed -n 's/^step=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    _pa=$(sed -n 's/^action=//p' "$UI_STATUS" 2>/dev/null | head -n 1)
    case "$_pa" in uninstall) _pv=Uninstall ;; logs) _pv="Save Logs" ;; update) _pv=Update ;; *) _pv=Install ;; esac
    case "$_ps" in
        menu) echo "menu|Installer is waiting for your choice." ;;
        running) case "$_pp" in ''|*[!0-9]*) _pp=0 ;; esac
                 echo "run|$_pv: ${_pp}% $_pst" ;;
        done) case "$_pa" in logs) echo "done|Logs saved." ;; *) echo "done|$_pv complete, rebooting..." ;; esac ;;
        *) return 1 ;;
    esac
}
# Fallback popup: native jci-dialog (drawn by the Mazda GUI, stays above CarPlay). Result via $UI_DIR/popup.res.
ui_popup_show() { # $1 = kind|text; runs the dialog in a background subshell, never blocks the install
    [ -x /jci/tools/jci-dialog ] || { log "UI: popup skipped (no jci-dialog)"; return 1; }
    _pk=${1%%|*}; _pt=${1#*|}; rm -f "$UI_DIR/popup.res" 2>/dev/null
    (
        case "$_pk" in
            menu) /jci/tools/jci-dialog --question --title="$MOD_NAME" --text="$_pt" --ok-label="Show installer" --cancel-label="Exit installer" & ;;
            run) /jci/tools/jci-dialog --question --title="$MOD_NAME" --text="$_pt" --ok-label="Show installer" --cancel-label="Dismiss" & ;;
            *) /jci/tools/jci-dialog --info --title="$MOD_NAME" --text="$_pt" --no-cancel & ;;
        esac
        _pdp=$!
        echo "$_pdp" > "$UI_DIR/popup.pid"
        wait "$_pdp"; _prc=$?
        echo "$_pk $_prc" > "$UI_DIR/popup.res.tmp" && mv -f "$UI_DIR/popup.res.tmp" "$UI_DIR/popup.res"
    ) >/dev/null 2>&1 &
    log "UI: fallback popup shown: $_pt"
    return 0
}
# Surface guard: if something else (e.g. CarPlay connecting) takes the screen, put surface 10 back.
# Event-driven via dbus-monitor when present + a 5 s safety re-assert. Rate-limited / backs off on ping-pong.
ui_guard_loop() { # runs in a background subshell
    _gmon="$UI_DIR/mon.out"; _gn=0; _gw0=0; _gwc=0; _gbk=0; _gown=0; _gmp=""
    _glast=$(date +%s); _greass=0; _gpend=0; _gpt=0; _gpop=0; _gtrig=0
    : > "$_gmon"
    if [ -x /usr/bin/dbus-monitor ]; then
        /usr/bin/dbus-monitor --address unix:path=/tmp/dbus_hmi_socket \
            "type='method_call',interface='com.jci.nativeguictrl',member='SetRequiredSurfaces'" > "$_gmon" 2>/dev/null &
        _gmp=$!
        echo "$_gmp" > "$UI_DIR/mon.pid"
        trap 'kill "$_gmp" 2>/dev/null; exit 0' 15
    fi
    while [ -d "$UI_DIR" ]; do
        sleep 1 2>/dev/null || :
        _gnow=$(date +%s); _gforeign=0
        if [ -s "$_gmon" ]; then
            _gargs=$(tail -n +$((_gn + 1)) "$_gmon" 2>/dev/null | sed -n 's/^ *string "\(.*\)"$/\1/p')
            _gn=$(wc -l < "$_gmon" 2>/dev/null | tr -d ' ')
            [ ! -f "$UI_DIR/own" ] || read -r _gown < "$UI_DIR/own" 2>/dev/null
            for _ga in $_gargs; do
                [ "$_ga" != 10 ] || continue
                [ $((_gnow - _gown)) -gt 2 ] || continue   # echo of our own call
                log "UI: surface guard: other request \"$_ga\""
                _gforeign=1; _gpend=1
                # lost the fight: a foreign request within 5 s after our own re-assert
                [ "$_greass" -le 0 ] || [ $((_gnow - _greass)) -gt 5 ] || _gtrig=1
                if [ $((_gnow - _gw0)) -gt 60 ]; then _gw0=$_gnow; _gwc=0; fi
                _gwc=$((_gwc + 1))
                if [ "$_gwc" -gt 10 ] && [ "$_gbk" = 0 ]; then _gbk=1; log "UI: surface guard: >10 foreign requests/60 s, backing off to 15 s"; _gtrig=1; fi
            done
        fi
        _gint=3; _gtmo=5
        if [ "$_gbk" = 1 ]; then _gint=15; _gtmo=15; fi
        if [ "$_gforeign" = 1 ] || [ $((_gnow - _glast)) -ge "$_gtmo" ]; then
            [ $((_gnow - _glast)) -ge "$_gint" ] || continue
            native_surface 10 >/dev/null 2>&1 || :
            _glast=$(date +%s)
            [ "$_gpend" != 1 ] || { _greass=$_glast; _gpend=0; }
        fi
        # popup result (Show installer / Exit installer)
        if [ "$_gpop" = 1 ] && [ -f "$UI_DIR/popup.res" ]; then
            read -r _gpk _gprc < "$UI_DIR/popup.res" 2>/dev/null
            rm -f "$UI_DIR/popup.res" "$UI_DIR/popup.pid" 2>/dev/null; _gpop=0
            if [ "$_gpk" != done ] && [ "$_gprc" = 0 ]; then
                log "UI: popup: show installer"
                _gw0=$_gnow; _gwc=0; _gbk=0; _greass=0; _gtrig=0
                native_surface 10 >/dev/null 2>&1 || :
                _glast=$(date +%s)
            elif [ "$_gpk" = menu ] && [ "$_gprc" = 1 ]; then
                log "UI: popup: exit installer"
                [ -z "$UI_REQ" ] || echo exit > "$UI_REQ" 2>/dev/null || :
            fi
        fi
        if [ "$_gtrig" = 1 ]; then
            _gtrig=0
            if [ "$_gpop" = 0 ] && [ $((_gnow - _gpt)) -ge 30 ]; then
                _gpx=$(ui_popup_text) && ui_popup_show "$_gpx" && { _gpop=1; _gpt=$_gnow; }
            fi
        fi
    done
}
ui_guard_start() {
    ui_guard_loop &
    UI_GUARD=$!
}
ui_stop() {
    ui_guard_stop
    if [ -n "$UI_OPERA" ]; then
        native_surface 9 >/dev/null 2>&1 || :
        kill "$UI_OPERA" 2>/dev/null || :
    fi
    [ -z "$UI_HELPER" ] || kill "$UI_HELPER" 2>/dev/null || :
    if [ -n "$UI_OPERA" ]; then
        sleep 1
        kill -0 "$UI_OPERA" 2>/dev/null && kill -9 "$UI_OPERA" 2>/dev/null || :
        native_surface 9 >/dev/null 2>&1 || :
    fi
    [ -z "$UI_DIR" ] || rm -rf "$UI_DIR" 2>/dev/null || :
    UI_DIR=""; UI_OPERA=""; UI_HELPER=""; UI_LOG=""; UI_REQ=""; UI_MODE=0; UI_STATUS="$UI_KEEP"
}
ui_req_take() { # consume the request file written by the helper; REQ = its word
    [ -n "$UI_REQ" ] && [ -f "$UI_REQ" ] || return 1
    REQ=$(cat "$UI_REQ" 2>/dev/null); rm -f "$UI_REQ"
    case "$REQ" in install|update|uninstall|logs|reboot|exit) return 0 ;; esac
    return 1
}
ui_wait_req() { # ui_wait_req <word> <max seconds>: wait for that page request (or the helper dying)
    _uw=$(date +%s)
    while :; do
        ui_req_take && [ "$REQ" = "$1" ] && return 0
        kill -0 "$UI_HELPER" 2>/dev/null || return 1
        [ $(( $(date +%s) - _uw )) -lt "$2" ] || return 1
        ui_sleep
    done
}
ui_start() {
    _uk=$UI_STATUS
    [ "${HUD_NO_UI:-0}" != 1 ] || return 1
    [ -x /jci/opera/opera ] && [ -d /jci/opera/opera_home ] && [ -x /usr/bin/dbus-send ] || return 1
    [ -S "/tmp/${WAYLAND_DISPLAY:-wayland-0}" ] || return 1
    for _uf in installer_ui ui_index.html ui.css ui.js; do
        [ -f "$APP/$_uf" ] && [ -s "$APP/$_uf" ] && ui_sum_ok "$_uf" || { log "UI: payload $_uf missing/corrupt -> classic menu"; return 1; }
    done
    UI_DIR=$(mktemp -d /tmp/hudui.XXXXXX 2>/dev/null) || return 1
    UI_STATUS="$UI_DIR/status"; UI_REQ="$UI_DIR/req"; UI_LOG="$UI_DIR/tail.log"
    mkdir "$UI_DIR/www" && cp "$APP/installer_ui" "$UI_DIR/installer_ui" && chmod 755 "$UI_DIR/installer_ui" &&
        cp "$APP/ui_index.html" "$UI_DIR/www/index.html" && cp "$APP/ui.css" "$APP/ui.js" "$UI_DIR/www/" &&
        cp -R /jci/opera/opera_home "$UI_DIR/opera-home" || { log "UI: cannot stage files"; ui_stop; UI_STATUS=$_uk; return 1; }
    : > "$UI_LOG"
    UI_STATE=menu; ui_write
    "$UI_DIR/installer_ui" --www "$UI_DIR/www" --status "$UI_STATUS" --req "$UI_REQ" --log "$UI_LOG" \
        --port-file "$UI_DIR/port" --idle 900 > "$UI_DIR/helper.log" 2>&1 &
    UI_HELPER=$!
    _un=0
    while [ ! -s "$UI_DIR/port" ] && [ "$_un" -lt 15 ]; do ui_sleep; _un=$((_un + 1)); kill -0 "$UI_HELPER" 2>/dev/null || break; done
    read -r _uport _utok < "$UI_DIR/port" 2>/dev/null
    case "$_uport" in ''|*[!0-9]*) log "UI: helper did not start"; ui_stop; return 1 ;; esac
    case "$_utok" in ''|*[!0-9a-f]*) log "UI: bad helper token"; ui_stop; return 1 ;; esac
    (
        export XDG_RUNTIME_DIR=/tmp WAYLAND_DISPLAY="${WAYLAND_DISPLAY:-wayland-0}" WAYLAND_IVI_SURFACE_ID=2
        export OPERA_DIR=/jci/opera/opera_dir OPERA_FONTS=/jci/fonts/CHN FREETYPE_FONT_SET=YES
        export JCI_HMI_BUS=unix:path=/tmp/dbus_hmi_socket JCI_SERVICE_BUS=unix:path=/tmp/dbus_service_socket
        export DBUS_SESSION_BUS_ADDRESS=unix:path=/tmp/dbus_hmi_socket DBUS_STARTER_ADDRESS=unix:path=/tmp/dbus_hmi_socket
        export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/tmp/dbus_service_socket
        export LD_LIBRARY_PATH="/jci/lib:/jci/opera/3rdpartylibs/freetype:/usr/lib/imx-mm/audio-codec:/usr/lib/imx-mm/parser:/data_persist/dev/lib:${LD_LIBRARY_PATH:-}"
        export OPERA_HOME="$UI_DIR/opera-home/"
        cd /jci/opera || exit 1
        exec /jci/opera/opera --secondary --noWatchdogs -u "http://127.0.0.1:$_uport/index.html?t=$_utok"
    ) > "$UI_DIR/opera.log" 2>&1 &
    UI_OPERA=$!
    _un=0
    while [ ! -f "$UI_REQ.ready" ]; do
        kill -0 "$UI_OPERA" 2>/dev/null && kill -0 "$UI_HELPER" 2>/dev/null || { log "UI: opera/helper exited early"; ui_stop; return 1; }
        [ "$_un" -lt 75 ] || { log "UI: page not ready in 15 s"; ui_stop; return 1; }
        ui_sleep; _un=$((_un + 1))
    done
    log "UI: page ready"
    native_surface 10 >/dev/null 2>&1 || { log "UI: cannot show surface"; ui_stop; return 1; }
    UI_MODE=1
    ui_guard_start
    log "UI: started (surface 10)"
    return 0
}
ui_menu() { # wait for the page's choice -> MODE (or exit); helper/opera death -> classic menu
    UI_STATE=menu; UI_ACTION=""; ui_write
    _um=$(date +%s)
    while :; do
        if ui_req_take; then
            case "$REQ" in
                install|update) MODE=$ACT_MODE ;;
                uninstall) MODE=uninstall ;;
                logs) MODE=logs ;;
                exit) exit 0 ;;
            esac
            if [ -n "$MODE" ]; then
                # Answer the page IMMEDIATELY (before remount/log/lock work) so it never falls back to the menu.
                log "UI: request taken: $REQ -> $MODE"
                UI_ACTION=$MODE; UI_STATE=running; UI_PCT=0; UI_STEP="Starting"; UI_MSG=""; UI_STEPS=""; UI_STEPI=0; ui_write
                return 0
            fi
        fi
        if ! kill -0 "$UI_HELPER" 2>/dev/null || ! kill -0 "$UI_OPERA" 2>/dev/null; then
            log "UI: helper/opera died -> classic menu"; ui_stop; return 0
        fi
        [ $(( $(date +%s) - _um )) -lt 900 ] || exit 0
        ui_sleep
    done
}
ui_begin() { # per-operation step list + work weights (payload KB + fixed units)
    UI_ACTION=$MODE; UI_STATE=running; UI_PCT=0; UI_DONE=0; UI_STEPI=0
    _ub=0
    case "$MODE" in
        install|update)
            UI_STEPS="Checking files|HUD library|Services|Bluetooth hook|Speed & lane data|Settings & menu"; _un=13
            for _uf in $REQUIRED $OPTIONAL; do
                [ -f "$APP/$_uf" ] || continue
                _us=$(wc -c < "$APP/$_uf" | tr -d ' ')
                _ub=$((_ub + ${_us:-0} / 1024))
            done ;;
        uninstall)
            UI_STEPS="Removing services|Applications menu & Settings|HUD library & Bluetooth hook|Cleaning up"; _un=11 ;;
        *) UI_STEPS=""; _un=1 ;;
    esac
    UI_FIX=$((_ub / 40 + 50))
    UI_TOTAL=$((_ub + _un * UI_FIX))
    progress 0 "Starting"
    log "ui_begin: $MODE (steps: ${UI_STEPS:-none}, total work $UI_TOTAL)"
}

ALREADY=0
{ [ -f "$CPHUD_HOOK" ] || [ -d "$MOD_DIR" ] || [ -f "$BLIB" ] || [ -d "$UCDIR" ] || [ -d "$NHDIR" ] || [ -d "$BSDIR" ] || [ -d "$HSDIR" ]; } && ALREADY=1
UI_INSTALLED=$ALREADY
UI_VERSION=$(awk '$3=="libpatch-blmjcicarplay.so" {print "build " substr($1,1,8); exit}' "$APP/checksums.txt" 2>/dev/null)
if [ "$ALREADY" = 1 ]; then
    ACT_LBL="Update"; ACT_MODE="update"
    PROMPT_TXT="Already installed. What would you like to do?"
else
    ACT_LBL="Install"; ACT_MODE="install"
    PROMPT_TXT="What would you like to do?"
fi

# ==============================================================================
# Menu: Install/Update | Uninstall | Save Logs (full-screen page, else jci-dialog / terminal)
# ==============================================================================
if ui_start; then
    log "UI: full-screen installer active"
    ui_menu
fi
if [ -n "$MODE" ]; then
    :
elif [ -x /jci/tools/jci-dialog ]; then
    killall -q jci-dialog 2>/dev/null || :
    /jci/tools/jci-dialog --3-button-dialog \
        --title="$MOD_NAME" \
        --text="$PROMPT_TXT" \
        --ok-label="$ACT_LBL" \
        --cancel-label="Uninstall" \
        --button3-label="Save Logs"
    case "$?" in
        0) MODE="$ACT_MODE" ;;
        1) MODE=uninstall ;;
        2) MODE=logs ;;
        *) exit 0 ;;
    esac
else
    echo "=== $MOD_NAME ==="
    echo "1) $ACT_LBL   2) Uninstall   3) Save Logs   *) Exit"
    printf "Select [1-3]: "; read CHOICE
    case "$CHOICE" in
        1) MODE="$ACT_MODE" ;;
        2) MODE=uninstall ;;
        3) MODE=logs ;;
        *) exit 0 ;;
    esac
fi

# A failing redirect on `exec` kills a non-interactive shell silently (UI would vanish): probe first, fall back to /tmp.
RUNLOG="$MYDIR/logs/${MODE}.log"
( : >> "$RUNLOG" ) 2>/dev/null || RUNLOG="/tmp/hud-installer-${MODE}.log"
exec >> "$RUNLOG" 2>&1
upt; START_UP=$UPT; UI_STARTED=$(date '+%H:%M:%S' 2>/dev/null)
log "=== $MODE START $(date '+%Y-%m-%d %H:%M:%S' 2>/dev/null) up=${UPT}s ==="
log "$MOD_NAME: $MODE"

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
    printf '%s = %s\n' "$_l" "$(run_to 3 dbus-send --print-reply --reply-timeout=2000 \
        --address=unix:path="$_b" --type=method_call --dest="$_d" "$_o" "$_m" "$@" \
        | grep -v '^method return' | tr -s ' \n' ' ')"
}

# Bus that currently owns a D-Bus name (prints socket path, empty if none).
bus_of() {
    for _s in /tmp/dbus_service_socket /tmp/dbus_hmi_socket; do
        [ -S "$_s" ] || continue
        run_to 3 dbus-send --print-reply --reply-timeout=2000 --address=unix:path="$_s" \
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
            | while read -r f; do grep -l -a -s -e 'CHudNavigation' -e 'Hud_Type' "$f" 2>/dev/null; done | head -n 10
    done | while read -r f; do
        echo "## $f ($(ls -la "$f" 2>/dev/null))"
        grep -a -o -E ".{0,60}($(echo $HUD_S16_KEYS $HUD_U8_KEYS $SLI_S16_KEYS | tr ' ' '|')).{0,60}" "$f" 2>/dev/null \
            | tr -c '[:print:]\n' '.' | head -n 60
    done
    command -v dbus-send >/dev/null 2>&1 || { echo "(no dbus-send)"; return 0; }
    for s in /tmp/dbus_service_socket /tmp/dbus_hmi_socket; do
        [ -S "$s" ] || continue
        echo "# names on $s matching settings|hud|vbs:"
        run_to 3 dbus-send --print-reply --reply-timeout=2000 --address=unix:path="$s" \
            --dest=org.freedesktop.DBus / org.freedesktop.DBus.ListNames \
            | grep -i -E 'setting|hud|vbs' | tr -s ' \n' ' '; echo
    done

    SB=$(bus_of com.jci.settings)
    echo "# registry via com.jci.settings (bus: ${SB:-not found}); reply = val user_fun_out status"
    if [ -n "$SB" ]; then
        RP=com/jci/blm/settings
        for k in $HUD_S16_KEYS; do
            dq "HUD/$k" "$SB" com.jci.settings /com/jci/settings com.jci.settings.Get_Settings_S16 \
                string:$RP string:HUD string:$k uint32:0 uint32:516
        done
        for k in $HUD_U8_KEYS; do
            dq "HUD/$k" "$SB" com.jci.settings /com/jci/settings com.jci.settings.Get_Settings_U8 \
                string:$RP string:HUD string:$k uint32:0 uint32:516
        done
        for k in $SLI_S16_KEYS; do
            dq "SpeedLimitInformation/$k" "$SB" com.jci.settings /com/jci/settings com.jci.settings.Get_Settings_S16 \
                string:$RP string:SpeedLimitInformation string:$k uint32:0 uint32:516
        done
    fi

    VB=$(bus_of com.jci.vbs.settings)
    echo "# ECU state via com.jci.vbs.settings (bus: ${VB:-not found})"
    if [ -n "$VB" ]; then
        V="$VB com.jci.vbs.settings /com/jci/vbs/settings"
        for m in GetVehicleType GetHUDTiltLvlReqVal GetHUDRotatLvlReqVal GetCalReq_DISP GetTSRStatus GetTSRMode; do
            dq "$m" $V com.jci.vbs.settings.$m
        done
        # reply = userInfoOut val type [contents status]
        i=0; while [ $i -le 47 ]; do
            dq "GetHECCustomizeStatus1[$i]" $V com.jci.vbs.settings.GetHECCustomizeStatus1 byte:$i uint32:0
            dq "GetHECCustomizeStatus2[$i]" $V com.jci.vbs.settings.GetHECCustomizeStatus2 byte:$i uint32:0
            i=$((i+1))
        done
        i=0; while [ $i -le 15 ]; do
            dq "GetHECIlluminationStatus[$i]" $V com.jci.vbs.settings.GetHECIlluminationStatus byte:$i uint32:0
            i=$((i+1))
        done
    fi
    echo "# log lines about HUD type / navigation:"
    grep -h -a -i -E 'hud.?type|CHudNav|HUDNavigation|StreetInformation' /tmp/*.log /var/log/* 2>/dev/null | tail -n 30 || :
}

dump_runtime_diag() {
    echo "=== RUNTIME DIAG ($(date 2>/dev/null)) ==="
    echo "--- uname / version ---"
    uname -a 2>&1 || :
    cat /jci/version.ini 2>/dev/null || :
    echo "--- ps ---"
    ps 2>&1 || :
    echo "--- ls $MOD_DIR ---"
    ls -la "$MOD_DIR" 2>&1 || :
    echo "--- usercfg: $UCDIR ---"
    ls -la "$UCDIR" "$UCBAK" 2>&1 || :
    echo "--- usercfg config (user settings; owner = usercfg program) ---"
    cat "$UCDIR/config" 2>/dev/null || echo "(no config)"
    echo "--- legacy $MOD_DIR/config (migration source, untouched) ---"
    cat "$MOD_DIR/config" 2>/dev/null || echo "(none)"
    echo "--- usercfg process & sm.conf entry ---"
    ps 2>&1 | grep '[u]sercfg' || echo "(usercfg not running)"
    grep -n -B1 -A3 'name="usercfg"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no usercfg entry in sm*.conf)"
    echo "--- navigation_hud_svc: $NHDIR ---"
    ls -la "$NHDIR" "$NHBAK" 2>&1 || :
    ps 2>&1 | grep '[n]avigation_hud_svc' || echo "(navigation_hud_svc not running)"
    grep -n -B1 -A3 'name="navigation_hud_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no navigation_hud_svc entry in sm*.conf)"
    echo "--- /tmp/navigation_hud_svc.log (tail 200) ---"
    tail -n 200 /tmp/navigation_hud_svc.log 2>/dev/null || echo "(no navigation_hud_svc.log)"
    echo "--- drive_assist_svc: $DADIR ---"
    ls -la "$DADIR" "$DABAK" 2>&1 || :
    ps 2>&1 | grep '[d]rive_assist_svc' || echo "(drive_assist_svc not running)"
    grep -n -B1 -A3 'name="drive_assist_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no drive_assist_svc entry in sm*.conf)"
    echo "--- /tmp/drive_assist_svc.log (tail 200) ---"
    tail -n 200 /tmp/drive_assist_svc.log 2>/dev/null || echo "(no drive_assist_svc.log)"
    echo "--- btle_svc: $BSDIR ---"
    ls -la "$BSDIR" "$BSBAK" 2>&1 || :
    ps 2>&1 | grep '[b]tle_svc' || echo "(btle_svc not running)"
    grep -n -B1 -A3 'name="btle_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf 2>/dev/null || echo "(no btle_svc entry in sm*.conf)"
    echo "--- /tmp/btle_svc.log (tail 200) ---"
    tail -n 200 /tmp/btle_svc.log 2>/dev/null || echo "(no btle_svc.log)"
    echo "--- /tmp/usercfg.log (tail 200) ---"
    tail -n 200 /tmp/usercfg.log 2>/dev/null || echo "(no usercfg.log)"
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
    if command -v dbus-send >/dev/null 2>&1 && [ -S /tmp/dbus_service_socket ]; then
        ( dbus-send --print-reply --address=unix:path=/tmp/dbus_service_socket \
            --type=method_call --dest=com.jci.lds.data /com/jci/lds/data \
            com.jci.lds.data.GetPosition 2>&1 & GP=$!; sleep 4; kill $GP 2>/dev/null )
    fi
    dump_hud_settings
    echo "--- splimd.log (legacy installs only, tail 200) ---"
    tail -n 200 "$MOD_DIR/splimd.log" 2>/dev/null || echo "(no splimd.log)"
    echo "--- /tmp/carplay_bridge.log (HUD + speed-limit engine, tail 200) ---"
    tail -n 200 /tmp/carplay_bridge.log 2>/dev/null || echo "(no carplay_bridge.log)"
    echo "--- btle_shim & bds ---"
    ls -la "$BDIR" "$BBAK" 2>&1 || :
    echo "crash counter: $(cat "$BDIR/btle_crash" 2>/dev/null || echo none)"
    [ -e "$BDIR/btle_off" ] && echo "btle_off: PRESENT" || echo "btle_off: absent"
    [ -e "$BDIR/btle_snoop" ] && echo "btle_snoop flag: PRESENT" || echo "btle_snoop flag: absent"
    [ -f /tmp/btle_snoop.btsnoop ] && echo "btsnoop file: $(wc -c < /tmp/btle_snoop.btsnoop | tr -d ' ') bytes" || echo "btsnoop file: none"
    BPID=$(pidof bds 2>/dev/null | awk '{print $1}')
    [ -n "$BPID" ] || BPID=$(ps 2>/dev/null | awk '$0 !~ /awk/ && $0 ~ /(^|[ \/])bds( |$)/ {print $1; exit}')
    echo "bds pid: ${BPID:-none}"
    if [ -n "$BPID" ]; then
        if grep -q libbtle_shim "/proc/$BPID/maps" 2>/dev/null; then echo "shim mapped into bds: YES"; else echo "shim mapped into bds: NO"; fi
        echo "bds environ LD_PRELOAD:"
        tr '\0' '\n' < "/proc/$BPID/environ" 2>/dev/null | grep LD_PRELOAD || :
    fi
    tail -n 100 /tmp/btle_shim.log 2>/dev/null || echo "(no btle_shim.log)"
    echo "=== END DIAG ==="
}

if [ "$MODE" = logs ]; then
    UI_ACTION=logs; UI_STATE=running; UI_STEPS="Collecting diagnostics|Copying logs"; UI_STEPI=0
    progress 4 "Collecting diagnostics"
    message "Collecting logs to USB...\nDo not remove the USB drive."
    dump_runtime_diag > "$MYDIR/logs/diag.log" 2>&1
    UI_STEPI=1; progress 70 "Copying logs"
    [ -f "$MOD_DIR/splimd.log" ] && cp -f "$MOD_DIR/splimd.log" "$MYDIR/logs/splimd.log" 2>/dev/null || :
    [ -f "$MOD_DIR/boot.log" ] && cp -f "$MOD_DIR/boot.log" "$MYDIR/logs/boot.log" 2>/dev/null || :
    [ -f "$MOD_DIR/config" ] && cp -f "$MOD_DIR/config" "$MYDIR/logs/splimd_config.txt" 2>/dev/null || :
    [ -f "$UCDIR/config" ] && cp -f "$UCDIR/config" "$MYDIR/logs/usercfg_config.txt" 2>/dev/null || :
    for f in /tmp/usercfg.log /tmp/usercfg.log.1; do
        [ -f "$f" ] && cp -f "$f" "$MYDIR/logs/${f##*/}" 2>/dev/null || :
    done
    ls -la "$UCDIR" "$UCBAK" > "$MYDIR/logs/usercfg_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="usercfg"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/usercfg_sm_entry.txt" 2>&1 || :
    for f in /tmp/navigation_hud_svc.log /tmp/navigation_hud_svc.log.1; do
        [ -f "$f" ] && cp -f "$f" "$MYDIR/logs/${f##*/}" 2>/dev/null || :
    done
    ls -la "$NHDIR" "$NHBAK" > "$MYDIR/logs/navigation_hud_svc_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="navigation_hud_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/navigation_hud_svc_sm_entry.txt" 2>&1 || :
    for f in /tmp/drive_assist_svc.log /tmp/drive_assist_svc.log.1; do
        [ -f "$f" ] && cp -f "$f" "$MYDIR/logs/${f##*/}" 2>/dev/null || :
    done
    ls -la "$DADIR" "$DABAK" > "$MYDIR/logs/drive_assist_svc_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="drive_assist_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/drive_assist_svc_sm_entry.txt" 2>&1 || :
    for f in /tmp/btle_svc.log /tmp/btle_svc.log.1; do
        [ -f "$f" ] && cp -f "$f" "$MYDIR/logs/${f##*/}" 2>/dev/null || :
    done
    ls -la "$BSDIR" "$BSBAK" > "$MYDIR/logs/btle_svc_dir.txt" 2>&1 || :
    grep -n -B1 -A3 'name="btle_svc"' /jci/sm/sm.conf /jci/sm/sm_WCP.conf > "$MYDIR/logs/btle_svc_sm_entry.txt" 2>&1 || :
    for f in /tmp/health_svc.log /tmp/health_svc.log.1; do
        [ -f "$f" ] && cp -f "$f" "$MYDIR/logs/${f##*/}" 2>/dev/null || :
    done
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
    # Lane-loss GPS log (always on, rotates to .1 at 256KB) + lane-match diagnostic log (dev opt-in via flag $MOD_DIR/lane_log; rotates to .1 at 256KB)
    for f in "$MOD_DIR/lane_match.log" "$MOD_DIR/lane_match.log.1" "$MOD_DIR/lane_loss.log" "$MOD_DIR/lane_loss.log.1"; do
        [ -f "$f" ] && cp -f "$f" "$MYDIR/logs/${f##*/}" 2>/dev/null || :
    done
    ls -la "$MOD_DIR" > "$MYDIR/logs/splimd_dir.txt" 2>&1 || :
    # CarPlay HUD (.so) + speed-limit engine log: /tmp/carplay_bridge.log, rotated to .log.1 past 512KB (tmpfs -> lost at power-off)
    for f in /tmp/carplay_bridge.log /tmp/carplay_bridge.log.1 /tmp/btle_shim.log* /tmp/btle_snoop.btsnoop "$BDIR"/persist.log* "$BDIR"/vmcap.log*; do
        [ -f "$f" ] && cp -f "$f" "$MYDIR/logs/${f##*/}" 2>/dev/null || :
    done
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
            _k=$(( $(wc -c < "$1" 2>/dev/null || echo 0) / 1024 + 1 ))
            [ $((PUSED + _k)) -gt "$PCAP" ] && { log "probe: skip $1 (cap)"; return 0; }
            cp -f "$1" "$PD/$_n" 2>/dev/null && PUSED=$((PUSED + _k))
            return 0
        }
        for f in "$PRB"/*; do probe_cp "$f"; done
        for f in /tmp/carplay_bridge.log /tmp/carplay_bridge.log.1; do probe_cp "$f"; done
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
    message "Logs saved to logs/ on USB!\nYou can remove the USB drive (no reboot needed)."
    run_end ok
    UI_STATE=done; UI_STEPI=2; UI_MSG="Logs saved to logs/ on the USB drive. You can remove it now (no reboot needed)."
    progress 100 "Done"
    if [ "$UI_MODE" = 1 ]; then
        ui_wait_req exit 120 || :
    else
        sleep 5
    fi
    killall -q jci-dialog 2>/dev/null || :
    exit 0
fi

# ==============================================================================
# Common pre-flight & rw remount for install / uninstall
# ==============================================================================
[ -f /jci/sm/sm.conf ] || fail "Missing /jci/sm/sm.conf"

if awk '$2=="/" && $4 ~ /(^|,)ro(,|$)/ {f=1} END {exit !f}' /proc/mounts; then
    ROOT_WAS_RO=1
fi
log "preflight: remount rw / begin"
mount -o remount,rw / || fail "Cannot remount root read-write"
log "preflight: remount rw / done"
ROOT_CHANGED=1
( echo 1 > "/sys/class/gpio/Watchdog Disable/value" ) 2>/dev/null || :
log "preflight: before message/ui_begin"
message "Running $MODE...\nDo not remove the USB drive."
ui_begin

backup_once() {
    if [ -e "$2" ] || [ -L "$2" ]; then
        [ -f "$2" ] && [ -s "$2" ] && [ ! -L "$2" ] || fail "Invalid backup: $2"
    else
        cp -p "$1" "$2" || fail "Backup failed: $1"
        cmp -s "$1" "$2" || fail "Backup verification failed: $1"
        log "Backup: $2"
    fi
}

SUMS="$APP/checksums.txt"
HAVE_MD5=0
command -v md5sum >/dev/null 2>&1 && HAVE_MD5=1

md5f() {
    if [ "$HAVE_MD5" = 1 ]; then $NICE md5sum "$1" 2>/dev/null | awk '{print $1}'
    else md5 -q "$1" 2>/dev/null; fi
}

lookup_sum() {
    [ -f "$SUMS" ] || return 1
    awk -v f="$1" '$3==f {print $1, $2; exit}' "$SUMS"
}

install_file() { # progress wrapper: weight = file size in KB
    _ifn=$1
    _ifs=$(wc -c < "$APP/$1" 2>/dev/null | tr -d ' ')
    _ifkb=$(( ${_ifs:-0} / 1024 ))
    [ -z "$UI_STATUS" ] || UI_MSG="Copying $1 ($(( _ifkb / 1024 + 1 )) MB)"
    install_file_do "$@"
    ui_add "$_ifkb"
}

install_file_do() { # $1=filename in $APP, $2=dest path, $3=sig file (optional)
    _name="$1"; _dst="$2"; _sig="$3"
    _src="$APP/$_name"
    _dir=$(dirname "$_dst")
    _sum=$(lookup_sum "$_name" 2>/dev/null || :)
    if [ -n "$_sum" ] && [ "$_sum" != "${_sum#* }" ]; then
        _emd5=${_sum%% *}; _esz=${_sum#* }
    else
        _emd5=""; _esz=""
    fi

    if [ -f "$_dst" ] && [ -n "$_esz" ]; then
        _dsz=$(wc -c < "$_dst" 2>/dev/null | tr -d ' ')
        if [ "$_dsz" = "$_esz" ]; then
            if [ -n "$_sig" ] && [ -f "$_sig" ] && [ "$(cat "$_sig" 2>/dev/null)" = "$_emd5:$_esz" ]; then
                log "Skip unchanged $_name"
                return 0
            fi
            if [ "$HAVE_MD5" = 1 ] && [ -n "$_emd5" ]; then
                log "Checking installed $_name (md5)..."
                _dmd5=$($NICE md5sum "$_dst" 2>/dev/null | awk '{print $1}')
                if [ "$_dmd5" = "$_emd5" ]; then
                    [ -n "$_sig" ] && printf '%s:%s\n' "$_emd5" "$_esz" > "$_sig" 2>/dev/null || :
                    log "Skip unchanged $_name (md5 match)"
                    return 0
                fi
            fi
        fi
    fi

    _stage=$(mktemp "$_dir/.${_name}.XXXXXX") || fail "Cannot stage $_name"
    TMP="$_stage"
    upt; _cpt0=$UPT
    log "Copy start: $_name (${_ifkb:-0} KB)"
    if [ -n "$UI_STATUS" ] && [ "${_ifkb:-0}" -gt 4096 ]; then
        # big file: copy in the background and poll the staged size so the bar moves smoothly
        cp -f "$_src" "$TMP" &
        _cpp=$!
        while kill -0 "$_cpp" 2>/dev/null; do
            _cps=$(wc -c < "$TMP" 2>/dev/null | tr -d ' ')
            ui_partial $(( ${_cps:-0} / 1024 ))
            ui_sleep
        done
        wait "$_cpp" || fail "Copy $_name failed"
    else
        cp -f "$_src" "$TMP" || fail "Copy $_name failed"
    fi
    if [ "$HAVE_MD5" = 1 ] && [ -n "$_emd5" ] && [ -n "$_esz" ]; then
        _tsz=$(wc -c < "$TMP" 2>/dev/null | tr -d ' ')
        _tmd5=$($NICE md5sum "$TMP" 2>/dev/null | awk '{print $1}')
        [ "$_tsz" = "$_esz" ] && [ "$_tmd5" = "$_emd5" ] || fail "Verify md5/size failed: $_name"
    else
        cmp -s "$_src" "$TMP" || fail "Verify failed: $_name"
    fi
    mv -f "$TMP" "$_dst" || fail "Cannot replace $_dst"
    TMP=""
    upt; log "Copy end: $_name (${_ifkb:-0} KB) in $((UPT - _cpt0)) s"
    [ -n "$_sig" ] && [ -n "$_emd5" ] && [ -n "$_esz" ] && printf '%s:%s\n' "$_emd5" "$_esz" > "$_sig" 2>/dev/null || :
    return 0
}

# ==============================================================================
# CarPlay HUD .so hook (sm.conf / sm_WCP.conf / devmgr_config_master.xml)
# ==============================================================================
original_reset() {
    [ -f "$1" ] || return 0
    awk '/<service[[:space:]]/ && /name[[:space:]]*=[[:space:]]*"jciCARPLAY"/ {
        if (match($0, /reset_board[[:space:]]*=[[:space:]]*"[^"]*"/)) {
            v=substr($0,RSTART,RLENGTH); sub(/^[^"]*"/,"",v); sub(/".*$/,"",v); print v
        }
    }' "$1"
}

# "yes" if the jciCARPLAY service in file $1 already declares LD_LIBRARY_PATH.
original_ldlib() {
    [ -f "$1" ] || return 0
    awk '/<service[[:space:]]/ && /name[[:space:]]*=[[:space:]]*"jciCARPLAY"/ {active=1}
         active && /env_name[[:space:]]*=[[:space:]]*"LD_LIBRARY_PATH"/ {print "yes"; exit}
         active && /<\/service[[:space:]]*>/ {exit}' "$1"
}

# patch_sm <conf> <reset_board|""> [service=jciCARPLAY] [hook=$CPHUD_HOOK]
# Non-jciCARPLAY services (bds): no reset_board / LD_LIBRARY_PATH edits; service missing = unchanged.
patch_sm() {
    awk -v mode="$MODE" -v hook="${4:-$CPHUD_HOOK}" -v reset="$2" -v svc="${3:-jciCARPLAY}" -v hadlib="$HADLIB" '
    function emit(    i,j,n,line,v,first,lp,libs,k,seen,part) {
        first=0; lp=0; libs=""
        for (i=1;i<=lines;i++) {
            line=block[i]
            if (line ~ /env_name[[:space:]]*=[[:space:]]*"LD_LIBRARY_PATH"/) lp=1
            if (line ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
                if (line !~ /env_value[[:space:]]*=[[:space:]]*"[^"]*"/) {bad=1; return}
                if (!first) first=i
                v=line; sub(/^.*env_value[[:space:]]*=[[:space:]]*"/,"",v); sub(/".*$/,"",v)
                n=split(v,part,/[[:space:]:]+/)
                for(j=1;j<=n;j++) if(part[j]!="" && part[j]!=hook && !seen[part[j]]++)
                    libs=sprintf("%s%s%s",libs,(libs=="" ? "" : " "),part[j])
            }
        }
        if(mode=="install" || mode=="update") libs=sprintf("%s%s",hook,(libs=="" ? "" : " " libs))
        for(i=1;i<=lines;i++) {
            line=block[i]
            if(i==1 && svc=="jciCARPLAY") {
                if(mode=="install" || mode=="update") sub(/reset_board[[:space:]]*=[[:space:]]*"[^"]*"/,"reset_board=\"no\"",line)
                else if(reset=="yes" || reset=="no") sub(/reset_board[[:space:]]*=[[:space:]]*"[^"]*"/,"reset_board=\"" reset "\"",line)
            }
            if(line ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
                if(i==first && libs!="") {
                    sub(/env_value[[:space:]]*=[[:space:]]*"[^"]*"/,"env_value=\"" libs "\"",line); print line
                }
            } else if (mode=="uninstall" && svc=="jciCARPLAY" && hadlib!="yes" && line ~ /env_name[[:space:]]*=[[:space:]]*"LD_LIBRARY_PATH"/ && line ~ /env_value[[:space:]]*=[[:space:]]*"\/jci\/lib:\/usr\/lib"/) {
                # drop the LD_LIBRARY_PATH we added on install -> clean uninstall
            } else print line
            if(i==1 && (mode=="install" || mode=="update")) {
                if(!first) print "            <environ_var env_name=\"LD_PRELOAD\" env_value=\"" hook "\"/>"
                if(!lp && svc=="jciCARPLAY") print "            <environ_var env_name=\"LD_LIBRARY_PATH\" env_value=\"/jci/lib:/usr/lib\"/>"
            }
        }
    }
    /<service[[:space:]]/ && $0 ~ ("name[[:space:]]*=[[:space:]]*\"" svc "\"") {active=1; lines=0; targets++}
    active {
        block[++lines]=$0
        if($0 ~ /<\/service[[:space:]]*>/) {emit(); active=0}
        next
    }
    {print}
    END {if(active || targets>1 || (targets!=1 && svc=="jciCARPLAY") || bad) exit 1}
    ' "$1"
}

# Hook the .so into jciCARPLAY (sm.conf / sm_WCP.conf) and NaviSupported=TRUE.
# Also installs/updates the .so itself and, with MODE=uninstall, un-hooks and
# restores the originals. Uses $MODE (install|update|uninstall).
cphud_apply() {
    LIB_INSTALLED=0
    for CONF in /jci/sm/sm.conf /jci/sm/sm_WCP.conf; do
        [ -f "$CONF" ] || continue
        [ ! -L "$CONF" ] || fail "Config is a symbolic link: $CONF"
        BAK="/data_persist/$(basename "$CONF").bak_precphud"
        if [ "$MODE" = install ] || [ "$MODE" = update ]; then backup_once "$CONF" "$BAK"; fi
        RESET=$(original_reset "$BAK")
        HADLIB=$(original_ldlib "$BAK")
        STAGE=$(mktemp "${CONF}.cphud.XXXXXX") || fail "Cannot stage $CONF"
        TMP="$STAGE"
        cp -p "$CONF" "$TMP" || fail "Cannot preserve permissions: $CONF"
        HADLIB="$HADLIB" patch_sm "$CONF" "$RESET" > "$TMP" || fail "Cannot parse jciCARPLAY in $CONF"
        if { [ "$MODE" = install ] || [ "$MODE" = update ]; } && [ "$LIB_INSTALLED" != 1 ]; then
            mkdir -p "$CPHUD_DIR" || fail "Cannot create $CPHUD_DIR"
            install_file "libpatch-blmjcicarplay.so" "$CPHUD_HOOK" ""
            chmod 0644 "$CPHUD_HOOK" 2>/dev/null || :
            LIB_INSTALLED=1
            TMP="$STAGE"   # install_file reuses/clears the global TMP -> restore our staged conf
        fi
        mv -f "$STAGE" "$CONF" || fail "Cannot replace $CONF"
        TMP=""
        log "Updated jciCARPLAY in $CONF"
    done

    if [ -f "$MASTER" ]; then
        MBAK="/data_persist/$(basename "$MASTER").bak_precphud"
        NAV=""
        if [ "$MODE" = install ] || [ "$MODE" = update ]; then
            backup_once "$MASTER" "$MBAK"
            NAV=TRUE
        elif [ -f "$MBAK" ]; then
            NAV=$(awk '
                {s=s $0 "\n"}
                END {if(match(s,/<name>[[:space:]]*NaviSupported[[:space:]]*<\/name>[[:space:]]*<value>[[:space:]]*(TRUE|FALSE)[[:space:]]*<\/value>/)) {
                    v=substr(s,RSTART,RLENGTH); sub(/^.*<value>[[:space:]]*/,"",v); sub(/[[:space:]]*<\/value>.*$/,"",v); print v
                }}' "$MBAK")
        fi
        if [ "$NAV" = TRUE ] || [ "$NAV" = FALSE ]; then
            STAGE=$(mktemp "${MASTER}.cphud.XXXXXX") || fail "Cannot stage $MASTER"
            TMP="$STAGE"
            cp -p "$MASTER" "$TMP" || fail "Cannot preserve permissions: $MASTER"
            awk -v value="$NAV" '
                {s=s $0 "\n"}
                END {
                    n=gsub(/<name>[[:space:]]*NaviSupported[[:space:]]*<\/name>[[:space:]]*<value>[[:space:]]*(TRUE|FALSE)[[:space:]]*<\/value>/,
                        "<name>NaviSupported</name><value>" value "</value>",s)
                    if(n!=1) exit 1
                    printf "%s",s
                }' "$MASTER" > "$TMP" || fail "NaviSupported missing or ambiguous"
            mv -f "$TMP" "$MASTER" || fail "Cannot replace $MASTER"
            TMP=""
            log "NaviSupported=$NAV"
        else
            log "No original NaviSupported value available; left unchanged"
        fi
    fi

}

# ==============================================================================
# btle_shim hook on bds (sm.conf / sm_WCP.conf)
# ==============================================================================
# bds_state <conf> -> "targets=N ours=N legacy=N foreign=N bad=N"
bds_state() {
    awk -v mark="$BTLE_MARK" -v leg="$BTLE_LEGACY" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    BEGIN {t=0;o=0;l=0;f=0;bad=0;act=0}
    {
        if (isbds($0)) { t++; act=1; if ($0 ~ /\/>[[:space:]]*$/ || $0 !~ />/) bad++ }
        if (act && $0 ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
            if (index($0, mark)) o++
            else if (index($0, leg)) l++
            else f++
        }
        if (act && $0 ~ /<\/service[[:space:]]*>/) act=0
    }
    END { if (act) bad++; printf "targets=%d ours=%d legacy=%d foreign=%d bad=%d\n", t, o, l, f, bad }
    ' "$1"
}
st_get() {
    printf '%s\n' "$1" | tr ' ' '\n' | awk -F= -v k="$2" '$1==k {print $2}'
}

# bds_edit <conf> add|del -> new content on stdout.
bds_edit() {
    awk -v mode="$2" -v hook="$BLIB" -v mark="$BTLE_MARK" -v leg="$BTLE_LEGACY" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    BEGIN {act=0}
    {
        if (act && $0 ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/ &&
            (index($0, mark) || index($0, leg))) next
        print
        if (isbds($0)) {
            act=1
            if (mode=="add") print "            <environ_var env_name=\"LD_PRELOAD\" env_value=\"" hook "\"/> " mark
        }
        if (act && $0 ~ /<\/service[[:space:]]*>/) act=0
    }
    ' "$1"
}

btle_apply_edit() {
    _c=$1; _m=$2
    _s=$(mktemp "${_c}.btle.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    bds_edit "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _ns=$(bds_state "$_s")
    case "$_m" in
        add) [ "$(st_get "$_ns" ours)" = 1 ] && [ "$(st_get "$_ns" foreign)" = 0 ] && [ "$(st_get "$_ns" legacy)" = 0 ] \
               || fail "Edit verification failed for $_c ($_ns)" ;;
        del) [ "$(st_get "$_ns" ours)" = 0 ] && [ "$(st_get "$_ns" legacy)" = 0 ] \
               || fail "Edit verification failed for $_c ($_ns)" ;;
    esac
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}

btle_backup_conf() {
    _n=$(basename "$1")
    if [ -e "$BBAK/$_n.orig" ] || [ -L "$BBAK/$_n.orig" ]; then
        [ -f "$BBAK/$_n.orig" ] && [ -s "$BBAK/$_n.orig" ] && [ ! -L "$BBAK/$_n.orig" ] || fail "Invalid backup: $BBAK/$_n.orig"
        return 0
    fi
    cp -p "$1" "$BBAK/$_n.orig" || fail "Backup failed: $1"
    cmp -s "$1" "$BBAK/$_n.orig" || fail "Backup verification failed: $1"
    md5f "$1" > "$BBAK/$_n.orig.md5"
    log "Backup: $BBAK/$_n.orig"
}


# ==============================================================================
# usercfg process entry (sm.conf / sm_WCP.conf): two marked lines inserted right before the
# bds <service>, i.e. at the same level as an entry that is known to exist and parse.
# ==============================================================================
uc_count() { # <conf> -> number of marker lines
    grep -cF -- "$UC_MARK" "$1" 2>/dev/null || :
}
uc_edit() { # <conf> add|del -> new content on stdout
    awk -v mode="$2" -v mark="$UC_MARK" -v bin="$UCBIN" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    index($0, mark) { next }
    {
        if (mode=="add" && !done && isbds($0)) {
            print "    <service type=\"process\" name=\"usercfg\" path=\"" bin "\" autorun=\"yes\" retry_count=\"5\" reset_board=\"no\"> " mark
            print "    </service> " mark
            done=1
        }
        print
    }
    ' "$1"
}
uc_apply_edit() { # <conf> add|del  (atomic; verified; conf untouched on doubt)
    _c=$1; _m=$2
    _s=$(mktemp "${_c}.uc.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    uc_edit "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _o=$(grep -c '<service[[:space:]]' "$_c"); _oc=$(grep -c '</service[[:space:]]*>' "$_c")
    _n=$(grep -c '<service[[:space:]]' "$_s"); _nc=$(grep -c '</service[[:space:]]*>' "$_s")
    case "$_m" in
        add) [ "$(uc_count "$_s")" = 2 ] && [ "$_n" = $((_o + 1)) ] && [ "$_nc" = $((_oc + 1)) ] \
               || fail "usercfg edit verification failed for $_c" ;;
        del) [ "$(uc_count "$_s")" = 0 ] && [ "$_n" = $((_o - 1)) ] && [ "$_nc" = $((_oc - 1)) ] \
               || fail "usercfg edit verification failed for $_c" ;;
    esac
    grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$_s" || fail "bds entry lost while editing $_c"
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}
uc_backup_conf() {
    _n=$(basename "$1")
    if [ -e "$UCBAK/$_n.orig" ] || [ -L "$UCBAK/$_n.orig" ]; then
        [ -f "$UCBAK/$_n.orig" ] && [ -s "$UCBAK/$_n.orig" ] && [ ! -L "$UCBAK/$_n.orig" ] || fail "Invalid backup: $UCBAK/$_n.orig"
        return 0
    fi
    cp -p "$1" "$UCBAK/$_n.orig" || fail "Backup failed: $1"
    cmp -s "$1" "$UCBAK/$_n.orig" || fail "Backup verification failed: $1"
    log "Backup: $UCBAK/$_n.orig"
}
# Config: keep the new file; else migrate the legacy one (copy, legacy untouched); else defaults. Atomic.
uc_config_install() {
    [ -s "$UCDIR/config" ] && return 0
    _t=$(mktemp "$UCDIR/.config.XXXXXX") || fail "Cannot stage $UCDIR/config"
    TMP="$_t"
    if [ -s "$MOD_DIR/config" ] && [ ! -L "$MOD_DIR/config" ]; then
        cp -f "$MOD_DIR/config" "$_t" || fail "Cannot migrate config"
        log "Migrated $MOD_DIR/config -> $UCDIR/config"
    else
        printf 'enabled=1\nsource=waze\nlanes=1\nautostreet=0\n' > "$_t" || fail "Cannot write default config"
    fi
    sync
    mv -f "$_t" "$UCDIR/config" || fail "Cannot place $UCDIR/config"
    TMP=""
}

# ==============================================================================
# navigation_hud_svc process entry (sm.conf / sm_WCP.conf): two marked lines inserted right before the
# bds <service>, i.e. at the same level as an entry that is known to exist and parse.
# ==============================================================================
nh_count() { # <conf> -> number of marker lines
    grep -cF -- "$NH_MARK" "$1" 2>/dev/null || :
}
nh_edit() { # <conf> add|del -> new content on stdout
    awk -v mode="$2" -v mark="$NH_MARK" -v bin="$NHBIN" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    index($0, mark) { next }
    {
        if (mode=="add" && !done && isbds($0)) {
            print "    <service type=\"process\" name=\"navigation_hud_svc\" path=\"" bin "\" autorun=\"yes\" retry_count=\"5\" reset_board=\"no\"> " mark
            print "    </service> " mark
            done=1
        }
        print
    }
    ' "$1"
}
nh_apply_edit() { # <conf> add|del  (atomic; verified; conf untouched on doubt)
    _c=$1; _m=$2
    _s=$(mktemp "${_c}.uc.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    nh_edit "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _o=$(grep -c '<service[[:space:]]' "$_c"); _oc=$(grep -c '</service[[:space:]]*>' "$_c")
    _n=$(grep -c '<service[[:space:]]' "$_s"); _nc=$(grep -c '</service[[:space:]]*>' "$_s")
    case "$_m" in
        add) [ "$(nh_count "$_s")" = 2 ] && [ "$_n" = $((_o + 1)) ] && [ "$_nc" = $((_oc + 1)) ] \
               || fail "navigation_hud_svc edit verification failed for $_c" ;;
        del) [ "$(nh_count "$_s")" = 0 ] && [ "$_n" = $((_o - 1)) ] && [ "$_nc" = $((_oc - 1)) ] \
               || fail "navigation_hud_svc edit verification failed for $_c" ;;
    esac
    grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$_s" || fail "bds entry lost while editing $_c"
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}
nh_backup_conf() {
    _n=$(basename "$1")
    if [ -e "$NHBAK/$_n.orig" ] || [ -L "$NHBAK/$_n.orig" ]; then
        [ -f "$NHBAK/$_n.orig" ] && [ -s "$NHBAK/$_n.orig" ] && [ ! -L "$NHBAK/$_n.orig" ] || fail "Invalid backup: $NHBAK/$_n.orig"
        return 0
    fi
    cp -p "$1" "$NHBAK/$_n.orig" || fail "Backup failed: $1"
    cmp -s "$1" "$NHBAK/$_n.orig" || fail "Backup verification failed: $1"
    log "Backup: $NHBAK/$_n.orig"
}

# ==============================================================================
# drive_assist_svc process entry (sm.conf / sm_WCP.conf): two marked lines inserted right before the
# bds <service>, i.e. at the same level as an entry that is known to exist and parse.
# ==============================================================================
da_count() { # <conf> -> number of marker lines
    grep -cF -- "$DA_MARK" "$1" 2>/dev/null || :
}
da_edit() { # <conf> add|del -> new content on stdout
    awk -v mode="$2" -v mark="$DA_MARK" -v bin="$DABIN" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    index($0, mark) { next }
    {
        if (mode=="add" && !done && isbds($0)) {
            print "    <service type=\"process\" name=\"drive_assist_svc\" path=\"" bin "\" autorun=\"yes\" retry_count=\"5\" reset_board=\"no\"> " mark
            print "    </service> " mark
            done=1
        }
        print
    }
    ' "$1"
}
da_apply_edit() { # <conf> add|del  (atomic; verified; conf untouched on doubt)
    _c=$1; _m=$2
    _s=$(mktemp "${_c}.uc.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    da_edit "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _o=$(grep -c '<service[[:space:]]' "$_c"); _oc=$(grep -c '</service[[:space:]]*>' "$_c")
    _n=$(grep -c '<service[[:space:]]' "$_s"); _nc=$(grep -c '</service[[:space:]]*>' "$_s")
    case "$_m" in
        add) [ "$(da_count "$_s")" = 2 ] && [ "$_n" = $((_o + 1)) ] && [ "$_nc" = $((_oc + 1)) ] \
               || fail "drive_assist_svc edit verification failed for $_c" ;;
        del) [ "$(da_count "$_s")" = 0 ] && [ "$_n" = $((_o - 1)) ] && [ "$_nc" = $((_oc - 1)) ] \
               || fail "drive_assist_svc edit verification failed for $_c" ;;
    esac
    grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$_s" || fail "bds entry lost while editing $_c"
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}
da_backup_conf() {
    _n=$(basename "$1")
    if [ -e "$DABAK/$_n.orig" ] || [ -L "$DABAK/$_n.orig" ]; then
        [ -f "$DABAK/$_n.orig" ] && [ -s "$DABAK/$_n.orig" ] && [ ! -L "$DABAK/$_n.orig" ] || fail "Invalid backup: $DABAK/$_n.orig"
        return 0
    fi
    cp -p "$1" "$DABAK/$_n.orig" || fail "Backup failed: $1"
    cmp -s "$1" "$DABAK/$_n.orig" || fail "Backup verification failed: $1"
    log "Backup: $DABAK/$_n.orig"
}

# ==============================================================================
# btle_svc process entry (sm.conf / sm_WCP.conf): two marked lines inserted right before the
# bds <service>, i.e. at the same level as an entry that is known to exist and parse.
# ==============================================================================
bs_count() { # <conf> -> number of marker lines
    grep -cF -- "$BS_MARK" "$1" 2>/dev/null || :
}
bs_edit() { # <conf> add|del -> new content on stdout
    awk -v mode="$2" -v mark="$BS_MARK" -v bin="$BSBIN" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    index($0, mark) { next }
    {
        if (mode=="add" && !done && isbds($0)) {
            print "    <service type=\"process\" name=\"btle_svc\" path=\"" bin "\" autorun=\"yes\" retry_count=\"5\" reset_board=\"no\"> " mark
            print "    </service> " mark
            done=1
        }
        print
    }
    ' "$1"
}
bs_apply_edit() { # <conf> add|del  (atomic; verified; conf untouched on doubt)
    _c=$1; _m=$2
    _s=$(mktemp "${_c}.uc.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    bs_edit "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _o=$(grep -c '<service[[:space:]]' "$_c"); _oc=$(grep -c '</service[[:space:]]*>' "$_c")
    _n=$(grep -c '<service[[:space:]]' "$_s"); _nc=$(grep -c '</service[[:space:]]*>' "$_s")
    case "$_m" in
        add) [ "$(bs_count "$_s")" = 2 ] && [ "$_n" = $((_o + 1)) ] && [ "$_nc" = $((_oc + 1)) ] \
               || fail "btle_svc edit verification failed for $_c" ;;
        del) [ "$(bs_count "$_s")" = 0 ] && [ "$_n" = $((_o - 1)) ] && [ "$_nc" = $((_oc - 1)) ] \
               || fail "btle_svc edit verification failed for $_c" ;;
    esac
    grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$_s" || fail "bds entry lost while editing $_c"
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}
bs_backup_conf() {
    _n=$(basename "$1")
    if [ -e "$BSBAK/$_n.orig" ] || [ -L "$BSBAK/$_n.orig" ]; then
        [ -f "$BSBAK/$_n.orig" ] && [ -s "$BSBAK/$_n.orig" ] && [ ! -L "$BSBAK/$_n.orig" ] || fail "Invalid backup: $BSBAK/$_n.orig"
        return 0
    fi
    cp -p "$1" "$BSBAK/$_n.orig" || fail "Backup failed: $1"
    cmp -s "$1" "$BSBAK/$_n.orig" || fail "Backup verification failed: $1"
    log "Backup: $BSBAK/$_n.orig"
}

# ==============================================================================
# health_svc process entry (sm.conf / sm_WCP.conf): two marked lines inserted right before the
# bds <service>, i.e. at the same level as an entry that is known to exist and parse.
# ==============================================================================
hs_count() { # <conf> -> number of marker lines
    grep -cF -- "$HS_MARK" "$1" 2>/dev/null || :
}
hs_edit() { # <conf> add|del -> new content on stdout
    awk -v mode="$2" -v mark="$HS_MARK" -v bin="$HSBIN" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    index($0, mark) { next }
    {
        if (mode=="add" && !done && isbds($0)) {
            print "    <service type=\"process\" name=\"health_svc\" path=\"" bin "\" autorun=\"yes\" retry_count=\"5\" reset_board=\"no\"> " mark
            print "    </service> " mark
            done=1
        }
        print
    }
    ' "$1"
}
hs_apply_edit() { # <conf> add|del  (atomic; verified; conf untouched on doubt)
    _c=$1; _m=$2
    _s=$(mktemp "${_c}.uc.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    hs_edit "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _o=$(grep -c '<service[[:space:]]' "$_c"); _oc=$(grep -c '</service[[:space:]]*>' "$_c")
    _n=$(grep -c '<service[[:space:]]' "$_s"); _nc=$(grep -c '</service[[:space:]]*>' "$_s")
    case "$_m" in
        add) [ "$(hs_count "$_s")" = 2 ] && [ "$_n" = $((_o + 1)) ] && [ "$_nc" = $((_oc + 1)) ] \
               || fail "health_svc edit verification failed for $_c" ;;
        del) [ "$(hs_count "$_s")" = 0 ] && [ "$_n" = $((_o - 1)) ] && [ "$_nc" = $((_oc - 1)) ] \
               || fail "health_svc edit verification failed for $_c" ;;
    esac
    grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$_s" || fail "bds entry lost while editing $_c"
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}
hs_backup_conf() {
    _n=$(basename "$1")
    if [ -e "$HSBAK/$_n.orig" ] || [ -L "$HSBAK/$_n.orig" ]; then
        [ -f "$HSBAK/$_n.orig" ] && [ -s "$HSBAK/$_n.orig" ] && [ ! -L "$HSBAK/$_n.orig" ] || fail "Invalid backup: $HSBAK/$_n.orig"
        return 0
    fi
    cp -p "$1" "$HSBAK/$_n.orig" || fail "Backup failed: $1"
    cmp -s "$1" "$HSBAK/$_n.orig" || fail "Backup verification failed: $1"
    log "Backup: $HSBAK/$_n.orig"
}

# ==============================================================================
# Legacy cleanup, Settings row, install / uninstall
# ==============================================================================
# Remove the pre-merge architecture (separate splimd daemon, splimctl listener,
# splimd_start.sh supervisor, autorun line, /data_persist/splim). Idempotent and
# silent when nothing is there. Patterns are exact paths so run.sh is never hit.
legacy_cleanup() {
    # Lane Test was removed from the product: drop any leftover binary from earlier installs.
    rm -f /tmp/lanetest "$MOD_DIR/lanetest" "$MOD_DIR/.lanetest.sig" 2>/dev/null || :
    pkill -f "$MOD_DIR/splimd_start.sh" 2>/dev/null || :
    pkill -f "$MOD_DIR/splimctl" 2>/dev/null || :
    pkill -f "$MOD_DIR/splimd " 2>/dev/null || :
    pkill -x splimctl 2>/dev/null || :
    pkill -x splimd 2>/dev/null || :
    autorun_remove
    rm -f "$MOD_DIR/splimd" "$MOD_DIR/splimctl" "$MOD_DIR/splimd_start.sh" \
        "$MOD_DIR/.splimd.sig" "$MOD_DIR/.splimctl.sig" "$MOD_DIR/.splimd_start.sh.sig" 2>/dev/null || :
    rm -f "$OUTFILE" "$OUTFILE.tmp" 2>/dev/null || :
    rm -rf "$MOD_DIR/.splimd.lock" 2>/dev/null || :
    rmdir /tmp/splimd.lock 2>/dev/null || :
    return 0
}
# Used only for cleanup of legacy installs (old autorun line launching splimd_start.sh).
autorun_remove() {
    [ -f "$AUTORUN" ] || return 0
    if grep -q "splimd_start.sh" "$AUTORUN"; then
        TMP=$(mktemp "$AUTORUN.splimd.XXXXXX") || fail "Cannot create temp autorun"
        grep -v "splimd_start.sh" "$AUTORUN" > "$TMP" || :
        chmod +x "$TMP" 2>/dev/null || :
        mv -f "$TMP" "$AUTORUN" || fail "Cannot replace autorun"
        TMP=""
    fi
    if [ "$(grep -v '^#' "$AUTORUN" | grep -cv '^[[:space:]]*$')" = 0 ]; then
        rm -f "$AUTORUN"
    fi
}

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
        install_file "$f" "$GUIDIR/$f" "" || { log "install $f failed -> skip System Health menu"; return 0; }
    done
    mkdir -p "$GUIDIR/img" 2>/dev/null || :
    for f in "$APP"/sign_*.png; do  # bien toc do (fail-soft: thieu anh chi mat nen bien)
        [ -f "$f" ] || continue
        install_file "$(basename "$f")" "$GUIDIR/img/$(basename "$f")" "" || log "install $(basename "$f") failed (ignored)"
    done
    OUT=$(sh "$APPSMENU" install "$SYSAPP" 2>&1)
    log "apps-menu: $OUT"
    sh "$APPSMENU" current "$SYSAPP" >/dev/null 2>&1 || rm -rf "$GUIDIR"
}
apps_menu_uninstall() {
    AM="$APPSMENU"; [ -f "$AM" ] || AM="$APP/apps-menu.sh"
    if [ -f "$AM" ] && [ -f "$SYSAPP" ]; then
        sh "$AM" uninstall "$SYSAPP" >/dev/null 2>&1 || log "WARN: apps-menu uninstall reported an error"
    fi
    rm -rf "$GUIDIR" 2>/dev/null || :
    log "apps-menu: removed System Health menu entry (if previously added)"
}
settings_row_uninstall() {
    SR="$SETROW"; [ -f "$SR" ] || SR="$APP/settings-row.sh"
    [ -f "$SR" ] && [ -f "$VEHJS" ] || return 0
    sh "$SR" uninstall "$VEHJS" >/dev/null 2>&1 || :
    log "settings-row: restored vehsettingsApp.js (if previously patched)"
}


run_install() {
    ui_stage 0 "Checking files"
    # Preflight: everything is verified BEFORE the first change (fail-closed).
    for f in $REQUIRED; do
        [ -f "$APP/$f" ] && [ -s "$APP/$f" ] && [ -r "$APP/$f" ] || fail "Missing/corrupt USB file: app/$f"
        if [ -f "$SUMS" ]; then
            _sum=$(lookup_sum "$f" 2>/dev/null || :)
            if [ -n "$_sum" ] && [ "$_sum" != "${_sum#* }" ]; then
                _emd5=${_sum%% *}; _esz=${_sum#* }
                [ "$(wc -c < "$APP/$f" | tr -d ' ')" = "$_esz" ] || fail "Size mismatch: app/$f"
                if [ "$HAVE_MD5" = 1 ]; then
                    [ "$($NICE md5sum "$APP/$f" 2>/dev/null | awk '{print $1}')" = "$_emd5" ] || fail "MD5 mismatch: app/$f"
                fi
            fi
        fi
    done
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

    ui_fix "Checking files"
    ui_stage 1 "Installing HUD library"
    legacy_cleanup
    ui_fix
    cphud_apply            # install/update the .so + hook jciCARPLAY + NaviSupported
    ui_fix
    ui_stage 2 "Installing services"

    # usercfg: stop a running copy, install atomically, config, then the sm entries (last).
    mkdir -p "$UCDIR" "$UCBAK" || fail "Cannot create $UCDIR"
    pkill -x usercfg 2>/dev/null || :
    install_file "usercfg" "$UCBIN" "$UCDIR/.usercfg.sig"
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
    install_file "navigation_hud_svc" "$NHBIN" "$NHDIR/.navigation_hud_svc.sig"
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
    install_file "drive_assist_svc" "$DABIN" "$DADIR/.drive_assist_svc.sig"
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
    install_file "btle_svc" "$BSBIN" "$BSDIR/.btle_svc.sig"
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
    install_file "health_svc" "$HSBIN" "$HSDIR/.health_svc.sig"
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
    install_file "libbtle_shim.so" "$BLIB" ""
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
    mkdir -p "$MOD_DIR" || fail "Cannot create $MOD_DIR"
    for f in $REQUIRED $OPTIONAL; do
        [ "$f" = "libpatch-blmjcicarplay.so" ] && continue
        [ "$f" = "libbtle_shim.so" ] && continue
        [ "$f" = "usercfg" ] && continue
        [ "$f" = "navigation_hud_svc" ] && continue
        [ "$f" = "drive_assist_svc" ] && continue
        [ "$f" = "btle_svc" ] && continue
        [ "$f" = "health_svc" ] && continue
        case "$f" in syshealth.*|sign_*.png) continue ;; esac
        [ -f "$APP/$f" ] || continue
        install_file "$f" "$MOD_DIR/$f" "$MOD_DIR/.$f.sig"
    done
    chmod +x "$MOD_DIR/settings-row.sh" 2>/dev/null || :
    rm -f "$MOD_DIR/vn_lanes.idx" "$MOD_DIR/.vn_lanes.idx.sig" 2>/dev/null || :  # legacy single lanes idx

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
    log "$MODE finished"
    ui_stage 5 "Saving diagnostics"
    dump_runtime_diag
    ui_fix
}

run_uninstall() {
    ui_stage 0 "Removing services"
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
    rm -f /tmp/btle_svc.log /tmp/btle_svc.log.1 2>/dev/null || :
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
    rm -f /tmp/drive_assist_svc.log /tmp/drive_assist_svc.log.1 2>/dev/null || :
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
    rm -f /tmp/navigation_hud_svc.log /tmp/navigation_hud_svc.log.1 2>/dev/null || :
    rm -f /tmp/usercfg.log /tmp/usercfg.log.1 2>/dev/null || :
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
    rm -f /tmp/health_svc.log /tmp/health_svc.log.1 2>/dev/null || :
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
    ui_fix
    log "uninstall finished"
}

case "$MODE" in
    install|update) run_install ;;
    uninstall)      run_uninstall ;;
esac

case "$MODE" in
    install)   DONE_LBL="Install" ;;
    update)    DONE_LBL="Update" ;;
    uninstall) DONE_LBL="Uninstall" ;;
    *)         DONE_LBL="$MODE" ;;
esac
sync
log "$MODE complete; backups retained in /data_persist"
case "$MODE" in uninstall) UI_INSTALLED=0 ;; *) UI_INSTALLED=1 ;; esac
run_end ok
UI_STATE=done; UI_STEPI=9
UI_MSG=$(ui_clean "${DONE_NOTE} You can remove the USB drive.")
progress 100 "$DONE_LBL complete"
if [ "$UI_MODE" = 1 ]; then
    # Page shows "Rebooting in N s" + Reboot now; the reboot itself is still required.
    _rn=10
    while [ "$_rn" -gt 0 ]; do
        UI_COUNT=$_rn; ui_write
        if ui_req_take && [ "$REQ" = reboot ]; then break; fi
        kill -0 "$UI_HELPER" 2>/dev/null || break
        sleep 1
        _rn=$((_rn - 1))
    done
    UI_COUNT=0; ui_write
else
    message "$DONE_LBL complete!$DONE_NOTE\nYou can remove the USB drive.\nRebooting in 5 seconds..."
    sleep 5
    killall -q jci-dialog 2>/dev/null || :
fi
cleanup
ROOT_CHANGED=0
LOCKED=0
sync
reboot || fail "Reboot failed"
exit 0
