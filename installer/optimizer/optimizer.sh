#!/bin/sh
# CMU Service Optimizer: sets autorun="no" for 14 unused services in /jci/sm/sm.conf + sm_WCP.conf
# (recipe + smedit.awk next to this file). Sourced by installer/run.sh (functions/variables only; no side
# effects at load time; every function prefixed opt_). State format is compatible with the standalone
# "CMU Service Optimizer" script: $OPT_BASE/active/{original,patched}.<conf> + checksums.md5.
#
# Why suspend/resume: our own installer edits sm*.conf, so a byte snapshot of the confs would stop matching
# after any Install/Update/Uninstall. opt_suspend (before the first conf edit) puts the ORIGINAL confs back,
# opt_resume (after the last edit) regenerates original/patched from the NEW confs and applies patched again.
# Install/Update AUTO-APPLY the optimizer (also on a fresh install) unless the optout marker exists.
# Functions with a *_core suffix or opt_prepare/opt_commit/opt_archive return 1 and set OPT_ERR (never exit);
# opt_enable/opt_disable/opt_suspend are fatal (fail); opt_resume is never fatal (falls back to services ON).
OPT_BASE=/data_persist/cmu-service-trim
OPT_ACTIVE="$OPT_BASE/active"
OPT_LOG="$OPT_BASE/update.log"
OPT_OPTOUT="$OPT_BASE/optout"   # explicit user opt-out (menu "Optimizer: Disable"): Install/Update then does not auto-enable
OPT_CONF=/jci/sm
OPT_FILES="sm.conf sm_WCP.conf"
OPT_ERR=""; OPT_ROLLBACK=""; OPT_STAGING=""; OPT_PREPARE=""; OPT_WAS_ON=0; OPT_STATE=off; OPT_NOTE=""

opt_log() { # installer log + persistent optimizer log
    log "optimizer: $*"
    [ ! -d "$OPT_BASE" ] || printf '%s\n' "$*" >> "$OPT_LOG" 2>/dev/null || :
}
opt_err() { OPT_ERR="$1"; opt_log "ERROR: $1"; return 1; }

opt_undo() { # roll back a half-done commit, drop staging/prepare dirs (also called from cleanup())
    for _un in $OPT_ROLLBACK; do
        if mv -f "$OPT_STAGING/undo.$_un" "$OPT_CONF/$_un" 2>/dev/null; then
            opt_log "Rolled back $_un"
        else
            opt_log "ERROR: could not roll back $_un (recovery files: $OPT_ACTIVE)"
        fi
    done
    [ -z "$OPT_ROLLBACK" ] || sync
    OPT_ROLLBACK=""
    [ -z "$OPT_STAGING" ] || rm -rf "$OPT_STAGING"
    [ -z "$OPT_PREPARE" ] || rm -rf "$OPT_PREPARE"
    OPT_STAGING=""; OPT_PREPARE=""
}
opt_abort() { opt_undo; opt_err "$1"; }

opt_check_mount() { # fw 74 ADR + no separate mount over /jci or the confs + sane root mount (fail-closed, like the original)
    [ -r /jci/version.ini ] && grep -q '74\.00\.' /jci/version.ini &&
        grep -q '^JCI_SW_FLAVOR="cmu150_ADR"' /jci/version.ini || { opt_err 'Expected Mazda Connect FW 74 ADR.'; return 1; }
    [ -d "$OPT_CONF" ] && [ ! -L /jci ] && [ ! -L "$OPT_CONF" ] || { opt_err 'Unexpected Service Manager directory.'; return 1; }
    for _n in $OPT_FILES; do
        [ -f "$OPT_CONF/$_n" ] && [ ! -L "$OPT_CONF/$_n" ] || { opt_err "Missing or unexpected $_n."; return 1; }
    done
    if [ -r /proc/self/mountinfo ]; then
        awk '
            $5 == "/" { roots++; if ($6 ~ /(^|,)ro(,|$)/) mode = "ro"; if ($6 ~ /(^|,)rw(,|$)/) mode = "rw" }
            $5 == "/jci" || $5 == "/jci/sm" || $5 == "/jci/sm/sm.conf" || $5 == "/jci/sm/sm_WCP.conf" { blocked = 1 }
            END { if (blocked || roots != 1 || mode == "") exit 1 }
        ' /proc/self/mountinfo || { opt_err 'A separate mount covers the configuration, or the root mount could not be verified.'; return 1; }
    else
        opt_log "mountinfo unavailable: mount check skipped"
    fi
    return 0
}

opt_state() { # prints off|on|foreign (reads files only)
    [ -d "$OPT_ACTIVE" ] || { echo off; return 0; }
    [ -f "$OPT_ACTIVE/checksums.md5" ] && (cd "$OPT_ACTIVE" && md5sum -c checksums.md5 >/dev/null 2>&1) || { echo foreign; return 0; }
    _os=0
    for _n in $OPT_FILES; do
        [ -f "$OPT_CONF/$_n" ] || { echo foreign; return 0; }
        if cmp -s "$OPT_CONF/$_n" "$OPT_ACTIVE/original.$_n"; then :
        elif cmp -s "$OPT_CONF/$_n" "$OPT_ACTIVE/patched.$_n"; then _os=1
        else echo foreign; return 0; fi
    done
    if [ "$_os" = 1 ]; then echo on; else echo off; fi
}
opt_foreign_msg() {
    echo "The Service Optimizer state does not match the current sm.conf (edited outside the optimizer). Nothing was changed. Check $OPT_LOG"
}

opt_prepare() { # build original/patched/checksums from the CURRENT confs into $OPT_PREPARE (not yet active)
    mkdir -p "$OPT_BASE" || { opt_err 'Cannot create the optimizer directory.'; return 1; }
    OPT_PREPARE=$(mktemp -d "$OPT_BASE/.prepare.XXXXXX") || { OPT_PREPARE=""; opt_err 'Cannot create a backup directory.'; return 1; }
    for _n in $OPT_FILES; do
        [ -f "$OPT_CONF/$_n" ] && [ ! -L "$OPT_CONF/$_n" ] || { opt_abort "Missing or unexpected $_n."; return 1; }
        cp -p "$OPT_CONF/$_n" "$OPT_PREPARE/original.$_n" && cp -p "$OPT_CONF/$_n" "$OPT_PREPARE/patched.$_n" ||
            { opt_abort "Cannot create copies of $_n."; return 1; }
        awk -v RECIPE="$OPTDIR/recipe" -f "$OPTDIR/smedit.awk" "$OPT_CONF/$_n" "$OPT_CONF/$_n" \
            > "$OPT_PREPARE/patched.$_n" 2>> "$OPT_LOG" &&
            awk -v MODE=check -v RECIPE="$OPTDIR/recipe" -f "$OPTDIR/smedit.awk" "$OPT_PREPARE/patched.$_n" \
            >> "$OPT_LOG" 2>&1 || { opt_abort "Cannot safely edit $_n. See $OPT_LOG."; return 1; }
    done
    (cd "$OPT_PREPARE" && md5sum original.sm.conf original.sm_WCP.conf patched.sm.conf patched.sm_WCP.conf > checksums.md5) ||
        { opt_abort 'Cannot record backup checksums.'; return 1; }
    sync
    return 0
}
opt_commit() { # make $OPT_PREPARE the active set (an existing active/ is replaced, moved aside first)
    _oo=""
    if [ -d "$OPT_ACTIVE" ]; then
        _oo=$(mktemp -d "$OPT_BASE/.old.XXXXXX") && mv "$OPT_ACTIVE" "$_oo/active" ||
            { rm -rf "$_oo" 2>/dev/null; opt_abort 'Cannot replace the previous backup.'; return 1; }
    fi
    if ! mv "$OPT_PREPARE" "$OPT_ACTIVE"; then
        [ -z "$_oo" ] || mv "$_oo/active" "$OPT_ACTIVE" 2>/dev/null
        rm -rf "$_oo" 2>/dev/null; opt_abort 'Cannot commit the backup directory.'; return 1
    fi
    OPT_PREPARE=""
    [ -z "$_oo" ] || rm -rf "$_oo" 2>/dev/null
    sync
    return 0
}
opt_archive() { # active -> restored.XXXX/backup (optimizer considered off afterwards)
    [ -d "$OPT_ACTIVE" ] || return 0
    _oa=$(mktemp -d "$OPT_BASE/restored.XXXXXX") && mv "$OPT_ACTIVE" "$_oa/backup" ||
        { opt_err 'Original files are in place, but could not archive the backup.'; return 1; }
    opt_log "Backup archive: $_oa/backup"
    return 0
}

opt_apply_core() { # opt_apply_core original|patched: stage + commit with undo rollback + final verify
    _ow=$1; _oc=""
    (cd "$OPT_ACTIVE" && md5sum -c checksums.md5) >> "$OPT_LOG" 2>&1 ||
        { opt_err 'A backup or patched file failed checksum verification.'; return 1; }
    for _n in $OPT_FILES; do
        if ! cmp -s "$OPT_CONF/$_n" "$OPT_ACTIVE/original.$_n" && ! cmp -s "$OPT_CONF/$_n" "$OPT_ACTIVE/patched.$_n"; then
            opt_err "$_n changed outside the optimizer. The backup is at $OPT_ACTIVE."; return 1
        fi
        cmp -s "$OPT_CONF/$_n" "$OPT_ACTIVE/$_ow.$_n" || _oc="$_oc $_n"
    done
    if [ -n "$_oc" ]; then
        OPT_STAGING=$(mktemp -d "$OPT_CONF/.cmu-service-trim.XXXXXX") || { OPT_STAGING=""; opt_err 'Cannot stage the update.'; return 1; }
        for _n in $_oc; do
            cp -p "$OPT_CONF/$_n" "$OPT_STAGING/undo.$_n" && cp -p "$OPT_ACTIVE/$_ow.$_n" "$OPT_STAGING/$_n" &&
                cmp -s "$OPT_STAGING/$_n" "$OPT_ACTIVE/$_ow.$_n" || { opt_abort "Cannot verify staged $_n."; return 1; }
        done
        sync
        for _n in $OPT_FILES; do
            cmp -s "$OPT_CONF/$_n" "$OPT_STAGING/undo.$_n" 2>/dev/null || [ ! -f "$OPT_STAGING/undo.$_n" ] ||
                { opt_abort "$_n was edited while preparing the update."; return 1; }
        done
        for _n in $_oc; do
            OPT_ROLLBACK="$_n $OPT_ROLLBACK"
            mv -f "$OPT_STAGING/$_n" "$OPT_CONF/$_n" && cmp -s "$OPT_CONF/$_n" "$OPT_ACTIVE/$_ow.$_n" ||
                { opt_abort "Cannot commit $_n."; return 1; }
        done
        sync
        OPT_ROLLBACK=""
        rm -rf "$OPT_STAGING"; OPT_STAGING=""
    fi
    for _n in $OPT_FILES; do
        cmp -s "$OPT_CONF/$_n" "$OPT_ACTIVE/$_ow.$_n" || { opt_err "Final verification failed for $_n."; return 1; }
    done
    opt_log "applied $_ow (changed:${_oc:- none})"
    return 0
}

opt_enable() { # fatal. off -> prepare from CURRENT confs + apply patched
    OPT_STATE=$(opt_state)
    case "$OPT_STATE" in
        foreign) fail "$(opt_foreign_msg)" ;;
        on) rm -f "$OPT_OPTOUT"; opt_log "enable: already on"; return 0 ;;
    esac
    opt_prepare && opt_commit && opt_apply_core patched || fail "$OPT_ERR"
    rm -f "$OPT_OPTOUT"
    DONE_NOTE="\nService Optimizer enabled: 14 unused services will not start."
}
opt_disable() { # fatal. on -> original confs back, active archived
    OPT_STATE=$(opt_state)
    case "$OPT_STATE" in
        foreign) fail "$(opt_foreign_msg)" ;;
        on) opt_apply_core original && opt_archive || fail "$OPT_ERR" ;;
        *) opt_archive || fail "$OPT_ERR" ;;
    esac
    mkdir -p "$OPT_BASE" && : > "$OPT_OPTOUT" || log "WARN: cannot write $OPT_OPTOUT"
    DONE_NOTE="\nService Optimizer disabled: the original service configuration is restored."
}

opt_preflight() { # optimizer action: firmware, mounts, state sanity (fatal, before any change)
    mkdir -p "$OPT_BASE" 2>/dev/null || :
    opt_check_mount || fail "$OPT_ERR"
    [ "$(opt_state)" != foreign ] || fail "$(opt_foreign_msg)"
}
opt_preflight_state() { # install/update/uninstall: refuse BEFORE changing anything when the state is unrecognised
    [ "$(opt_state)" != foreign ] || fail "$(opt_foreign_msg)"
}

opt_suspend() { # call BEFORE the first sm*.conf edit: state on -> original confs back (verified); remembered in OPT_WAS_ON
    OPT_WAS_ON=0
    OPT_STATE=$(opt_state)
    case "$OPT_STATE" in
        foreign) fail "$(opt_foreign_msg)" ;;
        on) opt_apply_core original || fail "$OPT_ERR"
            OPT_WAS_ON=1; opt_log "suspended (original confs restored)" ;;
        *) opt_archive || fail "$OPT_ERR" ;;   # stale active (confs == original): nothing to resume
    esac
}
opt_resume() { # call AFTER the last sm*.conf edit; never fatal. Applies when it was on OR the user has not opted out
    if [ "$OPT_WAS_ON" != 1 ] && [ -e "$OPT_OPTOUT" ]; then
        opt_log "auto-apply skipped (user opted out)"
        DONE_NOTE="$DONE_NOTE\nService Optimizer is off (your choice)."
        return 0
    fi
    OPT_WAS_ON=0
    mkdir -p "$OPT_BASE" 2>/dev/null || :
    if ! opt_check_mount; then
        opt_log "auto-apply skipped: $OPT_ERR"
        DONE_NOTE="$DONE_NOTE\nService Optimizer not applied (unsupported firmware)."
        return 0
    fi
    if opt_prepare && opt_commit && opt_apply_core patched; then
        opt_log "resumed (regenerated from the new confs)"
        DONE_NOTE="$DONE_NOTE\n14 unused services disabled at startup (Optimizer)."
    else
        opt_log "resume FAILED ($OPT_ERR): optimizer switched off, all services stay enabled"
        opt_undo
        opt_archive || :
        DONE_NOTE="$DONE_NOTE\nService Optimizer could not be applied (all services stay enabled); run Optimizer: Enable later."
    fi
}
opt_off_for_uninstall() { # uninstall: services back on, active archived
    opt_suspend
    opt_archive || fail "$OPT_ERR"
    rm -f "$OPT_OPTOUT"
    [ "$OPT_WAS_ON" != 1 ] || OPT_NOTE="\nService Optimizer was turned off (all services run again)."
}

opt_run() { # MODE=optimizer: toggle by current state
    ui_stage 0 "Checking system"
    opt_preflight
    ui_fix
    ui_stage 1 "Updating services"
    case "$(opt_state)" in
        on) opt_disable ;;
        *) opt_enable ;;
    esac
    ui_fix
    log "optimizer finished"
}
