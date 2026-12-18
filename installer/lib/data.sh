#!/bin/sh
# Speed & lane index data + helper scripts copied to MOD_DIR.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
data_install() { # idx files, settings-row.sh, apps-menu.sh -> $MOD_DIR (payload is grouped in subfolders of app/)
    mkdir -p "$MOD_DIR" || fail "Cannot create $MOD_DIR"
    for f in $REQUIRED $OPTIONAL; do
        case "$f" in bin/*|syshealth/*) continue ;; esac   # binaries / GUI files are installed elsewhere
        [ -f "$APP/$f" ] || continue
        _b=${f##*/}
        install_file "$f" "$MOD_DIR/$_b" "$MOD_DIR/.$_b.sig"
    done
    chmod +x "$MOD_DIR/settings-row.sh" 2>/dev/null || :
    rm -f "$MOD_DIR/vn_lanes.idx" "$MOD_DIR/.vn_lanes.idx.sig" 2>/dev/null || :  # legacy single lanes idx
}
