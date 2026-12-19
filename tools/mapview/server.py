#!/usr/bin/env python3
"""Bản đồ debug cục bộ cho matcher tốc độ + làn (chỉ loopback, chỉ dùng khi dev).

Chạy từ gốc repo:  python3 -I tools/mapview/server.py
Mỗi nguồn (hkt/waze) = 1 tiến trình `splimd_host --query --stdin` chạy liên tục.
"""
import argparse
import json
import os
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse, parse_qs

HERE = os.path.dirname(os.path.abspath(__file__))


class Source:
    """Một tiến trình splimd_host + khoá riêng."""

    def __init__(self, name, host_bin, speed, lanes):
        self.name, self.host_bin, self.speed, self.lanes = name, host_bin, speed, lanes
        self.lock = threading.Lock()
        self.proc = None
        self._spawn()

    def _spawn(self):
        self.proc = subprocess.Popen(
            [self.host_bin, self.speed, "--lanes-track", self.lanes,
             "--query", "--src", self.name, "--stdin"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL, text=True, bufsize=1)

    def _ask_once(self, line):
        p = self.proc
        if p is None or p.poll() is not None:
            raise RuntimeError("tiến trình đã chết")
        p.stdin.write(line)
        p.stdin.flush()
        for _ in range(12):  # bỏ qua dòng banner không phải JSON
            out = p.stdout.readline()
            if out == "":
                raise RuntimeError("EOF từ splimd_host")
            if out.lstrip().startswith("{"):
                return out.strip()
        raise RuntimeError("không nhận được JSON")

    def query(self, line):
        with self.lock:
            try:
                return self._ask_once(line)
            except Exception:
                try:
                    if self.proc:
                        self.proc.kill()
                except Exception:
                    pass
                self._spawn()  # respawn 1 lần rồi thử lại
                return self._ask_once(line)


SOURCES = {}


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def _send(self, code, body, ctype="application/json; charset=utf-8"):
        data = body.encode("utf-8") if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(data)

    def _err(self, code, msg):
        self._send(code, json.dumps({"error": msg}, ensure_ascii=False))

    def do_GET(self):
        try:
            u = urlparse(self.path)
            if u.path in ("/", "/index.html"):
                with open(os.path.join(HERE, "index.html"), "r", encoding="utf-8") as f:
                    return self._send(200, f.read(), "text/html; charset=utf-8")
            if u.path == "/sources":
                return self._send(200, json.dumps(list(SOURCES.keys())))
            if u.path == "/segments":
                return self._segments(parse_qs(u.query))
            if u.path == "/match":
                return self._match(parse_qs(u.query))
            self._err(404, "không tìm thấy")
        except Exception as e:
            try:
                self._err(500, "lỗi server: %s" % e)
            except Exception:
                pass

    def _match(self, qs):
        def g(k):
            v = qs.get(k, [""])[0].strip()
            return v
        try:
            lat, lon = float(g("lat")), float(g("lon"))
        except ValueError:
            return self._err(400, "lat/lon không hợp lệ")
        if not (-90 <= lat <= 90 and -180 <= lon <= 180):
            return self._err(400, "lat/lon ngoài phạm vi")
        hdg = g("hdg")
        if hdg:
            try:
                hdg = str(float(hdg))
            except ValueError:
                return self._err(400, "hdg không hợp lệ")
        spd = g("spd")
        if spd:
            try:
                spd = str(float(spd))
            except ValueError:
                return self._err(400, "spd không hợp lệ")
        name = g("source")
        if not name:
            name = "hkt" if "hkt" in SOURCES else next(iter(SOURCES), "")
        src = SOURCES.get(name)
        if src is None:
            return self._err(400, "nguồn không có: %r" % name)
        tail = ""
        if hdg or spd:
            tail = " " + (hdg if hdg else "nan")
            if spd:
                tail += " " + spd
        line = "%r %r%s\n" % (lat, lon, tail)
        try:
            out = src.query(line)
            json.loads(out)
        except Exception as e:
            return self._err(500, "matcher lỗi: %s" % e)
        self._send(200, out)


def _segments(self, qs):
    try:
        mnla, mnlo, mxla, mxlo = [float(x) for x in qs.get("bbox", [""])[0].split(",")]
    except ValueError:
        return self._err(400, "bbox phải là minlat,minlon,maxlat,maxlon")
    if not (-90 <= mnla <= mxla <= 90 and -180 <= mnlo <= mxlo <= 180):
        return self._err(400, "bbox ngoài phạm vi")
    name = qs.get("source", [""])[0].strip()
    if not name:
        name = "hkt" if "hkt" in SOURCES else next(iter(SOURCES), "")
    src = SOURCES.get(name)
    if src is None:
        return self._err(400, "nguồn không có: %r" % name)
    try:
        out = src.query("bbox %r %r %r %r\n" % (mnla, mnlo, mxla, mxlo))
        json.loads(out)
    except Exception as e:
        return self._err(500, "matcher lỗi: %s" % e)
    self._send(200, out)


Handler._segments = _segments


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8787)
    ap.add_argument("--host-bin", default="build/splimd_host")
    ap.add_argument("--hkt-speed", default="installer/packages/nav/app/data/vn_speed_hkt.idx")
    ap.add_argument("--hkt-lanes", default="installer/packages/nav/app/data/vn_lanes_hkt.idx")
    ap.add_argument("--waze-speed", default="installer/packages/nav/app/data/vn_speed_waze.idx")
    ap.add_argument("--waze-lanes", default="installer/packages/nav/app/data/vn_lanes_waze.idx")
    a = ap.parse_args()

    if not os.path.exists(a.host_bin):
        raise SystemExit("Thiếu %s — chạy `make host` trước." % a.host_bin)
    for name, sp, ln in (("hkt", a.hkt_speed, a.hkt_lanes),
                         ("waze", a.waze_speed, a.waze_lanes)):
        if os.path.exists(sp) and os.path.exists(ln):
            SOURCES[name] = Source(name, a.host_bin, sp, ln)
    if not SOURCES:
        raise SystemExit("Không có nguồn nào đủ cả 2 file idx.")

    srv = ThreadingHTTPServer(("127.0.0.1", a.port), Handler)  # chỉ loopback
    print("Nguồn đang chạy: %s" % ", ".join(SOURCES))
    print("Mở: http://127.0.0.1:%d" % a.port)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        for s in SOURCES.values():
            try:
                s.proc.kill()
            except Exception:
                pass


if __name__ == "__main__":
    main()
