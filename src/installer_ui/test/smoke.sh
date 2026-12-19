#!/bin/sh
# Host test for installer_ui: token rejection, bad requests, status JSON, action/ready files, exit.
# usage: smoke.sh <installer_ui_host>
BIN=${1:?installer_ui binary}
HERE=$(cd "$(dirname "$0")" && pwd)
WWW="$HERE/../www"
D=$(mktemp -d "${TMPDIR:-/tmp}/iuitest.XXXXXX") || exit 1
PASS=0; FAIL=0
ok()  { PASS=$((PASS+1)); }
bad() { FAIL=$((FAIL+1)); echo "FAIL: $1"; }
eq()  { [ "$2" = "$3" ] && ok || bad "$1: got '$2' want '$3'"; }
has() { case "$2" in *"$3"*) ok ;; *) bad "$1: '$3' not in '$2'" ;; esac; }
PID=""
trap '[ -z "$PID" ] || kill $PID 2>/dev/null; rm -rf "$D"' EXIT INT TERM
command -v curl >/dev/null || { echo "installer_ui smoke: curl missing, SKIP"; exit 0; }

cat > "$D/status" <<'S'
state=running
action=install
pct=45
step=Copying "files"
msg=Hello\there
installed=1
version=build abc
stepi=2
countdown=0
reboot_pending=1
ask_h=Reboot now?
ask_yes=Reboot
ask_no=Not now
steps=One|Two|Three
S
printf 'line1\nline "2"\nline3\nline4\nline5\n' > "$D/log"
"$BIN" --www "$WWW" --status "$D/status" --req "$D/req" --log "$D/log" --port-file "$D/port" --idle 30 &
PID=$!
i=0; while [ ! -s "$D/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
read PORT TOKEN < "$D/port"
[ -n "$PORT" ] && [ "${#TOKEN}" = 32 ] && ok || bad "port-file ($PORT/$TOKEN)"
B="http://127.0.0.1:$PORT"
code() { curl -s -o /dev/null -m 5 -w '%{http_code}' "$@"; }

eq "no token" "$(code "$B/status")" 403
eq "bad token" "$(code "$B/status?t=00000000000000000000000000000000")" 403
eq "short token" "$(code "$B/status?t=${TOKEN%??}")" 403
eq "token prefix+extra" "$(code "$B/status?t=${TOKEN}zz")" 403
eq "token query" "$(code "$B/status?t=$TOKEN")" 200
eq "token header" "$(code -H "X-Token: $TOKEN" "$B/status")" 200
eq "post no token" "$(code -X POST -d a=install "$B/action")" 403
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "state" "$J" '"state":"running"'
has "action" "$J" '"action":"install"'
has "pct" "$J" '"pct":45'
has "step esc" "$J" '"step":"Copying \"files\""'
has "msg" "$J" '"msg":"Hello\\there"'
has "installed" "$J" '"installed":true'
has "version" "$J" '"version":"build abc"'
has "steps" "$J" '"steps":["One","Two","Three"]'
has "stepi" "$J" '"stepi":2'
has "log tail" "$J" '"log_tail":["line \"2\"","line3","line4","line5"]'
printf 'state=bogus\npct=999\n' > "$D/status"
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "bad state -> wait" "$J" '"state":"wait"'
has "pct clamp" "$J" '"pct":100'
rm -f "$D/status"
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "missing status" "$J" '"state":"wait"'

# home state + features
printf 'state=home\nfeature=\nfeats=hud|x2|BAD!|toolongidentifier1\nf_hud=Mazda HUD|CarPlay "HUD"|Installed · build abc|1\nf_x2=Second||Not installed|0\nf_BAD!=no|no|no|1\n' > "$D/status"
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "home state" "$J" '"state":"home"'
has "feature empty" "$J" '"feature":""'
has "feature hud" "$J" '"features":[{"id":"hud","title":"Mazda HUD","desc":"CarPlay \"HUD\"","status":"Installed · build abc","on":true,"ok":true,"why":""},{"id":"x2","title":"Second","desc":"","status":"Not installed","on":false,"ok":true,"why":""}]'
printf 'state=menu\nfeature=hud\nfeats=hud\nf_hud=T|D|S|0\n' > "$D/status"
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "menu feature" "$J" '"feature":"hud"'
has "feature off" "$J" '"on":false'
printf 'state=home\nfeats=a1|b2\nf_a1=A|d|Needs a newer installer|0|0|Needs a newer installer\nf_b2=B|d|ok|0|1|\n' > "$D/status"
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "disabled row ok false" "$J" '"ok":false,"why":"Needs a newer installer"'
has "enabled row ok true" "$J" '"id":"b2","title":"B","desc":"d","status":"ok","on":false,"ok":true'
printf 'state=menu\nfeature=hud\nfeats=hud\nf_hud=T|D|S|0|1|\npk_actions=install bogus logs\npk_reboot=install\npk_install_desc=Do "it"\npk_uninstall_desc=Remove\npk_logs_desc=Logs\npk_uninstall_confirm=Sure?\n' > "$D/status"
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "pkg actions whitelist" "$J" '"actions":["install","logs"]'
has "pkg reboot" "$J" '"reboot":["install"]'
has "pkg install desc escaped" "$J" '"install_desc":"Do \"it\""'
has "pkg confirm" "$J" '"confirm":"Sure?"'
printf 'state=menu\nfeature=hud\nfeats=hud\nf_hud=T|D|S|0\n' > "$D/status"
printf 'state=menu\nfeature=BAD!\nfeats=hud\n' > "$D/status"
J=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "bad feature id -> empty" "$J" '"feature":""'
has "missing f_ line -> no feature" "$J" '"features":[]'
rm -f "$D/status"

# static files + token substitution; whitelist only
H=$(curl -s -m 5 "$B/index.html?t=$TOKEN")
has "index served" "$H" '<html'
case "$H" in *__TOKEN__*) bad "token placeholder left" ;; *) ok ;; esac
has "token injected" "$H" "$TOKEN"
eq "css" "$(code "$B/ui.css?t=$TOKEN")" 200
eq "js" "$(code "$B/ui.js?t=$TOKEN")" 200
curl -s "$B/index.html?t=$TOKEN" | grep -q 'id="p-time"' && ok || bad "index: thieu #p-time rieng"
curl -s "$B/ui.js?t=$TOKEN" | grep -q "setTxt('p-time'" && ok || bad "ui.js: thieu setTxt p-time"
curl -s "$B/ui.js?t=$TOKEN" | grep "setTxt('p-msg'" | grep -q elapsed && bad "ui.js: p-msg con chua elapsed" || ok
eq "traversal" "$(code --path-as-is "$B/../main.c?t=$TOKEN")" 404
eq "other file" "$(code "$B/main.c?t=$TOKEN")" 404

# bad actions
eq "GET /action" "$(code "$B/action?t=$TOKEN")" 404
eq "DELETE" "$(code -X DELETE "$B/status?t=$TOKEN")" 405
eq "empty body" "$(code -X POST -H 'Content-Length: 0' "$B/action?t=$TOKEN")" 400
eq "bad key" "$(code -X POST -d 'b=install' "$B/action?t=$TOKEN")" 400
eq "bad value" "$(code -X POST -d 'a=rm -rf' "$B/action?t=$TOKEN")" 400
eq "path value" "$(code -X POST -d 'a=install/../x' "$B/action?t=$TOKEN")" 400
eq "extra field" "$(code -X POST -d 'a=install&b=1' "$B/action?t=$TOKEN")" 400
eq "open-BAD!" "$(code -X POST -d 'a=open-BAD!' "$B/action?t=$TOKEN")" 400
eq "open- empty" "$(code -X POST -d 'a=open-' "$B/action?t=$TOKEN")" 400
eq "open- upper" "$(code -X POST -d 'a=open-HUD' "$B/action?t=$TOKEN")" 400
eq "open- too long" "$(code -X POST -d 'a=open-abcdefghijklm' "$B/action?t=$TOKEN")" 400
eq "open- path" "$(code -X POST -d 'a=open-a/../b' "$B/action?t=$TOKEN")" 400
eq "oversize body" "$(code -X POST -d "a=$(printf 'x%.0s' $(seq 1 100))" "$B/action?t=$TOKEN")" 413
[ ! -e "$D/req" ] && ok || bad "req file created by a bad request"

# ready + action + 409 until consumed
eq "ready" "$(code -X POST -d a=ready "$B/action?t=$TOKEN")" 204
[ -e "$D/req.ready" ] && ok || bad "ready file"
eq "install" "$(code -X POST -d a=install "$B/action?t=$TOKEN")" 204
eq "req content" "$(cat "$D/req")" install
eq "second action 409" "$(code -X POST -d a=logs "$B/action?t=$TOKEN")" 409
rm -f "$D/req"
eq "open-hud 204" "$(code -X POST -d a=open-hud "$B/action?t=$TOKEN")" 204
eq "open-hud content" "$(cat "$D/req")" open-hud
rm -f "$D/req"
eq "open-12chars" "$(code -X POST -d a=open-abcdefghijkl "$B/action?t=$TOKEN")" 204
rm -f "$D/req"
eq "back 204" "$(code -X POST -d a=back "$B/action?t=$TOKEN")" 204
eq "back content" "$(cat "$D/req")" back
rm -f "$D/req"
eq "after consume" "$(code -X POST -d a=reboot "$B/action?t=$TOKEN")" 204
eq "reboot content" "$(cat "$D/req")" reboot
rm -f "$D/req"
# garbage over a raw socket must not kill it
printf 'GARBAGE\r\n\r\n' | (command -v nc >/dev/null && nc -w 1 127.0.0.1 "$PORT" >/dev/null 2>&1); 
kill -0 $PID 2>/dev/null && ok || bad "died on garbage"
# reboot_pending / ask labels in /status; "later" is an accepted request word
printf "state=home\nreboot_pending=1\nask_h=Reboot now?\nask_yes=Reboot\nask_no=Not now\n" > "$D/status.new" && mv "$D/status.new" "$D/status"
ST=$(curl -s -m 5 "$B/status?t=$TOKEN")
has "reboot_pending" "$ST" '"reboot_pending":1'
has "ask_h" "$ST" '"ask_h":"Reboot now?"'
has "ask_yes" "$ST" '"ask_yes":"Reboot"'
eq "later 204" "$(code -X POST -d a=later "$B/action?t=$TOKEN")" 204
rm -f "$D/req"
# exit
eq "exit" "$(code -X POST -d a=exit "$B/action?t=$TOKEN")" 204
i=0; while kill -0 $PID 2>/dev/null && [ $i -lt 30 ]; do sleep 0.1; i=$((i+1)); done
kill -0 $PID 2>/dev/null && bad "still running after exit" || ok
wait $PID 2>/dev/null; PID=""

# evdev input: fake device (a FIFO under --input-dir, written like the kernel would), probe log, /input queue
if command -v python3 >/dev/null; then
    mkdir -p "$D/in" && mkfifo "$D/in/event0" && mkfifo "$D/in/mouse0"
    "$BIN" --www "$WWW" --status "$D/status" --req "$D/req3" --port-file "$D/port3" --idle 30 --input-dir "$D/in" --probe "$D/probe.log" &
    PID=$!
    i=0; while [ ! -s "$D/port3" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
    read PORT3 TOKEN3 < "$D/port3"
    ( python3 -I -c '
import struct, sys, time
f = open(sys.argv[1], "wb", buffering=0)
fmt = "@llHHi"
for t, c, v in [(0,0,0),(2,8,1),(2,8,-1),(1,28,1),(1,28,0),(1,1,1)]:
    f.write(struct.pack(fmt, 1, 2, t, c, v))
time.sleep(1.5)
' "$D/in/event0" ) &
    WP=$!
    sleep 1
    J=$(curl -s -m 5 "http://127.0.0.1:$PORT3/input?since=0&t=$TOKEN3")
    eq "input events" "$J" '{"seq":4,"ev":["next","prev","select","back"]}'
    J=$(curl -s -m 5 "http://127.0.0.1:$PORT3/input?since=3&t=$TOKEN3")
    eq "input since" "$J" '{"seq":4,"ev":["back"]}'
    eq "input needs token" "$(code "http://127.0.0.1:$PORT3/input?since=0")" 403
    eq "probe key" "$(code -X POST -d k=77 "http://127.0.0.1:$PORT3/probe?t=$TOKEN3")" 204
    eq "probe bad" "$(code -X POST -d k=abc "http://127.0.0.1:$PORT3/probe?t=$TOKEN3")" 400
    wait $WP 2>/dev/null
    grep -q "ls $D/in\|--- ls $D/in" "$D/probe.log" && ok || bad "probe: no device list"
    grep -q "^event0$" "$D/probe.log" && ok || bad "probe: event0 not listed"
    grep -q "ev dev=0 type=2 code=8 value=1" "$D/probe.log" && ok || bad "probe: raw event not logged"
    grep -q "dom keydown keyCode=77" "$D/probe.log" && ok || bad "probe: dom key not logged"
    kill $PID 2>/dev/null; wait $PID 2>/dev/null; PID=""
fi
# idle timeout
"$BIN" --www "$WWW" --status "$D/status" --req "$D/req2" --port-file "$D/port2" --idle 1 &
PID=$!
i=0; while kill -0 $PID 2>/dev/null && [ $i -lt 60 ]; do sleep 0.1; i=$((i+1)); done
kill -0 $PID 2>/dev/null && bad "idle timeout" || ok
wait $PID 2>/dev/null; PID=""
# bad args
"$BIN" --bogus 1 >/dev/null 2>&1; eq "bad args rc" $? 2

echo "installer_ui smoke: pass=$PASS fail=$FAIL"
[ "$FAIL" = 0 ]
