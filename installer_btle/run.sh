#!/bin/sh
# Mazda BLE shim USB installer (Vietmap HUD emulation). STANDALONE: independent of the HUD /
# speed-limit mod. Footprint:
#   /data_persist/btle_shim/   libbtle_shim.so, backup/, btle_off, btle_crash, btle_snoop, persist.log*, install.log
#   the `bds` <service> in /jci/sm/sm.conf and /jci/sm/sm_WCP.conf (one marked LD_PRELOAD line)
# Install/Update: preflight (fail-closed) -> backup originals (once) -> add marked LD_PRELOAD -> reboot.
# Uninstall:      restore original confs (or remove only our line) -> delete /data_persist/btle_shim -> reboot.
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH

SELF=$(readlink -f "$0" 2>/dev/null) || exit 1
MYDIR=$(dirname "$SELF")
APP="$MYDIR/app"

BDIR=/data_persist/btle_shim
BLIB="$BDIR/libbtle_shim.so"
BBAK="$BDIR/backup"
BLOG="$BDIR/install.log"
LEGACY_LIB=/data_persist/cp-hud-mod/libbtle_shim.so
CONFS="/jci/sm/sm.conf /jci/sm/sm_WCP.conf"
MARK='<!--btle_shim-->'
REQUIRED="libbtle_shim.so"

LOCK=/tmp/mazda-btle-installer.lock
TMP=""
ROOT_WAS_RO=0
ROOT_CHANGED=0
LOCKED=0
DONE_NOTE=""
MOD_NAME="Mazda BLE shim (Vietmap HUD)"

log() {
    printf '[btle-installer] %s\n' "$*"
    [ -d "$BDIR" ] && printf '%s\n' "$*" >> "$BLOG" 2>/dev/null
    :
}
message() {
    if [ -x /jci/tools/jci-dialog ]; then
        killall -q jci-dialog 2>/dev/null || :
        /jci/tools/jci-dialog --info --title="$MOD_NAME" \
            --text="$1" --no-cancel 2>/dev/null &
    else
        printf '[INFO] %s\n' "$1"
    fi
}
cleanup() {
    [ -z "$TMP" ] || rm -f "$TMP" 2>/dev/null
    if [ "$ROOT_CHANGED" = 1 ] && [ "$ROOT_WAS_RO" = 1 ]; then
        sync
        mount -o remount,ro / 2>/dev/null || :
    fi
    [ "$LOCKED" != 1 ] || rmdir "$LOCK" 2>/dev/null || :
    :
}
fail() {
    log "ERROR: $*" >&2
    message "Operation FAILED: $*\nCheck logs/ on the USB drive. No reboot requested."
    sync
    exit 1
}
trap cleanup 0
trap 'exit 1' 1 2 15

hwclock --hctosys 2>/dev/null || :

# Make the USB folder writable for logs.
MP="$MYDIR"
while [ "$MP" != / ] && ! awk -v p="$MP" '$2==p {f=1} END {exit !f}' /proc/mounts 2>/dev/null; do
    MP=$(dirname "$MP")
done
[ "$MP" = / ] || mount -o remount,rw "$MP" 2>/dev/null || :
mkdir -p "$MYDIR/logs" 2>/dev/null || :

# ==============================================================================
# Menu
# ==============================================================================
ALREADY=0
{ [ -f "$BLIB" ] || [ -d "$BDIR" ]; } && ALREADY=1
if [ "$ALREADY" = 1 ]; then
    ACT_LBL="Update"; ACT_MODE="update"
    PROMPT_TXT="Already installed. What would you like to do?"
else
    ACT_LBL="Install"; ACT_MODE="install"
    PROMPT_TXT="What would you like to do?"
fi
if [ -x /jci/tools/jci-dialog ]; then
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

exec >> "$MYDIR/logs/${MODE}.log" 2>&1
log "$MOD_NAME: $MODE ($(date 2>/dev/null))"

# ==============================================================================
# Helpers
# ==============================================================================
md5f() {   # md5 of a file (md5sum on the car; md5 -q fallback for dev hosts)
    if command -v md5sum >/dev/null 2>&1; then md5sum "$1" 2>/dev/null | awk '{print $1}'
    else md5 -q "$1" 2>/dev/null; fi
}

if [ "$MODE" = logs ]; then
    message "Collecting logs to USB...\nDo not remove the USB drive."
    L="$MYDIR/logs"
    for f in /tmp/btle_shim.log* /tmp/hci_btsnoop.log /tmp/btle_snoop.btsnoop "$BDIR"/persist.log*; do
        [ -f "$f" ] && cp -f "$f" "$L/${f##*/}" 2>/dev/null || :
    done
    for c in $CONFS; do
        [ -f "$c" ] && cp -f "$c" "$L/$(basename "$c").current" 2>/dev/null || :
    done
    [ -f "$BLOG" ] && cp -f "$BLOG" "$L/btle_install_log.txt" 2>/dev/null || :
    for f in "$BBAK"/*.md5; do
        [ -f "$f" ] && cp -f "$f" "$L/backup_${f##*/}" 2>/dev/null || :
    done
    BPID=$(pidof bds 2>/dev/null | awk '{print $1}')
    [ -n "$BPID" ] || BPID=$(ps 2>/dev/null | awk '$0 !~ /awk/ && $0 ~ /(^|[ \/])bds( |$)/ {print $1; exit}')
    { echo "== uptime"; uptime 2>&1
      echo "== files in $BDIR"; ls -la "$BDIR" "$BBAK" 2>&1
      echo "== crash counter: $(cat "$BDIR/btle_crash" 2>/dev/null || echo none)"
      [ -e "$BDIR/btle_off" ] && echo "btle_off: PRESENT" || echo "btle_off: absent"
      [ -e "$BDIR/btle_snoop" ] && echo "btle_snoop flag: PRESENT" || echo "btle_snoop flag: absent"
      [ -f /tmp/btle_snoop.btsnoop ] && echo "btsnoop file: $(wc -c < /tmp/btle_snoop.btsnoop | tr -d ' ') bytes" || echo "btsnoop file: none"
      for c in $CONFS; do [ -f "$c" ] && echo "current md5 $c: $(md5f "$c")"; done
      echo "== bds LD_PRELOAD lines:"; grep -n 'LD_PRELOAD' $CONFS 2>&1
      echo "== bds ps"; ps 2>&1 | awk 'NR==1 || ($0 !~ /awk/ && $0 ~ /bds/)'
      echo "bds pid: ${BPID:-none}"
      if [ -n "$BPID" ]; then
          if grep -q libbtle_shim "/proc/$BPID/maps" 2>/dev/null; then echo "shim mapped into bds: YES"; else echo "shim mapped into bds: NO"; fi
          echo "bds environ LD_PRELOAD:"; tr '\0' '\n' < "/proc/$BPID/environ" 2>/dev/null | grep LD_PRELOAD
      fi
      echo "== carplay_bridge.log vmhud (tail 200)"
      [ -f /tmp/carplay_bridge.log ] && tail -200 /tmp/carplay_bridge.log | grep vmhud
      echo "== carplay_bridge.log (tail 50)"
      [ -f /tmp/carplay_bridge.log ] && tail -50 /tmp/carplay_bridge.log
      echo "== dmesg (tail 100)"; dmesg 2>&1 | tail -100
    } > "$L/btle_diag.txt" 2>&1
    log "Saved BLE logs to $L"
    sync
    message "Logs saved to logs/ on USB!\nYou can remove the USB drive (no reboot needed)."
    sleep 5
    killall -q jci-dialog 2>/dev/null || :
    exit 0
fi

# ==============================================================================
# bds <service> editing (awk). Single-line start tag assumed; block ends at </service>.
# ==============================================================================
# bds_state <conf> -> "targets=N ours=N legacy=N foreign=N bad=N"
bds_state() {
    awk -v mark="$MARK" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    BEGIN {t=0;o=0;l=0;f=0;bad=0;act=0}
    {
        if (isbds($0)) { t++; act=1; if ($0 ~ /\/>[[:space:]]*$/ || $0 !~ />/) bad++ }
        if (act && $0 ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
            if (index($0, mark)) o++
            else if (index($0, "/data_persist/cp-hud-mod/libbtle_shim.so")) l++
            else f++
        }
        if (act && $0 ~ /<\/service[[:space:]]*>/) act=0
    }
    END { if (act) bad++; printf "targets=%d ours=%d legacy=%d foreign=%d bad=%d\n", t, o, l, f, bad }
    ' "$1"
}
st_get() { # st_get <state-string> <key>
    printf '%s\n' "$1" | tr ' ' '\n' | awk -F= -v k="$2" '$1==k {print $2}'
}

# bds_edit <conf> add|del  -> new content on stdout. Removes our/legacy LD_PRELOAD line in bds;
# for add, inserts ours right after the bds start tag.
bds_edit() {
    awk -v mode="$2" -v hook="$BLIB" -v mark="$MARK" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    BEGIN {act=0}
    {
        if (act && $0 ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/ &&
            (index($0, mark) || index($0, "/data_persist/cp-hud-mod/libbtle_shim.so"))) next
        print
        if (isbds($0)) {
            act=1
            if (mode=="add") print "            <environ_var env_name=\"LD_PRELOAD\" env_value=\"" hook "\"/> " mark
        }
        if (act && $0 ~ /<\/service[[:space:]]*>/) act=0
    }
    ' "$1"
}

# apply_edit <conf> add|del : stage in same dir, keep perms, mv. Verifies result.
apply_edit() {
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

# Backup once, never overwritten: backup/<name>.orig + <name>.orig.md5
backup_conf() {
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

SUMS="$APP/checksums.txt"
lookup_sum() { [ -f "$SUMS" ] && awk -v f="$1" '$3==f {print $1, $2; exit}' "$SUMS"; }

# ==============================================================================
# Common: lock + rw remount
# ==============================================================================
mkdir "$LOCK" 2>/dev/null || fail "Another installation may be running"
LOCKED=1

# Preflight (fail-closed), before ANY change.
HOOKABLE=""
for c in $CONFS; do
    [ -f "$c" ] || continue
    [ ! -L "$c" ] || fail "Config is a symbolic link: $c"
    grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$c" 2>/dev/null || continue
    S=$(bds_state "$c")
    [ "$(st_get "$S" targets)" = 1 ] && [ "$(st_get "$S" bad)" = 0 ] || fail "Cannot parse bds in $c ($S)"
    if [ "$MODE" != uninstall ] && [ "$(st_get "$S" foreign)" != 0 ]; then
        fail "bds in $c already has a foreign LD_PRELOAD; refusing (nothing changed)"
    fi
    HOOKABLE="$HOOKABLE $c"
done
if [ "$MODE" != uninstall ]; then
    [ -n "$HOOKABLE" ] || fail "No bds service found in sm.conf / sm_WCP.conf"
    for f in $REQUIRED; do
        [ -f "$APP/$f" ] && [ -s "$APP/$f" ] || fail "Missing/corrupt USB file: app/$f"
        _sum=$(lookup_sum "$f") || :
        [ -n "$_sum" ] || fail "No checksum for app/$f"
        [ "$(wc -c < "$APP/$f" | tr -d ' ')" = "${_sum#* }" ] || fail "Size mismatch: app/$f"
        [ "$(md5f "$APP/$f")" = "${_sum%% *}" ] || fail "MD5 mismatch: app/$f"
    done
fi

if awk '$2=="/" && $4 ~ /(^|,)ro(,|$)/ {f=1} END {exit !f}' /proc/mounts 2>/dev/null; then
    ROOT_WAS_RO=1
fi
mount -o remount,rw / || fail "Cannot remount root read-write"
ROOT_CHANGED=1
( echo 1 > "/sys/class/gpio/Watchdog Disable/value" ) 2>/dev/null || :
message "Running $MODE...\nDo not remove the USB drive."

run_install() {
    mkdir -p "$BBAK" || fail "Cannot create $BBAK"
    # shim library (atomic, verified)
    _st=$(mktemp "$BDIR/.libbtle_shim.so.XXXXXX") || fail "Cannot stage shim"
    TMP="$_st"
    cp -f "$APP/libbtle_shim.so" "$_st" || fail "Copy shim failed"
    cmp -s "$APP/libbtle_shim.so" "$_st" || fail "Verify shim failed"
    chmod 0644 "$_st" 2>/dev/null || :
    mv -f "$_st" "$BLIB" || fail "Cannot place shim"
    TMP=""
    for c in $HOOKABLE; do
        _n=$(basename "$c")
        backup_conf "$c"
        S=$(bds_state "$c")
        if [ "$(st_get "$S" ours)" = 1 ] && [ "$(st_get "$S" legacy)" = 0 ]; then
            log "bds hook already present in $c (kept)"
            [ -f "$BBAK/$_n.written.md5" ] || md5f "$c" > "$BBAK/$_n.written.md5"
            continue
        fi
        apply_edit "$c" add
        md5f "$c" > "$BBAK/$_n.written.md5"
        log "Hooked bds in $c"
    done
    # optional HCI capture: enable_snoop on the USB (app/enable_snoop) -> create the flag file
    if [ -f "$APP/enable_snoop" ]; then
        : > "$BDIR/btle_snoop" && log "HCI snoop enabled (btle_snoop created)" || log "WARN: cannot create btle_snoop"
    fi
    # leftovers of the old combined installer
    if [ -f "$LEGACY_LIB" ]; then rm -f "$LEGACY_LIB"; log "Removed legacy $LEGACY_LIB"; fi
    DONE_NOTE="\nA reboot is required to load the shim into bds."
    log "$MODE finished"
}

run_uninstall() {
    for c in $CONFS; do
        [ -f "$c" ] && [ ! -L "$c" ] || continue
        grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$c" 2>/dev/null || continue
        _n=$(basename "$c")
        S=$(bds_state "$c")
        [ "$(st_get "$S" ours)" != 0 ] || [ "$(st_get "$S" legacy)" != 0 ] || { log "No btle hook in $c"; continue; }
        _cur=$(md5f "$c")
        _w=""; _o=""
        [ -f "$BBAK/$_n.written.md5" ] && _w=$(cat "$BBAK/$_n.written.md5")
        [ -f "$BBAK/$_n.orig.md5" ] && _o=$(cat "$BBAK/$_n.orig.md5")
        if [ -n "$_w" ] && [ -n "$_o" ] && [ "$_cur" = "$_w" ] && [ "$(st_get "$S" legacy)" = 0 ] && [ -f "$BBAK/$_n.orig" ]; then
            _s=$(mktemp "${c}.btle.XXXXXX") || fail "Cannot stage $c"
            TMP="$_s"
            cp -p "$BBAK/$_n.orig" "$_s" || fail "Restore copy failed: $c"
            [ "$(md5f "$_s")" = "$_o" ] || fail "Backup md5 mismatch: $_n"
            mv -f "$_s" "$c" || fail "Cannot restore $c"
            TMP=""
            [ "$(md5f "$c")" = "$_o" ] || fail "Restore verification failed: $c"
            log "Restored original $c (byte-identical)"
        else
            log "$c changed by others (or legacy) -> removing only the btle line"
            apply_edit "$c" del
        fi
    done
    # nothing may still reference the shim
    for c in $CONFS; do
        [ -f "$c" ] || continue
        if grep -q 'libbtle_shim' "$c" 2>/dev/null; then fail "Reference to libbtle_shim remains in $c"; fi
    done
    if [ -f "$LEGACY_LIB" ]; then rm -f "$LEGACY_LIB"; log "Removed legacy $LEGACY_LIB"; fi
    rm -rf "$BDIR" || fail "Cannot remove $BDIR"
    DONE_NOTE="\nThe BLE shim was removed."
    echo "[btle-installer] uninstall finished"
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
echo "[btle-installer] $MODE complete"
message "$DONE_LBL complete!$DONE_NOTE\nYou can remove the USB drive.\nRebooting in 5 seconds..."
sleep 5
killall -q jci-dialog 2>/dev/null || :
cleanup
ROOT_CHANGED=0
LOCKED=0
sync
reboot || fail "Reboot failed"
