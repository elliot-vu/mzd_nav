#!/bin/sh
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
stock_dir=${1:-}
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

. "$repo/installer/packages/cpusb/package.sh"

CPUSB_CONF_DIR="$work/sm"
CPUSB_STATE_DIR="$work/state"
CPUSB_LEGACY_OPT="$work/legacy"
LAYER_BASE="$work/layers"
normal="$CPUSB_CONF_DIR/sm.conf"
wireless="$CPUSB_CONF_DIR/sm_WCP.conf"
mkdir -p "$CPUSB_CONF_DIR"

cpusb_paths() { :; }
cpusb_prepare_write() { printf 'remount\n' >> "$work/trace"; }
smconf_preflight() { printf 'preflight\n' >> "$work/trace"; }
smconf_register() { :; }
smconf_begin() {
    SMCONF_SUSP=optimizer
    printf 'begin\n' >> "$work/trace"
}
smconf_commit() { printf 'commit\n' >> "$work/trace"; }
smconf_applied() { [ "$1" = optimizer ]; }
smconf_state() { printf 'off\n'; }
fail() { printf '%s\n' "$*" >&2; exit 1; }
log() { :; }
progress() { :; }

run() (
    MODE=$1
    TMP=
    pkg_cpusb_preflight
    case "$MODE" in
        install|update) pkg_cpusb_install ;;
        uninstall) pkg_cpusb_uninstall ;;
    esac
)

write_fixture() {
    cat > "$1" <<'XML'
<services>
    <service name="mfid" path="/usr/bin/mfid" args="">
        <dependency type="service" value="jciUSBMGR"/>
        <dependency type="service" value="jciBCA"/>
    </service>
    <service name="jciBCA" autorun="yes">
        <dependency type="service" value="bds"/>
    </service>
    <service name="unrelated" autorun="yes">
        <dependency type="service" value="jciBCA"/>
    </service>
</services>
XML
}

if [ -n "$stock_dir" ]; then
    cp "$stock_dir/sm.conf" "$work/normal.stock"
    cp "$stock_dir/sm_WCP.conf" "$work/wireless.stock"
    printf '%s\n' "Testing extracted SM configs"
else
    write_fixture "$work/normal.stock"
    sed 's/args=""/args="wcp"/' "$work/normal.stock" > "$work/wireless.stock"
    printf '%s\n' "Testing local SM fixtures"
fi
cp "$work/normal.stock" "$normal"
cp "$work/wireless.stock" "$wireless"

expect_failure() {
    cp "$normal" "$work/normal.before"
    cp "$wireless" "$work/wireless.before"
    : > "$work/trace"
    if run "$1" > "$work/error" 2>&1; then
        printf 'Expected %s to fail\n' "$1" >&2
        exit 1
    fi
    cmp "$normal" "$work/normal.before"
    cmp "$wireless" "$work/wireless.before"
    ! grep -Eq '^(remount|begin|commit)$' "$work/trace"
}

# A missing dependency without the package marker is foreign, even when only
# one configuration differs. The normal configuration must stay untouched.
awk '
    /<service .*name="mfid"/ { in_mfid=1 }
    in_mfid && /value="jciBCA"/ { next }
    /<\/service>/ { in_mfid=0 }
    { print }
' "$work/wireless.stock" > "$wireless"
expect_failure install
expect_failure uninstall
cp "$work/wireless.stock" "$wireless"

# The package must also refuse ambiguously duplicated target lines.
awk '
    /<service .*name="mfid"/ { in_mfid=1 }
    in_mfid && /value="jciBCA"/ { print }
    /<\/service>/ { in_mfid=0 }
    { print }
' "$work/wireless.stock" > "$wireless"
expect_failure install
cp "$work/wireless.stock" "$wireless"

assert_installed() {
    # Build expected output independently. Exact comparison proves that
    # other dependency lines and both USB and BCA services were preserved.
    awk '
        /<service .*name="mfid"/ { in_mfid=1 }
        in_mfid && /<dependency .*value="jciBCA"/ {
            match($0, /^[[:space:]]*/)
            print substr($0, 1, RLENGTH) "<!-- cpusb: " substr($0, RLENGTH+1) " -->"
            next
        }
        /<\/service>/ { in_mfid=0 }
        { print }
    ' "$1" > "$work/expected"
    cmp "$work/expected" "$2"
}

: > "$work/trace"
run install
[ "$(cat "$work/trace")" = "$(printf 'preflight\nremount\nbegin\ncommit')" ]
assert_installed "$work/normal.stock" "$normal"
assert_installed "$work/wireless.stock" "$wireless"
run update
assert_installed "$work/normal.stock" "$normal"
assert_installed "$work/wireless.stock" "$wireless"

# Recover if the first file was committed and the second remained stock.
cp "$work/wireless.stock" "$wireless"
run update
assert_installed "$work/normal.stock" "$normal"
assert_installed "$work/wireless.stock" "$wireless"

if [ -n "$stock_dir" ]; then
    # Exercise the actual optimizer parser and verify that its edits and
    # this package's reversible marker commute for the stock inputs.
    optimizer="$repo/installer/packages/optimizer"
    optimize() {
        awk -v RECIPE="$optimizer/recipe" -f "$optimizer/smedit.awk" "$1" "$1"
    }
    for conf in "$normal" "$wireless"; do
        cpusb_edit uninstall "$conf" > "$work/base"
        optimize "$work/base" > "$work/base.optimized"
        optimize "$conf" > "$work/marked.optimized"
        awk -v MODE=check -v RECIPE="$optimizer/recipe" -f "$optimizer/smedit.awk" \
            "$work/marked.optimized" >/dev/null
        cpusb_edit uninstall "$work/marked.optimized" > "$work/optimized.restored"
        cmp "$work/base.optimized" "$work/optimized.restored"
    done
fi

run uninstall
cmp "$work/normal.stock" "$normal"
cmp "$work/wireless.stock" "$wireless"
run uninstall
cmp "$work/normal.stock" "$normal"
cmp "$work/wireless.stock" "$wireless"

# An independent change made after installation survives uninstall.
run install
printf '%s\n' '<!-- separate installer edit -->' >> "$normal"
run uninstall
cp "$work/normal.stock" "$work/expected"
printf '%s\n' '<!-- separate installer edit -->' >> "$work/expected"
cmp "$work/expected" "$normal"
cmp "$work/wireless.stock" "$wireless"
printf '%s\n' 'CarPlay USB Startup package tests passed'
