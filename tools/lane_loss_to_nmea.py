#!/usr/bin/env python3
"""Chuyen lane_loss.log -> $GPRMC (gia tri RAW) de replay: splimd_host <idx> --lanes-track <lanes.idx> --stdin
Dung: python3 -I tools/lane_loss_to_nmea.py <log> [--event N]   (N = 1,2,.. ; mac dinh 1; 0 = tat ca)
Dong log: 'EVENT ...' mo block; 'F ms=.. raw=lat,lon spd=m/s crs=deg|-1 ...' la 1 fix. Gio RMC = ms (don dieu)."""
import re
import sys

TS = re.compile(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d{3}\+07|\?{4}-\?\?-\?\? \?\?:\?\?:\?\?\.\?{3}\+07) ')


def cs(body):
    c = 0
    for ch in body:
        c ^= ord(ch)
    return '%02X' % c


def rmc(ms, lat, lon, spd, crs):
    sec = ms / 1000.0
    hh = int(sec // 3600) % 24
    mm = int(sec // 60) % 60
    ss = sec - int(sec // 60) * 60
    la, lo = abs(lat), abs(lon)
    ld, lod = int(la), int(lo)
    body = 'GPRMC,%02d%02d%06.3f,A,%02d%09.6f,%s,%03d%09.6f,%s,%.3f,%s,171226,,' % (
        hh, mm, ss, ld, (la - ld) * 60, 'N' if lat >= 0 else 'S',
        lod, (lo - lod) * 60, 'E' if lon >= 0 else 'W',
        spd / 0.514444, ('%.1f' % crs) if crs >= 0 else '')
    return '$%s*%s' % (body, cs(body))


def main(argv):
    if len(argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    path, want = argv[1], 1
    if '--event' in argv:
        want = int(argv[argv.index('--event') + 1])
    pat = re.compile(r'^F ms=(-?\d+) raw=(-?[\d.]+),(-?[\d.]+) spd=([\d.]+) crs=(-?[\d.]+)')
    ev = 0
    last = None
    with open(path, 'r', errors='replace') as fh:
        for line in fh:
            line = TS.sub('', line, count=1)   # optional leading UTC+7 timestamp
            if line.startswith('EVENT '):
                ev += 1
                continue
            if want and ev != want:
                continue
            m = pat.match(line)
            if not m:
                continue
            ms = int(m.group(1))
            if ms == last:
                continue
            last = ms
            print(rmc(ms, float(m.group(2)), float(m.group(3)), float(m.group(4)), float(m.group(5))))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
