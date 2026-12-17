#!/bin/sh
# Bo thu bien toc do HUD (USB, doc lap). KHONG sua file he thong ben vung, KHONG reboot.
# Chep hudsigntest vao /tmp, chay nen ~6 phut va cap nhat hudtest_log.txt tren USB.
PATH=/usr/bin:/bin:/usr/sbin:/sbin
export PATH

SELF=$(readlink -f "$0" 2>/dev/null) || exit 1
MYDIR=$(dirname "$SELF")
APP="$MYDIR/app"
BIN=/tmp/hudsigntest
PIDF=/tmp/hudsigntest.pid
LOGF=/tmp/hudsigntest.log
TITLE="Test bien toc do HUD"

message() {
    if [ -x /jci/tools/jci-dialog ]; then
        killall -q jci-dialog 2>/dev/null || :
        /jci/tools/jci-dialog --info --title="$TITLE" \
            --text="$1" --no-cancel 2>/dev/null &
    else
        printf '[INFO] %s\n' "$1"
    fi
}
fail() {
    printf '[hudtest] ERROR: %s\n' "$*" >&2
    message "LOI: $*\nKhong thay doi gi."
    exit 1
}

md5f() {
    if command -v md5sum >/dev/null 2>&1; then md5sum "$1" 2>/dev/null | awk '{print $1}'
    else md5 -q "$1" 2>/dev/null; fi
}

# --- checksum (fail-closed)
SUMS="$APP/checksums.txt"
[ -f "$SUMS" ] || fail "Thieu app/checksums.txt"
[ -f "$APP/hudsigntest" ] || fail "Thieu app/hudsigntest"
EXP=$(awk '$3=="hudsigntest" {print $1; exit}' "$SUMS")
[ -n "$EXP" ] || fail "checksums.txt khong co hudsigntest"
[ "$(md5f "$APP/hudsigntest")" = "$EXP" ] || fail "MD5 hudsigntest khong khop"

# --- kill ban cu
if [ -f "$PIDF" ]; then
    OLD=$(cat "$PIDF" 2>/dev/null)
    if [ -n "$OLD" ] && kill -0 "$OLD" 2>/dev/null; then
        kill "$OLD" 2>/dev/null || :
        _i=0
        while [ $_i -lt 90 ] && kill -0 "$OLD" 2>/dev/null; do sleep 1; _i=$((_i + 1)); done
        kill -0 "$OLD" 2>/dev/null && fail "Test cu dang khoi phuc cai dat"
    fi
    rm -f "$PIDF"
fi

# --- chep binary vao /tmp
rm -f "$BIN"
cp "$APP/hudsigntest" "$BIN" || fail "Khong chep duoc vao /tmp"
chmod +x "$BIN"
[ "$(md5f "$BIN")" = "$EXP" ] || fail "Chep sai /tmp/hudsigntest"

# --- chay nen va dong bo log ra USB trong luc test
USBLOG="$MYDIR/hudtest_log.txt"
USB_MOUNT="$MYDIR"
while [ "$USB_MOUNT" != / ] && ! awk -v p="$USB_MOUNT" '$2==p { f=1 } END { exit !f }' /proc/mounts; do
    USB_MOUNT=$(dirname "$USB_MOUNT")
done
if [ "$USB_MOUNT" != / ]; then
    mount -o remount,rw "$USB_MOUNT" 2>/dev/null || :
fi
printf "[hudtest] starting\n" > "$LOGF"
NOHUP=""
command -v nohup >/dev/null 2>&1 && NOHUP=nohup
export BIN PIDF LOGF USBLOG USB_MOUNT NOHUP
setsid sh -c '
    $NOHUP "$BIN" >> "$LOGF" 2>&1 &
    P=$!
    echo "$P" > "$PIDF"
    snapshot="$USBLOG.tmp"
    save_log() {
        # Avoid writing into the mount directory on the CMU after unplugging the USB.
        [ "$USB_MOUNT" != / ] || return 1
        awk -v p="$USB_MOUNT" "\$2==p { f=1 } END { exit !f }" /proc/mounts || return 1
        if cmp -s "$LOGF" "$USBLOG"; then return 0; fi
        cp -f "$LOGF" "$snapshot" && mv -f "$snapshot" "$USBLOG" || return 1
        sync
    }
    log_loop() {
        reported=0
        while kill -0 "$P" 2>/dev/null; do
            if save_log 2>/dev/null; then
                reported=0
            elif [ "$reported" -eq 0 ]; then
                printf "[hudtest] USB log write failed; retrying, local log at %s\n" "$LOGF" >> "$LOGF"
                reported=1
            fi
            sleep 2
        done
    }
    log_loop &
    LOGGER=$!
    wait "$P"
    RC=$?
    wait "$LOGGER"
    printf "hudsigntest exit=%s\n" "$RC" >> "$LOGF"
    save_log
    rm -f "$PIDF"
    :
' </dev/null >/dev/null 2>&1 &

message "Dang thu bien 10 km/h trong 6 phut.\nKiem tra bien 10 da hien truoc khi thu.\nKhong bat dan duong CarPlay khi test."
exit 0
