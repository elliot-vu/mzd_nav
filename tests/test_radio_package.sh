#!/bin/sh
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TESTDIR=$(mktemp -d)
trap 'rm -rf "$TESTDIR"' EXIT

. "$ROOT/installer/packages/radio/package.sh"
. "$ROOT/installer/packages/nav/lib/cphud.sh"

APP="$TESTDIR/app"
RADIO_LIBRARY="$TESTDIR/libjciuiasystem.so"
RADIO_DIR="$TESTDIR/radio"
RADIO_HOOK="$RADIO_DIR/libno_radio_autoplay.so"
RADIO_PAYLOAD=lib/libno_radio_autoplay.so
RADIO_CONF_DIR="$TESTDIR/sm"
RADIO_OPT_ACTIVE="$TESTDIR/optimizer/active"
FAVORITE=/data_persist/health_svc/libsyshealth_favorite.so
RADIO_NORMAL="$RADIO_CONF_DIR/sm.conf"
RADIO_WCP="$RADIO_CONF_DIR/sm_WCP.conf"
mkdir -p "$APP/lib" "$RADIO_CONF_DIR"
printf stock > "$RADIO_LIBRARY"
printf preload > "$APP/$RADIO_PAYLOAD"
RADIO_STOCK_SHA=$(radio_sha "$RADIO_LIBRARY")
HOOK_SHA=$(radio_sha "$APP/$RADIO_PAYLOAD")
cat > "$RADIO_NORMAL" <<'CONF'
<services>
    <service name="jciMMUI" path="/jci/mmui/svcjcimmui.so">
        <dependency type="service" value="jciRadio"/>
    </service>
    <service name="other">
        <environ_var env_name="LD_PRELOAD" env_value="/other.so"/>
    </service>
</services>
CONF
sed '/name="jciMMUI"/a\
        <environ_var env_name="LD_PRELOAD" env_value="/extra.so:/data_persist/health_svc/libsyshealth_favorite.so"/>
' "$RADIO_NORMAL" > "$RADIO_WCP"
cp "$RADIO_NORMAL" "$TESTDIR/normal.stock"
cp "$RADIO_WCP" "$TESTDIR/wcp.stock"

radio_paths() { :; }
radio_prepare_write() { touch "$TESTDIR/remounted"; }
progress() { :; }
log() { :; }
fail() { printf '%s\n' "$*" >&2; exit 1; }
pkg_check_dir() {
    PKG_ERR="wrong hash"
    [ "$(radio_sha "$1/$2")" = "$HOOK_SHA" ]
}
install_file() { cp "$APP/$1" "$2"; }

run() (
    MODE=$1
    TMP=
    trap '[ -z "$TMP" ] || rm -f "$TMP"' EXIT
    pkg_radio_preflight
    case "$MODE" in
        install|update) pkg_radio_install ;;
        uninstall) pkg_radio_uninstall ;;
    esac
)
expect_failure() {
    rm -f "$TESTDIR/remounted"
    if run "$1" > "$TESTDIR/error" 2>&1; then
        printf 'Expected Radio Autoplay %s to fail\n' "$1" >&2
        exit 1
    fi
    [ ! -e "$TESTDIR/remounted" ]
}
count_hook() { grep -cF "$RADIO_HOOK" "$1"; }

printf corrupt > "$APP/$RADIO_PAYLOAD"
expect_failure install
cmp "$RADIO_NORMAL" "$TESTDIR/normal.stock"
[ ! -e "$RADIO_HOOK" ]
printf preload > "$APP/$RADIO_PAYLOAD"

# An older installer without a shared transaction must refuse an active optimizer.
mkdir -p "$RADIO_OPT_ACTIVE"
expect_failure install
rmdir "$RADIO_OPT_ACTIVE"

# The current framework brackets all SM updates with its optimizer transaction.
smconf_preflight() { echo preflight >> "$TESTDIR/optimizer.trace"; }
smconf_state() { echo off; }
smconf_begin() { echo begin >> "$TESTDIR/optimizer.trace"; }
smconf_commit() { echo commit >> "$TESTDIR/optimizer.trace"; }

printf broken > "$RADIO_WCP"
expect_failure install
cmp "$RADIO_NORMAL" "$TESTDIR/normal.stock"
cp "$TESTDIR/wcp.stock" "$RADIO_WCP"

: > "$TESTDIR/optimizer.trace"
run install
[ "$(cat "$TESTDIR/optimizer.trace")" = "$(printf 'preflight\nbegin\ncommit\n')" ]
[ "$(radio_sha "$RADIO_HOOK")" = "$HOOK_SHA" ]
[ "$(count_hook "$RADIO_NORMAL")" -eq 1 ]
[ "$(count_hook "$RADIO_WCP")" -eq 1 ]
[ "$(radio_sha "$RADIO_LIBRARY")" = "$RADIO_STOCK_SHA" ]
grep -qF "env_value=\"$RADIO_HOOK /extra.so:$FAVORITE\"" "$RADIO_WCP"
grep -qF 'env_value="/other.so"' "$RADIO_NORMAL"
run update
[ "$(count_hook "$RADIO_NORMAL")" -eq 1 ]
[ "$(count_hook "$RADIO_WCP")" -eq 1 ]

# A reboot between the two configuration writes leaves a valid hook in place.
# Update can finish a partial installation without adding duplicate entries.
cp "$TESTDIR/wcp.stock" "$RADIO_WCP"
run update
[ "$(count_hook "$RADIO_NORMAL")" -eq 1 ]
[ "$(count_hook "$RADIO_WCP")" -eq 1 ]

run uninstall
[ ! -e "$RADIO_HOOK" ]
cmp "$RADIO_NORMAL" "$TESTDIR/normal.stock"
cmp "$RADIO_WCP" "$TESTDIR/wcp.stock"
run uninstall

# Nav Favorite can install and uninstall around an active Radio package.
run install
for conf in "$RADIO_NORMAL" "$RADIO_WCP"; do
    MODE=install HADLIB="" patch_sm "$conf" "" jciMMUI "$FAVORITE" > "$conf.nav"
    mv "$conf.nav" "$conf"
    grep -qF "$FAVORITE" "$conf"
    [ "$(count_hook "$conf")" -eq 1 ]
done
run uninstall
for conf in "$RADIO_NORMAL" "$RADIO_WCP"; do
    grep -qF "$FAVORITE" "$conf"
    ! grep -qF "$RADIO_HOOK" "$conf"
done
run install
for conf in "$RADIO_NORMAL" "$RADIO_WCP"; do
    MODE=uninstall HADLIB="" patch_sm "$conf" "" jciMMUI "$FAVORITE" > "$conf.nav"
    mv "$conf.nav" "$conf"
    ! grep -qF "$FAVORITE" "$conf"
    [ "$(count_hook "$conf")" -eq 1 ]
done

printf foreign > "$RADIO_LIBRARY"
expect_failure update
run uninstall
[ "$(cat "$RADIO_LIBRARY")" = foreign ]

(
    set +u
    MYDIR="$ROOT/installer"
    . "$MYDIR/lib/packages.sh"
    # Supply the supported firmware identity without reading the host's /jci.
    pkg_fw_ok() { [ -z "$1" ] || [ "$1" = MAZ_CMU-150_74.00.324 ]; }
    pkg_scan
    pkg_valid radio
    pkg_open radio
    pkg_action_ok install
    pkg_action_ok uninstall
    pkg_needs_reboot install
    pkg_needs_reboot uninstall
)

printf 'Radio package lifecycle passed\n'
