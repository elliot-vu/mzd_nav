#!/bin/sh
set -eu

if [ "$#" -ne 1 ]; then
    echo "usage: $0 /absolute/path/to/extracted/rootfs" >&2
    exit 2
fi

repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
rootfs=$(CDPATH= cd -- "$1" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src=tools/radio_patch/runtime_probe.c
docker run --rm --platform linux/amd64 -v "$repo":/work:ro -v "$work":/probe -w /work \
    "${TC_IMAGE:-hud_osm-m3-builder}" sh -ec '
    gcc=/opt/m3-toolchain/bin/arm-cortexa9_neon-linux-gnueabi-gcc
    "$gcc" -std=c99 -O2 -Wall -Wextra -Werror -DPROVIDER -shared -fPIC \
        -Wl,-soname,libjcivbsamclient.so -o /probe/libjcivbsamclient.so "$1"
    "$gcc" -std=c99 -O2 -Wall -Wextra -Werror -DUIA -shared -fPIC \
        -o /probe/libjciuiasystem.so "$1" -L/probe -ljcivbsamclient
    cp /probe/libjciuiasystem.so /probe/other_ui.so
    "$gcc" -std=c99 -O2 -Wall -Wextra -Werror -o /probe/probe "$1" -ldl
' sh "$src"

docker run --rm --platform linux/arm/v7 \
    -v "$rootfs":/cmu:ro \
    -v "$work":/cmu/tmp:ro \
    -v "$work/libjcivbsamclient.so":/cmu/jci/lib/libjcivbsamclient.so:ro \
    -v "$repo/installer/packages/radio/app/lib":/cmu/home:ro \
    --entrypoint /usr/sbin/chroot "${CMU_EMU_IMAGE:-cmu_emu_armv7}" /cmu /bin/sh -ec '
    export LD_LIBRARY_PATH=/jci/lib
    /tmp/probe /tmp/libjciuiasystem.so FM FM
    export LD_PRELOAD=/home/libno_radio_autoplay.so
    for name in AM FM DAB XM; do
        /tmp/probe /tmp/libjciuiasystem.so "$name" NONE
    done
    for name in USB NONE fmradio; do
        /tmp/probe /tmp/libjciuiasystem.so "$name" "$name"
    done
    /tmp/probe /tmp/other_ui.so FM FM
'
