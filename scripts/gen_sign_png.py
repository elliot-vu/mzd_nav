#!/usr/bin/env python3
"""Sinh PNG anti-aliased cho bien gioi han toc do cua System Health (khong co so).
Chay: python3 -I scripts/gen_sign_png.py [outdir]   (can Pillow)
Kich thuoc nguyen phai khop SIGN_SIZES trong apps/syshealth/syshealth.js."""
import os, sys
from PIL import Image, ImageDraw

SIZES = [32, 44, 48, 49, 54, 62, 69]
SS = 8  # supersample


def ring(size):
    S = size * SS
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    u = S / 100.0

    def disc(r, col):
        d.ellipse([50 * u - r * u, 50 * u - r * u, 50 * u + r * u, 50 * u + r * u], fill=col)
    disc(49.5, (0x5a, 0x23, 0x26, 255))   # vien ngoai mong: r44.5..49.5
    disc(44.5, (0, 0, 0, 0))              # khe trong suot r42..44.5
    disc(42, (0xf4, 0xf4, 0xf4, 255))     # dia trang
    disc(41.5, (0xc6, 0x28, 0x28, 255))   # vong do r30.5..41.5
    disc(30.5, (0xf4, 0xf4, 0xf4, 255))   # long trang
    return im.resize((size, size), Image.LANCZOS)


def nolimit(size):
    S = size * SS
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    u = S / 100.0
    import math
    r, w = 44.0, 6.0
    # net dut 10 on / 7 off (theo don vi chu vi svg: stroke-dasharray 10 7)
    circ = 2 * math.pi * r
    per = 17.0
    n = int(round(circ / per))
    step = 360.0 / n
    for i in range(n):
        a0 = i * step
        a1 = a0 + step * 10.0 / 17.0
        bb = [(50 - r - w / 2) * u, (50 - r - w / 2) * u, (50 + r + w / 2) * u, (50 + r + w / 2) * u]
        d.arc(bb, a0 - 90, a1 - 90, fill=(0x3a, 0x3e, 0x44, 255), width=int(round(w * u)))
    return im.resize((size, size), Image.LANCZOS)


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "apps", "syshealth", "img")
    os.makedirs(out, exist_ok=True)
    for s in SIZES:
        ring(s).save(os.path.join(out, "sign_%d.png" % s), optimize=True)
        nolimit(s).save(os.path.join(out, "sign_none_%d.png" % s), optimize=True)
    print("ok", len(SIZES) * 2, "files ->", out)


main()
