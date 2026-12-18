#!/bin/sh
# Smoke test btle_svc (ban host): chay that voi navigation_hud_svc host (D-Bus gia) + usercfg host (D-Bus gia).
# UDP gia (thay libbtle_shim.so) -> btle_svc -> HTTP that toi navhud host. Kiem: activate/PUT limit + nav (/hud/snapshot,
# limit_owner=vietmap), link=0 -> deactive, callback settings (source/enabled/alertdemo), nav/limit kem street,
# tai kich hoat sau khi navhud khoi dong lai, UDP sai bi bo.
# Dung: smoke.sh <build/btle_svc_host> <build/navhud_host> <build/usercfg_host>
export HUDLOG_FLUSH_MS=100   # hudlog host tests: flush quickly
BT=${1:-build/btle_svc_host}; NH=${2:-build/navhud_host}; UC=${3:-build/usercfg_host}
NHP=47697; UCP=47698; UDP=47702            # phai khop BT_HOSTDEF trong Makefile
T=$(mktemp -d) || exit 2
PIDS=""; NHPID=""
cleanup() { { for p in $PIDS $NHPID; do kill "$p"; done; wait; } 2>/dev/null; rm -rf "$T"; }
trap cleanup EXIT
fail=0
ck() { if [ "$2" != "$3" ]; then fail=$((fail+1)); echo "FAIL: $1 (got '$2' want '$3')"; fi; }
snap() { curl -s http://127.0.0.1:$NHP/hud/snapshot | grep "^$1=" | cut -d= -f2-; }
wait_snap() { i=0; while [ $i -lt $(($3 * 5)) ]; do v=$(snap "$1"); [ "$v" = "$2" ] && { echo "$v"; return; }; sleep 0.2; i=$((i+1)); done; echo "$v"; }
udp() { python3 -I -c 'import socket,sys; s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.sendto(sys.argv[2].encode(),("127.0.0.1",int(sys.argv[1])))' $UDP "$1"; }
# gui lien tuc 1 dong trong N giay (shim ~1/s; btle_svc luon bind)
udp_for() { i=0; while [ $i -lt $2 ]; do udp "$1"; sleep 0.25; i=$((i+1)); done; }

start_nh() { "$NH" --port $NHP --log "$T/nh.log" --lease 10000 --keepalive 500 & NHPID=$!; }
start_nh
"$UC" --port $UCP --dir "$T/uc" --legacy "$T/none" --log "$T/uc.log" & PIDS="$!"
sleep 1
"$BT" --log "$T/bt.log" & PIDS="$PIDS $!"
sleep 1

# source mac dinh != vietmap -> bt khong bind, khong activate
udp "VMHUD1 link=1 lim=50"; sleep 1
ck "default source: vietmap inactive" "$(snap limit_owner)" none
# /health bao link that du source != vietmap (System Health khong duoc hien BLE down khi source=waze)
hl() { curl -s http://127.0.0.1:47701/health | tr ';' '\n' | grep "^$1=" | cut -d= -f2-; }
ck "health link=1 with source!=vietmap" "$(hl link)" 1
ck "health vietmap_active=0" "$(hl vietmap_active)" 0
ck "health limit=50 (System Health reads key limit)" "$(hl limit)" 50

curl -s -o /dev/null -X PUT -d 'source=vietmap' http://127.0.0.1:$UCP/settings
sleep 1.5
udp_for "VMHUD1 link=1 lim=50 cam=100000 spd=0 icon=254 ndist=300 st=Nguyen Trai" 6
ck "limit via vietmap" "$(wait_snap limit 50 6)" 50
ck "limit owner vietmap" "$(snap limit_owner)" vietmap
ck "nav owner vietmap" "$(snap nav_owner)" vietmap
ck "street" "$(snap street)" "Nguyen Trai"
ck "health turn_event=14 (mapped like HUD, icon 254 unknown -> straight)" "$(hl turn_event)" 14
ck "health turn_side=3" "$(hl turn_side)" 3

# Captured nine-slot H50 payload (0x05) -> four lanes -> choose lanes allowing a right turn.
udp_for "VMHUD1 link=1 lim=50 icon=32 ndist=300 st=Nguyen Trai" 4
curl -s -o /dev/null -X POST -d 'source=lane' http://127.0.0.1:$NHP/hud/active
curl -s -o /dev/null -X PUT -d 'source=lane&lane_count=3&lane_dirs=02010500000000000000000000000000&node_dist=300' http://127.0.0.1:$NHP/hud/data
ck "H50 nav without lane payload keeps SPLIM lanes" "$(wait_snap lanes_owner lane 4)" lane
ck "SPLIM raw hint decided against Vietmap nav (maneuver at node -> turn lane only)" "$(snap lanes)" 1616010000000000
ck "lane decision reason in snapshot" "$(snap lane_reason)" ok-maneuver-lanes
udp_for "VMHUD1 link=1 lim=50 icon=32 ndist=300 lanes=00000606050a000000 st=Nguyen Trai" 4
ck "H50 overrides SPLIM lanes" "$(wait_snap lanes_owner vietmap 4)" vietmap
ck "H50 right lane" "$(snap lanes)" 1616160100000000
ck "health H50 directions in lane order" "$(hl lane_dirs)" 0x03030105
ck "H50 lanes sent to HUD" "$(cat "$T"/nh_*.log | grep -c 'STUB lanes 1616160100000000' | awk '{print ($1 > 0)}')" 1
udp_for "VMHUD1 link=1 lim=50 icon=32 ndist=300 lanes=000000000000000000 st=Nguyen Trai" 4
curl -s -o /dev/null -X PUT -d 'source=lane&lane_count=3&lane_dirs=02010500000000000000000000000000&node_dist=300' http://127.0.0.1:$NHP/hud/data
ck "H50 clear restores SPLIM lanes" "$(wait_snap lanes_owner lane 4)" lane
ck "restored SPLIM lane bytes" "$(snap lanes)" 1616010000000000
ck "health H50 lanes cleared" "$(hl lane_dirs)" 0x
udp_for "VMHUD1 link=1 lim=50 icon=0 ndist=4294967295 lanes=00000606050a000000 st=" 4
ck "H50 lanes without a maneuver" "$(wait_snap lanes_owner vietmap 4)" vietmap
ck "H50 lanes without a maneuver: straight lanes, not all-22" "$(snap lanes)" 0101010100000000
ck "health H50 directions without a route" "$(hl lane_dirs)" 0x03030105

# UDP sai: bi bo, gia tri cu khong doi
udp_for "GARBAGE link=1 lim=99" 4
udp_for "VMHUD1 link=1 lim=999" 2
ck "bad udp ignored" "$(snap limit)" 50

# doi limit
udp_for "VMHUD1 link=1 lim=60" 6
ck "limit changes" "$(wait_snap limit 60 5)" 60

# alertdemo (PUT /speedalert alert=4 = Demo 10 km/h) -> limit 10; tat demo -> tro ve limit BLE
curl -s -o /dev/null -X PUT -d 'alert=4' http://127.0.0.1:$UCP/speedalert
udp_for "VMHUD1 link=1 lim=60" 6
ck "alertdemo -> limit 10" "$(wait_snap limit 10 6)" 10
curl -s -o /dev/null -X PUT -d 'alert=1' http://127.0.0.1:$UCP/speedalert
udp_for "VMHUD1 link=1 lim=60" 6
ck "demo off -> BLE limit 60" "$(wait_snap limit 60 6)" 60

# link=0 -> deactive
udp_for "VMHUD1 link=1 lim=60 lanes=000000000500000000" 4
ck "health can show a single H50 lane" "$(hl lane_dirs)" 0x01
udp_for "VMHUD1 link=0 lim=0" 6
ck "link=0 -> owner none" "$(wait_snap limit_owner none 6)" none
ck "health H50 lanes gone after disconnect" "$(hl lane_dirs)" 0x

# tai kich hoat sau khi navhud khoi dong lai
udp_for "VMHUD1 link=1 lim=40" 6
ck "limit 40" "$(wait_snap limit 40 6)" 40
kill $NHPID; wait $NHPID 2>/dev/null; sleep 0.5
start_nh
udp_for "VMHUD1 link=1 lim=40" 12
ck "re-activated after navhud restart" "$(wait_snap limit 40 8)" 40
ck "owner vietmap after restart" "$(snap limit_owner)" vietmap

# tat enabled -> deactive; bat lai -> hoat dong
curl -s -o /dev/null -X PUT -d 'enabled=0' http://127.0.0.1:$UCP/settings
ck "disabled -> owner none" "$(wait_snap limit_owner none 8)" none
curl -s -o /dev/null -X PUT -d 'enabled=1' http://127.0.0.1:$UCP/settings
udp_for "VMHUD1 link=1 lim=70" 8
ck "re-enabled -> limit 70" "$(wait_snap limit 70 6)" 70

# doi sang source khac (hkt): NAV van duoc day, LIMIT thi khong (khong che limit splim)
curl -s -o /dev/null -X PUT -d 'source=hkt' http://127.0.0.1:$UCP/settings
udp_for "VMHUD1 link=1 lim=70 cam=100000 spd=0 icon=254 ndist=300 st=Le Loi" 8
ck "source=hkt -> limit owner none" "$(wait_snap limit_owner none 8)" none
ck "source=hkt -> nav owner vietmap" "$(wait_snap nav_owner vietmap 8)" vietmap
ck "source=hkt -> street" "$(snap street)" "Le Loi"
ck "source=hkt -> vietmap limit not published" "$(snap limit)" 0
# splim (drive_assist gia) dat limit 55: hien, nav van la vietmap
curl -s -o /dev/null -X POST -d 'source=splim' http://127.0.0.1:$NHP/hud/active
curl -s -o /dev/null -X PUT -d 'source=splim&limit=55' http://127.0.0.1:$NHP/hud/data
udp_for "VMHUD1 link=1 lim=70 cam=100000 spd=0 icon=254 ndist=300 st=Le Loi" 4
ck "hkt: splim limit shown" "$(wait_snap limit 55 4)" 55
ck "hkt: limit owner splim" "$(snap limit_owner)" splim
ck "hkt: nav owner still vietmap" "$(snap nav_owner)" vietmap
# demo khong ap dung khi source != vietmap
curl -s -o /dev/null -X PUT -d 'alert=4' http://127.0.0.1:$UCP/speedalert
udp_for "VMHUD1 link=1 lim=70 st=Le Loi" 4
ck "hkt + demo: limit stays splim 55" "$(snap limit)" 55
curl -s -o /dev/null -X PUT -d 'alert=1' http://127.0.0.1:$UCP/speedalert
# Speed data = Off (enabled=0): nav van hien
curl -s -o /dev/null -X PUT -d 'enabled=0' http://127.0.0.1:$UCP/settings
udp_for "VMHUD1 link=1 lim=70 icon=254 ndist=300 st=Le Loi" 6
ck "enabled=0 -> nav owner vietmap" "$(wait_snap nav_owner vietmap 6)" vietmap
curl -s -o /dev/null -X PUT -d 'enabled=1' http://127.0.0.1:$UCP/settings
# link=0 -> nav ve none
udp_for "VMHUD1 link=0 lim=0" 6
ck "link=0 -> nav owner none" "$(wait_snap nav_owner none 6)" none

[ $fail -eq 0 ] && echo "btle_svc smoke: ok" || { echo "btle_svc smoke: $fail FAIL"; tail -20 "$T"/bt_*.log; }
[ $fail -eq 0 ]
