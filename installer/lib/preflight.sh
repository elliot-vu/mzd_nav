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

sums_verify() { # $@ = paths relative to $APP. ONE md5sum + ONE awk for all (each spawn costs ~0.3 s on the car).
    # SV_STRICT=1: a file without a checksums.txt entry is a failure. Prints "BAD <name>" lines; rc 0 = all good.
    [ "$HAVE_MD5" = 1 ] && [ -f "$SUMS" ] || return 0
    [ $# -gt 0 ] || return 0
    _svo=$(cd "$APP" && $NICE md5sum "$@" 2>/dev/null | awk -v strict="${SV_STRICT:-0}" -v want="$#" '
        NR==FNR { m[$3]=$1; next }
        { tot++; n=$2; if (!(n in m)) { if (strict==1) print "BAD " n; next } if ($1 != m[n]) print "BAD " n }
        END { if (tot != want) print "BAD (md5sum failed: " tot+0 "/" want ")" }' "$SUMS" - 2>/dev/null)
    [ -z "$_svo" ] || { echo "$_svo"; return 1; }
    return 0
}

idx_installed_current() { # data/*.idx already installed with a verified sig (same test install_file uses to skip) -> USB copy is never read
    case "$1" in data/*.idx) ;; *) return 1 ;; esac
    _ib=${1##*/}
    [ -f "$MOD_DIR/$_ib" ] && [ -f "$MOD_DIR/.$_ib.sig" ] || return 1
    _is=$(lookup_sum "$1" 2>/dev/null || :)
    [ -n "$_is" ] && [ "$_is" != "${_is#* }" ] || return 1
    [ "$(fsize "$MOD_DIR/$_ib")" = "${_is#* }" ] && [ "$(cat "$MOD_DIR/.$_ib.sig" 2>/dev/null)" = "${_is%% *}:${_is#* }" ]
}

preflight_payload() { # every REQUIRED payload file present + size/md5 match checksums.txt (before the first change)
    # Speed: one batched md5sum; big data/*.idx already installed+verified (install will skip them, never read) are
    # presence-checked only. A file that must be copied is still fully hashed here (and again after the copy).
    _pl=""
    for f in $REQUIRED; do
        [ -f "$APP/$f" ] && [ -s "$APP/$f" ] && [ -r "$APP/$f" ] || fail "Missing/corrupt USB file: app/$f"
        if idx_installed_current "$f"; then log "preflight: $f already installed+verified -> not hashed"; continue; fi
        _pl="$_pl $f"
    done
    [ -f "$SUMS" ] || return 0
    if [ "$HAVE_MD5" = 1 ]; then
        # shellcheck disable=SC2086
        _bad=$(sums_verify $_pl) || fail "MD5 mismatch: app/${_bad#BAD }"
    else
        for f in $_pl; do
            _sum=$(lookup_sum "$f" 2>/dev/null || :)
            [ -n "$_sum" ] && [ "$_sum" != "${_sum#* }" ] || continue
            [ "$(fsize "$APP/$f")" = "${_sum#* }" ] || fail "Size mismatch: app/$f"
        done
    fi
}
