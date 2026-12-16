#!/bin/sh
set -eu

FAKELOC="${FAKELOC_PY:-/Users/elliotvu/Downloads/fake-location/fakeloc.py}"

usage() {
    cat <<EOF
Usage:
  $(basename "$0") <lat,lon>
  $(basename "$0") <lat,> <lon>
  $(basename "$0") <fakeloc_mac_flags...>

Change fake location on an already-running VIETMAP LIVE.app without restarting it.
Examples:
  $(basename "$0") 21.035172,105.793928
  $(basename "$0") 21.035172, 105.793928
  $(basename "$0") --from 21.029903,105.802368 --to 21.035172,105.793928 --mode drive
Env: FAKELOC_PY (override fakeloc.py path)
EOF
}

if [ "$#" -eq 0 ]; then
    usage >&2
    exit 1
fi

case "$1" in
    -h|--help)
        usage
        exit 0
        ;;
    -*)
        MODE="forward"
        ;;
    *)
        if [ "$#" -eq 1 ]; then
            COORD="$(printf '%s' "$1" | tr -d ' ')"
            MODE="coord"
        elif [ "$#" -eq 2 ]; then
            LAT="${1%,}"
            LON="$2"
            COORD="$LAT,$LON"
            MODE="coord"
        else
            usage >&2
            exit 1
        fi
        ;;
esac

if [ ! -f "$FAKELOC" ]; then
    echo "fakeloc.py not found: $FAKELOC" >&2
    exit 1
fi

APP_PID="$(pgrep -f 'VIETMAP LIVE\.app/Runner|vn\.vietmap\.live\.app/Runner' | head -n 1 || true)"
if [ -z "$APP_PID" ]; then
    echo "VIETMAP LIVE is not running. Start it first with:" >&2
    echo "  tools/vmhud_mac/run_vietmap_mac.sh --no-fakeloc" >&2
    exit 1
fi

if pgrep -f 'fake-location/fakeloc\.py' >/dev/null 2>&1; then
    pkill -INT -f 'fake-location/fakeloc\.py' || true
    sleep 0.5
fi

if [ "$MODE" = "forward" ]; then
    exec python3 "$FAKELOC" mac --pid "$APP_PID" "$@"
else
    exec python3 "$FAKELOC" mac --pid "$APP_PID" --from "$COORD"
fi
