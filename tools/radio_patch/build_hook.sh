#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
output=installer/packages/radio/app/lib/libno_radio_autoplay.so
mkdir -p "$repo/$(dirname "$output")"
${DOCKER:-docker} run --rm --platform linux/amd64 -v "$repo":/work -w /work "${TC_IMAGE:-hud_osm-m3-builder}" sh -ec '
    sdk=/opt/m3-toolchain/bin/arm-cortexa9_neon-linux-gnueabi
    temporary=$(mktemp "${1%/*}/.radio-hook.XXXXXX")
    trap '"'"'rm -f "$temporary"'"'"' EXIT
    "$sdk-gcc" -std=c99 -O2 -Wall -Wextra -Werror -march=armv7-a -mtune=cortex-a9 \
        -fPIC -fvisibility=hidden -shared -Wl,--no-undefined -Wl,--build-id=none \
        -Wl,-s -Wl,-soname,libno_radio_autoplay.so -o "$temporary" \
        tools/radio_patch/preload.c -ldl -lpthread
    chmod 755 "$temporary"
    mv -f "$temporary" "$1"
' sh "$output"
