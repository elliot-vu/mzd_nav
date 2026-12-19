#!/bin/sh
# CarPlay HUD .so hook (sm.conf / sm_WCP.conf / devmgr_config_master.xml).
# Sourced by installer/run.sh (definitions only; no side effects at load time). Do not run directly.
# ==============================================================================
# CarPlay HUD .so hook (sm.conf / sm_WCP.conf / devmgr_config_master.xml)
# ==============================================================================
original_reset() {
    [ -f "$1" ] || return 0
    awk '/<service[[:space:]]/ && /name[[:space:]]*=[[:space:]]*"jciCARPLAY"/ {
        if (match($0, /reset_board[[:space:]]*=[[:space:]]*"[^"]*"/)) {
            v=substr($0,RSTART,RLENGTH); sub(/^[^"]*"/,"",v); sub(/".*$/,"",v); print v
        }
    }' "$1"
}

# "yes" if the jciCARPLAY service in file $1 already declares LD_LIBRARY_PATH.
original_ldlib() {
    [ -f "$1" ] || return 0
    awk '/<service[[:space:]]/ && /name[[:space:]]*=[[:space:]]*"jciCARPLAY"/ {active=1}
         active && /env_name[[:space:]]*=[[:space:]]*"LD_LIBRARY_PATH"/ {print "yes"; exit}
         active && /<\/service[[:space:]]*>/ {exit}' "$1"
}

# patch_sm <conf> <reset_board|""> [service=jciCARPLAY] [hook=$CPHUD_HOOK]
# Non-jciCARPLAY services (bds): no reset_board / LD_LIBRARY_PATH edits; service missing = unchanged.
patch_sm() {
    awk -v mode="$MODE" -v hook="${4:-$CPHUD_HOOK}" -v reset="$2" -v svc="${3:-jciCARPLAY}" -v hadlib="$HADLIB" '
    function emit(    i,j,n,line,v,first,lp,libs,k,seen,part) {
        first=0; lp=0; libs=""
        for (i=1;i<=lines;i++) {
            line=block[i]
            if (line ~ /env_name[[:space:]]*=[[:space:]]*"LD_LIBRARY_PATH"/) lp=1
            if (line ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
                if (line !~ /env_value[[:space:]]*=[[:space:]]*"[^"]*"/) {bad=1; return}
                if (!first) first=i
                v=line; sub(/^.*env_value[[:space:]]*=[[:space:]]*"/,"",v); sub(/".*$/,"",v)
                n=split(v,part,/[[:space:]:]+/)
                for(j=1;j<=n;j++) if(part[j]!="" && part[j]!=hook && !seen[part[j]]++)
                    libs=sprintf("%s%s%s",libs,(libs=="" ? "" : " "),part[j])
            }
        }
        if(mode=="install" || mode=="update") libs=sprintf("%s%s",hook,(libs=="" ? "" : " " libs))
        for(i=1;i<=lines;i++) {
            line=block[i]
            if(i==1 && svc=="jciCARPLAY") {
                if(mode=="install" || mode=="update") sub(/reset_board[[:space:]]*=[[:space:]]*"[^"]*"/,"reset_board=\"no\"",line)
                else if(reset=="yes" || reset=="no") sub(/reset_board[[:space:]]*=[[:space:]]*"[^"]*"/,"reset_board=\"" reset "\"",line)
            }
            if(line ~ /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/) {
                if(i==first && libs!="") {
                    sub(/env_value[[:space:]]*=[[:space:]]*"[^"]*"/,"env_value=\"" libs "\"",line); print line
                }
            } else if (mode=="uninstall" && svc=="jciCARPLAY" && hadlib!="yes" && line ~ /env_name[[:space:]]*=[[:space:]]*"LD_LIBRARY_PATH"/ && line ~ /env_value[[:space:]]*=[[:space:]]*"\/jci\/lib:\/usr\/lib"/) {
                # drop the LD_LIBRARY_PATH we added on install -> clean uninstall
            } else print line
            if(i==1 && (mode=="install" || mode=="update")) {
                if(!first) print "            <environ_var env_name=\"LD_PRELOAD\" env_value=\"" hook "\"/>"
                if(!lp && svc=="jciCARPLAY") print "            <environ_var env_name=\"LD_LIBRARY_PATH\" env_value=\"/jci/lib:/usr/lib\"/>"
            }
        }
    }
    /<service[[:space:]]/ && $0 ~ ("name[[:space:]]*=[[:space:]]*\"" svc "\"") {active=1; lines=0; targets++}
    active {
        block[++lines]=$0
        if($0 ~ /<\/service[[:space:]]*>/) {emit(); active=0}
        next
    }
    {print}
    END {if(active || targets>1 || (targets!=1 && svc=="jciCARPLAY") || bad) exit 1}
    ' "$1"
}

# Hook the .so into jciCARPLAY (sm.conf / sm_WCP.conf) and NaviSupported=TRUE.
# Also installs/updates the .so itself and, with MODE=uninstall, un-hooks and
# restores the originals. Uses $MODE (install|update|uninstall).
cphud_apply() {
    LIB_INSTALLED=0
    for CONF in /jci/sm/sm.conf /jci/sm/sm_WCP.conf; do
        [ -f "$CONF" ] || continue
        [ ! -L "$CONF" ] || fail "Config is a symbolic link: $CONF"
        BAK="/data_persist/$(basename "$CONF").bak_precphud"
        if [ "$MODE" = install ] || [ "$MODE" = update ]; then backup_once "$CONF" "$BAK"; fi
        RESET=$(original_reset "$BAK")
        HADLIB=$(original_ldlib "$BAK")
        STAGE=$(mktemp "${CONF}.cphud.XXXXXX") || fail "Cannot stage $CONF"
        TMP="$STAGE"
        cp -p "$CONF" "$TMP" || fail "Cannot preserve permissions: $CONF"
        HADLIB="$HADLIB" patch_sm "$CONF" "$RESET" > "$TMP" || fail "Cannot parse jciCARPLAY in $CONF"
        if { [ "$MODE" = install ] || [ "$MODE" = update ]; } && [ "$LIB_INSTALLED" != 1 ]; then
            mkdir -p "$CPHUD_DIR" || fail "Cannot create $CPHUD_DIR"
            install_file "bin/libpatch-blmjcicarplay.so" "$CPHUD_HOOK" ""
            chmod 0644 "$CPHUD_HOOK" 2>/dev/null || :
            LIB_INSTALLED=1
            TMP="$STAGE"   # install_file reuses/clears the global TMP -> restore our staged conf
        fi
        mv -f "$STAGE" "$CONF" || fail "Cannot replace $CONF"
        TMP=""
        log "Updated jciCARPLAY in $CONF"
    done

    if [ -f "$MASTER" ]; then
        MBAK="/data_persist/$(basename "$MASTER").bak_precphud"
        NAV=""
        if [ "$MODE" = install ] || [ "$MODE" = update ]; then
            backup_once "$MASTER" "$MBAK"
            NAV=TRUE
        elif [ -f "$MBAK" ]; then
            NAV=$(awk '
                {s=s $0 "\n"}
                END {if(match(s,/<name>[[:space:]]*NaviSupported[[:space:]]*<\/name>[[:space:]]*<value>[[:space:]]*(TRUE|FALSE)[[:space:]]*<\/value>/)) {
                    v=substr(s,RSTART,RLENGTH); sub(/^.*<value>[[:space:]]*/,"",v); sub(/[[:space:]]*<\/value>.*$/,"",v); print v
                }}' "$MBAK")
        fi
        if [ "$NAV" = TRUE ] || [ "$NAV" = FALSE ]; then
            STAGE=$(mktemp "${MASTER}.cphud.XXXXXX") || fail "Cannot stage $MASTER"
            TMP="$STAGE"
            cp -p "$MASTER" "$TMP" || fail "Cannot preserve permissions: $MASTER"
            awk -v value="$NAV" '
                {s=s $0 "\n"}
                END {
                    n=gsub(/<name>[[:space:]]*NaviSupported[[:space:]]*<\/name>[[:space:]]*<value>[[:space:]]*(TRUE|FALSE)[[:space:]]*<\/value>/,
                        "<name>NaviSupported</name><value>" value "</value>",s)
                    if(n!=1) exit 1
                    printf "%s",s
                }' "$MASTER" > "$TMP" || fail "NaviSupported missing or ambiguous"
            mv -f "$TMP" "$MASTER" || fail "Cannot replace $MASTER"
            TMP=""
            log "NaviSupported=$NAV"
        else
            log "No original NaviSupported value available; left unchanged"
        fi
    fi

}

