#!/bin/sh

cptime_paths() {
    CPTIME_CONF_DIR=/jci/sm
    CPTIME_DIR=/data_persist/cptime
    CPTIME_OBSERVER="$CPTIME_DIR/cptime-observer"
    CPTIME_PAYLOAD=bin/cptime-observer
    CPTIME_HOOK="$CPTIME_DIR/libcptime-frame.so"
    CPTIME_HOOK_PAYLOAD=lib/libcptime-frame.so
    CPTIME_LEGACY_OPT=/data_persist/cmu-service-trim/active
}

cptime_edit() {
    LC_ALL=C awk -v mode="$1" -v observer="$CPTIME_OBSERVER" -v hook="$CPTIME_HOOK" '
        BEGIN {
            start = "        <service type=\"process\" name=\"cptime_observer\" path=\"" observer "\" autorun=\"yes\" retry_count=\"0\" reset_board=\"no\" exit_allowed=\"yes\" started_after_exit_allowed=\"yes\" args=\"\">"
            dep = "            <dependency type=\"service\" value=\"stage_1\"/>"
            finish = "        </service>"
            owned_preload = "            <environ_var env_name=\"LD_PRELOAD\" env_value=\"" hook "\"/> <!-- cptime preload -->"
        }
        function preload(line,    head, value, tail, token_count, i, found, parts) {
            if (!match(line, /env_value[[:space:]]*=[[:space:]]*"[^"]*"/)) { bad=1; return line }
            head = substr(line, 1, RSTART-1)
            value = substr(line, RSTART, RLENGTH)
            tail = substr(line, RSTART+RLENGTH)
            i = index(value, "\"")
            head = head substr(value, 1, i)
            value = substr(value, i+1, length(value)-i-1)
            token_count = split(value, parts, /[[:space:]:]+/)
            for (i=1; i<=token_count; i++) if (parts[i]==hook) found++
            if (found) {
                if (found!=1 || index(value,hook " ")!=1) { bad=1; return line }
                if (mode=="uninstall") return head substr(value,length(hook)+2) "\"" tail
                return line
            }
            if (mode=="uninstall") return line
            return head hook " " value "\"" tail
        }
        /^[[:space:]]*<service[[:space:]]/ && /[[:space:]]name[[:space:]]*=[[:space:]]*"cptime_observer"/ {
            if (++owned != 1 || $0 != start || getline <= 0 || $0 != dep || getline <= 0 || $0 != finish)
                exit 1
            next
        }
        /^[[:space:]]*<service[[:space:]]/ && /[[:space:]]name[[:space:]]*=[[:space:]]*"stage_1"/ {
            if (++anchors != 1) exit 1
            if (mode != "uninstall") {
                print start
                print dep
                print finish
            }
        }
        /^[[:space:]]*<service[[:space:]]/ && /[[:space:]]name[[:space:]]*=[[:space:]]*"carplayd"/ {
            if (++carplay_count != 1 || $0 !~ /[[:space:]]path[[:space:]]*=[[:space:]]*"\/usr\/bin\/carplayd"/ ||
                $0 !~ />[[:space:]]*$/ || $0 ~ /\/>[[:space:]]*$/) exit 1
            carplay = 1
        }
        carplay && /env_name[[:space:]]*=[[:space:]]*"LD_PRELOAD"/ {
            if (++preloads != 1 || $0 !~ /^[[:space:]]*<environ_var[[:space:]]/ ||
                $0 !~ /\/>[[:space:]]*(<!--.*-->)?[[:space:]]*$/) exit 1
            if ($0 == owned_preload) {
                if (mode != "uninstall") print
            } else print preload($0)
            next
        }
        carplay && /^[[:space:]]*<\/service>[[:space:]]*$/ {
            if (!preloads && mode != "uninstall") print owned_preload
            carplay = 0
        }
        { print }
        END { if (bad || anchors != 1 || carplay_count != 1 || carplay) exit 1 }
    ' "$2"
}

cptime_prepare_write() {
    if awk '$2 == "/" && $4 ~ /(^|,)ro(,|$)/ { f = 1 } END { exit !f }' /proc/mounts; then
        ROOT_WAS_RO=1
    fi
    mount -o remount,rw / || fail "Cannot remount root read-write"
    ROOT_CHANGED=1
    UI_STATE=running
    progress 20 "Preparing CarPlay timing"
}

pkg_cptime_preflight() {
    local conf
    cptime_paths
    command -v smconf_preflight >/dev/null 2>&1 &&
        command -v smconf_register >/dev/null 2>&1 ||
        fail "CarPlay Boot Timing requires the installer with shared SM configuration support"
    [ ! -e "$CPTIME_LEGACY_OPT" ] || [ -d "$LAYER_BASE/optimizer" ] ||
        fail "Update the unregistered Service Optimizer in this installer first"
    [ ! -L "$CPTIME_DIR" ] && { [ ! -e "$CPTIME_DIR" ] || [ -d "$CPTIME_DIR" ]; } &&
        [ ! -L "$CPTIME_OBSERVER" ] && { [ ! -e "$CPTIME_OBSERVER" ] || [ -f "$CPTIME_OBSERVER" ]; } &&
        [ ! -L "$CPTIME_HOOK" ] && { [ ! -e "$CPTIME_HOOK" ] || [ -f "$CPTIME_HOOK" ]; } &&
        [ ! -L "$CPTIME_DIR/installed" ] && { [ ! -e "$CPTIME_DIR/installed" ] || [ -f "$CPTIME_DIR/installed" ]; } ||
        fail "Unexpected CarPlay timing destination"
    if [ "$MODE" != uninstall ]; then
        pkg_check_dir "$APP" "$CPTIME_PAYLOAD" "$CPTIME_HOOK_PAYLOAD" ||
            fail "CarPlay timing payload verification failed: $PKG_ERR"
    fi
    smconf_preflight
    for conf in "$CPTIME_CONF_DIR/sm.conf" "$CPTIME_CONF_DIR/sm_WCP.conf"; do
        [ -f "$conf" ] && [ ! -L "$conf" ] && cptime_edit "$MODE" "$conf" >/dev/null ||
            fail "Cannot verify startup observer in $conf"
    done
    cptime_prepare_write
}

cptime_replace_confs() (
    local normal wcp stage
    normal="$CPTIME_CONF_DIR/sm.conf"
    wcp="$CPTIME_CONF_DIR/sm_WCP.conf"
    stage=$(mktemp -d "$CPTIME_CONF_DIR/.cptime.XXXXXX") || return 1
    trap 'rm -f "$stage"/normal.old "$stage"/normal.new "$stage"/wcp.new; rmdir "$stage"' EXIT
    cp -p "$normal" "$stage/normal.old" &&
        cp -p "$normal" "$stage/normal.new" &&
        cp -p "$wcp" "$stage/wcp.new" &&
        cptime_edit "$1" "$normal" > "$stage/normal.new" &&
        cptime_edit "$1" "$wcp" > "$stage/wcp.new" || return 1
    mv -f "$stage/normal.new" "$normal" || return 1
    if ! mv -f "$stage/wcp.new" "$wcp"; then
        mv -f "$stage/normal.old" "$normal" || log "Could not roll back $normal"
        return 1
    fi
    sync
)

cptime_change() {
    local layers layer changed
    smconf_begin
    layers=$SMCONF_SUSP
    progress 60 "Updating the startup observer"
    changed=0
    cptime_replace_confs "$1" && changed=1
    smconf_commit
    [ "$changed" = 1 ] || fail "Cannot update both Service Manager configurations"
    for layer in $layers; do
        smconf_applied "$layer" || fail "Timing configuration changed, but '$layer' could not be reapplied. Retry before rebooting."
    done
}

pkg_cptime_install() {
    mkdir -p "$CPTIME_DIR" || fail "Cannot create CarPlay timing directory"
    install_file "$CPTIME_PAYLOAD" "$CPTIME_OBSERVER" ""
    install_file "$CPTIME_HOOK_PAYLOAD" "$CPTIME_HOOK" ""
    chmod 0755 "$CPTIME_OBSERVER" || fail "Cannot make CarPlay timing observer executable"
    chmod 0644 "$CPTIME_HOOK" || fail "Cannot set CarPlay frame hook permissions"
    sync
    cptime_change install
    : > "$CPTIME_DIR/installed" || fail "Cannot record installation"
    DONE_NOTE="CarPlay Boot Timing will record the next boot."
}

pkg_cptime_uninstall() {
    cptime_change uninstall
    rm -f "$CPTIME_OBSERVER" "$CPTIME_HOOK" "$CPTIME_DIR/installed" || fail "Cannot remove CarPlay timing observer"
    rmdir "$CPTIME_DIR" 2>/dev/null || :
    DONE_NOTE="Saved CarPlay startup timings were retained."
}

pkg_cptime_logs() {
    local name destination note
    cptime_paths
    UI_ACTION=logs
    UI_STATE=running
    progress 25 "Copying CarPlay boot timings"
    destination=""
    for name in boot-timing.log boot-timing-previous.log; do
        if [ -f "$CPTIME_DIR/$name" ] && [ ! -L "$CPTIME_DIR/$name" ]; then
            [ -n "$destination" ] ||
                destination=$(mktemp -d "$MYDIR/logs/carplay-boot.XXXXXX") ||
                fail "Cannot create a CarPlay timing log folder on USB"
            cp "$CPTIME_DIR/$name" "$destination/$name" || fail "Cannot copy $name to USB"
        fi
    done
    if [ -n "$destination" ]; then
        note="CarPlay startup timings saved to logs/${destination##*/}/ on the USB drive."
        sync
    else
        note="No CarPlay timing logs yet. Install the observer and reboot."
    fi
    message "$note"
    run_end ok
    UI_STATE=done
    UI_MSG="$note"
    progress 100 "Done"
    if [ "$UI_MODE" = 1 ]; then ui_wait_req exit 120 || :; fi
}
