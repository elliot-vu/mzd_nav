#!/bin/sh
# Loaded by the package framework. The stock UIA library is only read for verification.
# The preload patches the UIA in memory only when its code is the stock 74.00.324A build; on any other
# build it keeps the Last Mode hook alone. The installer just reports which of the two will happen.
RADIO_STOCK_MD5=cf270e4fdec716e4706211b3b488bf28

radio_paths() {
    RADIO_LIBRARY=/jci/mmui/uia/libjciuiasystem.so
    RADIO_VBS_CLIENT=/jci/lib/libjcivbsamclient.so
    RADIO_DIR=/data_persist/radio-autoplay
    RADIO_PAYLOAD=lib/libno_radio_autoplay.so
    RADIO_HOOK="$RADIO_DIR/libno_radio_autoplay.so"
    RADIO_CONF_DIR=/jci/sm
    RADIO_OPT_ACTIVE=/data_persist/cmu-service-trim/active
}

radio_arm_library() {
    # ELF magic, 32-bit little endian, current version, ET_DYN and EM_ARM.
    od -A n -v -t u1 -N 20 "$1" 2>/dev/null | awk '
        { for (i=1; i<=NF; i++) b[++n]=$i }
        END { exit !(n==20 && b[1]==127 && b[2]==69 && b[3]==76 && b[4]==70 &&
            b[5]==1 && b[6]==1 && b[7]==1 && b[17]==3 && b[18]==0 && b[19]==40 && b[20]==0) }
    '
}

radio_vbs_capable() {
    local library
    for library in "$RADIO_LIBRARY" "$RADIO_VBS_CLIENT"; do
        [ -r "$library" ] && radio_arm_library "$library" &&
            LC_ALL=C grep -aFq VBS_AM_LastModeStatus_enable "$library" &&
            LC_ALL=C grep -aFq VBS_AM_GetLastMode "$library" || return 1
    done
}

radio_stock_note() {
    local sum
    sum=$(md5sum "$RADIO_LIBRARY" 2>/dev/null) || sum=
    sum=${sum%% *}
    if [ "$sum" = "$RADIO_STOCK_MD5" ]; then
        log "Radio Autoplay: stock MMUI System library recognised, full protection (hook + in-memory patch)"
    else
        log "WARNING: Radio Autoplay: MMUI System library md5 ${sum:-unreadable} is not the supported stock build; only the Last Mode hook will be active, radio may still start as a fallback source"
    fi
}

radio_edit_conf() {
    awk -v hook="$RADIO_HOOK" -v mode="$MODE" '
        function edit_preload(line,    head, value, tail, rest, offset, start, width, found, pos, keep_empty) {
            if (!match(line, /env_value[[:space:]]*=[[:space:]]*"[^"]*"/)) {
                bad=1; return line
            }
            head=substr(line, 1, RSTART-1)
            value=substr(line, RSTART, RLENGTH)
            tail=substr(line, RSTART+RLENGTH)
            pos=index(value, "\"")
            head=head substr(value, 1, pos)
            value=substr(value, pos+1, length(value)-pos-1)
            rest=value
            while (match(rest, /[^[:space:]:]+/)) {
                if (substr(rest, RSTART, RLENGTH)==hook) {
                    if (found++) bad=1
                    start=offset+RSTART
                    width=RLENGTH
                }
                offset+=RSTART+RLENGTH-1
                rest=substr(value, offset+1)
            }
            if (mode!="uninstall") {
                if (found) return line
                return head hook " " value "\"" tail
            }
            if (!found) return line
            keep_empty=(value==hook " ")
            if (start+width<=length(value)) width++
            else if (start>1) { start--; width++ }
            value=substr(value, 1, start-1) substr(value, start+width)
            if (value=="" && !keep_empty && tail !~ /<!--/) return ""
            return head value "\"" tail
        }
        /^[[:space:]]*<service[[:space:]]/ {
            if (active) bad=1
            if ($0 ~ /[[:space:]]name[[:space:]]*=[[:space:]]*"jciMMUI"/) {
                if (++services != 1 || $0 !~ />[[:space:]]*$/ || $0 ~ /\/[[:space:]]*>/) bad=1
                active=1
            }
        }
        active && /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/ {
            if (++preloads != 1 || $0 !~ /^[[:space:]]*<environ_var[[:space:]]/ ||
                $0 !~ /\/>[[:space:]]*(<!--.*-->)?[[:space:]]*$/) bad=1
            line=edit_preload($0)
            if (line!="") print line
            next
        }
        active && /^[[:space:]]*<\/service[[:space:]]*>/ {
            if (!preloads && mode!="uninstall")
                print "            <environ_var env_name=\"LD_PRELOAD\" env_value=\"" hook "\"/>"
            active=0
        }
        { print }
        END { if (bad || active || services!=1) exit 1 }
    ' "$1"
}

radio_prepare_write() {
    if awk '$2=="/" && $4 ~ /(^|,)ro(,|$)/ {f=1} END {exit !f}' /proc/mounts; then
        ROOT_WAS_RO=1
    fi
    mount -o remount,rw / || fail "Cannot remount root read-write"
    ROOT_CHANGED=1
    UI_STATE=running
    progress 25 "Preparing Radio Autoplay"
}

pkg_radio_preflight() {
    local conf source optimizer_state
    radio_paths
    if [ "$MODE" != uninstall ]; then
        radio_vbs_capable || fail "Radio Autoplay requires ARM MMUI and the VBS Last Mode API"
        pkg_check_dir "$APP" "$RADIO_PAYLOAD" || fail "Radio Autoplay payload verification failed: $PKG_ERR"
    fi
    [ ! -L "$RADIO_DIR" ] && [ ! -L "$RADIO_HOOK" ] &&
        { [ ! -e "$RADIO_HOOK" ] || [ -f "$RADIO_HOOK" ]; } ||
        fail "Unexpected Radio Autoplay destination"
    if command -v smconf_preflight >/dev/null 2>&1; then
        smconf_preflight
        optimizer_state=$(smconf_state)
    elif [ -e "$RADIO_OPT_ACTIVE" ]; then
        fail "Service Optimizer is active. Use an installer with shared SM configuration support."
    fi
    [ -d "$RADIO_CONF_DIR" ] && [ ! -L "$RADIO_CONF_DIR" ] || fail "Invalid Service Manager directory"
    for conf in "$RADIO_CONF_DIR/sm.conf" "$RADIO_CONF_DIR/sm_WCP.conf"; do
        source=$conf
        if [ "${optimizer_state:-}" = on ]; then
            source="$OPT_ACTIVE/original.${conf##*/}"
        fi
        [ -f "$conf" ] && [ ! -L "$conf" ] && radio_edit_conf "$source" >/dev/null ||
            fail "Cannot parse jciMMUI in $conf"
    done
    radio_prepare_write
}

radio_write_confs() {
    local conf
    if command -v smconf_begin >/dev/null 2>&1; then smconf_begin; fi
    for conf in "$RADIO_CONF_DIR/sm.conf" "$RADIO_CONF_DIR/sm_WCP.conf"; do
        TMP=$(mktemp "${conf}.radio.XXXXXX") || fail "Cannot stage $conf"
        cp -p "$conf" "$TMP" && radio_edit_conf "$conf" > "$TMP" ||
            fail "Cannot stage jciMMUI in $conf"
        if cmp -s "$conf" "$TMP"; then
            rm -f "$TMP"
        else
            mv -f "$TMP" "$conf" || fail "Cannot replace $conf"
        fi
        TMP=
    done
    if command -v smconf_commit >/dev/null 2>&1; then smconf_commit; fi
}

pkg_radio_install() {
    # Publish the hook before introducing any references to it.
    mkdir -p "$RADIO_DIR" || fail "Cannot create Radio Autoplay directory"
    radio_stock_note
    install_file "$RADIO_PAYLOAD" "$RADIO_HOOK" ""
    chmod 0644 "$RADIO_HOOK" || fail "Cannot set Radio Autoplay library permissions"
    sync
    radio_write_confs
    log "Installed Radio Autoplay preload for jciMMUI"
    progress 100 "Radio Autoplay installed"
}

pkg_radio_uninstall() {
    # Remove both references before deleting the library.
    radio_write_confs
    sync
    rm -f "$RADIO_HOOK" || fail "Cannot remove Radio Autoplay library"
    rmdir "$RADIO_DIR" 2>/dev/null || :
    log "Removed Radio Autoplay preload from jciMMUI"
    progress 100 "Radio Autoplay uninstalled"
}

# Save Logs: radio_*.log of /data_persist/hudlogs -> USB logs/radio/ (one cp, sizes verified, NOTHING is deleted on the car) +
# state.txt (hook present/md5, stock library md5, the sm.conf lines that reference the hook). Needs no other package.
pkg_radio_logs() {
    local dst src n bad
    radio_paths
    dst="$MYDIR/logs/radio"
    progress 10 "Preparing"
    mkdir -p "$dst" 2>/dev/null || fail "Cannot create logs/radio on the USB drive"
    progress 30 "Collecting hook state"
    ts7
    {
        echo "Radio Autoplay state $TS7"
        if [ -f "$RADIO_HOOK" ]; then echo "hook: installed ($RADIO_HOOK)"; else echo "hook: not installed"; fi
        echo "--- md5 (hook, stock MMUI System library) ---"
        md5sum "$RADIO_HOOK" "$RADIO_LIBRARY" 2>&1
        echo "--- $RADIO_DIR ---"
        ls -la "$RADIO_DIR" 2>&1
        echo "--- lines of sm.conf / sm_WCP.conf that reference the hook ---"
        grep -n -F "$RADIO_HOOK" "$RADIO_CONF_DIR/sm.conf" "$RADIO_CONF_DIR/sm_WCP.conf" 2>&1 || echo "(none)"
    } > "$dst/state.txt" 2>&1 || :
    progress 55 "Copying radio logs"
    set -- /data_persist/hudlogs/radio_*.log
    if [ -f "$1" ]; then
        n=$#
        cp -f "$@" "$dst/" 2>/dev/null || :
        # sizes of every source file vs its copy: ONE ls + ONE awk (each spawn costs ~0.3 s on the car)
        bad=$({ ls -ln "$@" 2>/dev/null; echo ---; ls -ln "$dst"/radio_*.log 2>/dev/null; } | awk -v want="$n" '
            function base(p) { sub(/^.*\//, "", p); return p }
            /^---$/ { copy=1; next }
            NF >= 9 { if (copy) c[base($NF)]=$5; else { s[base($NF)]=$5; k++ } }
            END { for (f in s) if (c[f] != s[f]) b++; print (k == want ? b + 0 : want) }')
        case "$bad" in 0) ;; *) fail "Radio log copy mismatch ($bad of $n files); nothing was deleted from the car" ;; esac
        log "radio logs: copied and verified $n file(s) to $dst"
        [ -z "$LOGS_NOTE_FILE" ] || printf 'Radio: %s log file(s).\n' "$n" > "$LOGS_NOTE_FILE" 2>/dev/null || :
    else
        log "radio logs: no radio_*.log in /data_persist/hudlogs (state.txt saved)"
    fi
    sync
    progress 100 "Radio logs saved"
    if [ "$LOGS_ALL" != 1 ]; then
        run_end ok
        UI_STATE=done; UI_STEPI=1; UI_MSG="Radio logs saved to logs/radio/ on the USB drive. You can remove it now (no reboot needed)."
        progress 100 "Done"
        if [ "$UI_MODE" = 1 ]; then ui_wait_req exit 120 || :; else sleep 3; fi
        killall -q jci-dialog 2>/dev/null || :
    fi
}
