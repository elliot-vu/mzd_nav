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
# lives in /data_persist/cmu-service-trim/active. A car with that state is protected by the generic layer protocol
# (lib/smconf.sh takes the layer from the USB package of the same kind and registers it at smconf_begin). Only the case
# where NOTHING can claim the state is refused here, BEFORE any sm*.conf is touched.
nav_layer_legacy() {
    [ -d /data_persist/cmu-service-trim/active ] || return 0
    smconf_load || fail "$SMCONF_ERR"
    case " $SMCONF_IDS " in *" optimizer "*) return 0 ;; esac
    fail "The Service Optimizer is active on this car. Use a USB drive that includes the Service Optimizer package. Nothing was changed."
}
