#!/bin/sh
# Mazda HUD USB installer: CarPlay HUD + Speed Limit as ONE product.
#
# The speed-limit engine (GPS via LDS D-Bus, map matching on vn_speed_waze.idx) lives INSIDE
# libpatch-blmjcicarplay.so. User settings belong to the separate early-started program `usercfg`
# (/data_persist/usercfg, HTTP 127.0.0.1:47650, launched by an sm.conf process entry); the .so
# no longer has a settings client (Vietmap BLE lives in btle_svc).
# Code lives in lib/*.sh (sourced below; verified against lib/checksums.txt BEFORE anything is changed).
# Single menu: Install/Update | Uninstall | Save Logs. The CMU Service Optimizer is part of Install/Update/Uninstall (optimizer/).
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
LIBDIR="$MYDIR/lib"

# --- Modules (lib/ sits next to run.sh on the USB). Fail-closed: every module must exist and match
# lib/checksums.txt (md5 + size) BEFORE anything is sourced or changed. ---
LIB_MODULES="common ui packages savelogs preflight cphud btle_shim services legacy gui data install uninstall"
# optimizer/ (CMU Service Optimizer: recipe + smedit.awk + optimizer.sh) is verified the same way, against optimizer/checksums.txt.
OPTDIR="$MYDIR/optimizer"
OPT_PARTS="recipe smedit.awk optimizer.sh"
lib_bad() { echo "[hud-installer] installer module problem: $1; nothing changed" >&2; exit 1; }
lib_check() { # lib_check <dir> <file name> <label>: exists, md5 + size match <dir>/checksums.txt
    _lf="$1/$2"
    [ -f "$_lf" ] && [ -s "$_lf" ] && [ -r "$_lf" ] || lib_bad "$3/$2 missing"
    _le=$(awk -v f="$2" '$3==f {print $1, $2; exit}' "$1/checksums.txt")
    [ -n "$_le" ] || lib_bad "$3/$2 has no checksum entry"
    _ls=$(ls -ln "$_lf" 2>/dev/null | awk '{print $5; exit}')
    [ "$_ls" = "${_le#* }" ] || lib_bad "$3/$2 size mismatch"
    if command -v md5sum >/dev/null 2>&1; then
        [ "$(md5sum "$_lf" 2>/dev/null | awk '{print $1}')" = "${_le%% *}" ] || lib_bad "$3/$2 md5 mismatch"
    fi
}
[ -s "$LIBDIR/checksums.txt" ] || lib_bad "lib/checksums.txt missing"
for _m in $LIB_MODULES; do lib_check "$LIBDIR" "$_m.sh" lib; done
[ -s "$OPTDIR/checksums.txt" ] || lib_bad "optimizer/checksums.txt missing"
for _m in $OPT_PARTS; do lib_check "$OPTDIR" "$_m" optimizer; done
for _m in $LIB_MODULES; do
    . "$LIBDIR/$_m.sh"
done
. "$OPTDIR/optimizer.sh"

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

ALREADY=0
{ [ -f "$CPHUD_HOOK" ] || [ -d "$MOD_DIR" ] || [ -f "$BLIB" ] || [ -d "$UCDIR" ] || [ -d "$NHDIR" ] || [ -d "$BSDIR" ] || [ -d "$HSDIR" ]; } && ALREADY=1
UI_INSTALLED=$ALREADY
UI_VERSION=$(awk '$3=="bin/libpatch-blmjcicarplay.so" {print "build " substr($1,1,8); exit}' "$APP/checksums.txt" 2>/dev/null)
if [ "$ALREADY" = 1 ]; then
    ACT_LBL="Update"; ACT_MODE="update"
    PROMPT_TXT="Already installed. What would you like to do?"
else
    ACT_LBL="Install"; ACT_MODE="install"
    PROMPT_TXT="What would you like to do?"
fi

# ==============================================================================
# Home (package list scanned from packages/, lib/packages.sh) -> package menu (its declared actions; full-screen page, else jci-dialog / terminal)
# ==============================================================================
pkg_scan
[ "$PKG_VALID" -ge 1 ] || lib_bad "No packages found (packages/ is empty or every package is invalid)"
if ui_start; then
    log "UI: full-screen installer active"
    ui_home
fi
[ -n "$MODE" ] || pkg_classic

# A failing redirect on `exec` kills a non-interactive shell silently (UI would vanish): probe first, fall back to /tmp.
# Run log: package "hud" keeps logs/<mode>.log; any other package logs/<id>-<mode>.log.
if [ "$PKG_ID" = hud ]; then RUNLOG="$MYDIR/logs/${MODE}.log"; else RUNLOG="$MYDIR/logs/${PKG_ID}-${MODE}.log"; fi
( : >> "$RUNLOG" ) 2>/dev/null || RUNLOG="/tmp/hud-installer-${PKG_ID}-${MODE}.log"
exec >> "$RUNLOG" 2>&1
upt; START_UP=$UPT; UI_STARTED=$(date '+%H:%M:%S' 2>/dev/null)
ts7; log "=== $MODE START $TS7 up=${UPT}s ==="
log "$MOD_NAME: $MODE (package $PKG_ID)"

# Save Logs (never reaches the common pre-flight)
[ "$MODE" != logs ] || { pkg_run logs; exit 0; }

# ==============================================================================
# Common pre-flight & rw remount for install / uninstall
# ==============================================================================
pkg_preflight

case "$MODE" in
    install|update) pkg_run install ;;
    uninstall)      pkg_run uninstall ;;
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
    # Package declared no reboot for this action: Done page with an Exit button only (no countdown).
    if [ "$UI_MODE" = 1 ]; then
        UI_COUNT=0; ui_write
        _rn=120
        while [ "$_rn" -gt 0 ]; do
            if ui_req_take && [ "$REQ" = exit ]; then break; fi
            kill -0 "$UI_HELPER" 2>/dev/null || break
            sleep 1
            _rn=$((_rn - 1))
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
