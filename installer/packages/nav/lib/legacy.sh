#!/bin/sh
# Cleanup of the pre-merge architecture (splimd/splimctl/autorun).
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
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


# The optimizer used to be integrated in this installer (and a standalone "CMU Service Optimizer" exists): its state
# lives in /data_persist/cmu-service-trim/active. Layers are now registered on the car by their own package; a car with
# that state but no registered layer can only be rebased by the optimizer package, so use the one on the USB drive or
# refuse BEFORE touching any sm*.conf (editing a conf under an active optimizer would make its backup stale).
nav_layer_legacy() {
    [ -d /data_persist/cmu-service-trim/active ] || return 0
    [ ! -e "$LAYER_BASE/optimizer" ] || return 0
    if [ -d "$PKGDIR/optimizer" ] && smconf_register optimizer "$PKGDIR/optimizer"; then
        log "legacy: Service Optimizer state found, layer registered from the USB package"
        return 0
    fi
    fail "The Service Optimizer is active on this car. Use a USB drive that includes the Service Optimizer package. Nothing was changed."
}
