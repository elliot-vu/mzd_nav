#!/bin/sh
# Pre-flight and payload file helpers (backup_once, checksums, install_file).
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
preflight_common() { # sm.conf present, remount rw /, watchdog off, first message + ui_begin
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
}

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

cp_big() { # 1 MB blocks (fewer syscalls on slow USB); fall back to cp if dd is missing/fails
    if command -v dd >/dev/null 2>&1 && dd if="$1" of="$2" bs=1048576 2>/dev/null; then return 0; fi
    cp -f "$1" "$2"
}
install_file() { # progress wrapper: weight = file size in KB
    _ifn=$1
    _ifs=$(fsize "$APP/$1")
    _ifkb=$(( ${_ifs:-0} / 1024 ))
    [ -z "$UI_STATUS" ] || UI_MSG="Copying ${1##*/} ($(( _ifkb / 1024 + 1 )) MB)"
    install_file_do "$@"
    ui_add "$_ifkb"
}

install_file_do() { # $1=path relative to $APP (e.g. bin/usercfg), $2=dest path, $3=sig file (optional)
    _name="$1"; _dst="$2"; _sig="$3"
    _src="$APP/$_name"
    _bn=${_name##*/}   # log text + staging name use the basename
    _dir=$(dirname "$_dst")
    _sum=$(lookup_sum "$_name" 2>/dev/null || :)
    if [ -n "$_sum" ] && [ "$_sum" != "${_sum#* }" ]; then
        _emd5=${_sum%% *}; _esz=${_sum#* }
    else
        _emd5=""; _esz=""
    fi

    if [ -f "$_dst" ] && [ -n "$_esz" ]; then
        _dsz=$(fsize "$_dst")
        if [ "$_dsz" = "$_esz" ]; then
            if [ -n "$_sig" ] && [ -f "$_sig" ] && [ "$(cat "$_sig" 2>/dev/null)" = "$_emd5:$_esz" ]; then
                log "Skip unchanged $_bn"
                return 0
            fi
            if [ "$HAVE_MD5" = 1 ] && [ -n "$_emd5" ]; then
                log "Checking installed $_bn (md5)..."
                _dmd5=$($NICE md5sum "$_dst" 2>/dev/null | awk '{print $1}')
                if [ "$_dmd5" = "$_emd5" ]; then
                    [ -n "$_sig" ] && printf '%s:%s\n' "$_emd5" "$_esz" > "$_sig" 2>/dev/null || :
                    log "Skip unchanged $_bn (md5 match)"
                    return 0
                fi
            fi
        fi
    fi

    _stage=$(mktemp "$_dir/.${_bn}.XXXXXX") || fail "Cannot stage $_bn"
    TMP="$_stage"
    upt; _cpt0=$UPT
    log "Copy start: $_bn (${_ifkb:-0} KB)"
    if [ -n "$UI_STATUS" ] && [ "${_ifkb:-0}" -gt 4096 ]; then
        # big file: copy in the background and poll the staged size so the bar moves smoothly
        cp_big "$_src" "$TMP" &
        _cpp=$!
        while kill -0 "$_cpp" 2>/dev/null; do
            _cps=$(fsize "$TMP")
            ui_partial $(( ${_cps:-0} / 1024 ))
            sleep 0.5 2>/dev/null || sleep 1
        done
        wait "$_cpp" || fail "Copy $_bn failed"
    else
        cp_big "$_src" "$TMP" || fail "Copy $_bn failed"
    fi
    if [ "$HAVE_MD5" = 1 ] && [ -n "$_emd5" ] && [ -n "$_esz" ]; then
        _tsz=$(fsize "$TMP")
        _tmd5=$($NICE md5sum "$TMP" 2>/dev/null | awk '{print $1}')
        [ "$_tsz" = "$_esz" ] && [ "$_tmd5" = "$_emd5" ] || fail "Verify md5/size failed: $_bn"
    else
        cmp -s "$_src" "$TMP" || fail "Verify failed: $_bn"
    fi
    mv -f "$TMP" "$_dst" || fail "Cannot replace $_dst"
    TMP=""
    upt; log "Copy end: $_bn (${_ifkb:-0} KB) in $((UPT - _cpt0)) s"
    [ -n "$_sig" ] && [ -n "$_emd5" ] && [ -n "$_esz" ] && printf '%s:%s\n' "$_emd5" "$_esz" > "$_sig" 2>/dev/null || :
    return 0
}

preflight_payload() { # every REQUIRED payload file present + size/md5 match checksums.txt (before the first change)
    for f in $REQUIRED; do
        [ -f "$APP/$f" ] && [ -s "$APP/$f" ] && [ -r "$APP/$f" ] || fail "Missing/corrupt USB file: app/$f"
        if [ -f "$SUMS" ]; then
            _sum=$(lookup_sum "$f" 2>/dev/null || :)
            if [ -n "$_sum" ] && [ "$_sum" != "${_sum#* }" ]; then
                _emd5=${_sum%% *}; _esz=${_sum#* }
                [ "$(fsize "$APP/$f")" = "$_esz" ] || fail "Size mismatch: app/$f"
                if [ "$HAVE_MD5" = 1 ]; then
                    [ "$($NICE md5sum "$APP/$f" 2>/dev/null | awk '{print $1}')" = "$_emd5" ] || fail "MD5 mismatch: app/$f"
                fi
            fi
        fi
    done
}
