#!/bin/sh
# Smoke test health_svc (host): fake /proc tree + real usercfg_host / navhud_host + python stub for /health of
# drive_assist_svc and btle_svc. Checks /services, /logs, /restart (whitelist, 409/429, respawn), CORS, single instance.
# Usage: smoke.sh <build/health_host> <build/usercfg_host> <build/navhud_host>
export HUDLOG_FLUSH_MS=100   # hudlog host tests: flush quickly
HS=${1:-build/health_host}; UC=${2:-build/usercfg_host}; NH=${3:-build/navhud_host}
HP=47710; UCP=47711; NHP=47712; DAP=47713; BTP=47714; CPP=47715
T=$(mktemp -d) || exit 2
PIDS=""
cleanup() {
  { for f in "$T"/proc/*/cmdline; do [ -f "$f" ] && kill "$(basename "$(dirname "$f")")"; done
    for p in $PIDS; do kill "$p"; done; wait; } 2>/dev/null
  rm -rf "$T"
}
trap cleanup EXIT
fail=0
ck() { if [ "$2" != "$3" ]; then fail=$((fail+1)); echo "FAIL: $1 (got '$2' want '$3')"; fi; }
# jq <url> <python-expr on d>
jq() { curl -s "$1" | python3 -I -c 'import sys,json; d=json.load(sys.stdin); print(eval(sys.argv[1]))' "$2" 2>/dev/null; }
svc() { jq "http://127.0.0.1:$HP/services" "[s for s in d['services'] if s['name']=='$1'][0]$2"; }
code() { curl -s -o /dev/null -w '%{http_code}' "$@"; }
wait_for() { i=0; while [ $i -lt $(($2 * 5)) ]; do [ "$(eval "$1")" = "$3" ] && return 0; sleep 0.2; i=$((i+1)); done; return 1; }

PROC=$T/proc; TMPD=$T/tmp; PER=$T/persist
mkdir -p "$PROC" "$TMPD" "$PER/btle_shim" "$T/bin"
echo "1000.00 900.00" > "$PROC/uptime"
# fake service: registers itself in the fake /proc, removes the entry on SIGTERM
cat > "$T/fakesvc.sh" <<'FS'
#!/bin/sh
NAME=$(basename "$0"); [ -n "$1" ] && NAME=$1
PROC=${FAKE_PROC:?}
d=$PROC/$$; mkdir -p "$d"
printf '/bin/%s\0' "$NAME" > "$d/cmdline"
echo "$$ ($NAME) S 1 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 100 1 1 1" > "$d/stat"
echo "100 50 1 1 0 1 0" > "$d/statm"
[ -n "$FAKE_MAPS" ] && echo "$FAKE_MAPS" > "$d/maps"
trap 'rm -rf "$d"; exit 0' TERM INT
while :; do sleep 0.2; done
FS
chmod 755 "$T/fakesvc.sh"
for n in usercfg navigation_hud_svc drive_assist_svc btle_svc; do cp "$T/fakesvc.sh" "$T/bin/$n"; done
export FAKE_PROC=$PROC
start_fake() { sh "$T/fakesvc.sh" "$1" & PIDS="$PIDS $!"; }
start_fake usercfg; start_fake navigation_hud_svc; start_fake drive_assist_svc; start_fake btle_svc
FAKE_MAPS="7f000000 r-xp /usr/lib/libpatch-blmjcicarplay.so" start_fake jciCARPLAY
FAKE_MAPS="7f000000 r-xp /data_persist/btle_shim/libbtle_shim.so" start_fake bds

# real usercfg + navhud (host) and a python stub for the two /health endpoints
"$UC" --port $UCP --dir "$T/uc" --legacy "$T/none" --log "$T/uc.log" & PIDS="$PIDS $!"
"$NH" --port $NHP --log "$T/nh.log" & PIDS="$PIDS $!"
cat > "$T/stub.py" <<'PY'
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer
class H(BaseHTTPRequestHandler):
    def do_GET(self):
        b = open(sys.argv[2]).read().encode()
        self.send_response(200 if self.path == "/health" else 404)
        self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def log_message(self, *a): pass
HTTPServer(("127.0.0.1", int(sys.argv[1])), H).serve_forever()
PY
echo "svc=drive_assist_svc;pid=1;enabled=1;source=hkt;lanes=1;autostreet=0;speed_idx=1;lane_idx=1;fix_age_s=2;limit=50" > "$T/da.txt"
echo "svc=btle_svc;pid=2;enabled=1;source=hkt;vietmap_active=0;ble_age_s=1;limit=60;link=1;icon=254;ndist=300;street=Le Loi;lane_dirs=0x03030105" > "$T/bt.txt"
python3 -I "$T/stub.py" $DAP "$T/da.txt" & PIDS="$PIDS $!"
python3 -I "$T/stub.py" $BTP "$T/bt.txt" & PIDS="$PIDS $!"
echo "svc=carplay_so;armed=1;tbt_entity=1;road=Le Loi;turn_event=5;dist_m=250" > "$T/cp.txt"
python3 -I "$T/stub.py" $CPP "$T/cp.txt" & PIDS="$PIDS $!"

LD="$T/hudlogs"; mkdir -p "$LD"
printf '[1] old a\n[2] old b\n' > "$LD/usercfg_20261217.log"
printf '[3] line three\n[4] line "four"\n[5] line five\n' > "$LD/usercfg_20261218.log"
echo "[9] shim persist" > "$LD/btle_persist_20261218.log"

"$HS" --port $HP --log "$T/hs.log" --proc "$PROC" --tmp "$TMPD" --persist "$PER" --logdir "$LD" --ports $UCP,$NHP,$DAP,$BTP,$CPP \
      --wait-ms 1500 --bin usercfg="$T/bin/usercfg" --bin navigation_hud_svc="$T/bin/navigation_hud_svc" & HSPID=$!; PIDS="$PIDS $HSPID"
sleep 1.5

# ---- /services
ck "7 services" "$(jq http://127.0.0.1:$HP/services "len(d['services'])")" 7
ck "usercfg running" "$(svc usercfg "['running']")" True
ck "usercfg state ok" "$(svc usercfg "['state']")" ok
ck "usercfg mode has source" "$(svc usercfg "['mode']['source']")" waze
ck "usercfg uptime from stat" "$(svc usercfg "['uptime_s']")" 999
ck "usercfg rss kb" "$(svc usercfg "['rss_kb']")" $((50 * $(getconf PAGESIZE) / 1024))
ck "navhud state ok" "$(svc navigation_hud_svc "['state']")" ok
ck "navhud mode has limit_owner" "$(svc navigation_hud_svc "['mode']['limit_owner']")" none
ck "drive ok" "$(svc drive_assist_svc "['state']")" ok
ck "drive mode speed_idx" "$(svc drive_assist_svc "['mode']['speed_idx']")" 1
ck "btle ok" "$(svc btle_svc "['state']")" ok
ck "btle mode.limit passes through /services" "$(svc btle_svc "['mode']['limit']")" 60
ck "btle directions pass through /services as hex" "$(svc btle_svc "['mode']['lane_dirs']")" 0x03030105
[ -n "$HS_DUMP" ] && curl -s http://127.0.0.1:$HP/services > "$HS_DUMP"
ck "carplay lib loaded" "$(svc carplay "['lib_loaded']")" 1
ck "carplay state ok" "$(svc carplay "['state']")" ok
ck "carplay owner from navhud" "$(svc carplay "['mode']['nav_owner']")" none
ck "carplay so_up" "$(svc carplay "['mode']['so_up']")" 1
ck "carplay so_road" "$(svc carplay "['mode']['so_road']")" "Le Loi"
ck "carplay so_tbt_entity" "$(svc carplay "['mode']['so_tbt_entity']")" 1
ck "shim ok" "$(svc btle_shim "['state']")" ok
ck "shim last log line" "$(svc btle_shim "['last']")" "[9] shim persist"
ck "usercfg last log line" "$(svc usercfg "['last']")" "[5] line five"
ck "self ok" "$(svc health_svc "['state']")" ok
ck "usercfg green" "$(svc usercfg "['color']")" green
ck "usercfg restarts 0" "$(svc usercfg "['restarts']")" 0
ck "navhud sources in mode" "$(svc navigation_hud_svc "['mode']['splim_active']")" 0
ck "navhud snapshot ok" "$(svc navigation_hud_svc "['mode']['snapshot_ok']")" 1
ck "shim crash counter" "$(svc btle_shim "['crash']")" 0
ck "restart idle" "$(jq http://127.0.0.1:$HP/services "d['restart']['state']")" idle
# warn / down transitions
echo "svc=drive_assist_svc;enabled=1;speed_idx=0;lane_idx=0" > "$T/da.txt"
wait_for "svc drive_assist_svc \"['state']\"" 5 warn; ck "drive warn when idx missing" "$(svc drive_assist_svc "['state']")" warn
ck "drive yellow" "$(svc drive_assist_svc "['color']")" yellow
touch "$PER/btle_shim/btle_off"
wait_for "svc btle_shim \"['state']\"" 5 warn; ck "shim warn when btle_off" "$(svc btle_shim "['state']")" warn
rm -f "$PER/btle_shim/btle_off"
echo 3 > "$PER/btle_shim/btle_crash"
wait_for "svc btle_shim \"['crash']\"" 5 3; ck "shim crash counter 3" "$(svc btle_shim "['crash']")" 3
ck "shim yellow on crashes" "$(svc btle_shim "['color']")" yellow
kill "$(ls "$PROC" | while read p; do [ -f "$PROC/$p/cmdline" ] && grep -q bds "$PROC/$p/cmdline" && echo "$p"; done)"
wait_for "svc btle_shim \"['state']\"" 5 down; ck "shim down when bds gone" "$(svc btle_shim "['state']")" down

# ---- /logs
ck "logs lines=3 (spans rotated file)" "$(jq "http://127.0.0.1:$HP/logs?svc=usercfg&lines=4" "d['lines'][0]+'|'+str(len(d['lines']))")" "[2] old b|4"
ck "logs escaped quotes" "$(jq "http://127.0.0.1:$HP/logs?svc=usercfg&lines=2" "d['lines'][0]")" '[4] line "four"'
ck "logs unknown svc 400" "$(code "http://127.0.0.1:$HP/logs?svc=nope")" 400
ck "logs traversal 400" "$(code "http://127.0.0.1:$HP/logs?svc=../etc/passwd")" 400
ck "logs missing file" "$(jq "http://127.0.0.1:$HP/logs?svc=btle_svc" "d['exists']")" False
ck "logs lines clamp" "$(code "http://127.0.0.1:$HP/logs?svc=usercfg&lines=99999")" 200
ck "logs wrong method 405" "$(code -X POST "http://127.0.0.1:$HP/logs?svc=usercfg")" 405

# ---- misc HTTP
ck "OPTIONS 204" "$(code -X OPTIONS http://127.0.0.1:$HP/restart)" 204
ck "CORS header" "$(curl -si http://127.0.0.1:$HP/services | tr -d '\r' | grep -ci '^access-control-allow-origin: \*')" 1
ck "404" "$(code http://127.0.0.1:$HP/nothing)" 404
ck "services wrong method 405" "$(code -X POST http://127.0.0.1:$HP/services)" 405

favorite() { curl -s -X POST "http://127.0.0.1:$HP/favorite"; }
press() {
    python3 -I - "$TMPD/hud_osm_syshealth_favorite" "$1" <<'PY'
import struct, sys, time
with open(sys.argv[1], 'wb') as f:
    f.write(struct.pack('=q', time.clock_gettime_ns(time.CLOCK_MONOTONIC) // 1000000 - int(sys.argv[2])))
PY
}
ck "Favorite requires POST" "$(code "http://127.0.0.1:$HP/favorite")" 405
ck "No pending Favorite" "$(favorite)" '{"pressed":false}'
press 0
ck "Fresh Favorite" "$(favorite)" '{"pressed":true}'
ck "Favorite is consumed once" "$(favorite)" '{"pressed":false}'
press 6000
ck "Expired Favorite discarded" "$(favorite)" '{"pressed":false}'

# ---- /restart
ck "restart carplay refused" "$(code -X POST -d svc=carplay http://127.0.0.1:$HP/restart)" 400
ck "restart health_svc refused" "$(code -X POST -d svc=health_svc http://127.0.0.1:$HP/restart)" 400
ck "restart bad name refused" "$(code -X POST -d 'svc=../x' http://127.0.0.1:$HP/restart)" 400
ck "restart no svc" "$(code -X POST http://127.0.0.1:$HP/restart)" 400
ck "restart wrong method" "$(code http://127.0.0.1:$HP/restart)" 405
OLD=$(svc usercfg "['pid']")
ck "restart usercfg accepted" "$(code -X POST -d svc=usercfg http://127.0.0.1:$HP/restart)" 202
ck "concurrent restart -> 409" "$(code -X POST -d svc=navigation_hud_svc http://127.0.0.1:$HP/restart)" 409
wait_for "jq http://127.0.0.1:$HP/services \"d['restart']['state']\"" 10 ok
ck "restart finished ok" "$(jq http://127.0.0.1:$HP/services "d['restart']['state']")" ok
wait_for "svc usercfg \"['running']\"" 5 True
NEW=$(svc usercfg "['pid']")
[ -n "$NEW" ] && [ "$NEW" != "$OLD" ] || { fail=$((fail+1)); echo "FAIL: usercfg pid unchanged ($OLD -> $NEW)"; }
PIDS="$PIDS $NEW"
ck "restarted usercfg counted" "$(svc usercfg "['restarts']")" 1
ck "restarted usercfg yellow" "$(svc usercfg "['color']")" yellow
ck "ack bad svc" "$(code -X POST -d svc=zzz http://127.0.0.1:$HP/ack)" 400
ck "ack wrong method" "$(code http://127.0.0.1:$HP/ack)" 405
ck "ack ok" "$(code -X POST -d svc=usercfg http://127.0.0.1:$HP/ack)" 200
sleep 2.2
ck "usercfg green after ack" "$(svc usercfg "['color']")" green
ck "same svc again too soon -> 429" "$(code -X POST -d svc=usercfg http://127.0.0.1:$HP/restart)" 429
grep -q "restart usercfg: spawned" "$T"/hs_*.log || { fail=$((fail+1)); echo "FAIL: restart not logged"; }

# ---- single instance
"$HS" --port $((HP+9)) --log "$T/hs.log" --proc "$PROC" >/dev/null 2>&1; ck "2nd health_svc exits 0" "$?" 0
"$UC" --port $((UCP+9)) --dir "$T/uc2" --legacy "$T/none" --log "$T/uc.log" >/dev/null 2>&1; ck "2nd usercfg exits 0" "$?" 0
"$NH" --port $((NHP+9)) --log "$T/nh.log" >/dev/null 2>&1; ck "2nd navigation_hud_svc exits 0" "$?" 0
ck "usercfg still answers" "$(code http://127.0.0.1:$UCP/settings)" 200
ck "no listener from 2nd health_svc" "$(code http://127.0.0.1:$((HP+9))/services)" 000

# ---- clean stop
kill $HSPID; wait $HSPID 2>/dev/null
grep -q "health_svc stop" "$T"/hs_*.log || { fail=$((fail+1)); echo "FAIL: no stop line"; }

if [ $fail -eq 0 ]; then echo "health_svc smoke: PASS"; else echo "health_svc smoke: $fail FAILED"; fi
exit $fail
