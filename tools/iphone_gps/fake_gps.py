#!/usr/bin/env python3
"""Gia lap GPS cho iPhone qua USB (pymobiledevice3) - dung de test HUD CarPlay.

Chi dung stdlib; goi CLI `pymobiledevice3` bang subprocess (khong shell=True).
"""
import argparse
import math
import os
import subprocess
import sys
import tempfile
import time
from datetime import datetime, timedelta, timezone

R_EARTH = 6371008.8
BASE = ["pymobiledevice3", "developer", "dvt", "simulate-location"]


def sim_cmd(args, a):
    """Mot cho duy nhat xu ly tunnel/udid.

    iOS 17+: `... simulate-location <sub> --tunnel '<UDID hoac rong>' ...`
    (can `sudo pymobiledevice3 remote tunneld` dang chay).
    iOS < 17 (--no-tunnel): `--udid UDID` (neu co); khong dung tunnel.
    """
    cmd = list(BASE) + list(args[:1])
    if a.no_tunnel:
        if a.udid:
            cmd += ["--udid", a.udid]
    else:
        cmd += ["--tunnel", a.udid or ""]
    return cmd + list(args[1:])


def run(cmd, a, check=True):
    print("+ " + " ".join(repr(c) if c == "" or " " in c else c for c in cmd), flush=True)
    if a.dry:
        return 0
    try:
        r = subprocess.run(cmd)
    except FileNotFoundError:
        sys.exit("Khong thay `pymobiledevice3` tren PATH. Cai: python3 -m pip install -U pymobiledevice3")
    if check and r.returncode:
        sys.exit("Lenh loi (exit %d)" % r.returncode)
    return r.returncode


def do_set(a, lat, lon):
    # `--` de toa do am khong bi hieu la option
    run(sim_cmd(["set", "--", "%.7f" % lat, "%.7f" % lon], a), a)


def do_clear(a):
    run(sim_cmd(["clear"], a), a, check=False)


# ---------------- geometry / GPX ----------------

def hav(p, q):
    la1, lo1, la2, lo2 = map(math.radians, (p[0], p[1], q[0], q[1]))
    h = math.sin((la2 - la1) / 2) ** 2 + math.cos(la1) * math.cos(la2) * math.sin((lo2 - lo1) / 2) ** 2
    return 2 * R_EARTH * math.asin(math.sqrt(h))


def interpolate(pts, speed_ms, dt):
    """Tra ve [(t_sec, lat, lon)] cach nhau dt giay theo toc do khong doi."""
    out = []
    step = speed_ms * dt
    carry = 0.0  # khoang cach con thieu de toi diem lay mau ke tiep
    t = 0.0
    out.append((0.0, pts[0][0], pts[0][1]))
    for p, q in zip(pts, pts[1:]):
        d = hav(p, q)
        if d <= 0:
            continue
        pos = step - carry if carry else step
        while pos <= d:
            f = pos / d
            t += dt
            out.append((t, p[0] + (q[0] - p[0]) * f, p[1] + (q[1] - p[1]) * f))
            pos += step
        carry = d - (pos - step)
    return out


def write_gpx(samples, path, start=None):
    """samples: [(t_sec_offset, lat, lon)] -> GPX co <time>."""
    start = start or datetime.now(timezone.utc)
    with open(path, "w") as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n'
                '<gpx version="1.1" creator="fake_gps.py" xmlns="http://www.topografix.com/GPX/1/1">\n'
                '<trk><name>fake</name><trkseg>\n')
        for t, la, lo in samples:
            ts = (start + timedelta(seconds=t)).strftime("%Y-%m-%dT%H:%M:%SZ")
            f.write('<trkpt lat="%.7f" lon="%.7f"><time>%s</time></trkpt>\n' % (la, lo, ts))
        f.write('</trkseg></trk></gpx>\n')


def parse_gpx(path):
    import xml.etree.ElementTree as ET
    out = []
    for el in ET.parse(path).getroot().iter():
        if el.tag.split('}')[-1] == "trkpt":
            tm = None
            for c in el:
                if c.tag.split('}')[-1] == "time" and c.text:
                    tm = datetime.strptime(c.text.strip()[:19], "%Y-%m-%dT%H:%M:%S").replace(tzinfo=timezone.utc)
            out.append((float(el.get("lat")), float(el.get("lon")), tm))
    if not out:
        sys.exit("GPX khong co trkpt")
    return out


def scale_gpx(src, dst, scale):
    pts = parse_gpx(src)
    base = next((p[2] for p in pts if p[2]), None)
    if base is None:
        sys.exit("GPX khong co <time>; khong the dung --speed-scale")
    samples, last = [], 0.0
    for la, lo, tm in pts:
        last = (tm - base).total_seconds() if tm else last + 1
        samples.append((last / scale, la, lo))
    write_gpx(samples, dst)


def nmea_to_samples(path):
    """Lay RMC hop le (status A): [(t_sec, lat, lon)], t tinh tu gio hhmmss (+ngay)."""
    out, day, prev = [], 0, None
    for line in open(path, errors="replace"):
        line = line.strip()
        if "RMC" not in line:
            continue
        f = line.split("*")[0].split(",")
        i = next((k for k, x in enumerate(f) if x.endswith("RMC")), None)
        if i is None or len(f) < i + 7 or f[i + 2] != "A":
            continue
        try:
            hh, mm, ss = int(f[i + 1][0:2]), int(f[i + 1][2:4]), float(f[i + 1][4:])
            la = float(f[i + 3][:2]) + float(f[i + 3][2:]) / 60
            lo = float(f[i + 5][:3]) + float(f[i + 5][3:]) / 60
        except ValueError:
            continue
        if f[i + 4] == "S":
            la = -la
        if f[i + 6] == "W":
            lo = -lo
        t = hh * 3600 + mm * 60 + ss
        if prev is not None and t + day * 86400 < prev:
            day += 1  # qua nua dem
        t += day * 86400
        prev = t
        out.append((t, la, lo))
    if not out:
        sys.exit("Khong co cau RMC hop le (status A) trong %s" % path)
    t0 = out[0][0]
    return [(t - t0, la, lo) for t, la, lo in out]


# ---------------- play ----------------

def play(a, gpx, loop=False):
    cmd = sim_cmd(["play", gpx], a)
    try:
        while True:
            run(cmd, a)
            if a.dry or not loop:
                break
    except KeyboardInterrupt:
        print("\nCtrl+C -> clear")
    finally:
        do_clear(a)


def tmp_gpx():
    fd, p = tempfile.mkstemp(suffix=".gpx", prefix="fakegps_")
    os.close(fd)
    return p


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--udid", help="UDID thiet bi (mac dinh: thiet bi duy nhat)")
    ap.add_argument("--dry", action="store_true", help="chi in lenh")
    ap.add_argument("--no-tunnel", action="store_true", help="iOS < 17 (khong dung --tunnel)")
    sub = ap.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("set"); s.add_argument("lat", type=float); s.add_argument("lon", type=float)
    sub.add_parser("clear")
    s = sub.add_parser("route")
    s.add_argument("points", nargs="+", help="LAT,LON ...")
    s.add_argument("--speed", type=float, required=True, help="km/h")
    s.add_argument("--interval", type=float, default=1.0)
    s.add_argument("--loop", action="store_true")
    s = sub.add_parser("gpx"); s.add_argument("file"); s.add_argument("--speed-scale", type=float, default=1.0)
    s = sub.add_parser("nmea"); s.add_argument("file"); s.add_argument("--out", help="giu file GPX o day")
    s.add_argument("--speed-scale", type=float, default=1.0)

    # cho phep dat --udid/--dry sau subcommand
    a, rest = ap.parse_known_args()
    sp = argparse.ArgumentParser(add_help=False)
    sp.add_argument("--udid"); sp.add_argument("--dry", action="store_true"); sp.add_argument("--no-tunnel", action="store_true")
    ex, rest = sp.parse_known_args(rest)
    if rest:
        ap.error("tham so la: %s" % " ".join(rest))
    a.udid = ex.udid or a.udid
    a.dry = a.dry or ex.dry
    a.no_tunnel = a.no_tunnel or ex.no_tunnel

    if a.cmd == "set":
        do_set(a, a.lat, a.lon)
    elif a.cmd == "clear":
        do_clear(a)
    elif a.cmd == "route":
        if len(a.points) < 2 or a.speed <= 0 or a.interval <= 0:
            ap.error("can >= 2 diem, speed > 0, interval > 0")
        try:
            pts = [tuple(float(v) for v in p.split(",")) for p in a.points]
            assert all(len(p) == 2 for p in pts)
        except (ValueError, AssertionError):
            ap.error("diem phai dang LAT,LON")
        if a.loop:
            pts = pts + pts[-2::-1]  # di roi quay lai (muot hon nhay ve diem dau)
        smp = interpolate(pts, a.speed / 3.6, a.interval)
        g = tmp_gpx(); write_gpx(smp, g)
        print("%d mau, ~%.0f s, gpx=%s" % (len(smp), smp[-1][0], g))
        play(a, g, a.loop)
    elif a.cmd == "gpx":
        g = a.file
        if a.speed_scale != 1.0:
            g = tmp_gpx(); scale_gpx(a.file, g, a.speed_scale)
        play(a, g)
    elif a.cmd == "nmea":
        smp = [(t / a.speed_scale, la, lo) for t, la, lo in nmea_to_samples(a.file)]
        g = a.out or tmp_gpx(); write_gpx(smp, g)
        print("%d mau RMC, gpx=%s" % (len(smp), g))
        play(a, g)


if __name__ == "__main__":
    main()
