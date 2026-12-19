#!/bin/sh
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
TESTDIR=$(mktemp -d)
trap 'rm -rf "$TESTDIR"' EXIT

. "$ROOT/installer/packages/radio/package.sh"

PKG_DIR="$TESTDIR/pkg"
RADIO_LIBRARY="$TESTDIR/libjciuiasystem.so"
RADIO_BACKUP="$RADIO_LIBRARY.radio-original"
mkdir -p "$PKG_DIR/payload"
printf stock > "$RADIO_LIBRARY"
printf PATCH > "$PKG_DIR/payload/test.bin"
printf '0 ./payload/test.bin\n' > "$PKG_DIR/payload/patch.txt"

RADIO_STOCK_SHA=$(radio_sha "$RADIO_LIBRARY")
RADIO_PATCHED_SHA=$(radio_sha "$PKG_DIR/payload/test.bin")
radio_paths() { :; }
radio_prepare_write() { touch "$TESTDIR/remounted"; }
progress() { :; }
log() { :; }
fail() { printf '%s\n' "$*" >&2; exit 1; }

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
        printf 'Expected radio %s to fail\n' "$1" >&2
        exit 1
    fi
    [ ! -e "$TESTDIR/remounted" ]
}

printf wrong > "$PKG_DIR/payload/test.bin"
expect_failure install
[ "$(radio_sha "$RADIO_LIBRARY")" = "$RADIO_STOCK_SHA" ]
[ ! -e "$RADIO_BACKUP" ]

printf PATCH > "$PKG_DIR/payload/test.bin"
# Resume after an interruption between saving the original and replacing it.
ln "$RADIO_LIBRARY" "$RADIO_BACKUP"
run install
[ "$(radio_sha "$RADIO_LIBRARY")" = "$RADIO_PATCHED_SHA" ]
[ "$(radio_sha "$RADIO_BACKUP")" = "$RADIO_STOCK_SHA" ]
run update

mv "$RADIO_BACKUP" "$RADIO_BACKUP.hold"
expect_failure uninstall
[ "$(radio_sha "$RADIO_LIBRARY")" = "$RADIO_PATCHED_SHA" ]
mv "$RADIO_BACKUP.hold" "$RADIO_BACKUP"

run uninstall
[ "$(radio_sha "$RADIO_LIBRARY")" = "$RADIO_STOCK_SHA" ]
[ ! -e "$RADIO_BACKUP" ]
run uninstall

printf foreign > "$RADIO_LIBRARY"
expect_failure install
expect_failure uninstall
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
