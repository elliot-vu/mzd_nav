#!/bin/sh
# Hoi quy host: speed-match -> lane_lookup_way (ver3) tren kich ban tong hop.
# Chay tu thu muc goc repo: sh tools/lane_regression.sh  (can `make host` truoc)
set -e
cd "$(dirname "$0")/.."
HOST=build/splimd_host
[ -x "$HOST" ] || { echo "thieu $HOST (make host)"; exit 2; }
T=$(mktemp -d "${TMPDIR:-/tmp}/lanereg.XXXXXX")
trap 'rm -rf "$T"' EXIT

cat > "$T/gen.py" <<'PY'
import sys, json, math
mode, out = sys.argv[1], sys.argv[2]
if mode == "geo":
    def ft(i, c, lanes=None):
        p = {"id": i, "roadType": 1, "fwdDirection": True, "revDirection": False, "fwdMaxSpeed": 50}
        if lanes: p["fwdLanes"] = lanes
        return {"type": "Feature", "properties": p, "geometry": {"type": "LineString", "coordinates": c}}
    lanes = {"node": [105.8, 21.002], "lane_count": 3, "lanes": [
        {"index": 0, "directions": ["left"]}, {"index": 1, "directions": ["straight"]},
        {"index": 2, "directions": ["straight"]}]}
    fc = {"type": "FeatureCollection", "features": [
        ft(1001, [[105.8, 20.998], [105.8, 21.0]]),
        ft(1002, [[105.8, 21.0], [105.8, 21.002]], lanes),
        ft(2001, [[105.8004, 21.0], [105.8004, 21.002]])]}
    open(out, "w").write(json.dumps(fc, separators=(",", ":")))
else:
    lon = float(sys.argv[3])
    def dm(v):
        d = int(v); return "%02d%07.4f" % (d, (v - d) * 60)
    def dml(v):
        d = int(v); return "%03d%07.4f" % (d, (v - d) * 60)
    lines = []
    n = 0
    lat = 21.0005
    while lat <= 21.0025 + 1e-9:
        body = "GPRMC,120000.00,A,%s,N,%s,E,19.4,0.0,010125,,,A" % (dm(lat), dml(lon))
        cs = 0
        for ch in body: cs ^= ord(ch)
        lines.append("$%s*%02X" % (body, cs))
        lat += 0.0002; n += 1
    open(out, "w").write("\n".join(lines) + "\n")
PY

python3 -I "$T/gen.py" geo "$T/synth.geojson"
python3 -I "$T/gen.py" nmea "$T/a.nmea" 105.8000
python3 -I "$T/gen.py" nmea "$T/p.nmea" 105.8004

python3 -I scripts/build_index.py "$T/synth.geojson" --source waze \
    --speed-out "$T/s.idx" --lanes-out "$T/l.idx"
python3 -I scripts/build_index.py --check "$T/l.idx"

run_track() {  # $1 = nmea, $2 = out
    "$HOST" "$T/s.idx" --lanes-track "$T/l.idx" --stdin < "$1" 2>/dev/null | grep '^TRACK ' > "$2" || true
}
run_track "$T/a.nmea" "$T/a.out"
run_track "$T/p.nmea" "$T/p.out"
echo "--- TRACK-A ---"; cat "$T/a.out"
echo "--- TRACK-P ---"; cat "$T/p.out"

fail() { echo "LANE REGRESSION FAIL: $1"; exit 1; }
[ -s "$T/a.out" ] || fail "TRACK-A khong co dong TRACK"
[ -s "$T/p.out" ] || fail "TRACK-P khong co dong TRACK"

# TRACK-A: phan tich bang python (tham so la duong dan)
cat > "$T/chk.py" <<'PY'
import sys, re
rows = []
for l in open(sys.argv[1]):
    d = dict(re.findall(r"(\w+)=(\S+)", l)); rows.append(d)
on = [r for r in rows if r["lane"] == "1"]
if not on: print("khong fix nao co lane=1"); sys.exit(1)
if not all(r["count"] == "3" for r in on): print("count != 3"); sys.exit(1)
ds = [int(r["dist"]) for r in on]
if any(b > a for a, b in zip(ds, ds[1:])): print("dist khong giam: %s" % ds); sys.exit(1)
if ds[0] - ds[-1] < 50 or ds[-1] > 40: print("dist khong ve ~0: %s" % ds); sys.exit(1)
if not all(r["way"] in ("0", "1") for r in on): print("way sai (can 0/1, khong phai 2)"); sys.exit(1)
after = [r for r in rows if float(r["lat"]) > 21.0021]
if not after: print("khong co fix sau nut"); sys.exit(1)
if any(r["lane"] != "0" for r in after): print("lane van hien sau nut"); sys.exit(1)
first = rows.index(on[0]); last = rows.index(on[-1])
if any(r["lane"] != "1" for r in rows[first:last + 1]): print("lane khong lien tuc"); sys.exit(1)
print("A OK: dist=%s, lane tat sau nut" % ds)
PY
python3 -I "$T/chk.py" "$T/a.out" || fail "TRACK-A (lane hien roi tat)"
if grep -q 'lane=1' "$T/p.out"; then fail "TRACK-P co lane=1 (duong song song khong duoc co lan)"; fi
echo "P OK: khong co lane=1"
echo "LANE REGRESSION PASS"
