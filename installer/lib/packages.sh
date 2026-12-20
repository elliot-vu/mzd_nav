#!/bin/sh
# Package registry + home page / classic package picker. Sourced by installer/run.sh (definitions only; no side
# effects at load time). Do not run directly.
#
# Packages live in installer/packages/<id>/ (next to run.sh on the USB):
#   package.conf   manifest = DATA (parsed with `read`, never sourced): api=1 id= title= desc= [version= build= order=
#                  actions= probe= firmware= reboot= install_desc= uninstall_desc= logs_desc= uninstall_confirm=]
#   package.sh     code: defines pkg_<id>_install / _uninstall / _logs (per `actions`) and optional pkg_<id>_preflight.
#                  Sourced ONLY when the package is opened (PKG_ID / PKG_DIR are set first). After the open sets APP
#                  ($PKG_DIR/app) and SUMS, an optional pkg_<id>_load verifies (pkg_check_dir) and sources the
#                  package's own modules; failure = package refused, nothing changed.
#   checksums.txt  "md5 size relpath" for every file of the package except itself
# To add a package: copy installer/packages/_template, edit package.conf, write the functions, `make checksums`.
# Directories starting with `_` or `.` are ignored. Max 16 packages. A broken package (missing file, checksum
# mismatch, bad conf, id != dir name, api != 1, wrong firmware) still gets a row but DISABLED with a short reason.
# Versions: `version=` is hand-maintained (dotted numeric, 1-4 parts; bump it when the package changes), `build=` is
# written by `make checksums` (hash of the package content without package.conf; a change with a forgotten version bump
# still shows as an update). On a successful install the framework records "version|build" in
# $PKG_STATE_DIR/<id> (removed after preflight and on uninstall); the home row compares it with the USB package:
# upd = "" (not installed) | current | update | older. Pure builtins, no spawn.
# The scan spawns only ONE md5sum + ONE awk for all packages (each spawn costs ~0.3 s on the car); the status
# ("Installed") comes from `probe=` paths via the `[ -e ]` builtin; a package's payload is verified by the package.
PKGDIR="$MYDIR/packages"
PKG_STATE_DIR=/data_persist/installer-state; PKG_STATES_LOGGED=0
PKG_MAX=16
PKG_IDS=""; PKG_N=0; PKG_VALID=0
FEAT_LINES=""; FEATURE=""
PKG_ERR=""; PKG_ID=""; PKG_DIR=""; PK_ACTIONS=""; PK_REBOOT=""; PK_LINES=""; PKG_REBOOT=0; PG=""; PKG_LOADED=""

pkg_set() { eval "P_${1}_${2}=\$3"; }
pkg_get() { eval "PG=\${P_${1}_${2}:-}"; }
pkg_idok() { case "$1" in ''|*[!a-z0-9]*) return 1 ;; esac; [ "${#1}" -le 12 ]; }
pkg_fail() { # pkg_fail <id> <short reason>: first reason wins
    pkg_get "$1" ok; [ "$PG" = 1 ] || return 0
    pkg_set "$1" ok 0; pkg_set "$1" why "$2"
    log "packages: $1 disabled: $2"
}
pkg_flat() { # PG := $1 without '|' (status-file field separator); no spawn
    PG=$1
    while :; do case "$PG" in *'|'*) PG="${PG%%|*}/${PG#*|}" ;; *) break ;; esac; done
}
pkg_words_in() { # pkg_words_in "<words>" "<allowed words>": every word allowed
    for _pw in $1; do case " $2 " in *" $_pw "*) ;; *) return 1 ;; esac; done
    return 0
}
pkg_fw_ok() { # firmware= : any listed word must occur in /jci/version.ini (builtin read loop)
    [ -n "$1" ] || return 0
    [ -r /jci/version.ini ] || return 1
    while IFS= read -r _pl || [ -n "$_pl" ]; do
        for _pw in $1; do case "$_pl" in *"$_pw"*) return 0 ;; esac; done
    done < /jci/version.ini
    return 1
}
pkg_parse() { # pkg_parse <dir id>: fill P_<id>_* from package.conf and validate it (no process spawned)
    _pf="$PKGDIR/$1"; _pbad=0
    pkg_set "$1" ok 1; pkg_set "$1" why ""
    for _px in package.conf package.sh checksums.txt; do
        [ -f "$_pf/$_px" ] && [ -s "$_pf/$_px" ] && [ -r "$_pf/$_px" ] || { pkg_fail "$1" "Missing $_px"; return 0; }
    done
    while IFS= read -r _line || [ -n "$_line" ]; do
        case "$_line" in ''|'#'*) continue ;; esac
        case "$_line" in *[[:cntrl:]]*) _pbad=1; break ;; esac
        [ "${#_line}" -le 256 ] || { _pbad=1; break; }
        case "$_line" in *=*) ;; *) continue ;; esac
        _pk=${_line%%=*}; _pv=${_line#*=}
        case "$_pk" in
            probe) pkg_get "$1" probe; pkg_set "$1" probe "${PG:+$PG }$_pv" ;;   # may repeat (lines are capped at 256)
            api|id|title|desc|version|build|order|actions|probe|firmware|reboot|install_desc|uninstall_desc|logs_desc|uninstall_confirm)
                pkg_set "$1" "$_pk" "$_pv" ;;
        esac
    done < "$_pf/package.conf"
    [ "$_pbad" = 0 ] || { pkg_fail "$1" "Invalid package.conf"; return 0; }
    pkg_get "$1" api
    case "$PG" in
        1) ;;
        ''|*[!0-9]*) pkg_fail "$1" "Invalid package.conf"; return 0 ;;
        *) pkg_fail "$1" "Needs a newer installer"; return 0 ;;
    esac
    pkg_get "$1" id; [ "$PG" = "$1" ] || { pkg_fail "$1" "Id does not match folder"; return 0; }
    pkg_get "$1" title; [ -n "$PG" ] || { pkg_fail "$1" "Invalid package.conf"; return 0; }
    pkg_get "$1" desc; [ -n "$PG" ] || { pkg_fail "$1" "Invalid package.conf"; return 0; }
    pkg_get "$1" order
    case "$PG" in '') pkg_set "$1" order 100 ;; *[!0-9]*) pkg_fail "$1" "Invalid package.conf"; return 0 ;; *) [ "${#PG}" -le 6 ] || { pkg_fail "$1" "Invalid package.conf"; return 0; } ;; esac
    pkg_get "$1" actions
    [ -n "$PG" ] && pkg_words_in "$PG" "install uninstall logs" || { pkg_fail "$1" "Invalid actions"; return 0; }
    _pa=$PG
    pkg_get "$1" reboot
    pkg_words_in "$PG" "$_pa" || { pkg_fail "$1" "Invalid reboot list"; return 0; }
    pkg_get "$1" firmware
    pkg_fw_ok "$PG" || { pkg_fail "$1" "Unsupported firmware"; return 0; }
    return 0
}
pkg_verify() { # pkg_verify <ids...>: package.conf + package.sh md5 vs checksums.txt, ONE md5sum + ONE awk; prints bad ids
    [ "$HAVE_MD5" = 1 ] && [ $# -gt 0 ] || return 0
    _pvf=""; _pvc=""
    for _pi in "$@"; do _pvf="$_pvf $_pi/package.conf $_pi/package.sh"; _pvc="$_pvc $_pi/checksums.txt"; done
    (cd "$PKGDIR" && $NICE md5sum $_pvf 2>/dev/null | awk -v ids="$*" -v cks="$_pvc" '
        BEGIN { n = split(cks, C, " ")
                for (i = 1; i <= n; i++) { split(C[i], p, "/"); while ((getline l < C[i]) > 0) { split(l, a, " "); m[p[1] "/" a[3]] = a[1] } close(C[i]) } }
        { if ($1 == m[$2]) good[substr($2, 1, index($2, "/") - 1)]++ }
        END { n = split(ids, I, " "); for (i = 1; i <= n; i++) if (good[I[i]] != 2) print I[i] }')
}
pkg_scan() { # fills PKG_IDS (sorted by order, then id), P_<id>_*, PKG_N, PKG_VALID
    PKG_IDS=""; PKG_N=0; PKG_VALID=0; _pall=""
    for _pd in "$PKGDIR"/*/; do
        [ -d "$_pd" ] || continue
        _pn=${_pd%/}; _pn=${_pn##*/}
        case "$_pn" in _*|.*) continue ;; esac
        pkg_idok "$_pn" || { log "packages: ignoring folder '$_pn' (id must be [a-z0-9]{1,12})"; continue; }
        if [ "$PKG_N" -ge "$PKG_MAX" ]; then log "packages: more than $PKG_MAX packages; ignoring '$_pn' and the rest"; break; fi
        PKG_N=$((PKG_N + 1)); _pall="$_pall $_pn"
        pkg_parse "$_pn"
    done
    set -f
    _pchk=""
    for _pn in $_pall; do pkg_get "$_pn" ok; [ "$PG" != 1 ] || _pchk="$_pchk $_pn"; done
    for _pn in $(pkg_verify $_pchk); do pkg_fail "$_pn" "Checksum mismatch"; done
    # stable insertion sort by integer order (the glob already gave id order)
    for _pn in $_pall; do
        pkg_get "$_pn" ok; [ "$PG" != 1 ] || PKG_VALID=$((PKG_VALID + 1))
        pkg_get "$_pn" order; _po=${PG:-100}
        _pnew=""; _pins=0
        for _pe in $PKG_IDS; do
            pkg_get "$_pe" order
            if [ "$_pins" = 0 ] && [ "$_po" -lt "${PG:-100}" ]; then _pnew="$_pnew $_pn"; _pins=1; fi
            _pnew="$_pnew $_pe"
        done
        [ "$_pins" = 1 ] || _pnew="$_pnew $_pn"
        PKG_IDS=${_pnew# }
    done
    set +f
    log "packages: $PKG_N found, $PKG_VALID usable: $PKG_IDS"
}
pkg_valid() { # pkg_valid <id>: registered AND usable
    pkg_idok "$1" || return 1
    for _pv2 in $PKG_IDS; do
        if [ "$_pv2" = "$1" ]; then pkg_get "$1" ok; [ "$PG" = 1 ]; return $?; fi
    done
    return 1
}
pkg_on() { # installed? = any probe path exists (builtin test only)
    pkg_get "$1" probe
    set -f; _pr=1
    for _pp in $PG; do [ -e "$_pp" ] && { _pr=0; break; }; done
    set +f
    return $_pr
}
pkg_first() { for _pf1 in $PKG_IDS; do pkg_valid "$_pf1" && { PG=$_pf1; return 0; }; done; PG=""; return 1; }
pkg_ids_joined() { _pj=""; for _pi in $PKG_IDS; do _pj="${_pj:+$_pj|}$_pi"; done; printf '%s' "$_pj"; }
pkg_ver_ok() { # dotted numeric, 1..4 parts of 1..9 digits (builtins only)
    case "$1" in ''|.*|*.|*..*|*[!0-9.]*) return 1 ;; esac
    _vr=$1; _vn=0
    while :; do
        _vp=${_vr%%.*}; [ "${#_vp}" -le 9 ] || return 1
        _vn=$((_vn + 1))
        case "$_vr" in *.*) _vr=${_vr#*.} ;; *) break ;; esac
    done
    [ "$_vn" -le 4 ]
}
pkg_ver_cmp() { # VC := -1|0|1 comparing dotted numeric $1 with $2 (3.10 > 3.9, 1.0 == 1; zeros stripped, never octal)
    _va=$1; _vb=$2; VC=0
    while [ -n "$_va" ] || [ -n "$_vb" ]; do
        case "$_va" in *.*) _vx=${_va%%.*}; _va=${_va#*.} ;; *) _vx=$_va; _va="" ;; esac
        case "$_vb" in *.*) _vy=${_vb%%.*}; _vb=${_vb#*.} ;; *) _vy=$_vb; _vb="" ;; esac
        while [ "${#_vx}" -gt 1 ] && [ "${_vx#0}" != "$_vx" ]; do _vx=${_vx#0}; done
        while [ "${#_vy}" -gt 1 ] && [ "${_vy#0}" != "$_vy" ]; do _vy=${_vy#0}; done
        [ -n "$_vx" ] || _vx=0
        [ -n "$_vy" ] || _vy=0
        if [ "$_vx" -lt "$_vy" ]; then VC=-1; return 0; fi
        if [ "$_vx" -gt "$_vy" ]; then VC=1; return 0; fi
    done
    return 0
}
pkg_rec_read() { # RV / RB := installed version / build from $PKG_STATE_DIR/<id> ("version|build"); junk = no record
    RV=""; RB=""
    [ -f "$PKG_STATE_DIR/$1" ] || return 1
    _rl=""; read -r _rl < "$PKG_STATE_DIR/$1" 2>/dev/null || :
    case "$_rl" in *'|'*) ;; *) return 1 ;; esac
    _rv=${_rl%%|*}; _rb=${_rl#*|}
    case "$_rv" in ''|*[!A-Za-z0-9._-]*) return 1 ;; esac
    [ "${#_rv}" -le 40 ] || return 1
    case "$_rb" in *[!0-9a-f]*) return 1 ;; esac
    [ "${#_rb}" -le 16 ] || return 1
    RV=$_rv; RB=$_rb
    return 0
}
pkg_vdisp() { case "$1" in [0-9]*) printf %s "v$1" ;; *) printf %s "$1" ;; esac; }   # display only (never stored/compared)
pkg_state_calc() { # pkg_state_calc <id>: P_<id>_upd ("" | current | update | older), P_<id>_iver; PG := row status text
    _sv=""; _sb=""; _su=""; _si=""
    pkg_get "$1" version; _sv=$PG
    pkg_get "$1" build; _sb=$PG
    if ! pkg_on "$1"; then
        pkg_set "$1" upd ""; pkg_set "$1" iver ""
        PG="Not installed${_sv:+ - $(pkg_vdisp "$_sv")}"; return 0
    fi
    if pkg_rec_read "$1"; then
        _si=$RV
        if [ "$_si" = "$_sv" ]; then VC=0
        elif pkg_ver_ok "$_si" && pkg_ver_ok "$_sv"; then pkg_ver_cmp "$_sv" "$_si"
        else VC=2; fi   # non-numeric on either side: different strings = update (fail soft)
        case "$VC" in
            0) if [ -z "$_sb" ] || [ "$RB" = "$_sb" ]; then _su=current; PG="Up to date - $(pkg_vdisp "$_sv")"
               else _su=update; PG="Update - $(pkg_vdisp "$_sv") (new build)"; fi ;;
            -1) _su=older; PG="Newer installed - $(pkg_vdisp "$_si")" ;;
            *) _su=update; PG="Update - $(pkg_vdisp "$_si") to $(pkg_vdisp "$_sv")" ;;
        esac
    else
        _su=update; PG="Update${_sv:+ - $(pkg_vdisp "$_sv")}"
    fi
    pkg_set "$1" upd "$_su"; pkg_set "$1" iver "$_si"
}
pkg_status_text() { # PG := short status for the row
    pkg_get "$1" ok
    if [ "$PG" != 1 ]; then pkg_get "$1" why; return 0; fi
    pkg_state_calc "$1"
}
pkg_rec_clear() { # pkg_rec_clear <id> [rmdir]: drop the installed record (failure/power loss midway must not leave "up to date")
    rm -f "$PKG_STATE_DIR/$1" 2>/dev/null || :
    [ -z "${2:-}" ] || rmdir "$PKG_STATE_DIR" 2>/dev/null || :
}
pkg_rec_write() { # pkg_rec_write <id>: atomically record the USB package's version|build as installed; failure is only logged
    pkg_get "$1" version; _wv=$PG; pkg_get "$1" build; _wb=$PG
    if mkdir -p "$PKG_STATE_DIR" 2>/dev/null && printf '%s|%s\n' "$_wv" "$_wb" > "$PKG_STATE_DIR/$1.tmp" 2>/dev/null && mv -f "$PKG_STATE_DIR/$1.tmp" "$PKG_STATE_DIR/$1" 2>/dev/null; then
        log "packages: recorded $1 $_wv|$_wb as installed"
    else
        rm -f "$PKG_STATE_DIR/$1.tmp" 2>/dev/null || :
        log "packages: WARNING could not record installed version of $1"
    fi
}
pkg_snapshot() { # f_<id>=title|desc|status|on|ok|why|upd|iver per package, once (the status file carries it); usable packages also
    # get m_<id>=actions|reboot|version|install_desc|uninstall_desc|logs_desc|confirm (all from package.conf, no spawn)
    # so the page can draw the package menu the moment a row is chosen, before pkg_open has finished
    FEAT_LINES=""; LA_IDS=""; UI_LOGSALL=0   # LA_IDS = usable packages declaring `logs`, in order: the home page's "Save Logs"
    _plog=""
    for _ps in $PKG_IDS; do
        pkg_get "$_ps" title; pkg_flat "$PG"; _pt=$PG
        pkg_get "$_ps" desc; pkg_flat "$PG"; _pd2=$PG
        pkg_status_text "$_ps"; pkg_flat "$PG"; _pst=$PG
        pkg_get "$_ps" ok; _pok=$PG; pkg_get "$_ps" why; pkg_flat "$PG"
        if [ "$_pok" = 1 ] && pkg_on "$_ps"; then _pon=1; else _pon=0; fi
        _pw=$PG; _pu=""; _piv=""
        if [ "$_pok" = 1 ]; then pkg_get "$_ps" upd; _pu=$PG; pkg_get "$_ps" iver; _piv=$PG; fi
        FEAT_LINES="${FEAT_LINES}f_${_ps}=${_pt}|${_pd2}|${_pst}|${_pon}|${_pok}|${_pw}|${_pu}|${_piv}
"
        pkg_get "$_ps" version
        _plog="${_plog:+$_plog, }$_ps ${PG:-?}:${_pu:-none}${_piv:+ (installed $_piv)}"
        [ "$_pok" = 1 ] || continue
        pkg_get "$_ps" actions; _pm=$PG
        case " $_pm " in *" logs "*) LA_IDS="${LA_IDS:+$LA_IDS }$_ps" ;; esac
        pkg_get "$_ps" reboot; _pm="$_pm|$PG"
        for _pk in version install_desc uninstall_desc logs_desc uninstall_confirm; do
            pkg_get "$_ps" "$_pk"; pkg_flat "$PG"; _pm="$_pm|$PG"
        done
        FEAT_LINES="${FEAT_LINES}m_${_ps}=${_pm}
"
    done
    [ -z "$LA_IDS" ] || UI_LOGSALL=1
    [ "$PKG_STATES_LOGGED" = 1 ] || { PKG_STATES_LOGGED=1; log "packages: versions: ${_plog:-none}"; }
}

pkg_check_dir() { # pkg_check_dir <dir> <file...>: each file present, md5 + size match <dir>/checksums.txt (ONE md5sum + ONE ls + ONE awk).
    # Fail-closed: a file without an entry is a failure. rc 1 + PKG_ERR on any problem. Used by a package's loader.
    _cd=$1; shift
    [ -f "$_cd/checksums.txt" ] && [ -s "$_cd/checksums.txt" ] || { PKG_ERR="${_cd##*/}/checksums.txt missing"; return 1; }
    for _cf in "$@"; do
        [ -f "$_cd/$_cf" ] && [ -s "$_cd/$_cf" ] && [ -r "$_cd/$_cf" ] || { PKG_ERR="${_cd##*/}/$_cf missing"; return 1; }
    done
    _cw=$#; [ "$HAVE_MD5" = 1 ] || _cw=0
    _co=$(cd "$_cd" && { [ "$HAVE_MD5" != 1 ] || $NICE md5sum "$@" 2>/dev/null; ls -ln "$@" 2>/dev/null; } | awk -v want="$#" -v wm="$_cw" '
        NR==FNR { if (NF >= 3) { m[$3]=$1; z[$3]=$2 } next }
        NF==2 && length($1)==32 { c++; if (!($2 in m) || m[$2] != $1) { print "BAD " $2 " md5"; bad=1 } next }
        NF>=9 { s++; n=$NF; if (!(n in z) || z[n] != $5) { print "BAD " n " size"; bad=1 } }
        END { if (c != wm || s != want) print "BAD (incomplete check " c+0 "/" s+0 ")" }' "$_cd/checksums.txt" - 2>/dev/null)
    [ -z "$_co" ] || { PKG_ERR="${_cd##*/}: ${_co%%
*}"; return 1; }
    return 0
}

# --- Open a package: verify its code loads, define its functions, publish its labels. rc 1 = refused (row disabled).
pkg_open() {
    pkg_valid "$1" || { log "packages: open-$1 ignored (unknown or disabled)"; return 1; }
    PKG_ID=$1; PKG_DIR="$PKGDIR/$1"
    APP="$PKG_DIR/app"; SUMS="$APP/checksums.txt"   # payload helpers (install_file*, sums_verify) work on the open package
    # Re-opening the package that was verified + sourced LAST in this process (Back, then the same row again) skips the
    # trial subshell, the re-source and the loader's md5 pass: its functions are still the ones defined. Any other
    # package in between (it may redefine names) or a failed load clears PKG_LOADED -> full path again.
    if [ "$PKG_LOADED" != "$1" ]; then
        PKG_LOADED=""
        if ! ( . "$PKG_DIR/package.sh" ) >/dev/null 2>&1; then
            pkg_fail "$1" "package.sh error"; pkg_snapshot; PKG_ID=""; return 1
        fi
        . "$PKG_DIR/package.sh"
        if command -v "pkg_${1}_load" >/dev/null 2>&1; then
            # optional loader: verifies the package's own modules (pkg_check_dir) BEFORE sourcing them; failure = nothing changed
            PKG_ERR=""
            "pkg_${1}_load" || { pkg_fail "$1" "${PKG_ERR:-Package modules missing or corrupt}"; pkg_snapshot; PKG_ID=""; return 1; }
        fi
        PKG_LOADED=$1
    fi
    pkg_get "$1" actions; PK_ACTIONS=$PG
    for _pa in $PK_ACTIONS; do
        command -v "pkg_${1}_$_pa" >/dev/null 2>&1 || { PKG_LOADED=""; pkg_fail "$1" "Missing pkg_${1}_$_pa"; pkg_snapshot; PKG_ID=""; return 1; }
    done
    pkg_get "$1" reboot; PK_REBOOT=$PG
    pkg_get "$1" version; [ -z "$PG" ] || UI_VERSION=$PG
    if pkg_on "$1"; then ALREADY_PKG=1; else ALREADY_PKG=0; fi
    UI_INSTALLED=$ALREADY_PKG
    pkg_state_calc "$1"; pkg_get "$1" upd; _pu=$PG
    if [ "$ALREADY_PKG" = 1 ]; then
        case "$_pu" in current) ACT_LBL="Reinstall" ;; older) ACT_LBL="Install older" ;; *) ACT_LBL="Update" ;; esac
        ACT_MODE="update"; PROMPT_TXT="Already installed. What would you like to do?"
    else ACT_LBL="Install"; ACT_MODE="install"; PROMPT_TXT="What would you like to do?"; fi
    PK_LINES="pk_actions=${PK_ACTIONS}
pk_reboot=${PK_REBOOT}
"
    for _pk in install_desc uninstall_desc logs_desc uninstall_confirm; do
        pkg_get "$1" "$_pk"; pkg_flat "$PG"; PK_LINES="${PK_LINES}pk_${_pk}=${PG}
"
    done
    return 0
}
pkg_action_ok() { # pkg_action_ok <install|uninstall|logs>: declared by the open package (update == install)
    case "$1" in update) _pq=install ;; *) _pq=$1 ;; esac
    case " $PK_ACTIONS " in *" $_pq "*) return 0 ;; esac
    return 1
}
pkg_needs_reboot() { # pkg_needs_reboot <mode>
    case "$1" in update) _pq=install ;; *) _pq=$1 ;; esac
    case " $PK_REBOOT " in *" $_pq "*) return 0 ;; esac
    return 1
}
pkg_run() { # pkg_run <install|uninstall|logs>: call pkg_<id>_<action>
    case "$1" in update) _pq=install ;; *) _pq=$1 ;; esac
    "pkg_${PKG_ID}_$_pq"
}
pkg_preflight() { # optional pkg_<id>_preflight
    if command -v "pkg_${PKG_ID}_preflight" >/dev/null 2>&1; then "pkg_${PKG_ID}_preflight"; fi
}

# --- Home page (full-screen UI): wait for open-<id> -> package menu; back returns here; helper/opera death -> classic.
ui_ask_wait() { # wait for yes (rc 0) / no or page death (rc 1); 120 s without an answer = no
    _aw=$(date +%s)
    while :; do
        if ui_req_take; then
            case "$REQ" in yes) return 0 ;; no|back) return 1 ;; exit) exit 0 ;; esac
        fi
        kill -0 "$UI_HELPER" 2>/dev/null || { ui_stop; return 1; }
        [ $(( $(date +%s) - _aw )) -lt 120 ] || return 1
        ui_wait
    done
}
ui_home() { # pkg_snapshot already ran in ui_start
    _hm=$(date +%s)
    while :; do
        FEATURE=""; PK_LINES=""; UI_STATE=home; UI_ACTION=""; UI_FEATS=$(pkg_ids_joined); ui_write
        while :; do
            if ui_req_take; then
                case "$REQ" in
                    exit) exit 0 ;;
                    open-*)
                        _hid=${REQ#open-}
                        if pkg_open "$_hid"; then
                            FEATURE=$_hid; log "UI: open package $_hid"
                            ui_menu
                            [ -z "$MODE" ] || return 0
                            [ "$UI_MODE" = 1 ] || return 0   # UI died: caller falls back to classic
                            _hm=$(date +%s)
                            break
                        fi
                        pkg_snapshot; break ;;
                    reboot)
                        if [ -f "$RB_FLAG" ]; then
                            UI_STATE=ask; UI_ASKH="Reboot now?"; UI_ASKY="Reboot"; UI_ASKN="Not now"
                            UI_MSG="The car restarts and the installed changes take effect. Save anything you need first."; ui_write
                            if ui_ask_wait; then
                                log "UI: reboot now confirmed at home"
                                reboot_now
                            fi
                            UI_ASKH=""; UI_ASKY=""; UI_ASKN=""; UI_MSG=""
                            [ "$UI_MODE" = 1 ] || return 0
                        else
                            log "UI: request 'reboot' dropped (no reboot pending)"
                        fi
                        break ;;
                    logs-all)
                        if [ -n "$LA_IDS" ]; then
                            # Save the logs of every package (run.sh calls run_logs_all); answer the page at once, like ui_menu
                            MODE=logs; LOGS_ALL=1; PKG_ID=""; FEATURE=""; PK_ACTIONS="logs"; PK_REBOOT=""; PK_LINES=""
                            log "UI: request taken: logs-all"
                            UI_ACTION=logs; UI_STATE=running; UI_PCT=0; UI_STEP="Starting"; UI_MSG=""; UI_STEPS=""; UI_STEPI=0; ui_write
                            return 0
                        fi
                        log "UI: request 'logs-all' dropped (no package offers logs)"; break ;;
                    later) log "UI: request 'later' ignored at home"; break ;;
                    *) log "UI: request '$REQ' dropped (home: only open-<id>/reboot/exit/logs-all are accepted)" ;;
                esac
            fi
            if ! kill -0 "$UI_HELPER" 2>/dev/null || ! kill -0 "$UI_OPERA" 2>/dev/null; then
                log "UI: helper/opera died -> classic menu"; ui_stop; return 0
            fi
            [ $(( $(date +%s) - _hm )) -lt 900 ] || exit 0
            ui_wait
        done
    done
}

# --- Classic (no UI): the action chooser of the open package (jci-dialog <=3 buttons, else numbered terminal list).
pkg_lbl() { case "$1" in install|update) PG=$ACT_LBL ;; uninstall) PG="Uninstall" ;; logs) PG="Save Logs" ;; *) PG=$1 ;; esac; }
pkg_classic_run() {
    _pcl=""; _pcn=0
    for _pa in $PK_ACTIONS; do
        case "$_pa" in install) _pcl="$_pcl $ACT_MODE" ;; *) _pcl="$_pcl $_pa" ;; esac
        _pcn=$((_pcn + 1))
    done
    set -- $_pcl
    if [ -x /jci/tools/jci-dialog ] && [ "$_pcn" -le 3 ]; then
        killall -q jci-dialog 2>/dev/null || :
        _b1=Exit; _b2=Exit; _b3=Exit
        [ -z "${1:-}" ] || { pkg_lbl "$1"; _b1=$PG; }
        [ -z "${2:-}" ] || { pkg_lbl "$2"; _b2=$PG; }
        [ -z "${3:-}" ] || { pkg_lbl "$3"; _b3=$PG; }
        /jci/tools/jci-dialog --3-button-dialog \
            --title="$MOD_NAME" \
            --text="$PROMPT_TXT" \
            --ok-label="$_b1" \
            --cancel-label="$_b2" \
            --button3-label="$_b3"
        case "$?" in
            0) _sel=${1:-} ;;
            1) _sel=${2:-} ;;
            2) _sel=${3:-} ;;
            *) exit 0 ;;
        esac
        [ -n "$_sel" ] || exit 0
        MODE=$_sel
    else
        echo "=== $MOD_NAME ==="
        _pn=0; _pm=""
        for _pe in "$@"; do _pn=$((_pn + 1)); pkg_lbl "$_pe"; _pm="$_pm   $_pn) $PG"; done
        echo "${_pm# }   *) Exit"
        printf "Select [1-%s]: " "$_pn"; read CHOICE
        case "$CHOICE" in ''|*[!0-9]*) exit 0 ;; esac
        [ "$CHOICE" -ge 1 ] && [ "$CHOICE" -le "$_pn" ] || exit 0
        _pn=0
        for _pe in "$@"; do _pn=$((_pn + 1)); [ "$_pn" != "$CHOICE" ] || MODE=$_pe; done
    fi
}
pkg_classic() { # exactly one usable package -> straight into it (old behaviour); several -> pick one first
    pkg_snapshot   # LA_IDS (packages with `logs`) for the "save all logs" choice
    if [ "$PKG_VALID" -le 1 ]; then
        pkg_first && pkg_open "$PG" || exit 1
        pkg_classic_run; return 0
    fi
    while :; do
        if [ -x /jci/tools/jci-dialog ]; then
            for _pc in $PKG_IDS; do
                pkg_valid "$_pc" || continue
                pkg_get "$_pc" title; _pt=$PG; pkg_get "$_pc" desc; _pd2=$PG; pkg_status_text "$_pc"
                killall -q jci-dialog 2>/dev/null || :
                /jci/tools/jci-dialog --3-button-dialog \
                    --title="$MOD_NAME" \
                    --text="$_pt\n$_pd2\n$PG" \
                    --ok-label="Open" --cancel-label="Next" --button3-label="Exit"
                case "$?" in
                    0) pkg_open "$_pc" || continue; pkg_classic_run; [ -z "$MODE" ] || return 0 ;;
                    1) ;;
                    *) exit 0 ;;
                esac
            done
            if [ -n "$LA_IDS" ]; then   # end of the cycle: one more choice, save the logs of every package
                killall -q jci-dialog 2>/dev/null || :
                /jci/tools/jci-dialog --3-button-dialog \
                    --title="$MOD_NAME" \
                    --text="Save the logs of all packages to the USB drive?" \
                    --ok-label="Save all logs" --cancel-label="Packages" --button3-label="Exit"
                case "$?" in
                    0) MODE=logs; LOGS_ALL=1; PKG_ID=""; return 0 ;;
                    1) ;;
                    *) exit 0 ;;
                esac
            fi
        else
            echo "=== $MOD_NAME ==="
            _pn=0
            for _pc in $PKG_IDS; do
                pkg_valid "$_pc" || continue
                _pn=$((_pn + 1)); pkg_get "$_pc" title; _pt=$PG; pkg_status_text "$_pc"
                echo "$_pn) $_pt - $PG"
            done
            [ -z "$LA_IDS" ] || echo "l) Save logs of all packages"
            printf "Select [1-%s]%s, other = Exit: " "$_pn" "${LA_IDS:+, l = save all logs}"; read CHOICE
            case "$CHOICE" in l|L) if [ -n "$LA_IDS" ]; then MODE=logs; LOGS_ALL=1; PKG_ID=""; return 0; fi; exit 0 ;; esac
            case "$CHOICE" in ''|*[!0-9]*) exit 0 ;; esac
            [ "$CHOICE" -ge 1 ] && [ "$CHOICE" -le "$_pn" ] || exit 0
            _pn=0
            for _pc in $PKG_IDS; do
                pkg_valid "$_pc" || continue
                _pn=$((_pn + 1))
                if [ "$_pn" = "$CHOICE" ]; then pkg_open "$_pc" && pkg_classic_run; break; fi
            done
            [ -z "$MODE" ] || return 0
        fi
    done
}

# --- Save Logs for ALL packages (home page button / classic menu): run every usable package's `logs` action (LA_IDS, in
# order). Each package is opened exactly like a normal open (pkg_open: checksums of its own modules) and its action runs
# in a SUBSHELL with LOGS_ALL=1, so one failing package (fail -> exit 1) or a broken one never stops the others. In that
# subshell `progress` is rescaled into the package's slice of the bar; a package must not wait for the Done screen,
# run_end or exit in this mode (LOGS_ALL=1), and may leave a one-line note in $LOGS_NOTE_FILE for the summary.
run_logs_all() {
    _lan=0; LA_STEPS=""; LA_OK=""; LA_BAD=""; LA_NOTES=""
    for _li in $LA_IDS; do
        _lan=$((_lan + 1)); pkg_get "$_li" title; pkg_flat "$PG"; LA_STEPS="${LA_STEPS:+$LA_STEPS|}$PG"
    done
    UI_ACTION=logs; UI_STATE=running; UI_STEPS=$LA_STEPS; UI_STEPI=0
    LA_TMP=$(mktemp -d /tmp/hudla.XXXXXX 2>/dev/null) || LA_TMP=""
    progress 1 "Saving logs of all packages"
    message "Saving logs of all packages to USB...\nDo not remove the USB drive."
    _lai=0
    for _li in $LA_IDS; do
        pkg_get "$_li" title; pkg_flat "$PG"; LA_TITLE=$PG
        LA_LO=$((_lai * 99 / _lan)); LA_HI=$(((_lai + 1) * 99 / _lan)); LA_I=$_lai
        ui_stage "$_lai" "$LA_TITLE"
        log "logs-all: package $_li ($((_lai + 1))/$_lan)"
        if ! pkg_open "$_li"; then
            log "logs-all: $_li could not be opened (${PKG_ERR:-package refused})"
            LA_BAD="${LA_BAD:+$LA_BAD, }$LA_TITLE"; _lai=$((_lai + 1)); continue
        fi
        LOGS_NOTE_FILE=""; [ -z "$LA_TMP" ] || LOGS_NOTE_FILE="$LA_TMP/$_li.note"
        (
            LOGS_ALL=1
            progress() { # package progress 0..100 -> its slice of the bar; step list/index belong to this run
                case "$1" in ''|*[!0-9]*) _lp=0 ;; *) _lp=$1 ;; esac
                [ "$_lp" -le 100 ] || _lp=100
                _lq=$((LA_LO + _lp * (LA_HI - LA_LO) / 100))
                [ "$_lq" -ge "$UI_PCT" ] || _lq=$UI_PCT
                UI_PCT=$_lq; UI_STEPI=$LA_I; UI_STEPS=$LA_STEPS
                [ -z "$2" ] || UI_STEP=$(ui_clean "$LA_TITLE: $2")
                ui_write
            }
            pkg_run logs
        )
        _lrc=$?
        if [ "$_lrc" = 0 ]; then
            LA_OK="${LA_OK:+$LA_OK, }$LA_TITLE"
            if [ -n "$LOGS_NOTE_FILE" ] && [ -f "$LOGS_NOTE_FILE" ]; then read -r _lnt < "$LOGS_NOTE_FILE" 2>/dev/null || _lnt=""; LA_NOTES="$LA_NOTES${_lnt:+ $_lnt}"; fi
            log "logs-all: $_li saved"
        else
            LA_BAD="${LA_BAD:+$LA_BAD, }$LA_TITLE"; log "logs-all: $_li FAILED (rc $_lrc)"
        fi
        UI_PCT=$LA_HI; _lai=$((_lai + 1))
    done
    LOGS_ALL=0; LOGS_NOTE_FILE=""
    [ -z "$LA_TMP" ] || rm -rf "$LA_TMP" 2>/dev/null || :
    [ -n "$LA_OK" ] || fail "No logs could be saved (${LA_BAD:-no package})"
    LA_SUM="Logs saved to logs/ on the USB drive: $LA_OK."
    [ -z "$LA_BAD" ] || LA_SUM="$LA_SUM Failed: $LA_BAD."
    log "logs-all: saved [$LA_OK] failed [${LA_BAD:-none}]"
    sync
    message "$LA_SUM\nYou can remove the USB drive (no reboot needed)."
    run_end ok
    UI_STATE=done; UI_STEPI=$_lan; UI_MSG=$(ui_clean "$LA_SUM$LA_NOTES You can remove it now (no reboot needed).")
    progress 100 "Done"
    if [ "$UI_MODE" = 1 ]; then
        ui_wait_req exit 120 || :
    else
        sleep 5
    fi
    killall -q jci-dialog 2>/dev/null || :
}
