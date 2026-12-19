#!/bin/sh
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
fixture=$(mktemp -d)
trap 'rm -rf "$fixture"' EXIT
cc -std=c99 -Wall -Wextra -Werror -DWINDOW_SEC=2 \
    "-DTIMING_LOG=\"$fixture/boot-timing.log\"" \
    "-DPREVIOUS_LOG=\"$fixture/boot-timing-previous.log\"" \
    "-DUSB_READY=\"$fixture/usb-ready\"" \
    "-DCPUSB_STATE=\"$fixture/cpusb-installed\"" \
    "-DFRAME_MARKER=\"$fixture/frame\"" \
    "$repo/src/cptime/boot_timing.c" -o "$fixture/observer"
current="$fixture/boot-timing.log"
previous="$fixture/boot-timing-previous.log"

# Missing signals get explicit timeout records.
"$fixture/observer"
grep -q 'event=observer_start source=baseline' "$current"
grep -q 'event=usb_driver_ready_missing source=observer_timeout' "$current"
grep -q 'event=first_frame_at_sink_missing source=observer_timeout' "$current"

# On a new run, a ready flag that predates the process is labeled accordingly.
touch "$fixture/cpusb-installed" "$fixture/usb-ready"
printf '7\n' > "$fixture/frame"
"$fixture/observer"
grep -q 'event=observer_start source=cpusb_installed' "$current"
grep -q 'event=usb_driver_ready source=already_present' "$current"
grep -qx 'uptime_ms=7 event=first_frame_at_sink source=video_sink' "$current"
grep -q 'event=observer_start source=baseline' "$previous"

# A frame observed after the process starts still uses the producer timestamp.
mv "$fixture/usb-ready" "$fixture/usb-hidden"
printf 'incomplete' > "$fixture/frame"
"$fixture/observer" &
observer_pid=$!
tries=0
while ! grep -q 'event=observer_start' "$current" 2>/dev/null || [ ! -s "$previous" ]; do
    tries=$((tries + 1))
    [ "$tries" -lt 15 ]
    sleep 0.1
done
sleep 0.2
mv "$fixture/usb-hidden" "$fixture/usb-ready"
printf '8\n' > "$fixture/frame"
wait "$observer_pid"
grep -q 'event=usb_driver_ready source=ready_flag' "$current"
grep -qx 'uptime_ms=8 event=first_frame_at_sink source=video_sink' "$current"
! grep -q 'event=.*_missing' "$current"

printf '%s\n' 'CarPlay Boot Timing observer tests passed'
