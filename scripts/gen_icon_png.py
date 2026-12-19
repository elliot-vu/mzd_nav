#!/usr/bin/env python3
"""Sinh sprite PNG cho System Health + data-URI icon cho installer_ui. TAT CA PNG la RGB DAC (khong kenh alpha, khong tRNS):
Opera cu cua xe khong tron alpha dung (cham tran, mat nua hinh) -> canh anti-alias duoc tron san len DUNG mau nen no nam tren,
moi nen dung that co 1 bien the (JS chon theo nen hien tai). Kich thuoc nguyen, khong scale.
Chay: python3 -I scripts/gen_icon_png.py        (can Pillow)
Ghi: src/apps/syshealth/img/sign_{ic,ar,ln,sg}_*.png (MOI anh 1 file rieng, khong sprite; ten bat dau 'sign_' de di theo glob payload),
     va VA LAI khoi /*SPR-BEGIN*/../*SPR-END*/ trong src/apps/syshealth/syshealth.js (bang IMGS: file nao ton tai),
     va khoi /*ICONS-BEGIN*/../*ICONS-END*/ trong src/installer_ui/www/ui.css (data URI)."""
import base64, io, math, os, re, sys
from PIL import Image, ImageDraw

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
IMG = os.path.join(ROOT, "src", "apps", "syshealth", "img")
SS = 6

def rgba(h, a=255):
    h = h.lstrip("#"); return (int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16), a)

COLORS = {"green": "#4cd27a", "yellow": "#f0b43c", "red": "#ff6b6b", "grey": "#6b7076", "dim": "#8b949e", "btn": "#e6edf3",
          "ok": "#3fb950", "off": "#484f58", "blue": "#58a6ff", "gblue": "#6e7681", "bad": "#f85149"}

class Cv(object):
    """canvas vuong 'size' px, toa do logic 'grid' don vi, supersample SS"""
    def __init__(self, size, grid, col, bg):
        self.S = size * SS; self.u = self.S / float(grid); self.col = rgba(col) if isinstance(col, str) else col
        self.bg = rgba(bg) if isinstance(bg, str) else bg
        self.im = Image.new("RGB", (self.S, self.S), self.bg[:3]); self.d = ImageDraw.Draw(self.im); self.size = size
    def P(self, p): return (p[0] * self.u, p[1] * self.u)
    def disc(self, c, r, col=None):
        x, y = self.P(c); r = r * self.u; self.d.ellipse([x - r, y - r, x + r, y + r], fill=col or self.col)
    def line(self, pts, w, col=None):
        col = col or self.col; wp = max(1, int(round(w * self.u)))
        q = [self.P(p) for p in pts]
        for i in range(len(q) - 1): self.d.line([q[i], q[i + 1]], fill=col, width=wp)
        for p in pts: self.disc(p, w / 2.0, col)
    def ring(self, c, r, w, col=None):
        self.disc(c, r + w / 2.0, col or self.col); self.disc(c, r - w / 2.0, self.bg)
    def poly(self, pts, col=None): self.d.polygon([self.P(p) for p in pts], fill=col or self.col)
    def rrect(self, a, b, r, w):
        x0, y0 = a; x1, y1 = b
        pts = [(x0 + r, y0), (x1 - r, y0)] + arc((x1 - r, y0 + r), r, -90, 0) + [(x1, y1 - r)] + arc((x1 - r, y1 - r), r, 0, 90) \
            + [(x0 + r, y1)] + arc((x0 + r, y1 - r), r, 90, 180) + [(x0, y0 + r)] + arc((x0 + r, y0 + r), r, 180, 270)
        self.line(pts + [pts[0]], w)
    def out(self): return self.im.resize((self.size, self.size), Image.LANCZOS)

def arc(c, r, a0, a1, n=24):
    return [(c[0] + r * math.cos(math.radians(a0 + (a1 - a0) * i / float(n))), c[1] + r * math.sin(math.radians(a0 + (a1 - a0) * i / float(n)))) for i in range(n + 1)]
def bez(p0, p1, p2, p3, n=20):
    r = []
    for i in range(n + 1):
        t = i / float(n); a = (1 - t) ** 3; b = 3 * (1 - t) ** 2 * t; c = 3 * (1 - t) * t * t; d = t ** 3
        r.append((a * p0[0] + b * p1[0] + c * p2[0] + d * p3[0], a * p0[1] + b * p1[1] + c * p2[1] + d * p3[1]))
    return r
def qbez(p0, p1, p2, n=14):
    return [((1 - i / float(n)) ** 2 * p0[0] + 2 * (1 - i / float(n)) * (i / float(n)) * p1[0] + (i / float(n)) ** 2 * p2[0],
             (1 - i / float(n)) ** 2 * p0[1] + 2 * (1 - i / float(n)) * (i / float(n)) * p1[1] + (i / float(n)) ** 2 * p2[1]) for i in range(n + 1)]

ICON_NAMES = ["nav", "road", "bt", "phone", "chip", "heart", "logs", "restart", "ack", "back", "raw", "tiles", "gps", "lane", "sw", "car", "gear", "clock"]

def draw_icon(name, size, col, sw, bg):
    c = Cv(size, 24, col, bg); L = c.line
    if name == "nav": c.poly([(12, 3), (19, 20), (12, 16), (5, 20)])
    elif name == "road":
        L([(7, 22), (10, 2)], sw); L([(17, 22), (14, 2)], sw)
        for a, b in ((4, 7), (11, 14), (18, 21)): L([(12, a), (12, b)], sw)
    elif name == "bt": L([(7, 7), (17, 17), (12, 22), (12, 2), (17, 7), (7, 17)], sw)
    elif name == "phone": c.rrect((6.5, 2), (17.5, 22), 2.5, sw); c.ring((12, 12), 2.8, sw); c.disc((12, 12), 0.9)
    elif name == "chip":
        c.rrect((7, 7), (17, 17), 1.5, sw)
        for x in (10, 14): L([(x, 3), (x, 7)], sw); L([(x, 17), (x, 21)], sw)
        for y in (10, 14): L([(3, y), (7, y)], sw); L([(17, y), (21, y)], sw)
    elif name == "heart": L([(2, 12), (7, 12), (9.5, 6), (13, 18), (15.5, 12), (22, 12)], sw)
    elif name == "logs": L([(5, 6), (19, 6)], sw); L([(5, 11), (19, 11)], sw); L([(5, 16), (14, 16)], sw)
    elif name == "restart": L(arc((12, 12), 7, 0, 310.3), sw); L([(19, 3), (19, 8), (14, 8)], sw)
    elif name == "ack": L([(4, 13), (9.5, 18.5), (20, 6.5)], sw)
    elif name == "back": L([(10, 5), (3.5, 12), (10, 19)], sw); L([(4, 12), (21, 12)], sw)
    elif name == "raw": L([(8, 6), (3, 12), (8, 18)], sw); L([(16, 6), (21, 12), (16, 18)], sw)
    elif name == "tiles":
        for x, y in ((4, 4), (13, 4), (4, 13), (13, 13)): L([(x, y), (x + 7, y), (x + 7, y + 7), (x, y + 7), (x, y)], sw)
    elif name == "gps": L(arc((12, 9.5), 7, 180, 360) + [(12, 22)] + [(5, 9.5)], sw); c.ring((12, 9.5), 2.5, sw)
    elif name == "lane": L([(12, 21), (12, 8)], sw); L([(7, 12), (12, 6), (17, 12)], sw)
    elif name == "sw": L([(4, 8), (20, 8)], sw); L([(4, 16), (20, 16)], sw)
    elif name == "car":
        L([(3, 15), (3, 11), (5.5, 6), (18.5, 6), (21, 11), (21, 15), (3, 15)], sw)
        L([(3, 15), (3, 18), (6, 18), (6, 15)], sw); L([(18, 15), (18, 18), (21, 18), (21, 15)], sw); c.disc((7.5, 12), 1); c.disc((16.5, 12), 1)
    elif name == "gear":
        c.ring((12, 12), 3.2, sw); c.ring((12, 12), 6.6, sw)
        for i in range(8):
            a = math.radians(i * 45); L([(12 + 9.5 * math.sin(a), 12 - 9.5 * math.cos(a)), (12 + 6.6 * math.sin(a), 12 - 6.6 * math.cos(a))], sw)
    elif name == "clock": c.ring((12, 12), 9, sw); L([(12, 7), (12, 12), (15.5, 14)], sw)
    return c.out()

BG = {"c": "#2b3037", "f": "#383f48", "t": "#1c2025", "p": "#0e1013", "b": "#25282c", "bf": "#33373c", "bw": "#3a2326", "bwf": "#4a2c30",
      "bo": "#1b3a28", "ch": "#1c2025"}
# (key = size|fg|bg, size, fg, stroke, bg, names)
ICON_STRIPS = []
CARD = ["nav", "road", "bt", "phone", "chip", "heart", "gear"]
FGS = ("green", "yellow", "red", "grey")
for ck in FGS: ICON_STRIPS.append(("20|%s|t" % ck, 20, ck, 2.0, "t", CARD))   # o the (tile) + header deu 20
ROW_ICONS = [n for n in ICON_NAMES if n not in ("back", "raw", "tiles", "gear")]   # ten dung trong hang chi tiet
for bg in ("p", "f"): ICON_STRIPS.append(("20|dim|%s" % bg, 20, "dim", 2.0, bg, ROW_ICONS))
for bg, nm in (("b", ["back", "logs", "raw", "tiles"]), ("bf", ["logs", "raw", "tiles"]), ("bw", ["restart"]), ("bwf", ["restart"]), ("bo", ["ack"])):
    ICON_STRIPS.append(("22|btn|%s" % bg, 22, "btn", 2.2, bg, nm))
ICON_STRIPS += [("14|ok|bo", 14, "ok", 2.4, "bo", ["road", "gps", "ack"]), ("14|dim|ch", 14, "dim", 2.4, "ch", ["road", "gps", "ack"])]
for bg in ("c", "f"):
    ICON_STRIPS += [("78|off|" + bg, 78, "off", 1.6, bg, ["nav", "road", "bt", "phone", "chip", "gear", "heart"]), ("49|off|" + bg, 49, "off", 1.6, bg, ["road"]),
                    ("43|blue|" + bg, 43, "blue", 2.2, bg, ["bt"]), ("43|gblue|" + bg, 43, "gblue", 2.2, bg, ["bt"]),
                    ("92|ok|" + bg, 92, "ok", 1.7, bg, ["chip"]), ("92|bad|" + bg, 92, "bad", 1.7, bg, ["chip"])]
    for ck in FGS: ICON_STRIPS.append(("123|%s|%s" % (ck, bg), 123, ck, 1.8, bg, ["heart"]))

# ---- mui ten re (toa do 100): o vuong DAC, nen #1c1f23 phu het o ----
ARR_FG = "#e6edf3"
def arrow_cells():
    return ["none", "dest", "uL", "uR", "tL", "tR"] + ["r%d" % d for d in range(-150, 151, 30)] + ["o%d" % d for d in range(0, 360, 30)]
def rot(p, deg, c):
    a = math.radians(deg); x = p[0] - c[0]; y = p[1] - c[1]
    return (c[0] + x * math.cos(a) - y * math.sin(a), c[1] + x * math.sin(a) + y * math.cos(a))
def fitp(s, cx, cy):
    return lambda p: (50 + s * (p[0] - cx), 50 + s * (p[1] - cy))
def draw_arrow(name, size, bg):
    cv = Cv(size, 100, ARR_FG, BG[bg]); w0 = 10
    if name == "none": cv.line([(30, 50), (70, 50)], w0)
    elif name == "dest":
        f = fitp(0.66, 50, 52); pts = bez((50, 88), (24, 58), (28, 16), (50, 16)) + bez((50, 16), (72, 16), (76, 58), (50, 88))
        cv.poly([f(p) for p in pts]); cv.disc(f((50, 44)), 9 * 0.66, cv.bg)
    elif name[0] == "o":
        f = fitp(0.6, 50, 50); ang = int(name[1:]); k = 0.6
        cv.ring(f((50, 64)), 21 * k, 8 * k, rgba("#555a60")); cv.line([f((50, 96)), f((50, 85))], w0 * k)
        for pl in ([(50, 44), (50, 12)], [(36, 26), (50, 10), (64, 26)]): cv.line([f(rot(p, ang, (50, 64))) for p in pl], w0 * k)
    elif name in ("uL", "uR"):
        f0 = fitp(0.6, 57, 54); k = 0.6
        pts = [(30, 90), (30, 44)] + qbez((30, 44), (30, 18), (50, 18)) + qbez((50, 18), (70, 18), (70, 44))[1:] + [(70, 64)]
        head = [(56, 52), (70, 68), (84, 52)]
        mir = (lambda p: (100 - p[0], p[1])) if name == "uR" else (lambda p: p)
        for pl in (pts, head): cv.line([f0(mir(p)) for p in pl], w0 * k)
    elif name in ("tL", "tR"):
        k = 0.66; left = name == "tL"; f = fitp(k, 43 if left else 57, 56)
        pts = [(34, 90), (34, 58)] + qbez((34, 58), (34, 38), (54, 38)) + [(76, 38)]
        head = [(62, 22), (80, 38), (62, 54)]
        mir = (lambda p: (100 - p[0], p[1])) if left else (lambda p: p)
        for pl in (pts, head): cv.line([f(mir(p)) for p in pl], w0 * k)
    else:
        r = int(name[1:]); f = fitp(0.7, 50, 55)
        for pl in ([(50, 88), (50, 22)], [(32, 40), (50, 22), (68, 40)]): cv.line([f(rot(p, r, (50, 55))) for p in pl], w0 * 0.7)
    return cv.out()
ARR_SIZES = (34, 56, 88)
ARR_BGS = {34: ("p", "f"), 56: ("c", "f"), 88: ("c", "f")}   # nen = nen that cua o chua (p hang chi tiet, f chon, c the)

# ---- o lan: tap mui ten lan duong chuan (than chung tu day, nhanh re ro rang), moi o 1 PNG dac ----
LANE_KEYS = ["00", "01", "02", "04", "08", "10", "20", "40", "80", "03", "05", "06", "07", "09", "11", "21", "22", "23"]
LW = 5.0
def _head(cv, tip, ang, hl=10.0, hw=7.5):
    """mui ten dac: tip, ang (do, 0=len, -90=trai, 90=phai); tra ve diem day mui ten"""
    a = math.radians(ang); dx, dy = math.sin(a), -math.cos(a); bx, by = tip[0] - dx * hl, tip[1] - dy * hl
    cv.poly([tip, (bx - dy * hw, by + dx * hw), (bx + dy * hw, by - dx * hw)]); return (bx + dx * 1.5, by + dy * 1.5)
def _lane_glyph(cv, mask):
    S, L, R = mask & 1, bool(mask & 2), bool(mask & 4)
    sl, sr, U, hl, hr = bool(mask & 8), bool(mask & 16), bool(mask & 32), bool(mask & 64), bool(mask & 128)
    left = L or sl or hl or U; right = R or sr or hr
    if not (S or L or R or sl or sr or hl or hr or U):   # none: than tron
        cv.line([(20, 34), (20, 12)], LW); return
    HK = U and (S or L)          # mu quay dau nho, nam o phan duoi than (kieu bien P.xxx)
    sx = 20.0
    if left and not right: sx = 27.0 if U else 25.0
    if right and not left: sx = 15.0
    if S and (sl or sr) and not (L or R): sx = 29.0 if (sl and not sr) else 11.0 if (sr and not sl) else 20.0
    jy = 30.0 if (S and (L or R)) else 27.0 if S else 24.0
    if HK: jy = 24.0 if not S else 17.0
    if (sl or sr) and S: jy = 35.0
    if (hl or hr) and not (L or R or sl or sr): jy = 14.0
    if U and not HK: jy = 30.0
    if S: b = _head(cv, (sx, 4.0), 0, 10.0, 6.5); cv.line([(sx, 38), (sx, b[1] + 2)], LW)
    else: cv.line([(sx, 38), (sx, jy - 2.0)], LW)
    def turn(side):
        s = -1 if side == "L" else 1
        if S: cv.line([(sx, jy), (sx + s * (9.0 if not HK else 12.0), jy)], LW); _head(cv, (sx + s * (18.0 if not HK else 23.0), jy), s * 90, 9.0, 6.5); return
        e = (sx + s * 7.0, jy - 7.0)
        cv.line([(sx, jy)] + qbez((sx, jy), (sx, jy - 7.0), e)[1:], LW); _head(cv, (e[0] + s * 9.0, e[1]), s * 90, 9.0, 6.5)
    def diag(ang, ln):
        a = math.radians(ang); dx, dy = math.sin(a), -math.cos(a); e = (sx + dx * ln, jy + dy * ln)
        cv.line([(sx, jy), e], LW); _head(cv, (e[0] + dx * 8.0, e[1] + dy * 8.0), ang, 9.0, 6.5)
    if L: turn("L")
    if R: turn("R")
    if sl: diag(-45, 12.0 if S else 8.0)
    if sr: diag(45, 12.0 if S else 8.0)
    if hl: diag(-135, 12.0)
    if hr: diag(135, 12.0)
    if HK:
        r = 5.5; cy = 31.5; cx = sx - r
        pts = [(cx + r * math.cos(math.radians(t)), cy - r * math.sin(math.radians(t))) for t in range(0, 181, 12)] + [(cx - r, cy + 2.0)]
        cv.line(pts, LW); _head(cv, (cx - r, 39.0), 180, 8.0, 6.0)
    elif U:
        r = 7.0; cx = sx - r; ty = jy - 8.0
        pts = [(sx, jy)] + [(cx + r * math.cos(math.radians(t)), ty - r * math.sin(math.radians(t))) for t in range(0, 181, 9)] + [(cx - r, ty + 3.0)]
        cv.line(pts, LW); _head(cv, (cx - r, ty + 14.0), 180, 9.0, 6.5)
def draw_lane(key, size, on):
    bg = "#2f5fa3" if on else "#1f2226"; col = "#ffffff" if on else "#8b9097"
    cv = Cv(size, 40, col, bg); _lane_glyph(cv, int(key, 16)); return cv.out()

# ---- bien toc do: nen phang ngay trong anh (bg c/f/p), khong vong trong suot ----
SIGN_SIZES = [56, 32]   # 56: the (nen c/f); 32: hang chi tiet (nen p thuong / f khi chon)
SIGN_BGS = {56: ("c", "f"), 32: ("p", "f")}
def draw_sign(kind, size, bg):
    cv = Cv(size, 100, "#000000", BG[bg])
    if kind == "r":
        cv.disc((50, 50), 49.5, rgba("#5a2326")); cv.disc((50, 50), 44.5, cv.bg)
        cv.disc((50, 50), 41.5, rgba("#c62828")); cv.disc((50, 50), 30.5, rgba("#f4f4f4"))
    else:
        r, w = 44.0, 6.0; n = int(round(2 * math.pi * r / 17.0)); step = 360.0 / n
        for i in range(n):
            cv.d.arc([(50 - r - w / 2) * cv.u, (50 - r - w / 2) * cv.u, (50 + r + w / 2) * cv.u, (50 + r + w / 2) * cv.u],
                     i * step - 90, i * step + step * 10.0 / 17.0 - 90, fill=rgba("#3a3e44"), width=int(round(w * cv.u)))
    return cv.out()

def write_set(items, prefix_dir):
    """items: [(filename, Image)] -> ghi tung PNG rieng (RGB dac)"""
    tot = 0
    for fn, im in items:
        assert im.mode == "RGB"; f = os.path.join(prefix_dir, fn); im.save(f, "PNG", optimize=True); tot += os.path.getsize(f)
    return tot

def b64(im):
    b = io.BytesIO(); im.save(b, "PNG", optimize=True); return base64.b64encode(b.getvalue()).decode()

# ---- icon cho installer_ui (luoi 64), nen bake san (RGB dac) ----
IU_BG = {"install": "#1c1e21", "uninstall": "#1c1e21", "logs": "#1c1e21", "warn": "#2e2719", "ok": "#132a1d", "err": "#301d1f"}
def iu_icon(kind, size):
    cv = Cv(size, 64, "#4cd27a", IU_BG[kind]); L = cv.line
    if kind == "install":
        c = rgba("#4cd27a"); L([(32, 8), (32, 36)], 5, c); L([(20, 26), (32, 38), (44, 26)], 5, c); L([(10, 40), (10, 54), (54, 54), (54, 40)], 5, c)
    elif kind == "uninstall":
        c = rgba("#ff8a8a"); L([(14, 18), (50, 18)], 5, c); L([(26, 18), (26, 12), (38, 12), (38, 18)], 5, c)
        L([(18, 18), (20, 52), (24, 56), (40, 56), (44, 52), (46, 18)], 5, c); L([(27, 28), (27, 46)], 4, c); L([(37, 28), (37, 46)], 4, c)
    elif kind == "logs":
        c = rgba("#7fb4ff"); L([(16, 8), (38, 8), (50, 20), (50, 56), (12, 56), (12, 8), (16, 8)], 5, c)
        L([(38, 8), (38, 22), (50, 22)], 4, c); L([(22, 32), (42, 32)], 4, c); L([(22, 41), (42, 41)], 4, c); L([(22, 50), (34, 50)], 4, c)
    elif kind == "warn":
        c = rgba("#f0b43c"); L([(32, 8), (4, 56), (60, 56), (32, 8)], 5, c); L([(32, 26), (32, 40)], 5, c); L([(32, 47), (32, 49)], 5, c)
    elif kind == "ok": L([(14, 34), (26, 46), (50, 18)], 6, rgba("#4cd27a"))
    elif kind == "err": L([(16, 16), (48, 48)], 6, rgba("#ff6b6b")); L([(48, 16), (16, 48)], 6, rgba("#ff6b6b"))
    return cv.out()
def spin(size, bg, filled):
    cv = Cv(size, 100, "#7fb4ff", bg); w = (3 if size <= 22 else 5) * 100.0 / size
    if filled: cv.disc((50, 50), 50)
    else: cv.ring((50, 50), 50 - w / 2.0, w)
    return cv.out()

def patch(path, begin, end, body):
    s = open(path, encoding="utf-8").read()
    pat = re.compile(re.escape(begin) + r".*?" + re.escape(end), re.S)
    if not pat.search(s): sys.exit("marker not found in " + path)
    open(path, "w", encoding="utf-8").write(pat.sub(lambda m: begin + "\n" + body + "\n" + end, s))

def main():
    os.makedirs(IMG, exist_ok=True)
    for f in os.listdir(IMG):
        if f.startswith("sign_") and f.endswith(".png"): os.remove(os.path.join(IMG, f))
    items = []; T = {"icons": {}, "arrows": {}, "lanes": {}, "signs": {}}
    for key, sz, fg, sw, bg, nm in ICON_STRIPS:
        T["icons"][key] = " ".join(nm)
        for n in nm: items.append(("sign_ic_%s_%d_%s_%s.png" % (n, sz, fg, bg), draw_icon(n, sz, COLORS[fg], sw, BG[bg])))
    for z in ARR_SIZES:
        an = ["none", "r0"] if z == 56 else arrow_cells()   # 56 chi dung cho mui ten thang/khong (the BLE)
        for bg in ARR_BGS[z]:
            T["arrows"]["%d|%s" % (z, bg)] = " ".join(an)
            for n in an: items.append(("sign_ar_%s_%d_%s.png" % (n, z, bg), draw_arrow(n, z, bg)))
    for z in (28, 24):
        for ck, on in (("on", True), ("off", False)):
            T["lanes"]["%d|%s" % (z, ck)] = " ".join(LANE_KEYS)
            for k in LANE_KEYS: items.append(("sign_ln_%d_%s_%s.png" % (z, ck, k), draw_lane(k, z, on)))
    for z in SIGN_SIZES:
        nms = ["%s_%s" % (k, b) for k in "rn" for b in SIGN_BGS[z]]
        T["signs"]["%d" % z] = " ".join(sorted(nms, key=lambda x: (x[0] != "r", x)))
        for n in nms: items.append(("sign_sg_%s_%d.png" % (n, z), draw_sign(n[0], z, n[2])))
    names = [i[0] for i in items]; assert len(names) == len(set(names))
    tot = write_set(items, IMG)
    def jt(d): return "{" + ",".join("'%s':'%s'" % (k, d[k]) for k in sorted(d)) + "}"
    js = "    var IMGS = {" + ",".join("%s:%s" % (k, jt(T[k])) for k in ("icons", "arrows", "lanes", "signs")) + "};"
    patch(os.path.join(ROOT, "src", "apps", "syshealth", "syshealth.js"), "/*SPR-BEGIN*/", "/*SPR-END*/", js)
    css = []
    for kind, sz in (("install", 64), ("uninstall", 64), ("logs", 64), ("warn", 56), ("ok", 60), ("err", 56)):
        css.append(".iu-g-%s{display:inline-block;width:%dpx;height:%dpx;vertical-align:middle;background:url(data:image/png;base64,%s) no-repeat 0 0}" % (kind, sz, sz, b64(iu_icon(kind, sz))))
    css.append(".iu-spin{background:url(data:image/png;base64,%s) no-repeat 0 0}" % b64(spin(22, "#181a1c", False)))
    css.append(".iu-spin.big{background:url(data:image/png;base64,%s) no-repeat 0 0}" % b64(spin(56, "#0e1013", False)))
    css.append(".iu-spin.big.alt{background:url(data:image/png;base64,%s) no-repeat 0 0}" % b64(spin(56, "#0e1013", True)))
    patch(os.path.join(ROOT, "src", "installer_ui", "www", "ui.css"), "/*ICONS-BEGIN*/", "/*ICONS-END*/", "\n".join(css))
    print("ok", len(items), "files", tot, "bytes")

main()
