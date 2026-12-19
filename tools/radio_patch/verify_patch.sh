#!/bin/sh
# Static check of the in-memory patch: patch_data.h must be exactly what build.py derives from the
# stock UIA + radio.s, and the patched ARM call sites must behave as intended (Unicorn, verify.py).
# usage: verify_patch.sh /absolute/path/to/extracted/rootfs
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 /absolute/path/to/extracted/rootfs" >&2
    exit 2
fi
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
stock=$(CDPATH= cd -- "$1" && pwd)/jci/mmui/uia/libjciuiasystem.so
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
python3 -I "$here/build.py" "$stock" --clang "${CLANG:-clang}" --header "$work/patch_data.h" \
    --patched "$work/patched.so" >/dev/null
cmp "$work/patch_data.h" "$here/patch_data.h" ||
    { echo "patch_data.h is stale: regenerate it with build.py --header" >&2; exit 1; }
python3 -I "$here/verify.py" "$work/patched.so"
echo "Radio patch data matches radio.s and the stock UIA"
