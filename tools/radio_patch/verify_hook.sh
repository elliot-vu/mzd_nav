#!/bin/sh
# Runtime check of libno_radio_autoplay.so against the real CMU loader and the stock UIA library.
# usage: verify_hook.sh /absolute/path/to/extracted/rootfs
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 /absolute/path/to/extracted/rootfs" >&2
    exit 2
fi

repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
rootfs=$(CDPATH= cd -- "$1" && pwd)
uia=jci/mmui/uia/libjciuiasystem.so
[ -f "$rootfs/$uia" ] || { echo "missing $rootfs/$uia" >&2; exit 2; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/bad" "$work/fake"
# Mismatch fixture: flip one byte of the last patch region (0x3dd18) in a copy of the stock UIA.
python3 -I -c '
import sys
data = bytearray(open(sys.argv[1], "rb").read())
data[0x3dd18] ^= 1
open(sys.argv[2], "wb").write(data)
' "$rootfs/$uia" "$work/bad/libjciuiasystem.so"

src=tools/radio_patch/runtime_probe.c
docker run --rm --platform linux/amd64 -v "$repo":/work:ro -v "$work":/probe -w /work \
    "${TC_IMAGE:-hud_osm-m3-builder}" sh -ec '
    gcc=/opt/m3-toolchain/bin/arm-cortexa9_neon-linux-gnueabi-gcc
    flags="-std=c99 -O2 -Wall -Wextra -Werror"
    "$gcc" $flags -DPROVIDER -shared -fPIC \
        -Wl,-soname,libjcivbsamclient.so -o /probe/libjcivbsamclient.so "$1"
    "$gcc" $flags -DUIA -shared -fPIC \
        -o /probe/fake/libjciuiasystem.so "$1" -L/probe -ljcivbsamclient
    cp /probe/fake/libjciuiasystem.so /probe/other_ui.so
    "$gcc" $flags -Itools/radio_patch -o /probe/probe "$1" -ldl
    # Same source and flags as the payload; only the log directory differs so the log can be read back.
    "$gcc" $flags -march=armv7-a -mtune=cortex-a9 -fPIC -fvisibility=hidden -shared \
        -Wl,--no-undefined -Wl,-soname,libno_radio_autoplay.so \
        -DRADIO_LOG_DIR="\"/tmp/hudlogs\"" -o /probe/hook_test.so tools/radio_patch/preload.c -ldl -lpthread
    chmod -R a+rwX /probe
' sh "$src"

docker run --rm --platform linux/arm/v7 \
    -v "$rootfs":/cmu:ro \
    -v "$work":/cmu/tmp \
    -v "$work/libjcivbsamclient.so":/cmu/jci/lib/libjcivbsamclient.so:ro \
    -v "$repo/installer/packages/radio/app/lib":/cmu/home:ro \
    --entrypoint /usr/sbin/chroot "${CMU_EMU_IMAGE:-cmu_emu_armv7}" /cmu /bin/sh -ec '
    export LD_LIBRARY_PATH=/jci/lib
    fake=/tmp/fake/libjciuiasystem.so
    real=/jci/mmui/uia/libjciuiasystem.so
    bad=/tmp/bad/libjciuiasystem.so
    # jciMMUI already has these loaded globally when it opens the UIA; the probe has to bring them.
    deps="${UIA_DEPS:-/usr/lib/libwebsockets.so.0}"

    echo "== without the hook: nothing changes"
    /tmp/probe hook $fake FM FM
    LD_PRELOAD="$deps" /tmp/probe patch $real stock none stock

    for hook in /tmp/hook_test.so /home/libno_radio_autoplay.so; do
        echo "== LD_PRELOAD=$hook"
        export LD_PRELOAD=$hook
        for name in AM FM DAB XM; do
            /tmp/probe hook $fake "$name" NONE
        done
        for name in USB NONE fmradio BTAUDIO; do
            /tmp/probe hook $fake "$name" "$name"
        done
        /tmp/probe hook /tmp/other_ui.so FM FM
        /tmp/probe boot $fake
        LD_PRELOAD="$hook $deps" /tmp/probe patch $real stock enable applied
        LD_PRELOAD="$hook $deps" /tmp/probe patch $real stock watcher applied
        LD_PRELOAD="$hook $deps" /tmp/probe patch $bad mismatch enable mismatch
        LD_PRELOAD="$hook $deps" /tmp/probe patch $bad mismatch watcher mismatch
        unset LD_PRELOAD
    done
'

log=$(ls "$work"/hudlogs/radio_*.log 2>/dev/null | head -n 1)
[ -n "$log" ] || { echo "no radio log written" >&2; exit 1; }
for want in 'hook 3.2 loaded pid=' 'patch=ok regions=10 trigger=enable' 'patch=ok regions=10 trigger=watcher' \
    'patch=skipped reason=mismatch offset=0x3dd18 trigger=enable' \
    'patch=skipped reason=mismatch offset=0x3dd18 trigger=watcher' \
    'patch=skipped reason=layout trigger=enable' \
    'active=FM prev=USB broadcast=FM current=FM -> active=NONE' \
    'active=USB prev=USB broadcast=FM current=FM -> active=USB' \
    'enable: LastModeStatus subscriber wrapped result=0' \
    'boot radio stop: SourceSelect on=CMUMEDIA off=FM rc=42' 'boot radio stop: SourceSelect on=CMUMEDIA off=DAB rc=42' \
    'boot radio stop: SourceSelect on=CMUMEDIA off=XM rc=42' 'SetLastMode #1 active=AM prev=USB broadcast=FM -> active=NONE' 'GetLastMode requested result=0'; do
    grep -qF -- "$want" "$log" || { echo "radio log lacks: $want" >&2; sed -n 1,60p "$log" >&2; exit 1; }
done
echo "--- radio log sample ---"
grep -F -e 'loaded pid' -e 'patch=' "$log" | head -n 8
echo "Radio hook runtime verification passed"
