#!/bin/sh
# Package "optimizer": CMU Service Optimizer (sets autorun="no" for 14 unused services in sm.conf + sm_WCP.conf).
# Independent of nav. All state/edit logic lives in the framework module lib/smconf.sh (shared with any package that
# edits sm*.conf); this file only drives it. recipe + smedit.awk (next to this file) are verified by the loader and
# copied to /data_persist/cmu-service-trim/tool/ so other packages can rebuild the layer after their own sm*.conf edits.
pkg_optimizer_load() { pkg_check_dir "$PKG_DIR" recipe smedit.awk; }
pkg_optimizer_preflight() {
    [ -f /jci/sm/sm.conf ] || fail "Missing /jci/sm/sm.conf"
    smconf_preflight                                   # unrecognised state -> refuse, nothing changed
    if [ "$MODE" != uninstall ]; then
        smconf_dryrun "$PKG_DIR" || fail "$OPT_ERR Nothing was changed."   # firmware / mounts / conf editable safely?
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
    smconf_begin                                       # layer ON -> verified original confs back (rebase)
    OPT_WANT=1
    opt_tool_seed "$PKG_DIR" || fail "$OPT_ERR"
    progress 50 "Disabling unused services"
    smconf_commit
    [ "$OPT_APPLIED" = 1 ] || fail "Service Optimizer could not be applied: $OPT_ERR"
    DONE_NOTE="\n14 unused services disabled at startup.\nA reboot is required."
}
pkg_optimizer_uninstall() {
    progress 30 "Restoring services"
    smconf_optimizer_remove
    DONE_NOTE="\nAll services run again.$OPT_NOTE"
}
