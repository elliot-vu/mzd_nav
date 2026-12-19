#!/bin/sh
# Package "optimizer": CMU Service Optimizer (sets autorun="no" for 14 unused services in sm.conf + sm_WCP.conf).
# Self-contained: ALL optimizer logic is in optimizer.sh (next to recipe + smedit.awk). On install it registers
# itself as a layer (layer.sh + those files, copied to /data_persist/installer-layers/optimizer/) so other packages
# that edit sm*.conf can suspend/resume it through the generic protocol in lib/smconf.sh.
pkg_optimizer_load() {
    pkg_check_dir "$PKG_DIR" layer.sh optimizer.sh recipe smedit.awk || return 1
    . "$PKG_DIR/optimizer.sh"
}
pkg_optimizer_preflight() {
    [ -f /jci/sm/sm.conf ] || fail "Missing /jci/sm/sm.conf"
    [ "$(opt_state)" != foreign ] || opt_reconcile check ||
        fail "The Service Optimizer state does not match the current sm.conf (edited outside the optimizer) and cannot be rebuilt. Nothing was changed. Check $OPT_LOG"
    smconf_preflight                                   # other layers: unrecognised state -> refuse, nothing changed
    if [ "$MODE" != uninstall ]; then
        opt_dryrun || fail "$OPT_ERR Nothing was changed."   # firmware / mounts / conf editable safely?
    fi
    if awk '$2=="/" && $4 ~ /(^|,)ro(,|$)/ {f=1} END {exit !f}' /proc/mounts; then
        ROOT_WAS_RO=1
    fi
    mount -o remount,rw / || fail "Cannot remount root read-write"
    ROOT_CHANGED=1
    UI_STATE=running
    message "Running $MODE...\nDo not remove the USB drive."
}
pkg_optimizer_install() {
    progress 20 "Preparing"
    smconf_register optimizer "$PKG_DIR" || fail "$SMCONF_ERR"
    rm -rf "$OPT_BASE/tool" "$OPT_BASE/tool.old" 2>/dev/null || :   # pre-registry location of the saved tool
    smconf_begin                                       # layer ON -> verified original confs back (rebase)
    smconf_want optimizer
    progress 50 "Disabling unused services"
    smconf_commit
    smconf_applied optimizer || fail "Service Optimizer could not be applied: $OPT_ERR"
    DONE_NOTE="\n14 unused services disabled at startup.\nA reboot is required."
}
pkg_optimizer_uninstall() {
    progress 30 "Restoring services"
    smconf_register optimizer "$PKG_DIR" || fail "$SMCONF_ERR"   # so the layer can be suspended even if never registered (standalone state)
    smconf_begin                                       # ON -> original confs back (verified)
    opt_archive || fail "$OPT_ERR"
    smconf_unregister optimizer
    rm -rf "$OPT_BASE/tool" "$OPT_BASE/tool.old" 2>/dev/null || :
    DONE_NOTE="\nAll services run again.$SMCONF_NOTE"
    [ "$OPT_WAS_ON" != 1 ] || DONE_NOTE="$DONE_NOTE\nService Optimizer was turned off (all services run again)."
}
