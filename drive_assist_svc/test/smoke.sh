#!/bin/sh
# Smoke test drive_assist_svc (ban host): chay that voi navigation_hud_svc host (D-Bus gia) + usercfg host (D-Bus gia).
# GPS gia: file /tmp/da_smoke/stub_fix.txt ("lat lon spd crs", -DDA_HOST_STUB). Kiem: activate splim/lane, PUT limit/lanes,
# lane theo mui ten CarPlay (GET /hud/snapshot), deactive khi tat, source=vietmap khong activate splim.
# Dung: smoke.sh <build/drive_assist_host> <build/navhud_host> <build/usercfg_host>
export HUDLOG_FLUSH_MS=100   # hudlog host tests: flush quickly
DA=${1:-build/drive_assist_host}; NH=${2:-build/navhud_host}; UC=${3:-build/usercfg_host}
NHP=47694; UCP=47695; D=/tmp/da_smoke           # phai khop DA_HOSTDEF trong Makefile
T=$(mktemp -d) || exit 2
PIDS=""
cleanup() { { for p in $PIDS; do kill "$p"; done; wait; } 2>/dev/null; rm -rf "$T" "$D"; }
trap cleanup EXIT
fail=0
ck() { if [ "$2" != "$3" ]; then fail=$((fail+1)); echo "FAIL: $1 (got '$2' want '$3')"; fi; }
snap() { curl -s http://127.0.0.1:$NHP/hud/snapshot | grep "^$1=" | cut -d= -f2-; }
# wait_snap <key> <value> <timeout_s>: doi toi khi snapshot[key]==value, in gia tri cuoi
wait_snap() { i=0; while [ $i -lt $(($3 * 5)) ]; do v=$(snap "$1"); [ "$v" = "$2" ] && { echo "$v"; return; }; sleep 0.2; i=$((i+1)); done; echo "$v"; }
fix() { echo "$1 105.8 19.4 0.0" > $D/stub_fix.txt; }

rm -rf "$D"; mkdir -p "$D"
python3 -I - "$T/s.geojson" <<'PY'
import sys, json
def ft(i, c, lanes=None):
    p = {"id": i, "roadType": 1, "fwdDirection": True, "revDirection": False, "fwdMaxSpeed": 50}
    if lanes: p["fwdLanes"] = lanes
    return {"type": "Feature", "properties": p, "geometry": {"type": "LineString", "coordinates": c}}
lanes = {"node": [105.8, 21.002], "lane_count": 3, "lanes": [
    {"index": 0, "directions": ["left"]}, {"index": 1, "directions": ["straight"]}, {"index": 2, "directions": ["straight"]}]}
open(sys.argv[1], "w").write(json.dumps({"type": "FeatureCollection", "features": [
    ft(1001, [[105.8, 20.998], [105.8, 21.0]]), ft(1002, [[105.8, 21.0], [105.8, 21.002]], lanes)]}, separators=(",", ":")))
PY
python3 -I scripts/build_index.py "$T/s.geojson" --source waze --speed-out "$D/vn_speed_waze.idx" --lanes-out "$D/vn_lanes_waze.idx" >/dev/null || { echo "FAIL: build idx"; exit 1; }

"$NH" --port $NHP --log "$T/nh.log" --lease 10000 --keepalive 500 & PIDS="$!"
"$UC" --port $UCP --dir "$T/uc" --legacy "$T/none" --log "$T/uc.log" & PIDS="$PIDS $!"
sleep 1
fix 21.0005
"$DA" --log "$T/da.log" & PIDS="$PIDS $!"

ck "limit published (splim)" "$(wait_snap limit 50 8)" 50
ck "limit owner splim" "$(snap limit_owner)" splim
ck "idle lane frame: nav owner lane" "$(snap nav_owner)" lane
ck "idle lanes: straight marked" "$(wait_snap lanes 1601010000000000 3)" 1601010000000000
ck "lanes owner lane" "$(snap lanes_owner)" lane

# lane theo mui ten CarPlay: re trai -> chi lan 0 (trai) duoc danh dau
curl -s -o /dev/null -X POST -d source=carplay http://127.0.0.1:$NHP/hud/active
curl -s -o /dev/null -X PUT -d 'source=carplay&turn_event=4&turn_side=1&dist=100&unit=1' http://127.0.0.1:$NHP/hud/data
fix 21.0008
ck "carplay left turn -> lane 0 marked" "$(wait_snap lanes 0116160000000000 6)" 0116160000000000
ck "carplay keeps nav owner" "$(snap nav_owner)" carplay
curl -s -o /dev/null -X POST -d source=carplay http://127.0.0.1:$NHP/hud/deactive

# tat enabled -> splim deactive (limit_owner=none, limit=0)
curl -s -o /dev/null -X PUT -d 'enabled=0' http://127.0.0.1:$UCP/settings
ck "disabled -> limit owner none" "$(wait_snap limit_owner none 8)" none
ck "disabled -> limit 0" "$(snap limit)" 0
# bat lai
curl -s -o /dev/null -X PUT -d 'enabled=1' http://127.0.0.1:$UCP/settings
fix 21.0005
ck "re-enabled -> limit 50" "$(wait_snap limit 50 10)" 50
# source=vietmap: drive_assist KHONG activate splim (gioi han do .so/BLE lo)
curl -s -o /dev/null -X PUT -d 'source=vietmap' http://127.0.0.1:$UCP/settings
ck "vietmap: splim not active" "$(wait_snap limit_owner none 8)" none
case "$(snap active)" in *splim*) fail=$((fail+1)); echo "FAIL: splim still active under source=vietmap";; esac
# lanes=0 va enabled -> khong con nguon nao
curl -s -o /dev/null -X PUT -d 'lanes=0' http://127.0.0.1:$UCP/settings
ck "lanes off -> no lane source" "$(wait_snap lanes_owner none 8)" none
ck "lanes=2 rejected" "$(curl -s -o /dev/null -w '%{http_code}' -X PUT -d 'lanes=2' http://127.0.0.1:$UCP/settings)" 400

[ $fail -eq 0 ] && echo "drive_assist smoke: ok" || { echo "drive_assist smoke: $fail FAIL"; tail -20 "$T"/da_*.log; }
[ $fail -eq 0 ]
