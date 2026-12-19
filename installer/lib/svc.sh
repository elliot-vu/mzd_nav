#!/bin/sh
# Early-started service entries in sm.conf / sm_WCP.conf (usercfg, navigation_hud_svc, drive_assist_svc,
# btle_svc, health_svc): two marked lines inserted right before the bds <service>, i.e. at the same level as
# an entry that is known to exist and parse. One generic implementation; the per-service wrappers live in the package (packages/nav/lib/services.sh).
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
