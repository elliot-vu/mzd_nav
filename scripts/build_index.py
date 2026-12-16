#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
build_index.py - GeoJSON hop nhat (waze-full / hkt-full) -> 2 file idx:
  * speed idx  : VNSL ver 1 (giu nguyen dinh dang cu, tuong thich matcher C)
  * lanes idx  : VNLN ver 3 (moi)

Chay:
  python3 -I build_index.py org-data/waze-full.geojson --source waze \
      --speed-out vn_speed_waze.idx --lanes-out vn_lanes_waze.idx [--bbox a,b,c,d]
  python3 -I build_index.py --selftest
  python3 -I build_index.py --check vn_lanes_waze.idx

VNLN ver 3 (little-endian):
  header 16 B : "VNLN", u32 ver=3, u32 node_count, u32 way_count
  node   28 B : i32 lat_e7, i32 lon_e7, u16 bearing_deci (0..3599, huong den nut),
                u8 lane_count (2..16), u8 rsv=0, u8 dirs[16]
                (dirs[i] bitmask: 0 thang,1 trai,2 phai,3 chech trai,4 chech phai,
                 5 quay dau,6 gat trai,7 gat phai; i=0 la lan trai nhat)
  way    12 B : u32 gid, i32 fwd_node, i32 rev_node (-1 = khong co), sap tang theo gid
  gid = chi so way (feature duoc chap nhan, tu 0) - CHUNG voi truong `way` cua VNSL.
"""
import sys, os, json, struct, argparse, array, tempfile, math, heapq, bisect

LAT0, LON0 = 7.0, 101.0
CELL = 0.01
NCOLS, NROWS = 1200, 1800
E7 = 10_000_000

DIRBIT = {"straight": 0, "left": 1, "right": 2, "slight_left": 3,
          "slight_right": 4, "uturn": 5, "sharp_left": 6, "sharp_right": 7}
INFER_RT = {3: 80, 6: 80, 7: 60, 2: 60, 1: 50, 4: 50, 17: 50, 22: 50}
DRIVE_RT = set(INFER_RT)

APPROACH_M = 30.0
MAX_CONN_M = 300.0
CONN_ANG = 35.0
MERGE_ANG = 20.0
DEDUP_M = 5.0

LN_HDR = struct.Struct("<4sIII")
LN_NODE = struct.Struct("<iiHBB16B")
LN_WAY = struct.Struct("<Iii")


# ---------------------------------------------------------------- helpers
def iter_features(path):
    f = open(path, 'rb')
    pre = f.read(256).decode('utf-8', 'replace')
    f.seek(pre.index('[') + 1)
    depth = 0; instr = False; esc = False; cur = bytearray()
    while True:
        chunk = f.read(1 << 20)
        if not chunk: break
        for c in chunk:
            if depth > 0: cur.append(c)
            if instr:
                if esc: esc = False
                elif c == 0x5c: esc = True
                elif c == 0x22: instr = False
                continue
            if c == 0x22: instr = True; continue
            if c == 0x7b:
                if depth == 0: cur = bytearray(b'{')
                depth += 1
            elif c == 0x7d:
                depth -= 1
                if depth == 0:
                    yield bytes(cur); cur = bytearray()


def simplify_dp(pts, tol_m=8.0):
    """Douglas-Peucker (pts = [(lon,lat)])."""
    n = len(pts)
    if n <= 2:
        return pts
    lat0 = pts[n // 2][1]
    mlat = 111320.0
    mlon = 111320.0 * math.cos(math.radians(lat0))
    xy = [((p[0]) * mlon, (p[1]) * mlat) for p in pts]
    keep = [False] * n
    keep[0] = keep[n - 1] = True
    stack = [(0, n - 1)]
    while stack:
        a, b = stack.pop()
        if b <= a + 1:
            continue
        ax, ay = xy[a]; bx, by = xy[b]
        dx, dy = bx - ax, by - ay
        seglen2 = dx * dx + dy * dy
        dmax = -1.0; idx = -1
        for i in range(a + 1, b):
            px, py = xy[i]
            if seglen2 <= 1e-9:
                d = math.hypot(px - ax, py - ay)
            else:
                t = ((px - ax) * dx + (py - ay) * dy) / seglen2
                t = 0.0 if t < 0 else (1.0 if t > 1 else t)
                cx, cy = ax + t * dx, ay + t * dy
                d = math.hypot(px - cx, py - cy)
            if d > dmax:
                dmax = d; idx = i
        if dmax > tol_m and idx > a:
            keep[idx] = True
            stack.append((a, idx)); stack.append((idx, b))
    return [pts[i] for i in range(n) if keep[i]]


def bearing_deg(lat1, lon1, lat2, lon2):
    mlat = 111320.0
    mlon = 111320.0 * math.cos(math.radians((lat1 + lat2) / 2))
    dy = (lat2 - lat1) * mlat
    dx = (lon2 - lon1) * mlon
    return (math.degrees(math.atan2(dx, dy)) + 360.0) % 360.0


def dist_m(lat1, lon1, lat2, lon2):
    mlat = 111320.0
    mlon = 111320.0 * math.cos(math.radians((lat1 + lat2) / 2))
    return math.hypot((lat2 - lat1) * mlat, (lon2 - lon1) * mlon)


def angdiff(a, b):
    return abs((a - b + 540.0) % 360.0 - 180.0)


def speed_for(raw, rt):
    if isinstance(raw, (int, float)) and not isinstance(raw, bool) and 5 <= raw <= 200:
        return int(round(raw)), 1
    return INFER_RT.get(rt, 50), 0


def tail_bearing(pts):
    """pts=[(lat,lon)] theo chieu chay; bearing ~30 m cuoi, huong ve cuoi."""
    n = len(pts)
    elat, elon = pts[-1]
    acc = 0.0
    j = n - 2
    while j > 0:
        acc = dist_m(pts[j][0], pts[j][1], elat, elon)
        if acc >= APPROACH_M:
            break
        j -= 1
    j = max(j, 0)
    return bearing_deg(pts[j][0], pts[j][1], elat, elon)


def head_bearing(pts):
    """bearing tu diem dau di vao long way (~30 m)."""
    n = len(pts)
    slat, slon = pts[0]
    j = 1
    while j < n - 1:
        if dist_m(slat, slon, pts[j][0], pts[j][1]) >= APPROACH_M:
            break
        j += 1
    return bearing_deg(slat, slon, pts[j][0], pts[j][1])


def poly_len(pts):
    s = 0.0
    for i in range(len(pts) - 1):
        s += dist_m(pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1])
    return s


def lane_dirs(ln):
    """-> (n, dirs[16]) hoac None."""
    if not isinstance(ln, dict):
        return None
    n = ln.get("lane_count")
    if not isinstance(n, int) or isinstance(n, bool) or not (2 <= n <= 16):
        return None
    dirs = [0] * 16
    for lane in ln.get("lanes") or []:
        if not isinstance(lane, dict):
            continue
        idx = lane.get("index")
        if not isinstance(idx, int) or isinstance(idx, bool) or not (0 <= idx < n):
            continue
        for d in lane.get("directions") or []:
            b = DIRBIT.get(d)
            if b is not None:
                dirs[idx] |= 1 << b
    if not any(dirs):
        return None
    return n, dirs


def k6(v):
    return int(round(v * 1e6))


def pkey(lat6, lon6):
    return (lat6 + 100_000_000) * (1 << 29) + (lon6 + 200_000_000)


# ---------------------------------------------------------------- build
def build(geojson, source, speed_out, lanes_out, bbox, simplify_m=0.0):
    import numpy as np

    outdir = os.path.dirname(os.path.abspath(speed_out))
    seg_tmp = tempfile.NamedTemporaryFile(prefix="segs_", suffix=".bin",
                                          dir=outdir, delete=False)
    seg_path = seg_tmp.name
    segw = open(seg_path, "wb", buffering=1 << 20)
    gkeys = array.array("i")
    gsegs = array.array("i")
    REC = struct.Struct("<iiiiBBI")
    st = {"nsegs": 0, "buf": bytearray(), "gid": -1}

    def cell_key(lon, lat):
        col = int((lon - LON0) / CELL)
        row = int((lat - LAT0) / CELL)
        if col < 0 or col >= NCOLS or row < 0 or row >= NROWS:
            return None, None, None
        return row * NCOLS + col, col, row

    def emit_polyline(pts, value, explicit, oneway):
        flags = (explicit & 1) | ((1 if oneway else 0) << 1)
        widx = st["gid"] & 0xFFFFFFFF
        buf = st["buf"]
        nsegs = st["nsegs"]
        for i in range(len(pts) - 1):
            lon1, lat1 = pts[i]
            lon2, lat2 = pts[i + 1]
            buf += REC.pack(int(round(lat1 * E7)), int(round(lon1 * E7)),
                            int(round(lat2 * E7)), int(round(lon2 * E7)),
                            value, flags, widx)
            k1, c1, r1 = cell_key(lon1, lat1)
            k2, c2, r2 = cell_key(lon2, lat2)
            if k1 is not None and k2 is not None:
                for cc in range(min(c1, c2), max(c1, c2) + 1):
                    for rr in range(min(r1, r2), max(r1, r2) + 1):
                        gkeys.append(rr * NCOLS + cc)
                        gsegs.append(nsegs)
            elif k1 is not None:
                gkeys.append(k1); gsegs.append(nsegs)
            elif k2 is not None:
                gkeys.append(k2); gsegs.append(nsegs)
            nsegs += 1
            if len(buf) >= (1 << 20):
                segw.write(buf); buf = bytearray()
        st["buf"] = buf
        st["nsegs"] = nsegs

    def in_bbox(lat, lon):
        return (not bbox) or (bbox[0] <= lat <= bbox[2] and bbox[1] <= lon <= bbox[3])

    # way connectivity (index = gid)
    s_lat = array.array("i"); s_lon = array.array("i")
    e_lat = array.array("i"); e_lon = array.array("i")
    s_brg = array.array("f"); e_brg = array.array("f"); wlen = array.array("f")
    wflag = array.array("b")  # bit0 fwd_ok, bit1 rev_ok

    raw_nodes = []   # (lat, lon, brg, n, dirs, gid, dirname)
    nskip = 0

    for raw in iter_features(geojson):
        try:
            ft = json.loads(raw)
        except ValueError:
            nskip += 1
            continue
        p = ft.get("properties") or {}
        rt = p.get("roadType")
        if rt not in DRIVE_RT:
            continue
        g = ft.get("geometry") or {}
        if g.get("type") != "LineString":
            continue
        coords = [c for c in (g.get("coordinates") or [])
                  if isinstance(c, list) and len(c) >= 2]
        if len(coords) < 2:
            continue

        st["gid"] += 1
        gid = st["gid"]
        fwd = p.get("fwdDirection") is True
        rev = p.get("revDirection") is True
        if not fwd and not rev:
            fwd = rev = True

        ll = [(c[1], c[0]) for c in coords]   # (lat, lon) theo chieu fwd
        s_lat.append(k6(ll[0][0])); s_lon.append(k6(ll[0][1]))
        e_lat.append(k6(ll[-1][0])); e_lon.append(k6(ll[-1][1]))
        s_brg.append(head_bearing(ll))
        e_brg.append(tail_bearing(ll))
        wlen.append(poly_len(ll))
        wflag.append((1 if fwd else 0) | (2 if rev else 0))

        # ---- lane nodes
        fl = lane_dirs(p.get("fwdLanes"))
        if fl:
            lat, lon = ll[-1]
            if in_bbox(lat, lon):
                raw_nodes.append((lat, lon, tail_bearing(ll), fl[0], fl[1], gid, 0))
        rl = lane_dirs(p.get("revLanes"))
        if rl:
            lat, lon = ll[0]
            if in_bbox(lat, lon):
                raw_nodes.append((lat, lon, tail_bearing(ll[::-1]), rl[0], rl[1], gid, 1))

        # ---- speed runs (bbox cat doan)
        runs = []
        cur = []
        for c in coords:
            lon, lat = c[0], c[1]
            if bbox and not (bbox[0] <= lat <= bbox[2] and bbox[1] <= lon <= bbox[3]):
                if len(cur) >= 2:
                    runs.append(cur)
                cur = []
                continue
            cur.append((lon, lat))
        if len(cur) >= 2:
            runs.append(cur)
        if not runs:
            continue
        fv, fe = speed_for(p.get("fwdMaxSpeed"), rt)
        rv, re_ = speed_for(p.get("revMaxSpeed"), rt)
        for run in runs:
            pts = run if simplify_m <= 0 else simplify_dp(run, simplify_m)
            if len(pts) < 2:
                continue
            if fwd and rev:
                if fv == rv and fe == re_:
                    emit_polyline(pts, fv, fe, 0)
                else:
                    emit_polyline(pts, fv, fe, 1)
                    emit_polyline(pts[::-1], rv, re_, 1)
            elif fwd:
                emit_polyline(pts, fv, fe, 1)
            else:
                emit_polyline(pts[::-1], rv, re_, 1)

    if st["buf"]:
        segw.write(st["buf"])
    segw.close()
    nsegs = st["nsegs"]
    nways = st["gid"] + 1

    # ---------------- ghi VNSL
    if nsegs == 0:
        os.unlink(seg_path)
        sys.exit("Khong co segment nao - kiem tra file/bbox.")
    keys = np.frombuffer(gkeys, dtype=np.int32)
    segids = np.frombuffer(gsegs, dtype=np.int32)
    order = np.argsort(keys, kind="stable")
    keys_s = keys[order]
    segids_s = segids[order].astype(np.uint32)
    uniq, starts, counts = np.unique(keys_s, return_index=True, return_counts=True)
    ncells = len(uniq)
    HDR = struct.Struct("<4sHHiiiIIIIIQQQ")
    hdr_size = HDR.size
    off_cells = (hdr_size + 63) & ~63
    off_segids = off_cells + ncells * 12
    off_segs = off_segids + len(segids_s) * 4
    with open(speed_out, "wb") as f:
        f.write(HDR.pack(b"VNSL", 1, 0,
                         int(round(LAT0 * E7)), int(round(LON0 * E7)), int(round(CELL * E7)),
                         NCOLS, NROWS, ncells, len(segids_s), nsegs,
                         off_cells, off_segids, off_segs))
        f.write(b"\x00" * (off_cells - hdr_size))
        cd = bytearray()
        cdp = struct.Struct("<iII").pack
        for k, s, c in zip(uniq.tolist(), starts.tolist(), counts.tolist()):
            cd += cdp(int(k), int(s), int(c))
        f.write(cd)
        f.write(segids_s.tobytes())
        with open(seg_path, "rb") as sf:
            while True:
                b = sf.read(1 << 20)
                if not b:
                    break
                f.write(b)
    os.unlink(seg_path)
    del gkeys, gsegs, keys, segids, order, keys_s, segids_s

    # ---------------- dedup node
    nodes = []       # [lat, lon, brg, n, dirs, owners[(gid,d)]]
    buckets = {}     # (ilat, ilon) cell 1e-4 deg -> [node idx]
    for (lat, lon, brg, n, dirs, gid, d) in raw_nodes:
        bi, bj = int(math.floor(lat * 1e4)), int(math.floor(lon * 1e4))
        hit = -1
        for di in (-1, 0, 1):
            for dj in (-1, 0, 1):
                for ni in buckets.get((bi + di, bj + dj), ()):
                    nd = nodes[ni]
                    if (nd[3] == n and nd[4] == dirs and angdiff(nd[2], brg) <= MERGE_ANG
                            and dist_m(nd[0], nd[1], lat, lon) <= DEDUP_M):
                        hit = ni
                        break
                if hit >= 0: break
            if hit >= 0: break
        if hit >= 0:
            nodes[hit][5].append((gid, d))
        else:
            nodes.append([lat, lon, brg, n, dirs, [(gid, d)]])
            buckets.setdefault((bi, bj), []).append(len(nodes) - 1)
    del buckets

    # ---------------- ban do dau mut (numpy sorted)
    ng = nways
    if ng:
        ek = np.empty(2 * ng, dtype=np.int64)
        ev = np.empty(2 * ng, dtype=np.int64)
        sl = np.frombuffer(s_lat, dtype=np.int32).astype(np.int64)
        so = np.frombuffer(s_lon, dtype=np.int32).astype(np.int64)
        el = np.frombuffer(e_lat, dtype=np.int32).astype(np.int64)
        eo = np.frombuffer(e_lon, dtype=np.int32).astype(np.int64)
        ar = np.arange(ng, dtype=np.int64)
        ek[:ng] = (sl + 100_000_000) * (1 << 29) + (so + 200_000_000)
        ev[:ng] = ar * 2          # 's'
        ek[ng:] = (el + 100_000_000) * (1 << 29) + (eo + 200_000_000)
        ev[ng:] = ar * 2 + 1      # 'e'
        o = np.argsort(ek, kind="stable")
        ek = ek[o]; ev = ev[o]
        del sl, so, el, eo, ar, o
    else:
        ek = np.empty(0, dtype=np.int64); ev = ek

    def at_point(lat6, lon6):
        key = pkey(lat6, lon6)
        a = int(np.searchsorted(ek, key, "left"))
        b = int(np.searchsorted(ek, key, "right"))
        return ev[a:b].tolist()

    def usable(g, d):
        return bool(wflag[g] & (1 if d == 0 else 2))

    def tstart(g, d):
        return (s_lat[g], s_lon[g], s_brg[g]) if d == 0 else \
               (e_lat[g], e_lon[g], (e_brg[g] + 180.0) % 360.0)

    def tend_brg(g, d):
        return e_brg[g] if d == 0 else (s_brg[g] + 180.0) % 360.0

    # ---------------- 300 m attach (nguoc dong)
    best = {}   # g*2+d -> (dist, node)
    for ni, nd in enumerate(nodes):
        heap = []
        for (g0, d0) in nd[5]:
            if not usable(g0, d0):
                # van gan cho way goc du huong khong "usable"
                pass
            k = g0 * 2 + d0
            if k not in best or best[k][0] > 0.0:
                best[k] = (0.0, ni)
                heapq.heappush(heap, (0.0, g0, d0))
        while heap:
            dist, g, d = heapq.heappop(heap)
            b = best.get(g * 2 + d)
            if b is None or b[1] != ni or b[0] < dist:
                continue
            la6, lo6, sb = tstart(g, d)
            for v in at_point(la6, lo6):
                g2, end = v >> 1, v & 1
                # travel_end cua (g2,d2) == diem nay: fwd -> end 'e'(1), rev -> end 's'(0)
                d2 = 0 if end == 1 else 1
                if g2 == g and d2 == d:
                    continue
                if not usable(g2, d2):
                    continue
                if angdiff(tend_brg(g2, d2), sb) > CONN_ANG:
                    continue
                nd_ = dist + wlen[g2]
                if nd_ > MAX_CONN_M:
                    continue
                k2 = g2 * 2 + d2
                bb = best.get(k2)
                if bb is None or nd_ < bb[0]:
                    best[k2] = (nd_, ni)
                    heapq.heappush(heap, (nd_, g2, d2))

    att = {}
    for k, (dist, ni) in best.items():
        g, d = k >> 1, k & 1
        e = att.setdefault(g, [-1, -1])
        e[d] = ni
    ways = sorted(att.items())

    with open(lanes_out, "wb") as f:
        f.write(LN_HDR.pack(b"VNLN", 3, len(nodes), len(ways)))
        for nd in nodes:
            f.write(LN_NODE.pack(int(round(nd[0] * E7)), int(round(nd[1] * E7)),
                                 int(round(nd[2] * 10)) % 3600, nd[3], 0, *nd[4]))
        for g, (fn, rn) in ways:
            f.write(LN_WAY.pack(g, fn, rn))

    print(f"source={source} ways={nways:,} speed_segs={nsegs:,} "
          f"nodes_raw={len(raw_nodes):,} nodes={len(nodes):,} wayattach={len(ways):,} "
          f"(json_err={nskip})")
    print(f"speed: {speed_out} {os.path.getsize(speed_out)/1e6:.1f} MB; "
          f"lanes: {lanes_out} {os.path.getsize(lanes_out)/1e3:.1f} KB")
    return {"ways": nways, "nodes": len(nodes), "wayattach": dict(ways)}


# ---------------------------------------------------------------- check
def check(path):
    try:
        data = open(path, "rb").read()
    except OSError as e:
        print(f"FAIL: {e}")
        return 1
    if len(data) < LN_HDR.size:
        print("FAIL: file qua ngan"); return 1
    magic, ver, nn, nw = LN_HDR.unpack_from(data, 0)
    if magic != b"VNLN" or ver != 3:
        print(f"FAIL: magic/ver {magic!r} {ver}"); return 1
    want = 16 + 28 * nn + 12 * nw
    if len(data) != want:
        print(f"FAIL: size {len(data)} != {want}"); return 1
    off = 16
    for i in range(nn):
        t = LN_NODE.unpack_from(data, off); off += 28
        lat, lon, brg, n, rsv = t[0], t[1], t[2], t[3], t[4]
        dirs = t[5:]
        if not (-900_000_000 <= lat <= 900_000_000 and -1_800_000_000 <= lon <= 1_800_000_000):
            print(f"FAIL: node {i} toa do"); return 1
        if brg >= 3600: print(f"FAIL: node {i} bearing {brg}"); return 1
        if not (2 <= n <= 16): print(f"FAIL: node {i} lane_count {n}"); return 1
        if rsv != 0: print(f"FAIL: node {i} rsv"); return 1
        if not any(dirs[:n]): print(f"FAIL: node {i} dirs rong"); return 1
        if any(dirs[n:]): print(f"FAIL: node {i} dirs ngoai lane_count"); return 1
    prev = -1
    for i in range(nw):
        g, fn, rn = LN_WAY.unpack_from(data, off); off += 12
        if g <= prev: print(f"FAIL: way {i} gid khong tang ({g} <= {prev})"); return 1
        prev = g
        for v in (fn, rn):
            if v != -1 and not (0 <= v < nn):
                print(f"FAIL: way {i} node ref {v}"); return 1
        if fn == -1 and rn == -1:
            print(f"FAIL: way {i} khong co node"); return 1
    print(f"OK nodes={nn} ways={nw}")
    return 0


# ---------------------------------------------------------------- selftest
def selftest():
    def feat(rt, coords, fwd=True, rev=False, lanes=None):
        pr = {"id": 1, "roadType": rt, "fwdDirection": fwd, "revDirection": rev,
              "fwdMaxSpeed": 60, "revMaxSpeed": None}
        if lanes:
            pr["fwdLanes"] = lanes
        return {"type": "Feature", "properties": pr,
                "geometry": {"type": "LineString", "coordinates": coords}}

    lanes = {"node": [105.0, 21.002], "lane_count": 3, "lanes": [
        {"index": 0, "directions": ["left"]},
        {"index": 1, "directions": ["straight"]},
        {"index": 2, "directions": ["straight", "right"]}]}
    feats = [
        feat(1, [[105.0, 21.000], [105.0, 21.001]]),                    # A gid0
        feat(1, [[105.0, 21.001], [105.0, 21.002]], lanes=lanes),       # B gid1
        feat(1, [[105.001, 21.000], [105.001, 21.001]]),                # C gid2 song song
        feat(5, [[105.0, 21.0], [105.0, 21.1]]),                        # bo (khong lai xe)
    ]
    with tempfile.TemporaryDirectory() as td:
        gj = os.path.join(td, "t.geojson")
        with open(gj, "w") as f:
            f.write(json.dumps({"type": "FeatureCollection", "features": feats}))
        sp = os.path.join(td, "s.idx"); ln = os.path.join(td, "l.idx")
        r = build(gj, "waze", sp, ln, None)
        assert check(ln) == 0, "check fail"
        assert r["nodes"] >= 1, "no nodes"
        wa = r["wayattach"]
        assert 0 in wa and wa[0][0] >= 0, f"A khong gan node: {wa}"
        assert 1 in wa and wa[1][0] >= 0, f"B khong gan node: {wa}"
        assert 2 not in wa, f"C bi gan nham: {wa}"
        with open(sp, "rb") as f:
            assert f.read(4) == b"VNSL"
    print("SELFTEST OK")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("geojson", nargs="?")
    ap.add_argument("--source", choices=["waze", "hkt"])
    ap.add_argument("--speed-out")
    ap.add_argument("--lanes-out")
    ap.add_argument("--bbox", default=None, help="minlat,minlon,maxlat,maxlon")
    ap.add_argument("--simplify-m", type=float, default=0.0,
                    help="tolerance Douglas-Peucker (m); 0 = giữ nguyên mọi đỉnh (mặc định, giống Waze editor)")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--check", metavar="PATH")
    a = ap.parse_args()
    if a.selftest:
        sys.exit(selftest())
    if a.check:
        sys.exit(check(a.check))
    if not (a.geojson and a.source and a.speed_out and a.lanes_out):
        ap.error("can <geojson> --source --speed-out --lanes-out")
    try:
        import numpy  # noqa
    except ImportError:
        sys.exit("Can numpy: pip install numpy")
    bbox = tuple(float(x) for x in a.bbox.split(",")) if a.bbox else None
    build(a.geojson, a.source, a.speed_out, a.lanes_out, bbox, a.simplify_m)


if __name__ == "__main__":
    main()
