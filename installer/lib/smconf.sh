#!/bin/sh
# Framework module: shared editing of /jci/sm/sm.conf + sm_WCP.conf by MORE THAN ONE package.
# The CMU Service Optimizer (package "optimizer": sets autorun="no" for 14 unused services) is a LAYER ON TOP of the
# confs that other packages edit (nav adds its services/hooks). A byte snapshot of the confs would stop matching after
# any other package edit, so every package that edits sm*.conf wraps ALL its edits like this:
#     smconf_preflight    # (before any change) unrecognised optimizer state -> refuse, nothing changed
#     smconf_begin        # (before the first edit) optimizer ON -> the verified ORIGINAL confs are put back
#     ... edit sm.conf / sm_WCP.conf ...
#     smconf_commit       # (after the last edit) optimizer was ON -> rebuild original/patched from the NEW confs
#                         # and apply patched again; a no-op when the optimizer is not active. Never fatal.
#     smconf_undo         # rolls back a half-done commit (cleanup() calls it)
# The rebuild uses the optimizer tool (recipe + smedit.awk) saved on the car in $OPT_BASE/tool (installed by the
# optimizer package, checksum-verified); if that is missing/mismatched the USB copy of the optimizer package is used
# (and re-seeds tool/); if neither exists the optimizer is switched off (conf without the layer, active/ archived) and
# OPT_NOTE tells the user how to re-enable it. State format (shared with the standalone "CMU Service Optimizer"):
# $OPT_BASE/active/{original,patched}.<conf> + checksums.md5, update.log, restored.XXXX/backup, tool/.
# Sourced by installer/run.sh (functions/variables only; no side effects at load time; helpers prefixed opt_).
# Functions with a *_core suffix or opt_prepare/opt_commit/opt_archive return 1 and set OPT_ERR (never exit);
# smconf_begin/smconf_preflight are fatal (fail); smconf_commit is never fatal.
OPT_BASE=/data_persist/cmu-service-trim
OPT_ACTIVE="$OPT_BASE/active"
OPT_LOG="$OPT_BASE/update.log"
OPT_CONF=/jci/sm
OPT_FILES="sm.conf sm_WCP.conf"
OPT_TOOL="$OPT_BASE/tool"
OPT_ERR=""; OPT_ROLLBACK=""; OPT_STAGING=""; OPT_PREPARE=""; OPT_WAS_ON=0; OPT_WANT=0; OPT_APPLIED=0; OPT_STATE=off; OPT_NOTE=""; OPTDIR=""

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

opt_tool_seed() { # opt_tool_seed <dir with recipe + smedit.awk>: atomically (re)create $OPT_TOOL with its own checksums.txt
    mkdir -p "$OPT_BASE" 2>/dev/null || { opt_err 'Cannot create the optimizer directory.'; return 1; }
    _ts=$(mktemp -d "$OPT_BASE/.tool.XXXXXX") || { opt_err 'Cannot stage the optimizer tool.'; return 1; }
    cp "$1/recipe" "$1/smedit.awk" "$_ts/" &&
        (cd "$_ts" && { md5sum recipe smedit.awk; ls -ln recipe smedit.awk; } | awk 'NF==2 { m[$2]=$1 } NF>=9 { print m[$NF], $5, $NF }' > checksums.txt) &&
        pkg_check_dir "$_ts" recipe smedit.awk || { rm -rf "$_ts"; opt_err 'Cannot save the optimizer tool.'; return 1; }
    rm -rf "$OPT_TOOL.old" 2>/dev/null
    if [ -d "$OPT_TOOL" ]; then mv "$OPT_TOOL" "$OPT_TOOL.old" || { rm -rf "$_ts"; opt_err 'Cannot replace the optimizer tool.'; return 1; }; fi
    mv "$_ts" "$OPT_TOOL" || { [ ! -d "$OPT_TOOL.old" ] || mv "$OPT_TOOL.old" "$OPT_TOOL"; rm -rf "$_ts"; opt_err 'Cannot save the optimizer tool.'; return 1; }
    rm -rf "$OPT_TOOL.old" 2>/dev/null
    sync
    opt_log "tool saved to $OPT_TOOL"
    return 0
}
opt_tool_pick() { # sets OPTDIR to a VERIFIED dir with recipe + smedit.awk: on-car tool/ first, else the USB optimizer package (re-seeds tool/)
    OPTDIR=""
    if pkg_check_dir "$OPT_TOOL" recipe smedit.awk; then OPTDIR="$OPT_TOOL"; return 0; fi
    opt_log "on-car tool unusable (${PKG_ERR:-missing})"
    if pkg_check_dir "$PKGDIR/optimizer" recipe smedit.awk; then
        OPTDIR="$PKGDIR/optimizer"
        opt_tool_seed "$OPTDIR" || opt_log "tool re-seed failed: $OPT_ERR"
        return 0
    fi
    opt_err 'The optimizer tool (recipe) is missing or damaged on the car and on the USB drive.'
    return 1
}

smconf_state() { opt_state; }
smconf_undo() { opt_undo; }
smconf_preflight() { # refuse BEFORE changing anything when the optimizer state is unrecognised
    [ "$(opt_state)" != foreign ] || fail "$(opt_foreign_msg)"
}

smconf_begin() { # call BEFORE the first sm*.conf edit: state on -> original confs back (verified); remembered in OPT_WAS_ON
    OPT_WAS_ON=0
    OPT_STATE=$(opt_state)
    case "$OPT_STATE" in
        foreign) fail "$(opt_foreign_msg)" ;;
        on) opt_apply_core original || fail "$OPT_ERR"
            OPT_WAS_ON=1; opt_log "layer lifted (original confs restored)" ;;
        *) opt_archive || fail "$OPT_ERR" ;;   # stale active (confs == original): nothing to rebuild
    esac
}
smconf_commit() { # call AFTER the last sm*.conf edit; never fatal. Rebuilds the layer when it was ON (or OPT_WANT=1: optimizer install)
    OPT_APPLIED=0
    if [ "$OPT_WAS_ON" != 1 ] && [ "$OPT_WANT" != 1 ]; then return 0; fi
    mkdir -p "$OPT_BASE" 2>/dev/null || :
    if opt_check_mount && opt_tool_pick && opt_prepare && opt_commit && opt_apply_core patched; then
        OPT_APPLIED=1
        opt_log "layer rebuilt from the new confs ($OPTDIR)"
        OPT_NOTE="$OPT_NOTE\n14 unused services stay disabled at startup (Service Optimizer re-applied)."
    else
        opt_log "rebuild FAILED ($OPT_ERR): optimizer switched off, all services stay enabled"
        opt_undo
        opt_archive || :
        OPT_NOTE="$OPT_NOTE\nService Optimizer was turned off ($OPT_ERR). Install the Service Optimizer package again to re-enable it."
    fi
    OPT_WAS_ON=0; OPT_WANT=0
}
smconf_dryrun() { # smconf_dryrun <dir with recipe + smedit.awk>: can the confs be edited safely? (read-only; rc 1 + OPT_ERR)
    opt_check_mount || return 1
    _dr=$(mktemp -d /tmp/smconf-dry.XXXXXX) || { opt_err 'Cannot create a temporary directory.'; return 1; }
    _dro=$(opt_state)
    for _n in $OPT_FILES; do
        _drs="$OPT_CONF/$_n"; [ "$_dro" != on ] || _drs="$OPT_ACTIVE/original.$_n"
        awk -v RECIPE="$1/recipe" -f "$1/smedit.awk" "$_drs" "$_drs" > "$_dr/p.$_n" 2>> "$_dr/err" &&
            awk -v MODE=check -v RECIPE="$1/recipe" -f "$1/smedit.awk" "$_dr/p.$_n" >> "$_dr/err" 2>&1 ||
            { opt_log "dry run: $(head -c 300 "$_dr/err" 2>/dev/null)"; rm -rf "$_dr"; opt_err "Cannot safely edit $_n."; return 1; }
    done
    rm -rf "$_dr"
    return 0
}
smconf_optimizer_remove() { # optimizer uninstall: ON -> original confs back (verified), active archived, tool/ removed. Fatal on error.
    smconf_begin
    opt_archive || fail "$OPT_ERR"
    rm -rf "$OPT_TOOL" "$OPT_TOOL.old" 2>/dev/null || :
    [ "$OPT_WAS_ON" != 1 ] || OPT_NOTE="$OPT_NOTE\nService Optimizer was turned off (all services run again)."
    OPT_WAS_ON=0
}
