#!/usr/bin/env python3
"""Sinh tai nguyen cua package homeui (man hinh chinh kieu "Ink": den thuan, dong ho phai tren, ten muc lon + hang 5 icon) -- chi thu vien chuan, ket qua xac dinh.
Chay: python3 -I scripts/gen_homeui_assets.py <outdir>
Ghi: <outdir>/images/{ic_*,icf_*,cpg}.png va <outdir>/css.block (khoi CSS, bao boi /*HOMEUI-BEGIN..END*/).
Day la GUI Mazda (khong phai trang installer) nen icon co alpha; nen bg la RGB. Ve bang supersample + khoang cach toi doan."""
import math, os, struct, sys, zlib

ACCENT = (0xe0, 0xa4, 0x58)       # amber
HANDSET_ROT = -135
KEYS = [("App", "app"), ("Ent", "ent"), ("Com", "com"), ("Nav", "nav"), ("Set", "set")]

# ---------------------------------------------------------------- PNG
def png(path, w, h, rows, ctype):
    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    raw = b"".join(b"\x00" + bytes(r) for r in rows)
    data = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, ctype, 0, 0, 0)) \
        + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b"")
    with open(path, "wb") as f:
        f.write(data)

# ---------------------------------------------------------------- hinh hoc (luoi 100x100)
def arc(c, r, a0, a1, n=28):
    return [(c[0] + r * math.cos(math.radians(a0 + (a1 - a0) * i / float(n))),
             c[1] + r * math.sin(math.radians(a0 + (a1 - a0) * i / float(n)))) for i in range(n + 1)]

def bez(p0, p1, p2, p3, n=20):
    out = []
    for i in range(n + 1):
        t = i / float(n); a = (1 - t) ** 3; b = 3 * (1 - t) ** 2 * t; c = 3 * (1 - t) * t * t; d = t ** 3
        out.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return out

def rrect(x0, y0, x1, y1, r):
    p = [(x0 + r, y0), (x1 - r, y0)] + arc((x1 - r, y0 + r), r, -90, 0, 8) + [(x1, y1 - r)] + arc((x1 - r, y1 - r), r, 0, 90, 8) \
        + [(x0 + r, y1)] + arc((x0 + r, y1 - r), r, 90, 180, 8) + [(x0, y0 + r)] + arc((x0 + r, y0 + r), r, 180, 270, 8)
    return p + [p[0]]

def circle(c, r):
    return arc(c, r, 0, 360, 48)

def polar(c, r, a):
    return (c[0] + r * math.cos(math.radians(a)), c[1] + r * math.sin(math.radians(a)))

def shape(name):
    """-> danh sach polyline (diem trong luoi 0..100)"""
    L = []
    if name == "app":
        for gx in (14, 55):
            for gy in (14, 55):
                L.append(rrect(gx, gy, gx + 31, gy + 31, 7))
    elif name == "ent":
        L.append(circle((28, 76), 13)); L.append(circle((72, 68), 13))
        L.append([(41, 76), (41, 22), (85, 12), (85, 68)])
    elif name == "com":   # handset: arched bar with two earpieces, rotated 45 degrees
        top = bez((8, 50), (14, 16), (86, 16), (92, 50), 28)
        inner = bez((68, 56), (62, 46), (38, 46), (32, 56), 16)
        p = top + [(92, 66)] + arc((84, 66), 8, 0, 90, 6)[1:] + [(76, 74)] + arc((76, 66), 8, 90, 180, 6)[1:] + [(68, 56)] \
            + inner[1:] + [(24, 66)] + arc((24, 66), 8, 0, 90, 6)[1:] + [(16, 74)] + arc((16, 66), 8, 90, 180, 6)[1:] + [(8, 50)]
        ang = math.radians(HANDSET_ROT)
        L.append([(50 + (x - 50) * math.cos(ang) - (y - 50) * math.sin(ang), 50 + (x - 50) * math.sin(ang) + (y - 50) * math.cos(ang)) for x, y in p])
    elif name == "nav":   # paper-plane arrow
        L.append([(10, 46), (90, 10), (54, 90), (44, 56), (10, 46)])
    elif name == "set":
        c = (50, 50); p = []
        for k in range(8):
            a = k * 45.0
            p += [polar(c, 31, a - 15), polar(c, 42, a - 9), polar(c, 42, a + 9), polar(c, 31, a + 15)]
            p += arc(c, 31, a + 15, a + 30, 4)[1:-1]
        p.append(p[0]); L.append(p); L.append(circle(c, 14))
    else:
        raise ValueError(name)
    if name == "com":   # fit the handset to the 10..90 box, keep aspect
        xs = [x for pl in L for x, _ in pl]; ys = [y for pl in L for _, y in pl]
        k = 80.0 / max(max(xs) - min(xs), max(ys) - min(ys))
        cx, cy = (max(xs) + min(xs)) / 2.0, (max(ys) + min(ys)) / 2.0
        L = [[(50 + (x - cx) * k, 50 + (y - cy) * k) for x, y in pl] for pl in L]
    return L

# ---------------------------------------------------------------- raster
class Layer(object):
    """mask supersample SS: 0/1 theo khoang cach toi cac doan"""
    def __init__(self, w, h, ss):
        self.w, self.h, self.ss = w, h, ss
        self.W, self.H = w * ss, h * ss
        self.m = bytearray(self.W * self.H)
    def stroke(self, pts, half):
        ss, W, H, m = self.ss, self.W, self.H, self.m
        q = [(x * ss, y * ss) for x, y in pts]; r = half * ss; r2 = r * r
        for i in range(len(q) - 1):
            (x0, y0), (x1, y1) = q[i], q[i + 1]
            dx, dy = x1 - x0, y1 - y0; l2 = dx * dx + dy * dy
            xa = max(0, int(min(x0, x1) - r - 1)); xb = min(W - 1, int(max(x0, x1) + r + 1))
            ya = max(0, int(min(y0, y1) - r - 1)); yb = min(H - 1, int(max(y0, y1) + r + 1))
            for y in range(ya, yb + 1):
                py = y + 0.5; row = y * W
                for x in range(xa, xb + 1):
                    px = x + 0.5
                    t = 0.0 if l2 == 0 else max(0.0, min(1.0, ((px - x0) * dx + (py - y0) * dy) / l2))
                    ex = px - (x0 + t * dx); ey = py - (y0 + t * dy)
                    if ex * ex + ey * ey <= r2:
                        m[row + x] = 1
    def disc(self, c, r):
        ss, W, H, m = self.ss, self.W, self.H, self.m
        cx, cy, rr = c[0] * ss, c[1] * ss, r * ss
        for y in range(max(0, int(cy - rr - 1)), min(H, int(cy + rr + 2))):
            for x in range(max(0, int(cx - rr - 1)), min(W, int(cx + rr + 2))):
                if (x + .5 - cx) ** 2 + (y + .5 - cy) ** 2 <= rr * rr:
                    m[y * W + x] = 1
    def alpha(self):
        ss, W = self.ss, self.W; n = ss * ss; out = []
        for y in range(self.h):
            r = []
            for x in range(self.w):
                s = 0
                for j in range(ss):
                    o = (y * ss + j) * W + x * ss
                    s += sum(self.m[o:o + ss])
                r.append(s * 255 // n)
            out.append(r)
        return out

def icon_layer(name, size, off, scale, stroke_px, ss, canvas=None):
    """canvas px (mac dinh = size); icon 100-don-vi duoc ve o off..off+scale*100"""
    cv = canvas or size
    lay = Layer(cv, cv, ss)
    for pl in shape(name):
        lay.stroke([(off + x * scale, off + y * scale) for x, y in pl], stroke_px / 2.0)
    return lay

def compose(w, h, layers):
    """layers = [(alpha_rows, (r,g,b))] theo thu tu duoi->tren -> rows RGBA (khong premultiplied)"""
    rows = []
    for y in range(h):
        row = bytearray()
        for x in range(w):
            ca = 0.0; cr = cg = cb = 0.0
            for al, col in layers:
                a = al[y][x] / 255.0
                if a <= 0:
                    continue
                oa = a + ca * (1 - a)
                cr = (col[0] * a + cr * ca * (1 - a)) / oa
                cg = (col[1] * a + cg * ca * (1 - a)) / oa
                cb = (col[2] * a + cb * ca * (1 - a)) / oa
                ca = oa
            if ca <= 0:
                row += b"\x00\x00\x00\x00"
            else:
                row += bytes(bytearray([int(cr + .5), int(cg + .5), int(cb + .5), int(ca * 255 + .5)]))
        rows.append(row)
    return rows

# ---------------------------------------------------------------- tai nguyen
def rows_a(lay, col):
    return compose(lay.w, lay.h, [(lay.alpha(), col)])

def main(out):
    img = os.path.join(out, "images")
    os.makedirs(img, exist_ok=True)
    for f in os.listdir(img):
        if f.endswith(".png"):
            os.remove(os.path.join(img, f))
    for _, f in KEYS:      # row icons 24x24: grey (idle) and white (focused)
        png(os.path.join(img, "ic_" + f + ".png"), 24, 24, rows_a(icon_layer(f, 24, 1, 0.222, 1.3, 6), (0x6e, 0x6e, 0x73)), 6)
        png(os.path.join(img, "icf_" + f + ".png"), 24, 24, rows_a(icon_layer(f, 24, 1, 0.222, 1.4, 6), (0xff, 0xff, 0xff)), 6)
    lay = Layer(22, 22, 6)  # generic phone + play glyph (black on the white pill)
    for pl in (rrect(5.5, 2.3, 16.5, 19.7, 2.4), [(9.6, 8.6), (9.6, 13.4), (13.6, 11), (9.6, 8.6)]):
        lay.stroke(pl, 0.7)
    png(os.path.join(img, "cpg.png"), 22, 22, rows_a(lay, (0, 0, 0)), 6)
    with open(os.path.join(out, "css.block"), "w") as fh:
        fh.write(css_block())

# ---------------------------------------------------------------- CSS (control area 800x420 = screen y 64..484)
RED, GREY, GREY2, DIV = "#b3121c", "#9a9a9a", "#9a9a9a", "#1c1c1e"
PITCH = 146                       # row item pitch: item i = x 48 + 146 i, 120 wide; hit slot 146 wide from x 35
FONT = '"Tipperary"'

def css_block():
    sel = lambda f: ", ".join(f % k for k, _ in KEYS)
    o = []
    A = o.append
    A("/*HOMEUI-BEGIN v1*/")
    A("/* Ink home menu (package homeui): clock top right, focused item name, 5-item row, CarPlay / Android Auto pill. Scoped under .HmuiOn (added by the JS block). */")
    A(".MainMenuCtrl.HmuiOn { background: #000; font-family: %s; color: #fff; }" % FONT)
    A(".HmuiOn .MainMenuCtrlEllipse, " + sel(".HmuiOn .MainMenuCtrl%sHighlight") + ", " + sel(".HmuiOn .MainMenuCtrl%sNormal") + ", " + sel(".HmuiOn .MainMenuCtrl%sFocus") + ", .HmuiOn .MainMenuCtrlIconName { display: none; }")
    A(".HmuiOn .HmuiTime { position: absolute; right: 48px; top: 18px; width: 340px; height: 88px; line-height: 88px; text-align: right; font-size: 80px; font-weight: normal; color: #fff; white-space: nowrap; }")
    A(".HmuiOn .HmuiDate { position: absolute; right: 48px; top: 108px; width: 360px; height: 20px; line-height: 20px; text-align: right; font-size: 15px; color: %s; white-space: nowrap; }" % GREY)
    A(".HmuiOn .HmuiPill { display: none; position: absolute; left: 48px; top: 28px; height: 40px; border: 2px solid #fff; border-radius: 24px; background: #fff; color: #000; font-size: 15px; font-weight: normal; white-space: nowrap; }")
    A(".HmuiOn.HmuiCP .HmuiPill { display: block; }")
    A(".HmuiOn.HmuiCardOn .HmuiPill { border-color: %s; }" % RED)
    A(".HmuiOn .HmuiPillIcon { position: absolute; left: 14px; top: 9px; width: 22px; height: 22px; background: url(../images/homeui/cpg.png) no-repeat; }")
    A(".HmuiOn .HmuiPillTxt { position: absolute; left: 46px; top: 0px; height: 40px; line-height: 40px; }")
    A(".HmuiOn .HmuiPillDot { position: absolute; top: 18px; width: 4px; height: 4px; border-radius: 2px; background: %s; }" % RED)
    A(".HmuiOn .HmuiPillSub { position: absolute; top: 0px; height: 40px; line-height: 40px; font-weight: normal; color: #555; }")
    A(".HmuiOn .HmuiRule { position: absolute; left: 48px; top: 132px; width: 40px; height: 2px; background: %s; }" % RED)
    A(".HmuiOn .HmuiSub { position: absolute; left: 48px; top: 152px; width: 600px; height: 16px; line-height: 16px; font-size: 13px; font-weight: normal; letter-spacing: 4px; color: %s; white-space: nowrap; }" % GREY)
    A(".HmuiOn .HmuiTitle { position: absolute; left: 48px; top: 166px; width: 704px; height: 84px; line-height: 84px; font-size: 64px; font-weight: normal; letter-spacing: -1px; color: #fff; white-space: nowrap; overflow: hidden; }")
    A(".HmuiOn.HmuiCardOn .HmuiTitle { color: #fff; }")
    A(".HmuiOn .HmuiHint { position: absolute; left: 48px; top: 252px; width: 704px; height: 22px; line-height: 22px; font-size: 17px; color: %s; white-space: nowrap; overflow: hidden; }" % GREY2)
    A(".HmuiOn .HmuiLine { position: absolute; left: 48px; top: 328px; width: 704px; height: 1px; background: %s; }" % DIV)
    A(sel(".HmuiOn .MainMenuCtrl%sDiv") + " { top: 329px; width: 120px; height: 87px; background: transparent; color: #6e6e73; font-size: 13px; "
      "-o-transition: color 200ms ease-out; transition: color 200ms ease-out; }")
    for i, (k, _) in enumerate(KEYS):
        A(".HmuiOn .MainMenuCtrl%sDiv { left: %dpx; }" % (k, 48 + PITCH * i))
    A(".HmuiOn .MainMenuCtrlCoinFocus { color: #fff; font-weight: normal; }")
    A(".HmuiOn .HmuiIcon { position: absolute; left: 48px; top: 19px; width: 24px; height: 24px; background-repeat: no-repeat; }")
    A(".HmuiOn .HmuiLabel { position: absolute; left: 0px; top: 51px; width: 120px; height: 18px; line-height: 18px; text-align: center; white-space: nowrap; overflow: hidden; }")
    A(".HmuiOn .HmuiUl { display: none; position: absolute; left: 46px; top: 77px; width: 28px; height: 2px; background: %s; }" % RED)
    A(".HmuiOn .MainMenuCtrlCoinFocus .HmuiUl { display: block; }")
    for k, f in KEYS:
        A(".HmuiOn .HmuiIcon%s { background-image: url(../images/homeui/ic_%s.png); }" % (k, f))
        A(".HmuiOn .MainMenuCtrlCoinFocus .HmuiIcon%s { background-image: url(../images/homeui/icf_%s.png); }" % (k, f))
    A("/*HOMEUI-END*/")
    return "\n".join(o) + "\n"

if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: python3 -I scripts/gen_homeui_assets.py <outdir>")
    main(sys.argv[1])
