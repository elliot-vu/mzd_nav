#!/bin/sh
# Smoke test usercfg (bản host, D-Bus giả): settings/listen/broadcast/config/migration + /speedalert chạy worker riêng
# (khi đang áp alert chậm thì /settings vẫn trả ngay, yêu cầu alert thứ hai -> 409). Dùng: smoke.sh <build/usercfg_host>
export HUDLOG_FLUSH_MS=100   # hudlog host tests: flush quickly
BIN=${1:-build/usercfg_host}
PORT=47690; CBPORT=47691
T=$(mktemp -d) || exit 2
PIDS=""
cleanup() { { for p in $PIDS; do kill "$p"; done; wait; } 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
fail=0; n=0
ck() { n=$((n+1)); if [ "$2" = "$3" ]; then :; else fail=$((fail+1)); echo "FAIL: $1 (got '$2' want '$3')"; fi; }
u=http://127.0.0.1:$PORT

mkdir -p "$T/legacy"; printf 'enabled=0\nsource=hkt\n' > "$T/legacy/config"
python3 -I - "$CBPORT" "$T/cb.log" <<'PY' &
import sys, http.server
port, log = int(sys.argv[1]), sys.argv[2]
class H(http.server.BaseHTTPRequestHandler):
    def do_POST(s):
        n = int(s.headers['Content-Length']); b = s.rfile.read(n).decode()
        open(log, 'a').write(s.path + ' ' + b + '\n')
        s.send_response(200); s.send_header('Content-Length', '0'); s.end_headers()
    def log_message(*a): pass
http.server.HTTPServer(('127.0.0.1', port), H).serve_forever()
PY
PIDS="$!"
UC_STUB_DELAY_MS=1200 "$BIN" --port $PORT --dir "$T/d" --legacy "$T/legacy/config" --log "$T/log" &
PIDS="$PIDS $!"
sleep 1.5

ck "migrated settings" "$(curl -s $u/settings)" "source=hkt;fallback=0;autostreet=0;alertdemo=0"
ck "legacy untouched" "$(cat "$T/legacy/config" | head -1)" "enabled=0"
ck "put (old enabled/lanes keys = unknown, ignored)" "$(curl -s -X PUT -d 'enabled=0&lanes=0&fallback=1' $u/settings)" "source=hkt;fallback=1;autostreet=0;alertdemo=0"
ck "config file" "$(tr '\n' ' ' < "$T/d/config")" "source=hkt fallback=1 autostreet=0 "
ck "GET set=1 (no preflight path)" "$(curl -s "$u/settings?set=1&autostreet=1&t=123")" "source=hkt;fallback=1;autostreet=1;alertdemo=0"
ck "POST alias" "$(curl -s -X POST -d 'autostreet=0' $u/settings)" "source=hkt;fallback=1;autostreet=0;alertdemo=0"
ck "put fallback=0" "$(curl -s -X PUT -d 'fallback=0' $u/settings)" "source=hkt;fallback=0;autostreet=0;alertdemo=0"
ck "put fallback=2 -> 400" "$(curl -s -o /dev/null -w '%{http_code}' -X PUT -d 'fallback=2' $u/settings)" "400"
ck "put source=vietmap ignored" "$(curl -s -X PUT -d 'source=vietmap' $u/settings)" "source=hkt;fallback=0;autostreet=0;alertdemo=0"
ck "put fallback=1 (restore)" "$(curl -s -X PUT -d 'fallback=1' $u/settings)" "source=hkt;fallback=1;autostreet=0;alertdemo=0"
ck "put lanes=2 = unknown key, no change" "$(curl -s -X PUT -d 'lanes=2' $u/settings)" "source=hkt;fallback=1;autostreet=0;alertdemo=0"
ck "put alert in settings -> 400" "$(curl -s -o /dev/null -w '%{http_code}' -X PUT -d 'alert=2' $u/settings)" "400"
ck "delete settings -> 405" "$(curl -s -o /dev/null -w '%{http_code}' -X DELETE $u/settings)" "405"
ck "unknown -> 404" "$(curl -s -o /dev/null -w '%{http_code}' $u/nope)" "404"
ck "preflight" "$(curl -s -o /dev/null -w '%{http_code}' -X OPTIONS $u/speedalert)" "204"
ck "bad url" "$(curl -s -o /dev/null -w '%{http_code}' -X POST -d 'url=http://evil.com/x' $u/settings/listen)" "400"
curl -s -o /dev/null -X POST -d "url=http://127.0.0.1:$CBPORT/cb" $u/settings/listen
sleep 0.5
ck "immediate push on listen" "$(tail -1 "$T/cb.log")" "/cb source=hkt;fallback=1;autostreet=0;alertdemo=0"
curl -s -o /dev/null -X PUT -d 'source=waze' $u/settings
sleep 0.5
ck "broadcast on change" "$(tail -1 "$T/cb.log")" "/cb source=waze;fallback=1;autostreet=0;alertdemo=0"
L=$(wc -l < "$T/cb.log")
curl -s -o /dev/null -X PUT -d 'source=waze' $u/settings; sleep 0.4
ck "no broadcast without change" "$(wc -l < "$T/cb.log")" "$L"

ck "alert read" "$(curl -s $u/speedalert)" "alert=3;alertfailed=0"
ck "alert bad value" "$(curl -s -o /dev/null -w '%{http_code}' -X PUT -d 'alert=9' $u/speedalert)" "400"
# alert chậm (>= 1200 ms/thao tác): /settings phải trả ngay, alert thứ hai -> 409
curl -s -X PUT -d 'alert=4' $u/speedalert > "$T/alert.out" &
sleep 0.25
t0=$(python3 -I -c 'import time;print(int(time.time()*1000))')
S=$(curl -s $u/settings)
t1=$(python3 -I -c 'import time;print(int(time.time()*1000))')
ck "settings answers during alert op" "$S" "source=waze;fallback=1;autostreet=0;alertdemo=0"
[ $((t1 - t0)) -lt 300 ] && ck "settings fast" ok ok || ck "settings fast ($((t1 - t0)) ms)" slow ok
ck "put settings during alert op" "$(curl -s -X PUT -d autostreet=1 $u/settings)" "source=waze;fallback=1;autostreet=1;alertdemo=0"
ck "second alert op busy" "$(curl -s -o /dev/null -w '%{http_code}' $u/speedalert)" "409"
wait_for() { i=0; while [ $i -lt 40 ]; do [ -s "$T/alert.out" ] && return; sleep 0.25; i=$((i+1)); done; }
wait_for
ck "alert put reply" "$(cat "$T/alert.out")" "alert=4;alertfailed=0"
sleep 0.5
ck "demo in settings" "$(curl -s $u/settings)" "source=waze;fallback=1;autostreet=1;alertdemo=1"
ck "demo broadcast" "$(tail -1 "$T/cb.log" | sed 's/.*alertdemo/alertdemo/')" "alertdemo=1"
ck "alert put 2 clears demo" "$(curl -s -X PUT -d 'alert=2' $u/speedalert)" "alert=2;alertfailed=0"
sleep 0.5
ck "demo cleared" "$(curl -s $u/settings | sed 's/.*alertdemo/alertdemo/')" "alertdemo=0"
ck "unlisten" "$(curl -s -o /dev/null -w '%{http_code}' -X DELETE -d "url=http://127.0.0.1:$CBPORT/cb" $u/settings/listen)" "200"
L=$(wc -l < "$T/cb.log")
curl -s -o /dev/null -X PUT -d 'source=hkt' $u/settings; sleep 0.4
ck "no push after unlisten" "$(wc -l < "$T/cb.log")" "$L"
echo "usercfg smoke: $((n - fail))/$n passed"
[ $fail -eq 0 ]
