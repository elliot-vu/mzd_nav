#!/bin/sh
# Early-started service entries in sm.conf / sm_WCP.conf (usercfg, navigation_hud_svc, drive_assist_svc,
# btle_svc, health_svc): two marked lines inserted right before the bds <service>, i.e. at the same level as
# an entry that is known to exist and parse. One generic implementation + thin per-service wrappers.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
svc_count() { # <mark> <conf> -> number of marker lines
    grep -cF -- "$1" "$2" 2>/dev/null || :
}
svc_edit() { # <mark> <bin> <name> <conf> add|del -> new content on stdout
    awk -v mode="$5" -v mark="$1" -v bin="$2" -v svc="$3" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    index($0, mark) { next }
    {
        if (mode=="add" && !done && isbds($0)) {
            print "    <service type=\"process\" name=\"" svc "\" path=\"" bin "\" autorun=\"yes\" retry_count=\"5\" reset_board=\"no\"> " mark
            print "    </service> " mark
            done=1
        }
        print
    }
    ' "$4"
}
svc_apply_edit() { # <mark> <bin> <name> <conf> add|del  (atomic; verified; conf untouched on doubt)
    _mk=$1; _sb=$2; _nm=$3; _c=$4; _m=$5
    _s=$(mktemp "${_c}.uc.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    svc_edit "$_mk" "$_sb" "$_nm" "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _o=$(grep -c '<service[[:space:]]' "$_c"); _oc=$(grep -c '</service[[:space:]]*>' "$_c")
    _n=$(grep -c '<service[[:space:]]' "$_s"); _nc=$(grep -c '</service[[:space:]]*>' "$_s")
    case "$_m" in
        add) [ "$(svc_count "$_mk" "$_s")" = 2 ] && [ "$_n" = $((_o + 1)) ] && [ "$_nc" = $((_oc + 1)) ] \
               || fail "$_nm edit verification failed for $_c" ;;
        del) [ "$(svc_count "$_mk" "$_s")" = 0 ] && [ "$_n" = $((_o - 1)) ] && [ "$_nc" = $((_oc - 1)) ] \
               || fail "$_nm edit verification failed for $_c" ;;
    esac
    grep -q 'name[[:space:]]*=[[:space:]]*"bds"' "$_s" || fail "bds entry lost while editing $_c"
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}
svc_backup_conf() { # <backup dir> <conf>
    _n=$(basename "$2")
    if [ -e "$1/$_n.orig" ] || [ -L "$1/$_n.orig" ]; then
        [ -f "$1/$_n.orig" ] && [ -s "$1/$_n.orig" ] && [ ! -L "$1/$_n.orig" ] || fail "Invalid backup: $1/$_n.orig"
        return 0
    fi
    cp -p "$2" "$1/$_n.orig" || fail "Backup failed: $2"
    cmp -s "$2" "$1/$_n.orig" || fail "Backup verification failed: $2"
    log "Backup: $1/$_n.orig"
}
uc_count() { svc_count "$UC_MARK" "$1"; }
uc_edit() { svc_edit "$UC_MARK" "$UCBIN" usercfg "$1" "$2"; }
uc_apply_edit() { svc_apply_edit "$UC_MARK" "$UCBIN" usercfg "$1" "$2"; }
uc_backup_conf() { svc_backup_conf "$UCBAK" "$1"; }
nh_count() { svc_count "$NH_MARK" "$1"; }
nh_edit() { svc_edit "$NH_MARK" "$NHBIN" navigation_hud_svc "$1" "$2"; }
nh_apply_edit() { svc_apply_edit "$NH_MARK" "$NHBIN" navigation_hud_svc "$1" "$2"; }
nh_backup_conf() { svc_backup_conf "$NHBAK" "$1"; }
da_count() { svc_count "$DA_MARK" "$1"; }
da_edit() { svc_edit "$DA_MARK" "$DABIN" drive_assist_svc "$1" "$2"; }
da_apply_edit() { svc_apply_edit "$DA_MARK" "$DABIN" drive_assist_svc "$1" "$2"; }
da_backup_conf() { svc_backup_conf "$DABAK" "$1"; }
bs_count() { svc_count "$BS_MARK" "$1"; }
bs_edit() { svc_edit "$BS_MARK" "$BSBIN" btle_svc "$1" "$2"; }
bs_apply_edit() { svc_apply_edit "$BS_MARK" "$BSBIN" btle_svc "$1" "$2"; }
bs_backup_conf() { svc_backup_conf "$BSBAK" "$1"; }
hs_count() { svc_count "$HS_MARK" "$1"; }
hs_edit() { svc_edit "$HS_MARK" "$HSBIN" health_svc "$1" "$2"; }
hs_apply_edit() { svc_apply_edit "$HS_MARK" "$HSBIN" health_svc "$1" "$2"; }
hs_backup_conf() { svc_backup_conf "$HSBAK" "$1"; }
# Config: keep the new file; else migrate the legacy one (copy, legacy untouched); else defaults. Atomic.
uc_config_install() {
    [ -s "$UCDIR/config" ] && return 0
    _t=$(mktemp "$UCDIR/.config.XXXXXX") || fail "Cannot stage $UCDIR/config"
    TMP="$_t"
    if [ -s "$MOD_DIR/config" ] && [ ! -L "$MOD_DIR/config" ]; then
        cp -f "$MOD_DIR/config" "$_t" || fail "Cannot migrate config"
        log "Migrated $MOD_DIR/config -> $UCDIR/config"
    else
        printf 'enabled=1\nsource=waze\nlanes=1\nautostreet=0\n' > "$_t" || fail "Cannot write default config"
    fi
    sync
    mv -f "$_t" "$UCDIR/config" || fail "Cannot place $UCDIR/config"
    TMP=""
}
