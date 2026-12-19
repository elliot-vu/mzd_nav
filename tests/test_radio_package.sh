#!/bin/sh
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TESTDIR=$(mktemp -d)
trap 'rm -rf "$TESTDIR"' EXIT

. "$ROOT/installer/packages/radio/package.sh"
. "$ROOT/installer/packages/nav/lib/cphud.sh"

APP="$TESTDIR/app"
RADIO_LIBRARY="$TESTDIR/libjciuiasystem.so"
RADIO_VBS_CLIENT="$TESTDIR/libjcivbsamclient.so"
RADIO_DIR="$TESTDIR/radio"
RADIO_HOOK="$RADIO_DIR/libno_radio_autoplay.so"
RADIO_PAYLOAD=lib/libno_radio_autoplay.so
RADIO_CONF_DIR="$TESTDIR/sm"
RADIO_OPT_ACTIVE="$TESTDIR/optimizer/active"
FAVORITE=/data_persist/health_svc/libsyshealth_favorite.so
RADIO_NORMAL="$RADIO_CONF_DIR/sm.conf"
RADIO_WCP="$RADIO_CONF_DIR/sm_WCP.conf"
mkdir -p "$APP/lib" "$RADIO_CONF_DIR"
arm_header() {
    printf '\177ELF\001\001\001\000\000\000\000\000\000\000\000\000\003\000\050\000'
}
{
    arm_header
    printf '\000VBS_AM_GetLastMode\000VBS_AM_LastModeStatus_enable\000'
} > "$TESTDIR/stock"
cp "$TESTDIR/stock" "$RADIO_LIBRARY"
cp "$TESTDIR/stock" "$RADIO_VBS_CLIENT"
printf preload > "$TESTDIR/hook"
cp "$TESTDIR/hook" "$APP/$RADIO_PAYLOAD"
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
log() { printf '%s\n' "$*" >> "$TESTDIR/log"; }
STOCK_SUM=cf270e4fdec716e4706211b3b488bf28
md5sum() { printf '%s  %s\n' "$STOCK_SUM" "$1"; }
fail() { printf '%s\n' "$*" >&2; exit 1; }
pkg_check_dir() {
    PKG_ERR="wrong hash"
    cmp -s "$1/$2" "$TESTDIR/hook"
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

# An ARM ELF without the VBS startup API is also unsupported.
arm_header > "$RADIO_VBS_CLIENT"
expect_failure install
cp "$TESTDIR/stock" "$RADIO_VBS_CLIENT"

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
cmp "$RADIO_HOOK" "$TESTDIR/hook"
[ "$(count_hook "$RADIO_NORMAL")" -eq 1 ]
[ "$(count_hook "$RADIO_WCP")" -eq 1 ]
cmp "$RADIO_LIBRARY" "$TESTDIR/stock"
grep -qF 'full protection (hook + in-memory patch)' "$TESTDIR/log"
! grep -qF WARNING "$TESTDIR/log"
grep -qF "env_value=\"$RADIO_HOOK /extra.so:$FAVORITE\"" "$RADIO_WCP"
grep -qF 'env_value="/other.so"' "$RADIO_NORMAL"
# An unrecognised MMUI System build still installs: the hook alone stays active, with a warning.
: > "$TESTDIR/log"
STOCK_SUM=00000000000000000000000000000000
printf 'old preload' > "$RADIO_HOOK"
run update
grep -qF 'WARNING: Radio Autoplay: MMUI System library md5 00000000000000000000000000000000' "$TESTDIR/log"
STOCK_SUM=cf270e4fdec716e4706211b3b488bf28
cmp "$RADIO_HOOK" "$TESTDIR/hook"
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
    pkg_scan
    pkg_valid radio
    pkg_open radio
    pkg_action_ok install
    pkg_action_ok uninstall
    pkg_needs_reboot install
    pkg_needs_reboot uninstall
)

# The built hook (3.2) exports the three VBS wrappers and carries the 3.2 strings.
BUILT="$ROOT/installer/packages/radio/app/lib/libno_radio_autoplay.so"
for sym in VBS_AM_LastModeStatus_enable VBS_AM_GetLastMode VBS_AM_SetLastMode; do
    LC_ALL=C grep -aFq "$sym" "$BUILT"
done
LC_ALL=C grep -aFq 'hook 3.2 loaded' "$BUILT"
LC_ALL=C grep -aFq 'boot radio stop' "$BUILT"
grep -qx 'version=3.3' "$ROOT/installer/packages/radio/package.conf"

printf 'Radio package lifecycle passed\n'
