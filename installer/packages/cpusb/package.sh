#!/bin/sh
# Loaded by the installer. The stock dependency is kept in an owned XML comment.
cpusb_paths() {
    CPUSB_CONF_DIR=/jci/sm
    CPUSB_STATE_DIR=/data_persist/cpusb
    CPUSB_LEGACY_OPT=/data_persist/cmu-service-trim/active
}

cpusb_edit() {
    LC_ALL=C awk -v action="$1" '
        BEGIN {
            bca = "^<dependency[[:space:]]+type=\"service\"[[:space:]]+value=\"jciBCA\"[[:space:]]*/>[[:space:]]*$"
            usb = "^<dependency[[:space:]]+type=\"service\"[[:space:]]+value=\"jciUSBMGR\"[[:space:]]*/>[[:space:]]*$"
            marker = "<!-- cpusb: "
            suffix = " -->"
        }
        {
            line = $0
            sub(/^[[:blank:]]*/, "", line)
            indent = substr($0, 1, length($0) - length(line))
            if (line ~ /^<service[[:space:]]/) {
                if (inside) bad = 1
                if (line ~ /[[:space:]]name[[:space:]]*=[[:space:]]*"mfid"/) {
                    services++
                    inside = 1
                    if (line !~ />[[:space:]]*$/ || line ~ /\/>[[:space:]]*$/ ||
                        line !~ /[[:space:]]path[[:space:]]*=[[:space:]]*"\/usr\/bin\/mfid"/)
                        bad = 1
                }
            }
            if (index(line, marker) == 1) {
                original = substr(line, length(marker) + 1, length(line) - length(marker) - length(suffix))
                if (!inside || substr(line, length(line) - length(suffix) + 1) != suffix || original !~ bca)
                    bad = 1
                else {
                    owned++
                    if (action == "uninstall") { print indent original; next }
                }
            } else if (inside && line ~ bca) {
                stock++
                if (action == "install" || action == "update") { print indent marker line suffix; next }
            } else if (inside && line ~ usb) usb_count++
            else if (inside && (line ~ /^<dependency[[:space:]].*"jciBCA"/ ||
                     line ~ /^<dependency[[:space:]].*"jciUSBMGR"/ || line ~ /cpusb:/)) bad = 1
            if (inside && line ~ /^<\/service[[:space:]]*>[[:space:]]*$/) inside = 0
            print
        }
        END {
            if (bad || inside || services != 1 || usb_count != 1 || stock + owned != 1) exit 1
        }
    ' "$2"
}

cpusb_prepare_write() {
    if awk '$2 == "/" && $4 ~ /(^|,)ro(,|$)/ { f = 1 } END { exit !f }' /proc/mounts; then
        ROOT_WAS_RO=1
    fi
    mount -o remount,rw / || fail "Cannot remount root read-write"
    ROOT_CHANGED=1
    UI_STATE=running
    progress 20 "Preparing the CarPlay startup test"
}

pkg_cpusb_preflight() {
    local conf
    cpusb_paths
    command -v smconf_preflight >/dev/null 2>&1 &&
        command -v smconf_register >/dev/null 2>&1 ||
        fail "CarPlay USB Startup requires the installer with shared SM configuration support"
    [ ! -e "$CPUSB_LEGACY_OPT" ] || [ -d "$LAYER_BASE/optimizer" ] ||
        fail "An unregistered Service Optimizer is active. Update it in this installer first."
    [ ! -L "$CPUSB_STATE_DIR" ] &&
        { [ ! -e "$CPUSB_STATE_DIR" ] || [ -d "$CPUSB_STATE_DIR" ]; } &&
        [ ! -L "$CPUSB_STATE_DIR/installed" ] &&
        { [ ! -e "$CPUSB_STATE_DIR/installed" ] || [ -f "$CPUSB_STATE_DIR/installed" ]; } ||
        fail "Unexpected CarPlay USB Startup state"
    [ -d "$CPUSB_CONF_DIR" ] && [ ! -L "$CPUSB_CONF_DIR" ] ||
        fail "Invalid Service Manager directory"
    smconf_preflight
    for conf in "$CPUSB_CONF_DIR/sm.conf" "$CPUSB_CONF_DIR/sm_WCP.conf"; do
        [ -f "$conf" ] && [ ! -L "$conf" ] && cpusb_edit "$MODE" "$conf" >/dev/null ||
            fail "Cannot verify the mfid dependency in $conf"
    done
    cpusb_prepare_write
}

cpusb_replace_confs() (
    local stage normal wcp
    normal="$CPUSB_CONF_DIR/sm.conf"
    wcp="$CPUSB_CONF_DIR/sm_WCP.conf"
    stage=$(mktemp -d "$CPUSB_CONF_DIR/.cpusb.XXXXXX") || return 1
    trap 'rm -f "$stage"/normal.old "$stage"/normal.new "$stage"/wcp.new; rmdir "$stage"' EXIT
    cp -p "$normal" "$stage/normal.old" &&
        cp -p "$normal" "$stage/normal.new" &&
        cp -p "$wcp" "$stage/wcp.new" &&
        cpusb_edit "$1" "$normal" > "$stage/normal.new" &&
        cpusb_edit "$1" "$wcp" > "$stage/wcp.new" || return 1
    mv -f "$stage/normal.new" "$normal" || return 1
    if ! mv -f "$stage/wcp.new" "$wcp"; then
        mv -f "$stage/normal.old" "$normal" || log "Could not roll back $normal"
        return 1
    fi
    sync
)

cpusb_change() {
    local layers layer changed
    smconf_begin
    layers=$SMCONF_SUSP
    progress 55 "Updating the mfid startup dependency"
    changed=0
    cpusb_replace_confs "$1" && changed=1
    smconf_commit
    [ "$changed" = 1 ] || fail "Cannot update both Service Manager configurations"
    for layer in $layers; do
        smconf_applied "$layer" || fail "CarPlay startup order changed, but '$layer' could not be reapplied. Retry before rebooting."
    done
}

pkg_cpusb_install() {
    mkdir -p "$CPUSB_STATE_DIR" || fail "Cannot create CarPlay USB Startup state"
    cpusb_change install
    : > "$CPUSB_STATE_DIR/installed" || fail "Cannot record installation"
    log "mfid waits for jciUSBMGR while jciBCA starts independently"
    progress 100 "CarPlay USB Startup installed"
}

pkg_cpusb_uninstall() {
    cpusb_change uninstall
    rm -f "$CPUSB_STATE_DIR/installed" || fail "Cannot remove installation state"
    rmdir "$CPUSB_STATE_DIR" 2>/dev/null || :
    log "Original mfid startup dependency restored"
    progress 100 "Original CarPlay startup order restored"
}
