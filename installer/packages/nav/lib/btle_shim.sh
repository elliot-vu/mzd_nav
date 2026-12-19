#!/bin/sh
# libbtle_shim.so hook in the bds service.
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
# ==============================================================================
# btle_shim hook on bds (sm.conf / sm_WCP.conf)
# ==============================================================================
# bds_state <conf> -> "targets=N ours=N legacy=N foreign=N bad=N"
bds_state() {
    awk -v mark="$BTLE_MARK" -v leg="$BTLE_LEGACY" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    BEGIN {t=0;o=0;l=0;f=0;bad=0;act=0}
    {
        if (isbds($0)) { t++; act=1; if ($0 ~ /\/>[[:space:]]*$/ || $0 !~ />/) bad++ }
        if (act && $0 ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
            if (index($0, mark)) o++
            else if (index($0, leg)) l++
            else f++
        }
        if (act && $0 ~ /<\/service[[:space:]]*>/) act=0
    }
    END { if (act) bad++; printf "targets=%d ours=%d legacy=%d foreign=%d bad=%d\n", t, o, l, f, bad }
    ' "$1"
}
st_get() {
    printf '%s\n' "$1" | tr ' ' '\n' | awk -F= -v k="$2" '$1==k {print $2}'
}

# bds_edit <conf> add|del -> new content on stdout.
bds_edit() {
    awk -v mode="$2" -v hook="$BLIB" -v mark="$BTLE_MARK" -v leg="$BTLE_LEGACY" '
    function isbds(s) { return (s ~ /<service[[:space:]]/ && s ~ /name[[:space:]]*=[[:space:]]*"bds"/) }
    BEGIN {act=0}
    {
        if (act && $0 ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/ &&
            (index($0, mark) || index($0, leg))) next
        print
        if (isbds($0)) {
            act=1
            if (mode=="add") print "            <environ_var env_name=\"LD_PRELOAD\" env_value=\"" hook "\"/> " mark
        }
        if (act && $0 ~ /<\/service[[:space:]]*>/) act=0
    }
    ' "$1"
}

btle_apply_edit() {
    _c=$1; _m=$2
    _s=$(mktemp "${_c}.btle.XXXXXX") || fail "Cannot stage $_c"
    TMP="$_s"
    cp -p "$_c" "$_s" || fail "Cannot preserve permissions: $_c"
    bds_edit "$_c" "$_m" > "$_s" || fail "Cannot edit $_c"
    [ -s "$_s" ] || fail "Empty result for $_c"
    _ns=$(bds_state "$_s")
    case "$_m" in
        add) [ "$(st_get "$_ns" ours)" = 1 ] && [ "$(st_get "$_ns" foreign)" = 0 ] && [ "$(st_get "$_ns" legacy)" = 0 ] \
               || fail "Edit verification failed for $_c ($_ns)" ;;
        del) [ "$(st_get "$_ns" ours)" = 0 ] && [ "$(st_get "$_ns" legacy)" = 0 ] \
               || fail "Edit verification failed for $_c ($_ns)" ;;
    esac
    mv -f "$_s" "$_c" || fail "Cannot replace $_c"
    TMP=""
}

btle_backup_conf() {
    _n=$(basename "$1")
    if [ -e "$BBAK/$_n.orig" ] || [ -L "$BBAK/$_n.orig" ]; then
        [ -f "$BBAK/$_n.orig" ] && [ -s "$BBAK/$_n.orig" ] && [ ! -L "$BBAK/$_n.orig" ] || fail "Invalid backup: $BBAK/$_n.orig"
        return 0
    fi
    cp -p "$1" "$BBAK/$_n.orig" || fail "Backup failed: $1"
    cmp -s "$1" "$BBAK/$_n.orig" || fail "Backup verification failed: $1"
    md5f "$1" > "$BBAK/$_n.orig.md5"
    log "Backup: $BBAK/$_n.orig"
}


