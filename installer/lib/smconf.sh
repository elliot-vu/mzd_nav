#!/bin/sh
# Framework module: protocol for "layers" on top of /jci/sm/sm.conf + sm_WCP.conf. Knows NOTHING about any specific
# package. A layer is a feature that keeps a whole-file snapshot of the confs (so any other edit of the confs would make
# the snapshot stale). The layer's owning package registers it on the car; every package that edits sm*.conf by
# rewriting lines wraps ALL its edits:
#     smconf_preflight    # (before any change) layer state unrecognised / layer files damaged -> refuse, nothing changed
#     smconf_begin        # (before the first edit) each layer is SUSPENDED (confs back to the state without the layer)
#     ... edit sm.conf / sm_WCP.conf ...
#     smconf_commit       # (after the last edit) suspended layers RESUME on the NEW confs; never fatal; note in SMCONF_NOTE
#     smconf_undo         # rolls back a half-done commit (cleanup() calls it)
# Registry (on the car): /data_persist/installer-layers/<id>/  (id [a-z0-9]{1,12}) = layer.sh + the files it needs +
# checksums.txt (md5 size name, for EVERY file). Files are verified (one md5sum) BEFORE layer.sh is sourced. A layer.sh
# defines (LAYER_DIR = the directory it was loaded from; its first lines list its files as "# LAYER_FILES: a b c"):
#     layer_<id>_state    prints off|on|foreign
#     layer_<id>_suspend  rc 0 ok (layer on -> original confs back); rc 1 + SMCONF_ERR = failed (framework fails)
#     layer_<id>_resume   rebuild the layer on the current confs; rc 0 applied, rc 1 not applied (sets SMCONF_NOTE)
#     layer_<id>_undo     roll back a half-done resume (no-op when nothing pending)
# Optional: layer_<id>_reconcile [check]  state foreign (confs edited outside the installer) -> rebuild the layer's snapshot
# so it includes that edit; "check" = read-only "would it work?" (rc 0/1), without = apply. Used by preflight/begin.
# Layers of USB packages (<usb>/<id>/layer.sh, verified) that are active on the car but not registered are taken from the
# USB and registered at smconf_begin; a verified USB copy that differs from the registered one replaces it likewise.
# A damaged/mismatching layer on the car is refused at smconf_preflight unless the USB drive has a package with the
# same id whose layer.sh verifies; that copy is used and the layer is registered again at smconf_begin.
# Sourced by installer/run.sh (functions/variables only; no side effects at load time).
LAYER_BASE=/data_persist/installer-layers
SMCONF_ERR=""; SMCONF_NOTE=""; SMCONF_READY=""; SMCONF_IDS=""; SMCONF_USB=""; SMCONF_SUSP=""; SMCONF_WANT=""; SMCONF_APPLIED=""

smconf_layer_files() { # smconf_layer_files <dir>: names listed in <dir>/checksums.txt (3rd column)
    awk 'NF>=3 { print $3 }' "$1/checksums.txt" 2>/dev/null
}
smconf_layer_ok() { # smconf_layer_ok <dir>: layer.sh + every listed file verified against <dir>/checksums.txt. rc 1 + PKG_ERR
    _lk_n=$(smconf_layer_files "$1")
    case " $(echo $_lk_n) " in *" layer.sh "*) ;; *) PKG_ERR="${1##*/}: layer.sh not listed"; return 1 ;; esac
    # shellcheck disable=SC2086
    pkg_check_dir "$1" $_lk_n
}
smconf_usb_ok() { # smconf_usb_ok <id>: the USB package <id> carries a layer.sh whose listed files verify. rc 1 = no/bad
    [ -d "$PKGDIR/$1" ] && [ -f "$PKGDIR/$1/layer.sh" ] && pkg_check_dir "$PKGDIR/$1" layer.sh || return 1
    _uf=$(sed -n 's/^# LAYER_FILES: //p' "$PKGDIR/$1/layer.sh" | head -n 1)
    [ -n "$_uf" ] || return 1
    # shellcheck disable=SC2086
    pkg_check_dir "$PKGDIR/$1" $_uf
}
smconf_usb_newer() { # smconf_usb_newer <id>: the USB copy of layer <id> differs from the one registered on the car (one awk)
    [ "$(awk 'NR==FNR { if (NF >= 3) m[$3]=$1; next } NF >= 3 { if (!($3 in m) || m[$3] != $1) d=1 } END { print d ? "diff" : "same" }' \
        "$PKGDIR/$1/checksums.txt" "$LAYER_BASE/$1/checksums.txt" 2>/dev/null)" = diff ]
}
smconf_source() { # smconf_source <id> <dir>: source layer.sh from <dir>; rc 1 + SMCONF_ERR when the protocol is not implemented
    LAYER_DIR="$2"
    . "$2/layer.sh"
    command -v "layer_${1}_state" >/dev/null 2>&1 && command -v "layer_${1}_suspend" >/dev/null 2>&1 &&
        command -v "layer_${1}_resume" >/dev/null 2>&1 && command -v "layer_${1}_undo" >/dev/null 2>&1 ||
        { SMCONF_ERR="Layer $1 does not implement the layer protocol."; return 1; }
}
smconf_load() { # verify + source every layer (once per run): registered ones (a newer valid USB copy wins) + unregistered
    # USB-package layers whose state is not off (so a package that edits sm*.conf is protected even when the layer was never
    # registered on the car). USB-sourced layers are listed in SMCONF_USB and registered at smconf_begin. rc 1 + SMCONF_ERR
    [ -z "$SMCONF_READY" ] || return 0
    SMCONF_IDS=""; SMCONF_USB=""
    for _ld in "$LAYER_BASE"/*/; do
        [ -d "$_ld" ] || continue
        _lid=$(basename "$_ld")
        case "$_lid" in
            ''|*[!a-z0-9]*) SMCONF_ERR="Unexpected entry in $LAYER_BASE: $_lid"; return 1 ;;
        esac
        [ "${#_lid}" -le 12 ] || { SMCONF_ERR="Unexpected entry in $LAYER_BASE: $_lid"; return 1; }
        _lsrc="$LAYER_BASE/$_lid"; _lwhy=""
        if [ -L "$_lsrc" ] || ! smconf_layer_ok "$_lsrc"; then
            _lwhy="${PKG_ERR:-not a plain directory}"
        elif [ -f "$PKGDIR/$_lid/layer.sh" ] && smconf_usb_newer "$_lid" && smconf_usb_ok "$_lid"; then
            log "smconf: layer $_lid on the USB drive differs from the saved one; using the USB copy"
            _lsrc="$PKGDIR/$_lid"; SMCONF_USB="$SMCONF_USB $_lid"
        fi
        if [ -n "$_lwhy" ]; then
            if smconf_usb_ok "$_lid"; then
                log "smconf: layer $_lid on the car unusable ($_lwhy); using the copy on the USB drive"
                _lsrc="$PKGDIR/$_lid"; SMCONF_USB="$SMCONF_USB $_lid"
            else
                SMCONF_ERR="The saved '$_lid' add-on on the car is missing or damaged ($_lwhy) and the USB drive has no valid copy. Nothing was changed."
                return 1
            fi
        fi
        smconf_source "$_lid" "$_lsrc" || return 1
        SMCONF_IDS="$SMCONF_IDS $_lid"
    done
    for _lp in "$PKGDIR"/*/layer.sh; do
        [ -f "$_lp" ] || continue
        _lid=$(basename "$(dirname "$_lp")")
        case "$_lid" in ''|_*|.*|*[!a-z0-9]*) continue ;; esac
        case " $SMCONF_IDS " in *" $_lid "*) continue ;; esac
        smconf_usb_ok "$_lid" || { log "smconf: USB layer $_lid skipped ($PKG_ERR)"; continue; }
        smconf_source "$_lid" "$PKGDIR/$_lid" || return 1
        [ "$("layer_${_lid}_state")" != off ] || continue
        log "smconf: layer $_lid is active on the car but not registered; taking it from the USB package"
        SMCONF_IDS="$SMCONF_IDS $_lid"; SMCONF_USB="$SMCONF_USB $_lid"
    done
    SMCONF_READY=1
    return 0
}
smconf_foreign() { # smconf_foreign <id> [apply]: layer state foreign -> is it recoverable (optional layer_<id>_reconcile [check])? rc 0 = ok
    command -v "layer_${1}_reconcile" >/dev/null 2>&1 || return 1
    if [ "${2:-}" = apply ]; then "layer_${1}_reconcile"; else "layer_${1}_reconcile" check; fi
}

smconf_register() { # smconf_register <id> <srcdir> [file...]: (re)install the layer atomically on the car. rc 1 + SMCONF_ERR
    _rg=$1; _rs=$2; shift 2
    case "$_rg" in ''|*[!a-z0-9]*) SMCONF_ERR="Invalid layer id"; return 1 ;; esac
    [ $# -gt 0 ] || set -- $(sed -n 's/^# LAYER_FILES: //p' "$_rs/layer.sh" 2>/dev/null | head -n 1)
    [ $# -gt 0 ] || { SMCONF_ERR="Layer $_rg lists no files"; return 1; }
    pkg_check_dir "$_rs" "$@" || { SMCONF_ERR="Layer $_rg files failed verification: $PKG_ERR"; return 1; }
    mkdir -p "$LAYER_BASE" 2>/dev/null || { SMCONF_ERR="Cannot create $LAYER_BASE"; return 1; }
    _rt=$(mktemp -d "$LAYER_BASE/.stage.XXXXXX") || { SMCONF_ERR="Cannot stage layer $_rg"; return 1; }
    for _rf in "$@"; do cp "$_rs/$_rf" "$_rt/$_rf" || { rm -rf "$_rt"; SMCONF_ERR="Cannot copy layer $_rg"; return 1; }; done
    (cd "$_rt" && { md5sum "$@"; ls -ln "$@"; } | awk 'NF==2 { m[$2]=$1 } NF>=9 { print m[$NF], $5, $NF }' > checksums.txt) &&
        smconf_layer_ok "$_rt" || { rm -rf "$_rt"; SMCONF_ERR="Cannot save layer $_rg"; return 1; }
    rm -rf "$LAYER_BASE/.old.$_rg" 2>/dev/null
    if [ -e "$LAYER_BASE/$_rg" ]; then mv "$LAYER_BASE/$_rg" "$LAYER_BASE/.old.$_rg" || { rm -rf "$_rt"; SMCONF_ERR="Cannot replace layer $_rg"; return 1; }; fi
    mv "$_rt" "$LAYER_BASE/$_rg" || { [ ! -e "$LAYER_BASE/.old.$_rg" ] || mv "$LAYER_BASE/.old.$_rg" "$LAYER_BASE/$_rg"; rm -rf "$_rt"; SMCONF_ERR="Cannot save layer $_rg"; return 1; }
    rm -rf "$LAYER_BASE/.old.$_rg" 2>/dev/null
    sync
    SMCONF_READY=""    # registry changed: reload on next use
    log "smconf: layer $_rg registered"
    return 0
}
smconf_unregister() { # smconf_unregister <id>
    rm -rf "$LAYER_BASE/$1" "$LAYER_BASE/.old.$1" 2>/dev/null
    rmdir "$LAYER_BASE" 2>/dev/null || :
    SMCONF_READY=""
    log "smconf: layer $1 unregistered"
}
smconf_want() { SMCONF_WANT="$SMCONF_WANT $1"; }   # resume layer <id> at smconf_commit even if it was off (its own package installs it)
smconf_applied() { case " $SMCONF_APPLIED " in *" $1 "*) return 0 ;; esac; return 1; }   # did layer <id> resume OK at the last commit?

smconf_state() { # aggregate: foreign > on > off ("unknown" when the registry cannot be loaded). Read-only.
    smconf_load || { echo unknown; return 0; }
    _ss=off
    for _si in $SMCONF_IDS; do
        case "$("layer_${_si}_state")" in foreign) echo foreign; return 0 ;; on) _ss=on ;; esac
    done
    echo "$_ss"
}
smconf_preflight() { # refuse BEFORE changing anything: layer files damaged or its state unrecognised
    smconf_load || fail "$SMCONF_ERR"
    for _pi in $SMCONF_IDS; do
        [ "$("layer_${_pi}_state")" != foreign ] || smconf_foreign "$_pi" ||
            fail "The '$_pi' add-on state does not match the current sm.conf (edited outside the installer) and cannot be rebuilt. Nothing was changed."
    done
}
smconf_begin() { # call BEFORE the first sm*.conf edit: every layer suspended (verified original confs back)
    SMCONF_SUSP=""; SMCONF_APPLIED=""; SMCONF_ERR=""
    smconf_load || fail "$SMCONF_ERR"
    for _bi in $SMCONF_IDS; do
        [ "$("layer_${_bi}_state")" != foreign ] || { smconf_foreign "$_bi" apply && [ "$("layer_${_bi}_state")" != foreign ]; } ||
            fail "The '$_bi' add-on state does not match the current sm.conf and cannot be rebuilt. Nothing was changed."
    done
    for _bi in $SMCONF_USB; do
        smconf_register "$_bi" "$PKGDIR/$_bi" || log "smconf: layer $_bi re-register failed: $SMCONF_ERR"
    done
    for _bi in $SMCONF_IDS; do
        _bs=$("layer_${_bi}_state")
        "layer_${_bi}_suspend" || fail "$SMCONF_ERR"
        [ "$_bs" != on ] || SMCONF_SUSP="$SMCONF_SUSP $_bi"
    done
}
smconf_commit() { # call AFTER the last sm*.conf edit; never fatal
    SMCONF_APPLIED=""
    smconf_load || { log "smconf: commit skipped: $SMCONF_ERR"; return 0; }
    for _ci in $SMCONF_IDS; do
        case " $SMCONF_SUSP $SMCONF_WANT " in *" $_ci "*) ;; *) continue ;; esac
        if "layer_${_ci}_resume"; then SMCONF_APPLIED="$SMCONF_APPLIED $_ci"; fi
    done
    SMCONF_SUSP=""; SMCONF_WANT=""
    return 0
}
smconf_undo() { # roll back half-done resumes (cleanup() calls it)
    [ -n "$SMCONF_READY" ] || return 0
    for _ui in $SMCONF_IDS; do "layer_${_ui}_undo"; done
}
