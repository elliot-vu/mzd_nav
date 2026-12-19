#!/bin/sh
# CMU Service Optimizer engine (package "optimizer"): sets autorun="no" for 14 unused services in /jci/sm/sm.conf +
# sm_WCP.conf, keeping a verified original/patched pair. All optimizer knowledge lives HERE (the installer framework only
# speaks the generic layer protocol, see lib/smconf.sh). Sourced by the package (from $PKG_DIR) and by the registered
# layer (from /data_persist/installer-layers/optimizer, LAYER_DIR). Functions/variables only, prefix opt_.
# State format (shared with the standalone "CMU Service Optimizer"): $OPT_BASE/active/{original,patched}.<conf> +
# checksums.md5, update.log, restored.XXXX/backup.
# opt_prepare/opt_commit/opt_archive/opt_apply_core return 1 and set OPT_ERR (never exit).
OPT_BASE=/data_persist/cmu-service-trim
OPT_ACTIVE="$OPT_BASE/active"
OPT_LOG="$OPT_BASE/update.log"
OPT_CONF=/jci/sm
OPT_FILES="sm.conf sm_WCP.conf"
OPTDIR="${LAYER_DIR:-${PKG_DIR:-}}"      # directory holding recipe + smedit.awk (verified by whoever sourced us)
OPT_ERR=""; OPT_ROLLBACK=""; OPT_STAGING=""; OPT_PREPARE=""; OPT_WAS_ON=0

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

# Reconcile: the confs were edited outside the optimizer (another package changed some lines/blocks while the optimizer
# state was not registered), so active/{original,patched} no longer match them (state "foreign"). Rebuild the pair:
# new original = old original + the external edit (per line: a line that differs between patched and the current conf is
# taken from the current conf when the optimizer never touched it; whole-line inserts/deletes are re-aligned with a small
# look-ahead), then the recipe is run on it and MUST reproduce the current conf byte for byte (both confs). Otherwise
# nothing changes and the state stays foreign. Args: original, patched, current (in this order).
OPT_RECON_AWK='
FNR == 1 { fi++ }
fi == 1 { O[FNR] = $0; no = FNR; next }
fi == 2 { P[FNR] = $0; np = FNR; next }
{ C[FNR] = $0; nc = FNR }
function bad(m) { print "reconcile: " m " (patched line " i ", current line " j ")" > "/dev/stderr"; exit 1 }
END {
    W = 60
    # stage 1: align original -> patched (the optimizer edits lines in place and removes some lines): OC[p] = the removed
    # original lines before patched line p + the original text of p; OT = removed lines after the last patched line
    o = 1
    for (p = 1; p <= np; p++) {
        i = p; j = 0
        pre = ""; found = 0
        if (o <= no && O[o] == P[p]) found = 1
        else if (o <= no && (p == np ? o == no : (o < no && O[o + 1] == P[p + 1]))) found = 1
        else {
            for (d = 1; d <= W && o + d <= no && !found; d++)
                if (O[o + d] == P[p] && (p == np || (o + d < no && O[o + d + 1] == P[p + 1]))) found = 1
            if (!found) for (d = 1; d <= W && o + d <= no && !found; d++)
                if (p == np ? o + d == no : (o + d < no && O[o + d + 1] == P[p + 1])) found = 1
            if (found) { d--; for (m = 0; m < d; m++) pre = pre O[o + m] "\n"; o += d }
        }
        if (!found) bad("original and patched cannot be aligned")
        OC[p] = pre O[o]; o++
    }
    OT = ""; for (; o <= no; o++) OT = OT O[o] "\n"
    # stage 2: patched -> current (external edits): OC[i] == P[i] means the optimizer never touched that line
    i = 1; j = 1
    while (i <= np || j <= nc) {
        if (i > np) { print C[j]; j++; continue }
        if (j > nc) { if (OC[i] != P[i]) bad("an optimizer line was removed"); print OC[i]; i++; continue }
        if (P[i] == C[j]) { print OC[i]; i++; j++; continue }
        if (OC[i] == P[i] && (i == np ? j == nc : (j < nc && P[i + 1] == C[j + 1]))) { print C[j]; i++; j++; continue }
        ok = 0
        for (k = 1; k <= W && j + k <= nc && !ok; k++)
            if (C[j + k] == P[i] && (i == np || j + k == nc || C[j + k + 1] == P[i + 1])) ok = k
        if (ok) { for (m = 0; m < ok; m++) print C[j + m]; j += ok; continue }
        for (d = 1; d <= W && i + d <= np && !ok; d++)
            if (P[i + d] == C[j] && (i + d == np || j == nc || P[i + d + 1] == C[j + 1])) ok = d
        if (ok) { for (m = 0; m < ok; m++) if (OC[i + m] != P[i + m]) bad("an optimizer line was deleted"); i += ok; continue }
        bad("edit touches a line the optimizer modified, or cannot be aligned")
    }
    printf "%s", OT
}'
opt_reconcile() { # opt_reconcile [check]: foreign -> rebuild active/ (see above). "check" = verify only. rc 1 + OPT_ERR (nothing changed)
    _rk=${1:-}
    _orr() { if [ "$_rk" = check ]; then OPT_ERR="$1"; log "optimizer: reconcile check: $1"; return 1; else opt_err "$1"; fi; }   # check = read-only: no persistent log
    [ -d "$OPT_ACTIVE" ] && [ -f "$OPT_ACTIVE/checksums.md5" ] || { _orr 'No optimizer backup to rebuild.'; return 1; }
    (cd "$OPT_ACTIVE" && md5sum -c checksums.md5 >/dev/null 2>&1) ||
        { _orr 'The optimizer backup is damaged (checksum mismatch); it cannot be rebuilt.'; return 1; }
    opt_check_mount || return 1
    _rd=$(mktemp -d "$OPT_BASE/.recon.XXXXXX") || { _orr 'Cannot create a temporary directory.'; return 1; }
    for _n in $OPT_FILES; do
        [ -f "$OPT_CONF/$_n" ] && [ ! -L "$OPT_CONF/$_n" ] || { rm -rf "$_rd"; _orr "Missing or unexpected $_n."; return 1; }
        cp -p "$OPT_CONF/$_n" "$_rd/original.$_n" && cp -p "$OPT_CONF/$_n" "$_rd/patched.$_n" ||
            { rm -rf "$_rd"; _orr "Cannot create copies of $_n."; return 1; }
        awk "$OPT_RECON_AWK" "$OPT_ACTIVE/original.$_n" "$OPT_ACTIVE/patched.$_n" "$OPT_CONF/$_n" > "$_rd/original.$_n" 2> "$_rd/err" &&
            awk -v RECIPE="$OPTDIR/recipe" -f "$OPTDIR/smedit.awk" "$_rd/original.$_n" "$_rd/original.$_n" > "$_rd/patched.$_n" 2>> "$_rd/err" &&
            awk -v MODE=check -v RECIPE="$OPTDIR/recipe" -f "$OPTDIR/smedit.awk" "$_rd/patched.$_n" >> "$_rd/err" 2>&1 &&
            cmp -s "$_rd/patched.$_n" "$OPT_CONF/$_n" ||
            { log "optimizer: reconcile $_n: $(head -c 300 "$_rd/err" 2>/dev/null)"; rm -rf "$_rd"
              _orr "The edit made to $_n outside the optimizer cannot be reproduced safely."; return 1; }
    done
    if [ "$_rk" = check ]; then rm -rf "$_rd"; return 0; fi
    rm -f "$_rd/err"
    (cd "$_rd" && md5sum original.sm.conf original.sm_WCP.conf patched.sm.conf patched.sm_WCP.conf > checksums.md5) ||
        { rm -rf "$_rd"; _orr 'Cannot record backup checksums.'; return 1; }
    sync
    _oa=$(mktemp -d "$OPT_BASE/restored.XXXXXX") && mv "$OPT_ACTIVE" "$_oa/backup" ||
        { rm -rf "$_rd" "$_oa" 2>/dev/null; _orr 'Cannot archive the previous backup.'; return 1; }
    if ! mv "$_rd" "$OPT_ACTIVE"; then
        mv "$_oa/backup" "$OPT_ACTIVE" 2>/dev/null; rm -rf "$_rd" 2>/dev/null
        _orr 'Cannot activate the rebuilt backup.'; return 1
    fi
    sync
    opt_log "reconciled external edit (previous backup kept at $_oa/backup)"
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

opt_dryrun() { # can the confs be edited safely? (read-only; rc 1 + OPT_ERR)
    opt_check_mount || return 1
    _dr=$(mktemp -d /tmp/opt-dry.XXXXXX) || { opt_err 'Cannot create a temporary directory.'; return 1; }
    _dro=$(opt_state)
    for _n in $OPT_FILES; do
        _drs="$OPT_CONF/$_n"; [ "$_dro" != on ] || _drs="$OPT_ACTIVE/original.$_n"
        awk -v RECIPE="$OPTDIR/recipe" -f "$OPTDIR/smedit.awk" "$_drs" "$_drs" > "$_dr/p.$_n" 2>> "$_dr/err" &&
            awk -v MODE=check -v RECIPE="$OPTDIR/recipe" -f "$OPTDIR/smedit.awk" "$_dr/p.$_n" >> "$_dr/err" 2>&1 ||
            { opt_log "dry run: $(head -c 300 "$_dr/err" 2>/dev/null)"; rm -rf "$_dr"; opt_err "Cannot safely edit $_n."; return 1; }
    done
    rm -rf "$_dr"
    return 0
}

opt_suspend() { # layer suspend: state on -> verified original confs back (remembered in OPT_WAS_ON); off -> drop a stale active/
    OPT_WAS_ON=0
    case "$(opt_state)" in
        foreign) SMCONF_ERR="The Service Optimizer state does not match the current sm.conf (edited outside the optimizer). Nothing was changed. Check $OPT_LOG"; return 1 ;;
        on) opt_apply_core original || { SMCONF_ERR="$OPT_ERR"; return 1; }
            OPT_WAS_ON=1; opt_log "layer lifted (original confs restored)" ;;
        *) opt_archive || { SMCONF_ERR="$OPT_ERR"; return 1; } ;;
    esac
    return 0
}
opt_resume() { # layer resume: rebuild original/patched from the CURRENT confs and apply patched. Never fatal; rc 1 = optimizer turned off
    mkdir -p "$OPT_BASE" 2>/dev/null || :
    if opt_check_mount && opt_prepare && opt_commit && opt_apply_core patched; then
        opt_log "layer rebuilt from the new confs ($OPTDIR)"
        SMCONF_NOTE="$SMCONF_NOTE\n14 unused services stay disabled at startup (Service Optimizer re-applied)."
        OPT_WAS_ON=0
        return 0
    fi
    opt_log "rebuild FAILED ($OPT_ERR): optimizer switched off, all services stay enabled"
    opt_undo
    opt_archive || :
    SMCONF_NOTE="$SMCONF_NOTE\nService Optimizer was turned off ($OPT_ERR). Install the Service Optimizer package again to re-enable it."
    OPT_WAS_ON=0
    return 1
}
