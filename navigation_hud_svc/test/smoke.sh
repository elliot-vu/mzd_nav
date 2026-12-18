#!/bin/sh
# Smoke test navigation_hud_svc (ban host, D-Bus gia): API /hud/*, uu tien, 409/400, lease, Msg1/Msg2/lanes ra log STUB.
# Dung: smoke.sh <build/navhud_host>
export HUDLOG_FLUSH_MS=100   # hudlog host tests: flush quickly
BIN=${1:-build/navhud_host}
PORT=47692
T=$(mktemp -d) || exit 2
PID=""
cleanup() { [ -n "$PID" ] && kill "$PID" 2>/dev/null; wait 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
fail=0
ck() { if [ "$2" != "$3" ]; then fail=$((fail+1)); echo "FAIL: $1 (got '$2' want '$3')"; fi; }
u=http://127.0.0.1:$PORT
code() { curl -s -o /dev/null -w '%{http_code}' "$@"; }

"$BIN" --port $PORT --log "$T/log" --lease 1500 --keepalive 200 &
PID=$!
sleep 1.2

# startup full clear (truoc moi frame active): msg1 rong, msg2, lanes 0, navisig 0 - dung 1 lan
SC=$(grep -n 'STUB msg1 icon=0 dist=0 unit=0 limit=0' "$T"/log_*.log | head -1 | cut -d: -f1)
ck "startup clear msg1" "$([ -n "$SC" ] && echo y)" y
grep -q 'STUB msg2 name=" "' "$T"/log_*.log; ck "startup clear msg2" $? 0
grep -q 'STUB lanes 0000000000000000' "$T"/log_*.log; ck "startup clear lanes0" $? 0
grep -q 'STUB navisig 0' "$T"/log_*.log; ck "startup clear navisig0" $? 0
ck "startup clear once" "$(grep -c 'FULL CLEAR' "$T"/log_*.log)" 1

ck "no source: data 409" "$(code -X PUT -d 'source=carplay&dist=5' $u/hud/data)" 409
ck "bad source 400" "$(code -X POST -d 'source=zzz' $u/hud/active)" 400
ck "unknown 404" "$(code $u/nope)" 404
ck "GET active 405" "$(code $u/hud/active)" 405
ck "preflight 204" "$(code -X OPTIONS $u/hud/data)" 204

ck "activate carplay" "$(curl -s -X POST -d source=carplay $u/hud/active)" ok
ck "carplay nav shown" "$(curl -s -X PUT -d 'source=carplay&turn_event=4&turn_side=1&dist=1200&unit=1&street=Le+Loi' $u/hud/data)" "ok;nav=shown;limit=-;lanes=-"
ck "carplay limit not allowed" "$(code -X PUT -d 'source=carplay&limit=50' $u/hud/data)" 400
curl -s -X POST -d source=lane $u/hud/active >/dev/null
ck "lane nav fields rejected" "$(code -X PUT -d 'source=lane&turn_event=9&dist=300&unit=1' $u/hud/data)" 400
ck "lane raw hint shown during carplay" "$(curl -s -X PUT -d 'source=lane&lane_count=3&lane_dirs=02010500000000000000000000000000&node_dist=120' $u/hud/data | cut -d';' -f4)" "lanes=shown"
curl -s -X POST -d source=splim $u/hud/active >/dev/null
curl -s -X PUT -d 'source=splim&limit=50' $u/hud/data >/dev/null
curl -s -X POST -d source=vietmap $u/hud/active >/dev/null
ck "vietmap limit wins" "$(curl -s -X PUT -d 'source=vietmap&limit=40' $u/hud/data | cut -d';' -f3)" "limit=shown"
ck "splim hidden under vietmap" "$(curl -s -X PUT -d 'source=splim&limit=60' $u/hud/data | cut -d';' -f3)" "limit=hidden"
S=$(curl -s $u/hud/snapshot)
ck "snap nav owner" "$(echo "$S" | grep '^nav_owner=')" "nav_owner=carplay"
ck "snap limit owner" "$(echo "$S" | grep '^limit_owner=')" "limit_owner=vietmap"
ck "snap limit" "$(echo "$S" | grep '^limit=')" "limit=40"
ck "snap lanes (carplay left at node -> left lane)" "$(echo "$S" | grep '^lanes=')" "lanes=0116160000000000"
ck "snap lane reason" "$(echo "$S" | grep '^lane_reason=')" "lane_reason=ok-maneuver-lanes"
ck "snap street" "$(echo "$S" | grep '^street=')" "street=Le Loi"
SR=$(curl -s $u/hud/sources)
ck "sources carplay active" "$(echo "$SR" | grep '^carplay.active=')" "carplay.active=1"
ck "sources vietmap limit raw" "$(echo "$SR" | grep '^vietmap.limit=')" "vietmap.limit=40"
ck "sources splim limit raw (hidden but kept)" "$(echo "$SR" | grep '^splim.limit=')" "splim.limit=60"
ck "sources lane hint raw" "$(echo "$SR" | grep '^lane.node_dist=')" "lane.node_dist=120"
ck "sources lane lanes (owned)" "$(echo "$SR" | grep '^lane.lanes=')" "lane.lanes=0116160000000000"
ck "sources carplay street raw" "$(echo "$SR" | grep '^carplay.street=')" "carplay.street=Le Loi"
sleep 0.5
grep -q 'STUB msg1 icon=[1-9][0-9]* dist=1200 unit=1 limit=40' "$T"/log_*.log; ck "msg1 with vietmap limit" $? 0
grep -q 'STUB lanes 0116160000000000' "$T"/log_*.log; ck "lanes sent" $? 0
grep -q 'STUB navisig' "$T"/log_*.log; ck "navisig sent" $? 0

curl -s -X POST -d source=vietmap $u/hud/deactive >/dev/null
ck "after vietmap deactive limit=splim" "$(curl -s $u/hud/snapshot | grep '^limit=')" "limit=60"
# lease: carplay giu, cac nguon khac het han sau 1.5 s khong request
sleep 2.2
S=$(curl -s $u/hud/snapshot)
ck "lease expires others" "$(echo "$S" | grep '^active=')" "active=carplay"
ck "carplay no lease" "$(echo "$S" | grep '^nav_owner=')" "nav_owner=carplay"
curl -s -X POST -d source=carplay $u/hud/deactive >/dev/null
ck "nav none after carplay off" "$(curl -s $u/hud/snapshot | grep '^nav_owner=')" "nav_owner=none"
sleep 0.5
grep -q 'STUB msg1 icon=0 dist=0 unit=0 limit=0' "$T"/log_*.log; ck "blank msg1 after deactive" $? 0
# keepalive khi dung yen: nhieu msg1 lien tiep khi dang co dan duong
curl -s -X POST -d source=carplay $u/hud/active >/dev/null
curl -s -X PUT -d 'source=carplay&turn_event=3&turn_side=2&dist=800&unit=1' $u/hud/data >/dev/null
sleep 0.3; a=$(grep -c 'STUB msg1' "$T"/log_*.log); sleep 1; b=$(grep -c 'STUB msg1' "$T"/log_*.log)
[ "$b" -gt "$a" ]; ck "keepalive re-asserts" $? 0
kill "$PID"; wait "$PID" 2>/dev/null; PID=""
grep -q 'navigation_hud_svc stop' "$T"/log_*.log; ck "clean stop" $? 0

if [ "$fail" -eq 0 ]; then echo "navhud smoke OK"; else echo "navhud smoke: $fail failure(s)"; exit 1; fi
