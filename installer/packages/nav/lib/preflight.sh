#!/bin/sh
# Package "nav": pre-flight (sm.conf, rw remount, step list) and payload verification.
# Sourced by package.sh (pkg_nav_load) after the checksum check (definitions only). Do not run directly.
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

ui_begin() { # per-operation step list + work weights (payload KB + fixed units)
    UI_ACTION=$MODE; UI_STATE=running; UI_PCT=0; UI_DONE=0; UI_STEPI=0
    _ub=0
    case "$MODE" in
        install|update)
            UI_STEPS="Checking files|HUD library|Services|Bluetooth hook|Speed & lane data|Settings & menu|Service optimizer"; _un=13
            for _uf in $REQUIRED $OPTIONAL; do
                [ -f "$APP/$_uf" ] || continue
                _us=$(fsize "$APP/$_uf")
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
