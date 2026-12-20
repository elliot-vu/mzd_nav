#!/bin/sh
# Mazda HUD USB installer: CarPlay HUD + Speed Limit as ONE product.
#
# The speed-limit engine (GPS via LDS D-Bus, map matching on vn_speed_waze.idx) lives INSIDE
# libpatch-blmjcicarplay.so. User settings belong to the separate early-started program `usercfg`
# (/data_persist/usercfg, HTTP 127.0.0.1:47650, launched by an sm.conf process entry); the .so
# no longer has a settings client (Vietmap BLE lives in btle_svc).
# Framework code lives in lib/*.sh (sourced below; verified against lib/checksums.txt BEFORE anything is changed);
# the Mazda HUD package ("nav") has its own lib/, app/ payload and optimizer/ under packages/nav/.
# Menu per package: Install/Update | Uninstall | Save Logs; the home page also has one Save Logs for ALL packages (run_logs_all). The CMU Service Optimizer is part of nav's Install/Update/Uninstall.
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

# Startup timing marks (centiseconds of uptime, builtin read of /proc/uptime: no spawn). Logged ONCE after the run log is
# opened (output before `exec >> $RUNLOG` is not persisted); a "Reboot later" resume has no meaningful marks.
ucs() { # ST_CS := uptime in 1/100 s
    ST_CS=0
    read -r _s1 _s2 < /proc/uptime 2>/dev/null || return 0
    _sf=${_s1#*.}00; _sf=${_sf%${_sf#??}}
    case "$_sf" in 0?) _sf=${_sf#0} ;; esac
    case "${_s1%%.*}$_sf" in ''|*[!0-9]*) return 0 ;; esac
    ST_CS=$(( ${_s1%%.*} * 100 + _sf ))
}
ucs; ST_T0=$ST_CS; ST_LIB=""; ST_LAUNCH=""; ST_SCAN=""; ST_PAGE=""; ST_SHOWN=""; ST_RESUME=0

SELF=$(readlink -f "$0" 2>/dev/null) || exit 1
MYDIR=${SELF%/*}; [ -n "$MYDIR" ] || MYDIR=/
LIBDIR="$MYDIR/lib"
UIPAY="$MYDIR/ui"   # payload of the full-screen page (installer_ui + ui files + checksums.txt); framework, not part of a package

# --- Framework modules (lib/ sits next to run.sh on the USB). Fail-closed: every module must exist and match
# lib/checksums.txt (md5 + size) BEFORE anything is sourced or changed. A package's own modules (packages/<id>/lib,
# optimizer/) are verified the same way when the package is OPENED (package.sh: pkg_<id>_load).
# ONE md5sum + ONE ls + ONE awk for ALL modules (each spawn costs ~0.3 s on the car). Without md5sum the size check still applies. ---
LIB_MODULES="common ui packages svc preflight smconf"
lib_bad() { echo "[hud-installer] installer module problem: $1; nothing changed" >&2; exit 1; }
lib_verify() { # lib_verify <dir> <label> <module file...>: exist + non-empty + readable, md5 + size match <dir>/checksums.txt
    _ld=$1; _ll=$2; shift 2
    [ -f "$_ld/checksums.txt" ] && [ -s "$_ld/checksums.txt" ] || lib_bad "$_ll/checksums.txt missing"
    for _lf in "$@"; do
        [ -f "$_ld/$_lf" ] && [ -s "$_ld/$_lf" ] && [ -r "$_ld/$_lf" ] || lib_bad "$_ll/$_lf missing"
    done
    _lw=$#; command -v md5sum >/dev/null 2>&1 || _lw=0
    _lo=$(cd "$_ld" && { [ "$_lw" = 0 ] || md5sum "$@" 2>/dev/null; ls -ln "$@" 2>/dev/null; } | awk -v want="$#" -v wm="$_lw" '
        NR==FNR { if (NF >= 3) { m[$3]=$1; z[$3]=$2 } next }
        NF==2 && length($1)==32 { c++; if (!($2 in m)) { if (e == "") e = $2 " has no checksum entry" } else if (m[$2] != $1 && md == "") md = $2 " md5 mismatch"; next }
        NF>=9 { s++; n=$NF; if (!(n in z)) { if (e == "") e = n " has no checksum entry" } else if (z[n] != $5 && sz == "") sz = n " size mismatch" }
        END { if (e != "") print e; if (sz != "") print sz; if (md != "") print md; if (c != wm || s != want) print "incomplete verification (" c+0 "/" s+0 " of " want ")" }' "$_ld/checksums.txt" - 2>/dev/null)
    [ -z "$_lo" ] || lib_bad "$_ll/${_lo%%
*}"
}
lib_verify "$LIBDIR" lib $(for _m in $LIB_MODULES; do printf '%s.sh ' "$_m"; done)
ucs; ST_LIB=$ST_CS
for _m in $LIB_MODULES; do
    . "$LIBDIR/$_m.sh"
done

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
    MP=${MP%/*}; [ -n "$MP" ] || MP=/
done
[ "$MP" = / ] || mount -o remount,rw "$MP" 2>/dev/null || :
mkdir -p "$MYDIR/logs" 2>/dev/null || :

# Defaults until a package is opened (pkg_open sets the real installed state / labels / version).
UI_INSTALLED=0; UI_VERSION=""
ACT_LBL="Install"; ACT_MODE="install"
PROMPT_TXT="What would you like to do?"

# ==============================================================================
# Home (package list scanned from packages/, lib/packages.sh) -> package menu (its declared actions; full-screen page, else jci-dialog / terminal)
# ==============================================================================
# The full-screen page starts FIRST (state "loading", no packages yet) so the user sees something at once; pkg_scan then
# runs while Opera boots. Any UI failure -> classic jci-dialog/terminal flow exactly as before.
ui_launch || :
pkg_scan
ucs; ST_SCAN=$ST_CS
[ "$UI_LAUNCHED" != 1 ] || ui_finish || :
if [ "$PKG_VALID" -lt 1 ]; then
    # nothing may be changed; with the page up show the error screen and wait for Exit (fail), else the old stderr message
    [ "$UI_MODE" != 1 ] || fail "No packages found (packages/ is empty or every package is invalid)"
    lib_bad "No packages found (packages/ is empty or every package is invalid)"
fi
if [ "$UI_MODE" = 1 ]; then
    log "UI: full-screen installer active"
    UI_FEATS=$(pkg_ids_joined); pkg_snapshot
    ui_home
fi
[ -n "$MODE" ] || pkg_classic

# A failing redirect on `exec` kills a non-interactive shell silently (UI would vanish): probe first, fall back to /tmp.
# Run log: package "nav" keeps logs/<mode>.log; any other package logs/<id>-<mode>.log.
# Save Logs of ALL packages (LOGS_ALL=1, from the home page or the classic menu): logs/logs-all.log.
if [ "$LOGS_ALL" = 1 ]; then RUNLOG="$MYDIR/logs/logs-all.log"
elif [ "$PKG_ID" = nav ]; then RUNLOG="$MYDIR/logs/${MODE}.log"; else RUNLOG="$MYDIR/logs/${PKG_ID}-${MODE}.log"; fi
( : >> "$RUNLOG" ) 2>/dev/null || RUNLOG="/tmp/hud-installer-${PKG_ID:-all}-${MODE}.log"
exec 5>&1 6>&2
exec >> "$RUNLOG" 2>&1
upt; START_UP=$UPT; UI_STARTED=$(date '+%H:%M:%S' 2>/dev/null)
ts7; log "=== $MODE START $TS7 up=${UPT}s ==="
if [ "$LOGS_ALL" = 1 ]; then log "Save Logs for all packages: $LA_IDS"; else pkg_get "$PKG_ID" title; log "${PG:-$MOD_NAME}: $MODE (package $PKG_ID)"; fi
if [ "$ST_RESUME" != 1 ] && [ -n "$ST_SCAN" ]; then   # where the time to the first screen went (ms since run.sh start)
    _sp=$ST_T0; _st="startup timing: start=up ${ST_T0}cs"
    for _sk in "libs:$ST_LIB" "ui_launched:$ST_LAUNCH" "scan:$ST_SCAN" "page_ready:$ST_PAGE" "shown:$ST_SHOWN"; do
        [ -n "${_sk#*:}" ] || continue
        _st="$_st ${_sk%%:*}=+$(( (${_sk#*:} - _sp) * 10 ))ms"; _sp=${_sk#*:}
    done
    log "$_st total=$(( (_sp - ST_T0) * 10 ))ms"
fi

# Save Logs (never reaches the common pre-flight)
[ "$LOGS_ALL" != 1 ] || { run_logs_all; exit 0; }
[ "$MODE" != logs ] || { pkg_run logs; exit 0; }

# ==============================================================================
# Common pre-flight & rw remount for install / uninstall
# ==============================================================================
pkg_preflight

# Installed-version record (framework-owned): dropped BEFORE the action so a failure or power loss midway never leaves a false
# "up to date"; written after a successful install/update (before the Done status); absent after uninstall.
pkg_rec_clear "$PKG_ID"
case "$MODE" in
    install|update) pkg_run install; pkg_rec_write "$PKG_ID" ;;
    uninstall)      pkg_run uninstall; pkg_rec_clear "$PKG_ID" 1 ;;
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
if ! pkg_needs_reboot "$MODE"; then
    # Package declared no reboot for this action: Done page with an Exit button only.
    if [ "$UI_MODE" = 1 ]; then
        UI_COUNT=0; ui_write
        _rn0=$(date +%s)
        while :; do
            if ui_req_take && [ "$REQ" = exit ]; then break; fi
            kill -0 "$UI_HELPER" 2>/dev/null || break
            [ $(( $(date +%s) - _rn0 )) -lt 120 ] || break   # ui_wait returns early: the ~120 s limit is time based
            ui_wait
        done
    else
        message "$DONE_LBL complete!$DONE_NOTE\nYou can remove the USB drive."
        sleep 3
        killall -q jci-dialog 2>/dev/null || :
    fi
    cleanup
    ROOT_CHANGED=0
    LOCKED=0
    sync
    exit 0
fi
# The action needs a reboot: remember it (survives re-running run.sh; /tmp is cleared by the reboot itself).
: > "$RB_FLAG" 2>/dev/null || :
LATER=0
if [ "$UI_MODE" = 1 ]; then
    # Done page: "Reboot now" (default) / "Reboot later". No countdown, nothing reboots by itself.
    UI_COUNT=0; UI_MSG=$(ui_clean "${DONE_NOTE} Changes take effect only after a reboot."); ui_write
    while :; do
        if ui_req_take; then
            [ "$REQ" != reboot ] || break
            [ "$REQ" != later ] || { LATER=1; break; }
            [ "$REQ" != exit ] || { LATER=1; break; }
        fi
        kill -0 "$UI_HELPER" 2>/dev/null || { LATER=2; break; }
        ui_wait
    done
else
    message "$DONE_LBL complete!$DONE_NOTE\nYou can remove the USB drive.\nRebooting in 5 seconds..."
    sleep 5
    killall -q jci-dialog 2>/dev/null || :
fi
if [ "$LATER" = 1 ] && [ "$REQ" = later ]; then
    # Reboot later: finish ALL cleanup of this action (sync, remount ro, lock release, log END already written), then
    # start a FRESH run.sh (same pid, same UI) at the home page, so the next action runs with clean state.
    log "Reboot later chosen (reboot pending flag kept)"
    # Answer the page FIRST (home with the fresh installed state), then do the slow cleanup/exec/scan: the page is usable at once.
    FEATURE=""; PK_LINES=""; pkg_snapshot; UI_STATE=home; UI_ACTION=""; UI_MSG=""; UI_ASKH=""; UI_ASKY=""; UI_ASKN=""; ui_write
    KEEP_UI=1; cleanup; ROOT_CHANGED=0; LOCKED=0; sync
    HUD_UI_RESUME=1; HUD_UI_DIR=$UI_DIR; HUD_UI_HELPER=$UI_HELPER; HUD_UI_OPERA=$UI_OPERA; HUD_UI_GUARD=$UI_GUARD
    export HUD_UI_RESUME HUD_UI_DIR HUD_UI_HELPER HUD_UI_OPERA HUD_UI_GUARD
    trap '' 0
    exec sh "$SELF" </dev/null >&5 2>&6
fi
if [ "$LATER" != 0 ]; then
    # Exit from the Done page, or the page died: leave without rebooting (flag stays; next run offers the reboot).
    cleanup; ROOT_CHANGED=0; LOCKED=0; sync
    exit 0
fi
reboot_now
