#!/bin/sh
set -eu

DIR="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"
SRC="$DIR/cb_bridge.m"
DYLIB="$DIR/libvm_cb_bridge.dylib"
APP="/Users/elliotvu/Applications/PlayCover/VIETMAP LIVE.app/Runner"
FAKELOC="${FAKELOC_PY:-/Users/elliotvu/Downloads/fake-location/fakeloc.py}"

usage() {
    cat <<EOF
Usage: $(basename "$0") [--name <HUD_NAME>] [--no-fakeloc [APP_ARGS...] | [FAKELOC_MAC_ARGS...]]

Launches VIETMAP LIVE with libvm_cb_bridge.dylib and attaches fakeloc.py.
  (default)          Run fakeloc.py mac --pid <PID> --from 21.029903,105.802368
  --name <HUD_NAME>  Override advertised HUD name (sets VMHUD_NAME, default VIETMAP_S2_HUD)
  <args...>          Forward custom args to: fakeloc.py mac --pid <PID> <args...>
  --no-fakeloc       Launch Runner directly with DYLD_INSERT_LIBRARIES (no fakeloc)
  -h, --help         Show this help
Env: VMHUD_NAME (HUD name), VMHUD_PORT (bridge port), FAKELOC_PY (fakeloc.py path), KEEP_APP=1
EOF
}

if [ "${1:-}" = "--name" ]; then
    if [ "$#" -lt 2 ] || [ -z "${2:-}" ]; then
        echo "--name requires a HUD name" >&2
        exit 1
    fi
    export VMHUD_NAME="$2"
    shift 2
fi

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    usage
    exit 0
fi

if [ ! -f "$DYLIB" ] || [ "$SRC" -nt "$DYLIB" ]; then
    SDK="$(xcrun --sdk macosx --show-sdk-path)"
    clang -target arm64-apple-ios14.0-macabi \
        -isysroot "$SDK" \
        -iframework "$SDK/System/iOSSupport/System/Library/Frameworks" \
        -Wall -Wextra -Wno-unused-parameter -fobjc-arc -shared \
        -framework Foundation -framework CoreBluetooth \
        "$SRC" -o "$DYLIB"
    codesign --force --sign - "$DYLIB"
fi

if [ "${1:-}" = "--no-fakeloc" ]; then
    shift
    exec env DYLD_INSERT_LIBRARIES="$DYLIB" "$APP" "$@"
fi

if [ ! -f "$FAKELOC" ]; then
    echo "fakeloc.py not found: $FAKELOC" >&2
    exit 1
fi

APP_PID=""
cleanup() {
    trap - INT TERM EXIT
    if [ -n "$APP_PID" ] && [ "${KEEP_APP:-0}" != "1" ]; then
        if kill -0 "$APP_PID" 2>/dev/null; then
            kill "$APP_PID" 2>/dev/null || true
            wait "$APP_PID" 2>/dev/null || true
        fi
    fi
}
trap cleanup EXIT
trap 'cleanup; exit 130' INT
trap 'cleanup; exit 143' TERM

env DYLD_INSERT_LIBRARIES="$DYLIB" "$APP" >"$DIR/vietmap_runner.log" 2>&1 &
APP_PID=$!

i=0
while [ "$i" -lt 5 ]; do
    sleep 0.5
    if ! kill -0 "$APP_PID" 2>/dev/null; then
        echo "VIETMAP LIVE exited early; tail of $DIR/vietmap_runner.log:" >&2
        tail -n 40 "$DIR/vietmap_runner.log" >&2 || true
        APP_PID=""
        exit 1
    fi
    i=$((i + 1))
done

echo "VIETMAP LIVE running (pid=$APP_PID), log=$DIR/vietmap_runner.log"
if [ "$#" -eq 0 ]; then
    python3 "$FAKELOC" mac --pid "$APP_PID" --from 21.029903,105.802368
else
    python3 "$FAKELOC" mac --pid "$APP_PID" "$@"
fi
