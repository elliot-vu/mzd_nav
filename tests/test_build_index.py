#!/usr/bin/env python3
"""Unit tests cho scripts/build_index.py. Chay: python3 -I tests/test_build_index.py"""
import importlib.util, io, json, os, struct, subprocess, sys, tempfile, unittest
from contextlib import redirect_stdout

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = os.path.join(ROOT, "scripts", "build_index.py")
spec = importlib.util.spec_from_file_location("build_index", SCRIPT)
bi = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bi)

HDR = struct.Struct("<4sHHiiiIIIIIQQQ")
SEG = struct.Struct("<iiiiBBI")


def feat(coords, rt=1, fwd=True, rev=False, fs=60, rs=None, fl=None, rl=None):
    p = {"roadType": rt, "fwdDirection": fwd, "revDirection": rev,
         "fwdMaxSpeed": fs, "revMaxSpeed": rs}
    if fl: p["fwdLanes"] = fl
    if rl: p["revLanes"] = rl
    return {"type": "Feature", "properties": p,
            "geometry": {"type": "LineString", "coordinates": coords}}


def lanes(n=3, spec_=None):
    spec_ = spec_ or [(0, ["left"]), (1, ["straight"]), (2, ["straight", "right"])]
    return {"node": [0, 0], "lane_count": n,
            "lanes": [{"index": i, "directions": d} for i, d in spec_]}


def north(lat0, lat1, lon=105.0):
    return [[lon, lat0], [lon, lat1]]


class Base(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.addCleanup(self.td.cleanup)

    def build(self, feats, bbox=None):
        gj = os.path.join(self.td.name, "t.geojson")
        with open(gj, "w") as f:
            f.write(json.dumps({"type": "FeatureCollection", "features": feats}))
        self.sp = os.path.join(self.td.name, "s.idx")
        self.ln = os.path.join(self.td.name, "l.idx")
        with redirect_stdout(io.StringIO()):
            r = bi.build(gj, "waze", self.sp, self.ln, bbox)
        return r

    def speed(self):
        d = open(self.sp, "rb").read()
        h = HDR.unpack_from(d, 0)
        nsegs, off_segs = h[10], h[13]
        segs = [SEG.unpack_from(d, off_segs + i * SEG.size) for i in range(nsegs)]
        return h, segs, d

    def lane(self):
        d = open(self.ln, "rb").read()
        magic, ver, nn, nw = struct.unpack_from("<4sIII", d, 0)
        nodes = [bi.LN_NODE.unpack_from(d, 16 + 28 * i) for i in range(nn)]
        ways = [bi.LN_WAY.unpack_from(d, 16 + 28 * nn + 12 * i) for i in range(nw)]
        return (magic, ver, nn, nw), nodes, ways, d


class TestSpeed(Base):
    def test_header_and_layout(self):
        self.build([feat(north(21.000, 21.001)), feat(north(21.001, 21.002))])
        h, segs, d = self.speed()
        self.assertEqual(h[0], b"VNSL"); self.assertEqual(h[1], 1)
        self.assertEqual((h[3], h[4], h[5]), (70000000, 1010000000, 100000))
        self.assertEqual((h[6], h[7]), (1200, 1800))
        self.assertEqual(h[10], 2)
        ncells, nsegids, off_cells, off_segids, off_segs = h[8], h[9], h[11], h[12], h[13]
        self.assertEqual(off_cells % 64, 0)
        self.assertEqual(off_segids, off_cells + 12 * ncells)
        self.assertEqual(off_segs, off_segids + 4 * nsegids)
        self.assertEqual(len(d), off_segs + SEG.size * 2)

    def test_gid_sequence_skips_nondrive_and_bad(self):
        self.build([feat(north(21.0, 21.001)),
                    feat(north(21.0, 21.002), rt=5),            # khong lai xe: khong tang gid
                    feat([[105.0, 21.0]]),                      # <2 diem
                    feat(north(21.002, 21.003))])
        _, segs, _ = self.speed()
        self.assertEqual([s[6] for s in segs], [0, 1])

    def test_direction_and_limits(self):
        # 2 chieu cung toc do -> 1 seg khong oneway; khac -> 2 seg oneway
        self.build([feat(north(21.0, 21.001), fwd=True, rev=True, fs=50, rs=50),
                    feat(north(21.002, 21.003), fwd=True, rev=True, fs=60, rs=40),
                    feat(north(21.004, 21.005), fwd=False, rev=True, rs=30),
                    feat(north(21.006, 21.007), fwd=False, rev=False, fs=70, rs=70)])
        _, segs, _ = self.speed()
        by = {}
        for s in segs: by.setdefault(s[6], []).append(s)
        self.assertEqual(len(by[0]), 1)
        self.assertEqual(by[0][0][4:6], (50, 1))        # value, flags explicit, bidirectional
        self.assertEqual(len(by[1]), 2)
        self.assertEqual(sorted((s[4], s[5]) for s in by[1]), [(40, 3), (60, 3)])
        f = [s for s in by[1] if s[4] == 60][0]
        r = [s for s in by[1] if s[4] == 40][0]
        self.assertLess(f[0], f[2]); self.assertGreater(r[0], r[2])   # fwd len tang, rev nguoc
        self.assertEqual(len(by[2]), 1)
        self.assertGreater(by[2][0][0], by[2][0][2])                  # rev-only: dao chieu
        self.assertEqual(by[2][0][4], 30)
        self.assertEqual(len(by[3]), 1)                               # neither -> both
        self.assertEqual(by[3][0][5] & 2, 0)

    def test_inferred_limit_when_missing(self):
        self.build([feat(north(21.0, 21.001), rt=3, fs=None),
                    feat(north(21.002, 21.003), rt=7, fs=3)])        # 3 ngoai 5..200
        _, segs, _ = self.speed()
        m = {s[6]: (s[4], s[5]) for s in segs}
        self.assertEqual(m[0], (80, 2)); self.assertEqual(m[1], (60, 2))

    def test_no_segments_exits(self):
        with self.assertRaises(SystemExit):
            self.build([feat(north(21.0, 21.001), rt=5)])


class TestBbox(Base):
    def test_clip_into_continuous_pieces(self):
        coords = [[105.0, 21.000], [105.0, 21.001], [106.0, 21.0015],
                  [105.0, 21.002], [105.0, 21.003]]
        self.build([feat(coords)])
        _, segs_all, _ = self.speed()
        self.assertEqual(len(segs_all), 4)
        self.build([feat(coords)], bbox=(20.9, 104.9, 21.1, 105.1))
        _, segs, _ = self.speed()
        self.assertEqual(len(segs), 2)                       # khong co segment "ma" noi qua cho bi cat
        for s in segs:
            self.assertLess(abs(s[1] - 1050000000), 1000000)
            self.assertLess(abs(s[3] - 1050000000), 1000000)
        self.assertEqual({s[6] for s in segs}, {0})

    def test_outside_way_dropped_gid_still_counted(self):
        self.build([feat(north(30.0, 30.001)), feat(north(21.0, 21.001))],
                   bbox=(20.9, 104.9, 21.1, 105.1))
        _, segs, _ = self.speed()
        self.assertEqual([s[6] for s in segs], [1])

    def test_single_point_run_dropped(self):
        self.build([feat(north(21.0, 21.001)),
                    feat([[105.0, 21.0], [105.0, 21.001], [106.0, 21.002]])],
                   bbox=(20.9, 104.9, 21.1, 105.1))
        _, segs, _ = self.speed()
        self.assertEqual(len(segs), 2)


class TestLanes(Base):
    def test_header_node_layout_and_dirs(self):
        every = [(0, ["straight"]), (1, ["left"]), (2, ["right"]), (3, ["slight_left"]),
                 (4, ["slight_right"]), (5, ["uturn"]), (6, ["sharp_left"]),
                 (7, ["sharp_right", "bogus"])]
        self.build([feat(north(21.0, 21.001), fl=lanes(8, every + [(99, ["left"])]))])
        (m, v, nn, nw), nodes, ways, d = self.lane()
        self.assertEqual((m, v, nn, nw), (b"VNLN", 3, 1, 1))
        self.assertEqual(len(d), 16 + 28 + 12)
        n = nodes[0]
        self.assertEqual((n[0], n[1]), (210010000, 1050000000))
        self.assertEqual(n[2], 0)                       # huong bac
        self.assertEqual((n[3], n[4]), (8, 0))
        self.assertEqual(list(n[5:13]), [1 << i for i in range(8)])
        self.assertEqual(list(n[13:]), [0] * 8)

    def test_invalid_lane_specs_ignored(self):
        bad = [lanes(1, [(0, ["left"])]), lanes(17, [(0, ["left"])]),
               lanes(3, [(0, ["nonsense"])]), {"lane_count": 3, "lanes": []}]
        self.build([feat(north(21.0 + i * 0.01, 21.001 + i * 0.01), fl=b) for i, b in enumerate(bad)]
                   + [feat(north(21.5, 21.501))])
        (_, _, nn, nw), *_ = self.lane()
        self.assertEqual((nn, nw), (0, 0))

    def test_rev_lanes_node_at_start(self):
        self.build([feat(north(21.0, 21.001), fwd=True, rev=True, rl=lanes())])
        (_, _, nn, nw), nodes, ways, _ = self.lane()
        self.assertEqual((nn, nw), (1, 1))
        self.assertEqual((nodes[0][0], nodes[0][2]), (210000000, 1800))
        self.assertEqual(ways[0], (0, -1, 0))

    def test_way_table_sorted_and_check(self):
        chain = [feat(north(21.0 + i * 0.001, 21.001 + i * 0.001)) for i in range(3)]
        chain.append(feat(north(21.003, 21.004), fl=lanes()))
        self.build(chain + [feat(north(21.1, 21.101), fl=lanes(2, [(0, ["left"]), (1, ["right"])]))])
        _, nodes, ways, _ = self.lane()
        gids = [w[0] for w in ways]
        self.assertEqual(gids, sorted(set(gids)))
        with redirect_stdout(io.StringIO()) as o:
            self.assertEqual(bi.check(self.ln), 0)
        self.assertIn("OK", o.getvalue())

    def test_dedup_same_node(self):
        # 2 way chung nut cuoi, cung lane/huong -> 1 node
        self.build([feat([[105.0, 21.0], [105.0, 21.001]], fl=lanes()),
                    feat([[105.00001, 21.0], [105.0, 21.001]], fl=lanes())])
        (_, _, nn, nw), *_ = self.lane()
        self.assertEqual((nn, nw), (1, 2))

    def test_lane_node_bbox_filter(self):
        self.build([feat(north(30.0, 30.001), fl=lanes()), feat(north(21.0, 21.001))],
                   bbox=(20.9, 104.9, 21.1, 105.1))
        (_, _, nn, nw), *_ = self.lane()
        self.assertEqual((nn, nw), (0, 0))


class TestAttach(Base):
    def attach(self, feats):
        self.build(feats)
        _, nodes, ways, _ = self.lane()
        return {g: (f, r) for g, f, r in ways}

    def test_straight_chain_300m(self):
        # moi way ~111 m: node o way3 (0 m); way2 111; way1 222; way0 333 > 300
        f = [feat(north(21.0 + i * 0.001, 21.001 + i * 0.001)) for i in range(3)]
        f.append(feat(north(21.003, 21.004), fl=lanes()))
        wa = self.attach(f)
        self.assertEqual(set(wa), {1, 2, 3})
        self.assertTrue(all(wa[g][0] == 0 for g in wa))

    def test_slight_bend_attaches(self):
        # lech ~10 do (< 35)
        f = [feat([[105.0, 21.000], [105.0, 21.001]]),
             feat([[105.0, 21.001], [105.0002, 21.002]], fl=lanes())]
        self.assertIn(0, self.attach(f))

    def test_sharp_turn_not_attached(self):
        f = [feat([[104.999, 21.001], [105.0, 21.001]]),                 # huong dong
             feat([[105.0, 21.001], [105.0, 21.002]], fl=lanes())]      # re bac 90 do
        wa = self.attach(f)
        self.assertEqual(set(wa), {1})

    def test_parallel_road_not_attached(self):
        f = [feat(north(21.0, 21.001, 105.001)),
             feat(north(21.001, 21.002), fl=lanes()),
             feat(north(21.0, 21.001, 105.0))]
        wa = self.attach(f)
        self.assertNotIn(0, wa)
        self.assertIn(2, wa)

    def test_long_way_over_300_not_attached(self):
        f = [feat(north(21.0, 21.004)),                                   # ~445 m
             feat(north(21.004, 21.005), fl=lanes())]
        self.assertEqual(set(self.attach(f)), {1})

    def test_oneway_wrong_direction_not_attached(self):
        # way0 chi cho chay nguoc (rev) nen khong "tiep noi" ve phia nut
        f = [feat(north(21.0, 21.001), fwd=False, rev=True),
             feat(north(21.001, 21.002), fl=lanes())]
        self.assertNotIn(0, self.attach(f))


class TestCli(Base):
    def test_selftest_passes(self):
        r = subprocess.run([sys.executable, "-I", SCRIPT, "--selftest"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("SELFTEST OK", r.stdout)

    def test_check_cli_ok_and_corrupt(self):
        self.build([feat(north(21.0, 21.001), fl=lanes())])
        r = subprocess.run([sys.executable, "-I", SCRIPT, "--check", self.ln], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0); self.assertIn("OK nodes=1 ways=1", r.stdout)
        d = bytearray(open(self.ln, "rb").read())
        for name, mut in [("trunc", lambda b: b[:-1]),
                          ("magic", lambda b: b"XXXX" + b[4:]),
                          ("ver", lambda b: b[:4] + struct.pack("<I", 2) + b[8:]),
                          ("rsv", lambda b: b[:16 + 11] + b"\x01" + b[16 + 12:]),
                          ("noderef", lambda b: b[:-4] + struct.pack("<i", 5)),
                          ("empty", lambda b: b"")]:
            p = os.path.join(self.td.name, name)
            open(p, "wb").write(bytes(mut(bytes(d))))
            r = subprocess.run([sys.executable, "-I", SCRIPT, "--check", p], capture_output=True, text=True)
            self.assertNotEqual(r.returncode, 0, name)
            self.assertIn("FAIL", r.stdout, name)
        r = subprocess.run([sys.executable, "-I", SCRIPT, "--check", "/nonexistent/x"], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)

    def test_cli_build_with_bbox(self):
        gj = os.path.join(self.td.name, "g.geojson")
        open(gj, "w").write(json.dumps({"type": "FeatureCollection", "features": [feat(north(21.0, 21.001), fl=lanes())]}))
        sp, ln = os.path.join(self.td.name, "s"), os.path.join(self.td.name, "l")
        r = subprocess.run([sys.executable, "-I", SCRIPT, gj, "--source", "hkt", "--speed-out", sp,
                            "--lanes-out", ln, "--bbox", "20.9,104.9,21.1,105.1"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(open(sp, "rb").read(4), b"VNSL")
        with redirect_stdout(io.StringIO()):
            self.assertEqual(bi.check(ln), 0)

    def test_cli_missing_args(self):
        r = subprocess.run([sys.executable, "-I", SCRIPT], capture_output=True, text=True)
        self.assertNotEqual(r.returncode, 0)


if __name__ == "__main__":
    unittest.main(verbosity=1, warnings='ignore')
