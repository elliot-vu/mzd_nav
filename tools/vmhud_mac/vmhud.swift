// vmhud.swift - macOS BLE peripheral gia lap "VIETMAP HUD" de nghien cuu giao thuc
// (thiet bi cua chinh nguoi dung). Chay: swift vmhud.swift [--name N] [--selftest] ...
// Chi dung Foundation + CoreBluetooth, khong thu vien ngoai.
//
// Khung (theo RE vietmap_hud_sdk, xem NOTES.md):
//  C5 (TX app, CRC16/MODBUS): A5 5A 37 C5 | len32 BE (=n+5) | CMD | payload n | CRC hi lo
//       CRC phu: len32+CMD+payload (khong gom header); tong = len+6.
//  C3 (app gui khi da co hudInfo + app NHAN tu HUD): A5 5A 37 C3 | len32 BE (=n+13) |
//       time32 BE | CMD/type | payload n | tail 8B (2 x 32-bit tu MD5+khoa) ; tong = len+8.
import Foundation
import CoreBluetooth

// MARK: - Cau hinh

struct Config {
    var name = "VIETMAP HUD"
    var model = "HUD_V3"
    var hw = "1.0"
    var fw = "1.0.0"
    var proto = "1.6"
    var obdv = "OBD_1.0"
    var sid = "0001"
    var replyType: UInt8 = 0x0E
    var replyHdr: UInt8 = 0xC3
    var tail: [UInt8] = [UInt8](repeating: 0, count: 8)
    var ackHeartbeat = false
    var selftest = false
    var quiet = false
    var logPath: String? = nil
    var services: [String] = ["ffe0", "fff0"]
    var with1804 = false
    var cycle = false
    var cycleSecs = 20.0
    var cycleStart = 1
    var bridgePort: UInt16? = nil
    var h50 = false
    /// Danh sach service quang ba; FFE0 dung dau.
    var advServices: [String] {
        if cycle { return ["ffe0", "fff0"] }
        let l = services.map { $0.lowercased() }
        return l.filter { $0 == "ffe0" } + l.filter { $0 != "ffe0" }
    }
}

func parseByte(_ s: String) -> UInt8? {
    let t = s.lowercased()
    if t.hasPrefix("0x") { return UInt8(t.dropFirst(2), radix: 16) }
    return UInt8(t)
}

func parseHex(_ s: String) -> [UInt8]? {
    let c = Array(s.filter { !" :,".contains($0) })
    if c.count % 2 != 0 { return nil }
    var out: [UInt8] = []
    var i = 0
    while i < c.count {
        guard let b = UInt8(String(c[i...i + 1]), radix: 16) else { return nil }
        out.append(b)
        i += 2
    }
    return out
}

func parseServices(_ s: String) -> [String]? {
    let l = s.split(separator: ",").map { $0.trimmingCharacters(in: .whitespaces).lowercased() }.filter { !$0.isEmpty }
    guard !l.isEmpty, l.allSatisfy({ $0.count == 4 && UInt16($0, radix: 16) != nil }) else { return nil }
    return l
}

func usage() {
    print("""
    vmhud.swift - gia lap "VIETMAP HUD" (BLE peripheral)
      --name N          ten quang ba (mac dinh "VIETMAP HUD"; app can ten chua "HUD")
      --model M --hw H --fw F --proto P --obdv O --sid S   truong tra loi HUDInfo
      --reply-type B    byte type cua khung tra loi (mac dinh 0x0E)
      --reply-hdr c3|c5 header khung tra loi (mac dinh c3, RE: app chi nhan C3)
      --tail HEX16      8 byte cuoi khung C3 (mac dinh 0)
      --ack-hb          tra loi heartbeat (CMD 2) bang khung echo (mac dinh tat)
      --services LIST   service quang ba, cach nhau dau phay (mac dinh "ffe0,fff0"; XXX0 -> char XXX1,XXX2)
      --with-1804       them service 1804 TX Power (char 2A07 doc duoc = 0)
      --cycle [SEC]     xoay vong profile quang ba (ten x service) moi SEC giay (mac dinh 20), dung khi co central ket noi
      --start N         bat dau xoay vong tu profile N
      --log FILE        file log (mac dinh vmhud_log.txt canh script)
      --quiet           chi log dong da giai ma + LIMIT CHANGED (bo hex dump / RAW)
      --bridge [PORT]   bat TCP loopback bridge tren 127.0.0.1:PORT (mac dinh 47655)
      --h50             bat che do H50 (AES-128-CBC handshake + ma hoa); tu dong bat khi ten chua "H50"
      --selftest        chay tu kiem tra, khong can Bluetooth
    """)
}

func parseArgs() -> Config {
    var c = Config()
    var a = Array(CommandLine.arguments.dropFirst())
    func next(_ flag: String) -> String {
        guard !a.isEmpty else { print("thieu gia tri cho \(flag)"); exit(2) }
        return a.removeFirst()
    }
    while !a.isEmpty {
        let f = a.removeFirst()
        switch f {
        case "--name": c.name = next(f)
        case "--model": c.model = next(f)
        case "--hw": c.hw = next(f)
        case "--fw": c.fw = next(f)
        case "--proto": c.proto = next(f)
        case "--obdv": c.obdv = next(f)
        case "--sid": c.sid = next(f)
        case "--reply-type":
            let v = next(f)
            guard let b = parseByte(v) else { print("reply-type khong hop le: \(v)"); exit(2) }
            c.replyType = b
        case "--reply-hdr":
            let v = next(f).lowercased()
            c.replyHdr = (v == "c5") ? 0xC5 : 0xC3
        case "--tail":
            let v = next(f)
            guard let b = parseHex(v), b.count == 8 else { print("tail can 16 ky tu hex"); exit(2) }
            c.tail = b
        case "--ack-hb": c.ackHeartbeat = true
        case "--services":
            let raw = next(f)
            guard let l = parseServices(raw) else {
                print("services can danh sach UUID 16-bit (4 hex), vd ffe0,fff0"); exit(2)
            }
            c.services = l
        case "--with-1804": c.with1804 = true
        case "--cycle":
            c.cycle = true
            if let n = a.first, let v = Double(n), v > 0 { c.cycleSecs = v; a.removeFirst() }
        case "--start":
            let v = next(f)
            guard let n = Int(v), n >= 1 else { print("start can so >= 1"); exit(2) }
            c.cycleStart = n
        case "--log": c.logPath = next(f)
        case "--bridge":
            if let n = a.first, !n.hasPrefix("-") {
                guard let p = UInt16(n), p > 0 else { print("bridge port khong hop le: \(n)"); exit(2) }
                c.bridgePort = p
                a.removeFirst()
            } else {
                c.bridgePort = 47655
            }
        case "--h50": c.h50 = true
        case "--selftest": c.selftest = true
        case "--quiet": c.quiet = true
        case "-h", "--help": usage(); exit(0)
        default: print("co khong biet: \(f)"); usage(); exit(2)
        }
    }
    if !c.h50 && c.name.uppercased().contains("H50") { c.h50 = true }
    if c.h50 && c.services == ["ffe0", "fff0"] { c.services = ["ffff"] }
    return c
}

// MARK: - AES-128-CBC (CommonCrypto via dlopen)

private let kCCSuccess: Int32 = 0
private let kCCEncrypt: Int32 = 0
private let kCCDecrypt: Int32 = 1
private let kCCAlgorithmAES: Int32 = 0
private let kCCOptionPKCS7Padding: Int32 = 1
private let kCCBlockSizeAES128 = 16
private let kCCKeySizeAES128 = 16

private typealias CCCryptFunc = @convention(c) (
    Int32, Int32, Int32,
    UnsafeRawPointer, Int,
    UnsafeRawPointer?,
    UnsafeRawPointer, Int,
    UnsafeMutableRawPointer, Int,
    UnsafeMutablePointer<Int>
) -> Int32

private let ccCryptFn: CCCryptFunc? = {
    for path in ["/usr/lib/system/libcommonCrypto.dylib", "/usr/lib/libcommonCrypto.dylib"] {
        guard let handle = dlopen(path, RTLD_NOW) else { continue }
        guard let sym = dlsym(handle, "CCCrypt") else { continue }
        return unsafeBitCast(sym, to: CCCryptFunc.self)
    }
    return nil
}()

private let h50Key: [UInt8] = Array("Walkiz52832iLock".utf8)
private let h50Iv:  [UInt8] = Array("1234567890ABCDEF".utf8)

func aes128Cbc(_ op: Int32, _ data: [UInt8], key: [UInt8], iv: [UInt8], pkcs7: Bool = true) -> [UInt8]? {
    guard let fn = ccCryptFn, !data.isEmpty else { return nil }
    let opts: Int32 = pkcs7 ? kCCOptionPKCS7Padding : 0
    var outLen = 0
    var out = [UInt8](repeating: 0, count: data.count + kCCBlockSizeAES128)
    let r = fn(op, kCCAlgorithmAES, opts,
               key, kCCKeySizeAES128, iv,
               data, data.count, &out, out.count, &outLen)
    return r == kCCSuccess ? Array(out[..<outLen]) : nil
}

// MARK: - CRC / khung

func crc16modbus(_ d: [UInt8]) -> UInt16 {
    var crc: UInt16 = 0xFFFF
    for b in d {
        crc ^= UInt16(b)
        for _ in 0..<8 {
            crc = (crc & 1) != 0 ? (crc >> 1) ^ 0xA001 : crc >> 1
        }
    }
    return crc
}

func be32(_ v: UInt32) -> [UInt8] {
    [UInt8(v >> 24 & 0xFF), UInt8(v >> 16 & 0xFF), UInt8(v >> 8 & 0xFF), UInt8(v & 0xFF)]
}

func rdBE32(_ d: [UInt8], _ o: Int) -> UInt32 {
    UInt32(d[o]) << 24 | UInt32(d[o + 1]) << 16 | UInt32(d[o + 2]) << 8 | UInt32(d[o + 3])
}

func hex(_ d: [UInt8]) -> String { d.map { String(format: "%02X", $0) }.joined(separator: " ") }

func buildC5(cmd: UInt8, payload: [UInt8]) -> [UInt8] {
    let body = be32(UInt32(payload.count + 5)) + [cmd] + payload
    let crc = crc16modbus(body)
    return [0xA5, 0x5A, 0x37, 0xC5] + body + [UInt8(crc >> 8), UInt8(crc & 0xFF)]
}

func buildC3(type: UInt8, payload: [UInt8], time: UInt32, tail: [UInt8]) -> [UInt8] {
    return [0xA5, 0x5A, 0x37, 0xC3] + be32(UInt32(payload.count + 13)) + be32(time) + [type] + payload + tail
}

struct Frame {
    var variant: UInt8
    var cmd: UInt8
    var payload: [UInt8]
    var time: UInt32?
    var tail: [UInt8]
    var raw: [UInt8]
    var crcStored: UInt16?
    var crcBE: UInt16?  // CRC tinh, ghi hi,lo
    var crcLE: UInt16?  // CRC tinh, ghi lo,hi (= crcBE hoan doi byte)
    var crcVerdict: String
}

enum ParseEvent {
    case frame(Frame)
    case garbage([UInt8])
}

final class Reassembler {
    var buf: [UInt8] = []
    var pending: Int { buf.count }

    func feed(_ data: [UInt8]) -> [ParseEvent] {
        buf += data
        var out: [ParseEvent] = []
        while true {
            // tim header A5 5A 37 (C3|C5)
            var idx = -1
            if buf.count >= 4 {
                for i in 0...(buf.count - 4) where buf[i] == 0xA5 && buf[i + 1] == 0x5A && buf[i + 2] == 0x37
                    && (buf[i + 3] == 0xC3 || buf[i + 3] == 0xC5) {
                    idx = i
                    break
                }
            }
            if idx < 0 {
                // giu toi da 3 byte cuoi (co the la dau header bi cat)
                if buf.count > 3 {
                    let drop = buf.count - 3
                    out.append(.garbage(Array(buf[0..<drop])))
                    buf.removeFirst(drop)
                }
                break
            }
            if idx > 0 {
                out.append(.garbage(Array(buf[0..<idx])))
                buf.removeFirst(idx)
            }
            if buf.count < 8 { break }
            let variant = buf[3]
            let len = Int(rdBE32(buf, 4))
            let total = variant == 0xC5 ? len + 6 : len + 8
            let minLen = variant == 0xC5 ? 5 : 13
            if len < minLen || len > 4096 {
                out.append(.garbage([buf[0]]))
                buf.removeFirst(1)
                continue
            }
            if buf.count < total { break }  // doi them manh
            let raw = Array(buf[0..<total])
            buf.removeFirst(total)
            out.append(.frame(Reassembler.decode(raw, variant: variant, len: len)))
        }
        return out
    }

    static func decode(_ raw: [UInt8], variant: UInt8, len: Int) -> Frame {
        if variant == 0xC5 {
            let body = Array(raw[4..<(4 + len)])
            let crc = crc16modbus(body)
            let swapped = (crc >> 8) | (crc << 8)
            let stored = UInt16(raw[raw.count - 2]) << 8 | UInt16(raw[raw.count - 1])
            let verdict = stored == crc ? "OK" : (stored == swapped ? "OK(byte-swapped)" : "BAD")
            return Frame(variant: variant, cmd: raw[8], payload: Array(raw[9..<(raw.count - 2)]), time: nil, tail: [],
                         raw: raw, crcStored: stored, crcBE: crc, crcLE: swapped, crcVerdict: verdict)
        }
        // C3: khong kiem duoc tail (MD5 + khoa trong app)
        return Frame(variant: variant, cmd: raw[12], payload: Array(raw[13..<(raw.count - 8)]), time: rdBE32(raw, 8),
                     tail: Array(raw[(raw.count - 8)...]), raw: raw, crcStored: nil, crcBE: nil, crcLE: nil,
                     crcVerdict: "n/a (C3: MD5 tail, khong kiem duoc)")
    }
}

// MARK: - Giai ma

func printable(_ d: [UInt8]) -> String {
    String(d.map { ($0 >= 0x20 && $0 < 0x7F) ? Character(UnicodeScalar($0)) : "." })
}

/// CMD 0x01: dist24 BE | f3..f5 | v6 | LIMIT (8 byte). Ngan hon -> raw.
func decodeCamera(_ p: [UInt8]) -> (text: String, limit: Int?) {
    guard p.count >= 8 else { return ("CAMERA (payload ngan \(p.count)B) raw=[\(hex(p))]", nil) }
    let dist = Int(p[0]) << 16 | Int(p[1]) << 8 | Int(p[2])
    let limit = Int(p[7])
    let d = dist == 100000 ? "100000(none)" : "\(dist)"
    var t = "CAMERA dist=\(d) f3..f5=[\(hex(Array(p[3...5])))] v6=\(p[6]) LIMIT=\(limit) km/h raw=[\(hex(p))]"
    if p.count > 8 { t += " extra=[\(hex(Array(p[8...])))]" }
    return (t, limit)
}

/// CMD 0x00: icon | dist u32 BE | l1 u8 | turn UTF-8 | l2 u8 | street UTF-8 | [eta(4) rem(4) spd(2)]
func decodeNav(_ p: [UInt8]) -> String {
    guard p.count >= 6 else { return "NAV (payload ngan \(p.count)B) raw=[\(hex(p))]" }
    let icon = p[0]
    let dist = rdBE32(p, 1)
    let l1 = Int(p[5])
    let d = dist == 0xFFFFFFFF ? "none" : "\(dist)"
    guard 6 + l1 <= p.count else {
        let turn = String(decoding: p[6..<p.count], as: UTF8.self)
        return "NAV icon=\(String(format: "%02X", icon)) dist=\(d) turn=\"\(turn)\" (l1 \(l1) vuot payload)"
    }
    let turn = String(decoding: p[6..<(6 + l1)], as: UTF8.self)
    var t = "NAV icon=\(String(format: "%02X", icon)) dist=\(d) turn=\"\(turn)\""
    var off = 6 + l1
    if off < p.count {
        let l2 = Int(p[off])
        off += 1
        guard off + l2 <= p.count else {
            let street = String(decoding: p[off..<p.count], as: UTF8.self)
            return t + " street=\"\(street)\" (l2 \(l2) vuot payload)"
        }
        let street = String(decoding: p[off..<(off + l2)], as: UTF8.self)
        t += " street=\"\(street)\""
        off += l2
        if off + 10 <= p.count {
            let eta = String(format: "%02u:%02u:%02u", UInt32(p[off + 1]), UInt32(p[off + 2]), UInt32(p[off + 3]))
            let rem = rdBE32(p, off + 4)
            let spd = Int(p[off + 8]) << 8 | Int(p[off + 9])
            t += " eta=\(eta) rem=\(rem) spd=\(spd)"
            off += 10
        }
        if off < p.count {
            t += " extra=[\(hex(Array(p[off...])))]"
        }
    }
    return t
}

var lastLimit: Int? = nil

func describe(_ f: Frame) -> (text: String, flagged: Bool) {
    var flagged = false
    var s: String
    switch f.cmd {
    case 0x01:
        s = decodeCamera(f.payload).text
    case 0x02:
        if f.payload.count >= 2 {
            let sp = Int(f.payload[0]) << 8 | Int(f.payload[1])
            s = "HEARTBEAT speed=" + (sp == 0xFFFF ? "none(FFFF)" : "\(sp)") + " payload=[\(hex(f.payload))]"
        } else {
            s = "HEARTBEAT payload=[\(hex(f.payload))]"
        }
    case 0x00:
        s = decodeNav(f.payload)
    case 0x0E:
        s = "GET_HUD_INFO payload=[\(hex(f.payload))]"
    default:
        s = "CMD 0x\(String(format: "%02X", f.cmd)) payload(\(f.payload.count)B)=[\(hex(f.payload))] ascii=\"\(printable(f.payload))\""
        // danh dau byte co the la gioi han toc do (boi so 5, 10..130)
        let cands = f.payload.enumerated().filter { $0.element >= 10 && $0.element <= 130 && $0.element % 5 == 0 }
        if !cands.isEmpty && f.cmd != 0x0E {
            s += "  ? possible-limit bytes: " + cands.map { "[\($0.offset)]=\($0.element)" }.joined(separator: " ")
            flagged = true
        }
    }
    return (s, flagged)
}

func hexdump(_ d: [UInt8]) -> String {
    var lines: [String] = []
    var i = 0
    while i < d.count {
        let chunk = Array(d[i..<min(i + 16, d.count)])
        let h = chunk.map { String(format: "%02X", $0) }.joined(separator: " ")
        lines.append(String(format: "    %04X  ", i) + h.padding(toLength: 47, withPad: " ", startingAt: 0) + "  |" + printable(chunk) + "|")
        i += 16
    }
    return lines.joined(separator: "\n")
}

// MARK: - H50 frame parse / response

func parseH50Frame(_ data: [UInt8]) -> (cmd: UInt8, payload: [UInt8])? {
    guard data.count >= 16, data.count % 16 == 0, data[0] == 0xA6, data[1] == 0x6A,
          (Int(data[6]) << 8 | Int(data[7])) == data.count else { return nil }
    var end = data.count
    while end > 9 && data[end - 1] == 0 { end -= 1 }
    guard end >= 11, data[end - 2] == 0x0D, data[end - 1] == 0x0A else { return nil }
    return (data[8], Array(data[9..<(end - 2)]))
}

func buildH50Response(request: [UInt8], cmd: UInt8, str: String) -> [UInt8]? {
    let sb = Array(str.utf8)
    let content = 9 + sb.count + 2
    let padded = (content + 15) & ~15
    var f = [UInt8](repeating: 0, count: padded)
    for i in 0..<min(6, request.count) { f[i] = request[i] }
    f[7] = UInt8(truncatingIfNeeded: sb.count + 9)
    f[8] = cmd
    for i in 0..<sb.count { f[9 + i] = sb[i] }
    f[9 + sb.count] = 0x0D
    f[9 + sb.count + 1] = 0x0A
    return aes128Cbc(kCCEncrypt, f, key: h50Key, iv: h50Iv, pkcs7: false)
}

// MARK: - Tra loi HUDInfo

func hudInfoString(_ c: Config) -> String {
    if c.h50 { return "0.0.0;0.0.0;H50;H50Protocol;" }
    return "MODEL:\(c.model),HW:\(c.hw),FW:\(c.fw),PROTOCOL:\(c.proto),OBDV:\(c.obdv),SID:\(c.sid)"
}

func buildReply(_ c: Config, type: UInt8, payload: [UInt8]) -> [UInt8] {
    if c.replyHdr == 0xC5 { return buildC5(cmd: type, payload: payload) }
    return buildC3(type: type, payload: payload, time: UInt32(truncatingIfNeeded: Int(Date().timeIntervalSince1970)), tail: c.tail)
}

// MARK: - Log

final class Logger {
    let fh: FileHandle?
    let df: DateFormatter
    init(path: String) {
        FileManager.default.createFile(atPath: path, contents: nil)
        fh = FileHandle(forWritingAtPath: path)
        fh?.seekToEndOfFile()
        df = DateFormatter()
        df.dateFormat = "yyyy-MM-dd HH:mm:ss.SSS"
    }
    func log(_ s: String) {
        let line = "[\(df.string(from: Date()))] \(s)"
        print(line)
        fflush(stdout)
        if let d = (line + "\n").data(using: .utf8) { fh?.write(d) }
    }
}

func defaultLogPath() -> String {
    let arg0 = CommandLine.arguments.first ?? "vmhud.swift"
    var dir = URL(fileURLWithPath: arg0).deletingLastPathComponent().path
    if !FileManager.default.fileExists(atPath: arg0) { dir = FileManager.default.currentDirectoryPath }
    if !FileManager.default.isWritableFile(atPath: dir) { dir = FileManager.default.currentDirectoryPath }
    return dir + "/vmhud_log.txt"
}

// MARK: - Selftest

func selftest() -> Bool {
    var fails = 0
    func check(_ name: String, _ ok: Bool, _ extra: String = "") {
        print((ok ? "PASS " : "FAIL ") + name + (extra.isEmpty ? "" : "  " + extra))
        if !ok { fails += 1 }
    }
    let v = crc16modbus(Array("123456789".utf8))
    check("CRC16/MODBUS(\"123456789\") == 0x4B37", v == 0x4B37, String(format: "got 0x%04X", v))

    // C5 camera: [type=2, dist=0x0150, limit=60]
    let sample: [UInt8] = [0xA5,0x5A,0x37,0xC3,0,0,0,0x15,0x6B,0x1D,0x53,0x67,0x01,0x01,0x86,0xA0,0,0,0,0x64,0x32,0xEA,0x1B,0x72,0x79,0xE0,0x5F,0x4E,0xFE]
    let sev = Reassembler().feed(sample)
    if case .frame(let sf)? = sev.first {
        let cd = decodeCamera(sf.payload)
        check("CMD01 sample -> LIMIT=50", sf.cmd == 1 && cd.limit == 50 && cd.text.contains("dist=100000(none) f3..f5=[00 00 00] v6=100 LIMIT=50"), cd.text)
    } else { check("CMD01 sample parse", false) }
    let turnBytes = Array("Rẽ trái".utf8)
    let streetBytes = Array("Đường không tên".utf8)
    let nv = decodeNav([0x05,0,0,0,100,UInt8(turnBytes.count)] + turnBytes + [UInt8(streetBytes.count)] + streetBytes + [0,1,23,45,0,0,0x04,0xD2,0,50])
    check("CMD00 decode", nv == "NAV icon=05 dist=100 turn=\"Rẽ trái\" street=\"Đường không tên\" eta=01:23:45 rem=1234 spd=50", nv)
    let nvFree = decodeNav([0xFE,0xFF,0xFF,0xFF,0xFF,0,UInt8(streetBytes.count)] + streetBytes)
    check("CMD00 free-drive", nvFree == "NAV icon=FE dist=none turn=\"\" street=\"Đường không tên\"", nvFree)
    let cam = buildC5(cmd: 1, payload: [0x01, 0x86, 0xA0, 0, 0, 0, 0x64, 60])
    check("C5 camera length == 19", cam.count == 19, "len=\(cam.count)")
    let r = Reassembler()
    var ev = r.feed(cam)
    if case .frame(let f)? = ev.first {
        check("C5 parse cmd/payload", f.cmd == 1 && f.payload == [1, 0x86, 0xA0, 0, 0, 0, 0x64, 60])
        check("C5 crc verdict OK", f.crcVerdict == "OK", f.crcVerdict)
        check("C5 describe", describe(f).text.contains("LIMIT=60"))
    } else { check("C5 parse", false) }

    // sua 1 byte -> BAD
    var bad = cam
    bad[bad.count - 3] ^= 0x01
    ev = Reassembler().feed(bad)
    if case .frame(let f)? = ev.first { check("C5 bad crc detected", f.crcVerdict == "BAD", f.crcVerdict) } else { check("C5 bad parse", false) }

    // phan manh 1 byte mot + rac phia truoc + 2 khung lien tiep
    let r2 = Reassembler()
    var got: [Frame] = []
    var garbage = 0
    for b in [0x00, 0x11] + cam + buildC5(cmd: 2, payload: [0xFF, 0xFF]) {
        for e in r2.feed([UInt8(b)]) {
            switch e {
            case .frame(let f): got.append(f)
            case .garbage(let g): garbage += g.count
            }
        }
    }
    check("fragment reassembly (1 byte/lan, 2 khung)", got.count == 2 && got[0].cmd == 1 && got[1].cmd == 2 && got.allSatisfy { $0.crcVerdict == "OK" }, "frames=\(got.count) garbage=\(garbage)")

    // C3 reply
    var cfg = Config()
    cfg.tail = [1, 2, 3, 4, 5, 6, 7, 8]
    let info = Array(hudInfoString(cfg).utf8)
    let rep = buildC3(type: 0x0E, payload: info, time: 0x01020304, tail: cfg.tail)
    check("C3 total == len+8 (app: total=len+8, payload=total-21)", Int(rdBE32(rep, 4)) + 8 == rep.count && info.count == rep.count - 21)
    ev = Reassembler().feed(rep)
    if case .frame(let f)? = ev.first {
        check("C3 parse", f.variant == 0xC3 && f.cmd == 0x0E && f.payload == info && f.time == 0x01020304 && f.tail == cfg.tail)
        check("C3 payload string", String(decoding: f.payload, as: UTF8.self) == "MODEL:HUD_V3,HW:1.0,FW:1.0.0,PROTOCOL:1.6,OBDV:OBD_1.0,SID:0001")
    } else { check("C3 parse", false) }

    // vector C5 tinh tay: cmd 0x0E payload [00]: body = 00 00 00 06 0E 00
    let gh = buildC5(cmd: 0x0E, payload: [0])
    check("C5 getHUDInfo frame", Array(gh[0..<10]) == [0xA5, 0x5A, 0x37, 0xC5, 0, 0, 0, 6, 0x0E, 0] && gh.count == 12, hex(gh))
    let (n1, w1) = charUUIDs(forService: "ffe0")
    let (n2, w2) = charUUIDs(forService: "fff0")
    let (n3, w3) = charUUIDs(forService: "ffff")
    check("char UUID theo service", n1.uuidString == "FFE1" && w1.uuidString == "FFE2" && n2.uuidString == "FFF1" && w2.uuidString == "FFF2")
    check("char UUID FFFF -> (1234, 9ABC)", n3.uuidString == "1234" && w3.uuidString == "9ABC")
    var sc = Config()
    check("advServices mac dinh FFE0 truoc", sc.advServices == ["ffe0", "fff0"])
    sc.services = ["fff0", "ffe0"]
    check("advServices dua FFE0 len dau", sc.advServices == ["ffe0", "fff0"])
    if let svcs = parseServices("ffe0,fff0,ffff") {
        sc.services = svcs
        check("parseServices ffe0,fff0,ffff", sc.advServices == ["ffe0", "fff0", "ffff"])
    } else {
        check("parseServices ffe0,fff0,ffff", false)
    }
    if let pkt = encodeBridgePacket(uuid: 0xFFF2, payload: [0xA5, 0x5A, 0x37]) {
        check("bridge packet framing", pkt == [0x00, 0x05, 0xFF, 0xF2, 0xA5, 0x5A, 0x37])
    } else {
        check("bridge packet framing", false)
    }
    check("bridge packet max len guard", encodeBridgePacket(uuid: 0xFFF1, payload: [UInt8](repeating: 0, count: 4095)) == nil)
    // H50 AES-128-CBC
    let h50ct: [UInt8] = [0x8D,0x96,0xE0,0x1C,0xCE,0x93,0xDF,0x8D,0x96,0x54,0x05,0xFA,0xE4,0xF6,0x4E,0x16]
    let h50pt: [UInt8] = [0xa6,0x6a,0x6b,0x1e,0x15,0xaf,0x00,0x10,0xfb,0x0d,0x0a,0x00,0x00,0x00,0x00,0x00]
    if let dec = aes128Cbc(kCCDecrypt, h50ct, key: h50Key, iv: h50Iv, pkcs7: false) {
        check("H50 AES decrypt handshake", dec == h50pt, "got \(hex(dec))")
    } else { check("H50 AES decrypt handshake", false, "decrypt returned nil") }
    if let enc = aes128Cbc(kCCEncrypt, [0x41,0x42,0x43], key: h50Key, iv: h50Iv) {
        if let dec2 = aes128Cbc(kCCDecrypt, enc, key: h50Key, iv: h50Iv) {
            check("H50 AES roundtrip PKCS7", dec2 == [0x41,0x42,0x43], "got \(hex(dec2))")
        } else { check("H50 AES roundtrip PKCS7", false, "decrypt failed") }
    } else { check("H50 AES roundtrip PKCS7", false, "encrypt failed") }
    // H50 frame parse
    let h50Frame: [UInt8] = [0xA6, 0x6A, 0, 0, 0, 0, 0, 0x10, 0xFB, 0x0D, 0x0A, 0, 0, 0, 0, 0]
    if let (fc, fp) = parseH50Frame(h50Frame) {
        check("H50 frame parse CMD", fc == 0xFB && fp.isEmpty)
    } else { check("H50 frame parse CMD", false) }
    // H50 response build
    let h50Req: [UInt8] = [0xA6, 0x6A, 0x11, 0x22, 0x33, 0x44, 0, 0x10, 0xFC, 0x0D, 0x0A, 0, 0, 0, 0, 0]
    if let h50Enc = buildH50Response(request: h50Req, cmd: 0xFC, str: "0.0.0;0.0.0;H50;H50Protocol;") {
        check("H50 response encrypted", h50Enc.count % 16 == 0 && h50Enc.count >= 48)
        if let h50Dec = aes128Cbc(kCCDecrypt, h50Enc, key: h50Key, iv: h50Iv, pkcs7: false) {
            check("H50 response header", h50Dec[0] == 0xA6 && h50Dec[1] == 0x6A && h50Dec[2] == 0x11)
            check("H50 response cmd", h50Dec[8] == 0xFC)
            let h50Found = h50Dec.count >= 24 && String(decoding: h50Dec[9..<(9+15)], as: UTF8.self).contains("H50")
            check("H50 response payload", h50Found)
        } else { check("H50 response decrypt", false) }
    } else { check("H50 response build", false) }

    print(fails == 0 ? "SELFTEST OK" : "SELFTEST FAIL (\(fails))")
    return fails == 0
}

// MARK: - Cycle profiles

struct AdvProfile { let name: String; let services: [String] }

func cycleProfiles() -> [AdvProfile] {
    let names = ["HUD-H1X", "VIETMAP HUD", "VIETMAP_H1X", "H1X", "HUD_V3", "VIETMAP", "HUD", "HUD-H50"]
    let lists: [[String]] = [["ffe0"], ["fff0"], ["ffe0", "1804"], []]
    var out: [AdvProfile] = []
    for n in names { for l in lists { out.append(AdvProfile(name: n, services: l)) } }
    return out
}

// MARK: - TCP loopback bridge

func encodeBridgePacket(uuid: UInt16, payload: [UInt8]) -> [UInt8]? {
    let totalLen = 2 + payload.count
    guard totalLen >= 2 && totalLen <= 4096 else { return nil }
    let len = UInt16(totalLen)
    var pkt = [UInt8(len >> 8), UInt8(len & 0xFF), UInt8(uuid >> 8), UInt8(uuid & 0xFF)]
    pkt.append(contentsOf: payload)
    return pkt
}

final class TcpBridge {
    let port: UInt16
    let log: Logger
    let onPacket: (CBUUID, [UInt8]) -> Void
    private let acceptQueue = DispatchQueue(label: "vmhud.bridge.accept", qos: .userInitiated)
    private let clientLock = NSLock()
    private var listenFD: Int32 = -1
    private var clientFD: Int32 = -1
    private var currentGen: UInt64 = 0

    init(port: UInt16, log: Logger, onPacket: @escaping (CBUUID, [UInt8]) -> Void) {
        self.port = port
        self.log = log
        self.onPacket = onPacket
    }

    func start() {
        let fd = Darwin.socket(AF_INET, SOCK_STREAM, 0)
        guard fd >= 0 else {
            log.log("BRIDGE socket() failed: errno=\(errno)")
            return
        }
        var yes: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, socklen_t(MemoryLayout<Int32>.size))

        var addr = sockaddr_in()
        addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_port = port.bigEndian
        addr.sin_addr = in_addr(s_addr: inet_addr("127.0.0.1"))

        let bindRes = withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                Darwin.bind(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }
        guard bindRes == 0 else {
            log.log("BRIDGE bind(127.0.0.1:\(port)) failed: errno=\(errno)")
            Darwin.close(fd)
            return
        }
        guard Darwin.listen(fd, 4) == 0 else {
            log.log("BRIDGE listen() failed: errno=\(errno)")
            Darwin.close(fd)
            return
        }
        listenFD = fd
        log.log("BRIDGE listening on 127.0.0.1:\(port)")
        acceptQueue.async { [weak self] in self?.acceptLoop() }
    }

    private func acceptLoop() {
        while listenFD >= 0 {
            let fd = Darwin.accept(listenFD, nil, nil)
            if fd < 0 {
                if errno == EINTR { continue }
                break
            }
            var yes: Int32 = 1
            setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, socklen_t(MemoryLayout<Int32>.size))

            var hadOld = false
            var gen: UInt64 = 0
            clientLock.lock()
            let oldFD = clientFD
            currentGen &+= 1
            gen = currentGen
            clientFD = fd
            if oldFD >= 0 {
                hadOld = true
                Darwin.shutdown(oldFD, SHUT_RDWR)
                Darwin.close(oldFD)
            }
            clientLock.unlock()

            DispatchQueue.main.async {
                if hadOld { self.log.log("BRIDGE disconnected") }
                self.log.log("BRIDGE connected")
            }
            DispatchQueue.global(qos: .userInitiated).async { [weak self] in
                self?.readLoop(fd: fd, gen: gen)
            }
        }
    }

    private func readExact(fd: Int32, count: Int) -> [UInt8]? {
        if count == 0 { return [] }
        var buf = [UInt8](repeating: 0, count: count)
        var off = 0
        while off < count {
            let n = buf.withUnsafeMutableBytes { ptr in
                Darwin.recv(fd, ptr.baseAddress!.advanced(by: off), count - off, 0)
            }
            if n < 0 {
                if errno == EINTR { continue }
                return nil
            }
            if n == 0 { return nil }
            off += n
        }
        return buf
    }

    private func writeExact(fd: Int32, data: [UInt8]) -> Bool {
        var off = 0
        while off < data.count {
            let n = data.withUnsafeBytes { ptr in
                Darwin.send(fd, ptr.baseAddress!.advanced(by: off), data.count - off, 0)
            }
            if n < 0 {
                if errno == EINTR { continue }
                return false
            }
            if n == 0 { return false }
            off += n
        }
        return true
    }

    private func readLoop(fd: Int32, gen: UInt64) {
        while true {
            guard let hdr = readExact(fd: fd, count: 2) else { break }
            let len = Int(hdr[0]) << 8 | Int(hdr[1])
            guard len >= 2 && len <= 4096 else {
                DispatchQueue.main.async { self.log.log("BRIDGE invalid frame len=\(len)") }
                break
            }
            guard let body = readExact(fd: fd, count: len) else { break }
            let uuidVal = UInt16(body[0]) << 8 | UInt16(body[1])
            let uuid = CBUUID(string: String(format: "%04X", uuidVal))
            let payload = Array(body.dropFirst(2))
            onPacket(uuid, payload)
        }
        clientLock.lock()
        let isCurrent = (currentGen == gen && clientFD == fd)
        if isCurrent {
            Darwin.close(fd)
            clientFD = -1
        }
        clientLock.unlock()
        if isCurrent {
            DispatchQueue.main.async { self.log.log("BRIDGE disconnected") }
        }
    }

    func send(uuid: UInt16, payload: [UInt8]) -> Bool {
        guard let pkt = encodeBridgePacket(uuid: uuid, payload: payload) else { return false }
        clientLock.lock()
        defer { clientLock.unlock() }
        guard clientFD >= 0 else { return false }
        return writeExact(fd: clientFD, data: pkt)
    }
}

// MARK: - BLE peripheral

let ttlUUID = CBUUID(string: "2A07")

/// Cap (notify, write) cua mot service 4-hex: FFFF -> (1234, 9ABC), XXX0 -> (XXX1, XXX2).
func charUUIDs(forService s: String) -> (CBUUID, CBUUID) {
    let u = s.uppercased()
    if u == "FFFF" { return (CBUUID(string: "1234"), CBUUID(string: "9ABC")) }
    let p = String(u.dropLast())
    return (CBUUID(string: p + "1"), CBUUID(string: p + "2"))
}

final class HudPeripheral: NSObject, CBPeripheralManagerDelegate {
    let cfg: Config
    let log: Logger
    var pm: CBPeripheralManager!
    var services: [CBMutableService] = []
    var chars: [CBMutableCharacteristic] = []
    var charService: [CBUUID: CBUUID] = [:]  // char -> service
    var subs: [(central: CBCentral, char: CBUUID)] = []
    var lastNotify: [UInt8] = []
    var pendingChunks: [(char: CBMutableCharacteristic, data: [UInt8])] = []
    var addedCount = 0
    let reasm = Reassembler()
    var hbCount = 0
    let profiles = cycleProfiles()
    var profIdx = 0
    var cycleTimer: Timer?
    var connected = false
    var h50HandshakeCount = 0
    var bridge: TcpBridge?

    init(cfg: Config, log: Logger) {
        self.cfg = cfg
        self.log = log
        super.init()
        pm = CBPeripheralManager(delegate: self, queue: nil, options: nil)
        if let port = cfg.bridgePort {
            let b = TcpBridge(port: port, log: log) { [weak self] uuid, bytes in
                DispatchQueue.main.async {
                    guard let self = self else { return }
                    self.markConnected()
                    if !self.cfg.quiet {
                        self.log.log("BRIDGE WRITE \(uuid.uuidString) \(bytes.count)B\n"
                            + "  RAW[first \(min(64, bytes.count))B]: \(hex(Array(bytes.prefix(64))))\n" + hexdump(bytes))
                    }
                    self.handle(bytes, from: uuid)
                }
            }
            self.bridge = b
            b.start()
        }
    }

    func authString() -> String {
        switch CBManager.authorization {
        case .allowedAlways: return "allowedAlways"
        case .denied: return "DENIED (cap quyen Bluetooth cho Terminal)"
        case .restricted: return "restricted"
        case .notDetermined: return "notDetermined (se hien hop thoai xin quyen)"
        @unknown default: return "unknown"
        }
    }

    func stateString(_ s: CBManagerState) -> String {
        switch s {
        case .unknown: return "unknown"
        case .resetting: return "resetting"
        case .unsupported: return "unsupported"
        case .unauthorized: return "unauthorized"
        case .poweredOff: return "poweredOff"
        case .poweredOn: return "poweredOn"
        @unknown default: return "?"
        }
    }

    func peripheralManagerDidUpdateState(_ p: CBPeripheralManager) {
        log.log("BT state = \(stateString(p.state)); authorization = \(authString())")
        guard p.state == .poweredOn else {
            if p.state == .unauthorized {
                log.log("Khong co quyen Bluetooth: System Settings > Privacy & Security > Bluetooth > bat cho Terminal, roi chay lai.")
            }
            return
        }
        guard services.isEmpty else { return }
        for s in cfg.advServices {
            let svc = CBMutableService(type: CBUUID(string: s), primary: true)
            let (a, b) = charUUIDs(forService: s)
            // vai tro write/notify chua ro -> moi char co du thuoc tinh
            let cs = [a, b].map {
                CBMutableCharacteristic(type: $0, properties: [.read, .write, .writeWithoutResponse, .notify], value: nil,
                                        permissions: [.readable, .writeable])
            }
            svc.characteristics = cs
            for c in cs { charService[c.uuid] = svc.uuid; chars.append(c) }
            services.append(svc)
        }
        if cfg.with1804 || cfg.cycle {
            let svc = CBMutableService(type: CBUUID(string: "1804"), primary: true)
            svc.characteristics = [CBMutableCharacteristic(type: ttlUUID, properties: [.read], value: Data([0]), permissions: [.readable])]
            services.append(svc)
        }
        for s in services { p.add(s) }
    }

    func peripheralManager(_ p: CBPeripheralManager, didAdd service: CBService, error: Error?) {
        if let e = error { log.log("add service \(service.uuid) loi: \(e)"); return }
        addedCount += 1
        log.log("Service \(service.uuid) da them (\(addedCount)/\(services.count))")
        if addedCount == services.count {
            if cfg.cycle {
                profIdx = (cfg.cycleStart - 1) % profiles.count
                applyProfile()
                cycleTimer = Timer.scheduledTimer(withTimeInterval: cfg.cycleSecs, repeats: true) { [weak self] _ in self?.cycleStep() }
                return
            }
            let uuids = cfg.advServices.map { CBUUID(string: $0) }
            p.startAdvertising([CBAdvertisementDataLocalNameKey: cfg.name, CBAdvertisementDataServiceUUIDsKey: uuids])
        }
    }

    func applyProfile() {
        let pr = profiles[profIdx]
        let tf = DateFormatter()
        tf.dateFormat = "HH:mm:ss"
        log.log("=== PROFILE \(profIdx + 1)/\(profiles.count) @\(tf.string(from: Date())) name=\(pr.name) services=\(pr.services.isEmpty ? "none" : pr.services.map { $0.uppercased() }.joined(separator: ",")) ===")
        var ad: [String: Any] = [CBAdvertisementDataLocalNameKey: pr.name]
        if !pr.services.isEmpty { ad[CBAdvertisementDataServiceUUIDsKey] = pr.services.map { CBUUID(string: $0) } }
        pm.startAdvertising(ad)
    }

    func cycleStep() {
        guard !connected else { return }
        pm.stopAdvertising()
        profIdx = (profIdx + 1) % profiles.count
        applyProfile()
    }

    func markConnected() {
        guard cfg.cycle, !connected else { return }
        connected = true
        cycleTimer?.invalidate()
        log.log("##########################################################")
        log.log("### CONNECTED during PROFILE \(profIdx + 1)/\(profiles.count) name=\(profiles[profIdx].name) services=\(profiles[profIdx].services.map { $0.uppercased() }.joined(separator: ",")) -- dung xoay vong ###")
        log.log("##########################################################")
    }

    func peripheralManagerDidStartAdvertising(_ p: CBPeripheralManager, error: Error?) {
        if let e = error { log.log("advertising loi: \(e)") } else {
            if cfg.cycle { return }
            log.log("Dang quang ba (name=\"\(cfg.name)\", services=\(cfg.advServices.map { $0.uppercased() }.joined(separator: ","))\(cfg.with1804 ? " +1804" : "")). Mo Vietmap Live > man hinh ket noi HUD.")
        }
    }

    func peripheralManager(_ p: CBPeripheralManager, central: CBCentral, didSubscribeTo c: CBCharacteristic) {
        markConnected()
        subs.removeAll { $0.central.identifier == central.identifier && $0.char == c.uuid }
        subs.append((central, c.uuid))
        log.log("SUBSCRIBE \(c.uuid) central=\(central.identifier) maxUpdateLen=\(central.maximumUpdateValueLength)")
    }

    func peripheralManager(_ p: CBPeripheralManager, central: CBCentral, didUnsubscribeFrom c: CBCharacteristic) {
        subs.removeAll { $0.central.identifier == central.identifier && $0.char == c.uuid }
        log.log("UNSUBSCRIBE \(c.uuid) central=\(central.identifier)")
        if subs.isEmpty && h50HandshakeCount > 0 {
            h50HandshakeCount = 0
            reasm.buf = []
            log.log("H50 handshake reset (all unsubscribed)")
        }
    }

    func peripheralManager(_ p: CBPeripheralManager, didReceiveRead request: CBATTRequest) {
        markConnected()
        log.log("READ \(request.characteristic.uuid) offset=\(request.offset) central=\(request.central.identifier)")
        if request.characteristic.uuid == ttlUUID {
            request.value = Data([0])
            p.respond(to: request, withResult: .success)
            return
        }
        if request.offset > lastNotify.count { p.respond(to: request, withResult: .invalidOffset); return }
        request.value = Data(lastNotify.dropFirst(request.offset))
        p.respond(to: request, withResult: .success)
    }

    func peripheralManager(_ p: CBPeripheralManager, didReceiveWrite requests: [CBATTRequest]) {
        markConnected()
        for req in requests {
            let bytes = [UInt8](req.value ?? Data())
            if !config.quiet {
                log.log("WRITE \(req.characteristic.uuid) \(bytes.count)B offset=\(req.offset) central=\(req.central.identifier)\n"
                    + "  RAW[first \(min(64, bytes.count))B]: \(hex(Array(bytes.prefix(64))))\n" + hexdump(bytes))
            }
            handle(bytes, from: req.characteristic.uuid)
        }
        if let first = requests.first { p.respond(to: first, withResult: .success) }
    }

    func handle(_ bytes: [UInt8], from char: CBUUID) {
        let is9ABC = (char == CBUUID(string: "9ABC"))

        if cfg.h50 && is9ABC {
            guard !bytes.isEmpty && bytes.count % 16 == 0 else {
                log.log("H50 9ABC bad len \(bytes.count)")
                return
            }
            guard let dec = aes128Cbc(kCCDecrypt, bytes, key: h50Key, iv: h50Iv, pkcs7: false) else {
                log.log("H50 decrypt FAILED \(bytes.count)B")
                return
            }
            if !cfg.quiet {
                log.log("H50 decrypted \(dec.count)B: \(hex(Array(dec.prefix(64))))")
            }
            guard let (cmd, payload) = parseH50Frame(dec) else {
                log.log("H50 bad frame header, length or terminator")
                return
            }
            if cmd == 0xFB || cmd == 0xFC || cmd == 0x24 {
                let resp: String
                switch cmd {
                case 0xFC: resp = "0.0.0;0.0.0;H50;H50Protocol;"
                case 0x24: resp = "0.0.0;NONE"
                default: resp = ""
                }
                if let enc = buildH50Response(request: dec, cmd: cmd, str: resp) {
                    notify(enc, writtenTo: char, skipEncrypt: true)
                    h50HandshakeCount += 1
                    log.log("H50 handshake step \(h50HandshakeCount)/3 cmd=0x\(String(format: "%02X", cmd)) -> \"\(resp)\"")
                } else {
                    log.log("H50 handshake response build FAILED")
                }
                return
            }
            guard h50HandshakeCount >= 3 else {
                log.log("H50 cmd 0x\(String(format: "%02X", cmd)) before handshake (step \(h50HandshakeCount)), ignoring")
                return
            }
            if cmd == 0x02 && !payload.isEmpty {
                let limit = Int(payload[0])
                let changed = lastLimit != limit
                let old = lastLimit.map { String($0) } ?? "none"
                lastLimit = limit
                log.log("H50 SPEED limit=\(limit)")
                if changed { log.log("*** LIMIT CHANGED: \(old) -> \(limit) ***") }
            }
            else if cmd == 0x04 && payload.count == 6 {
                let dist = Int(payload[0]) << 16 | Int(payload[1]) << 8 | Int(payload[2])
                log.log("H50 REMAIN dist=\(dist)m time=\(payload[3])h\(payload[4])m progress=\(payload[5])%")
            }
            else if cmd == 0x05 && payload.count == 11 && payload[1] <= 9 {
                let count = payload[0] == 0 ? 0 : Int(payload[1])
                let start = 2 + (9 - count) / 2
                log.log("H50 LANES count=\(count) codes=\(hex(Array(payload[start..<(start + count)])))")
            }
            else if cmd == 0x06 && payload.count >= 6 && payload.count == 6 + Int(payload[5]) {
                let dir = payload[0]
                let dist = Int(payload[1]) << 16 | Int(payload[2]) << 8 | Int(payload[3])
                let text = String(decoding: payload[6...], as: UTF8.self)
                log.log(dir == 0 ? "H50 NAV clear" : "H50 NAV dir=\(dir) dist=\(dist)m text=\"\(text)\"")
            }
            else {
                log.log("H50 CMD 0x\(String(format: "%02X", cmd)) payload(\(payload.count)B)")
            }
            return
        }

        let events = reasm.feed(bytes)
        if is9ABC {
            let hasFrame = events.contains { if case .frame = $0 { return true }; return false }
            if !hasFrame {
                let shown = bytes.count <= 512 ? bytes : Array(bytes.prefix(512))
                let trunc = bytes.count > 512 ? " (truncated from \(bytes.count)B)" : ""
                log.log("  9ABC RAW \(bytes.count)B\(trunc): \(hex(shown)) | ascii=\"\(printable(shown))\"")
            }
        }
        processEvents(events, is9ABC: is9ABC, char: char)
    }

    func processEvents(_ events: [ParseEvent], is9ABC: Bool, char: CBUUID) {
        for e in events {
            switch e {
            case .garbage(let g):
                if config.quiet { continue }
                let limit = is9ABC ? 512 : 64
                let shown = Array(g.prefix(limit))
                let extra = is9ABC ? " ascii=\"\(printable(shown))\"" : ""
                log.log("  RAW/garbage (khong phai khung A5 5A 37) \(g.count)B: \(hex(shown))\(extra)")
            case .frame(let f):
                let (txt, flag) = describe(f)
                if f.cmd == 0x01, let lim = decodeCamera(f.payload).limit {
                    let changed = lastLimit != lim
                    let old = lastLimit.map { String($0) } ?? "none"
                    lastLimit = lim
                    if config.quiet {
                        log.log(txt)
                        if changed { log.log("*** LIMIT CHANGED: \(old) -> \(lim) ***") }
                        respond(to: f, writtenTo: char)
                        continue
                    }
                    if changed { log.log("*** LIMIT CHANGED: \(old) -> \(lim) ***") }
                } else if config.quiet && (f.cmd == 0x00 || f.cmd == 0x01) {
                    log.log(txt)
                    respond(to: f, writtenTo: char)
                    continue
                }
                var line = "  FRAME hdr=A5 5A 37 \(String(format: "%02X", f.variant)) len=\(f.raw.count) cmd=0x\(String(format: "%02X", f.cmd)) | \(txt)"
                if let t = f.time { line += "\n    time=\(t) tail=[\(hex(f.tail))]" }
                if let st = f.crcStored, let be = f.crcBE, let le = f.crcLE {
                    line += String(format: "\n    CRC %@ stored=%04X computed(hi,lo)=%04X computed(lo,hi)=%04X", f.crcVerdict, st, be, le)
                } else {
                    line += "\n    CRC \(f.crcVerdict)"
                }
                if flag { line += "\n    *** POSSIBLE SPEED LIMIT ***" }
                log.log(line)
                respond(to: f, writtenTo: char)
            }
        }
        if reasm.pending > 0 { log.log("  (dang doi them manh: \(reasm.pending)B trong bo dem)") }
    }

    func respond(to f: Frame, writtenTo char: CBUUID) {
        switch f.cmd {
        case 0x0E:
            let info = Array(hudInfoString(cfg).utf8)
            let frame = buildReply(cfg, type: cfg.replyType, payload: info)
            log.log("  -> HUDInfo reply type=0x\(String(format: "%02X", cfg.replyType)) hdr=\(String(format: "%02X", cfg.replyHdr)): \(hudInfoString(cfg))\n" + hexdump(frame))
            notify(frame, writtenTo: char)
        case 0x02:
            hbCount += 1
            if cfg.ackHeartbeat {
                let frame = buildReply(cfg, type: 0x02, payload: f.payload)
                log.log("  -> heartbeat ack #\(hbCount)")
                notify(frame, writtenTo: char)
            }
        default:
            break
        }
    }

    /// Uu tien char da subscribe cung service voi char duoc ghi; khong co -> tat ca char da subscribe.
    func notify(_ frame: [UInt8], writtenTo char: CBUUID, skipEncrypt: Bool = false) {
        let outFrame = frame
        lastNotify = outFrame
        var bridgeSent = false
        if let bridge = bridge {
            let notifyUuid: UInt16
            if char == CBUUID(string: "FFE2") {
                notifyUuid = 0xFFE1
            } else if char == CBUUID(string: "9ABC") {
                notifyUuid = 0x1234
            } else {
                notifyUuid = 0xFFF1
            }
            if bridge.send(uuid: notifyUuid, payload: outFrame) {
                bridgeSent = true
                log.log("  -> BRIDGE NOTIFY \(String(format: "%04X", notifyUuid)) \(outFrame.count)B")
            }
        }
        let subChars = Set(subs.map { $0.char })
        guard !subChars.isEmpty else {
            if !bridgeSent {
                log.log("  (khong co central nao subscribe, khong gui duoc notify; giu lai cho READ)")
            }
            return
        }
        let svc = charService[char]
        var targets = chars.filter { subChars.contains($0.uuid) && charService[$0.uuid] == svc }
        if targets.isEmpty { targets = chars.filter { subChars.contains($0.uuid) } }
        log.log("  -> notify tren: \(targets.map { $0.uuid.uuidString }.joined(separator: ","))")
        for t in targets {
            let mtu = max(20, subs.filter { $0.char == t.uuid }.map { $0.central.maximumUpdateValueLength }.min() ?? 20)
            var i = 0
            while i < outFrame.count {
                pendingChunks.append((t, Array(outFrame[i..<min(i + mtu, outFrame.count)])))
                i += mtu
            }
        }
        flush()
    }

    func flush() {
        while let c = pendingChunks.first {
            if pm.updateValue(Data(c.data), for: c.char, onSubscribedCentrals: nil) {
                pendingChunks.removeFirst()
            } else {
                return  // doi peripheralManagerIsReady
            }
        }
    }

    func peripheralManagerIsReady(toUpdateSubscribers p: CBPeripheralManager) { flush() }
}

// MARK: - main

let config = parseArgs()
if config.selftest {
    exit(selftest() ? 0 : 1)
}

let logger = Logger(path: config.logPath ?? defaultLogPath())
logger.log("vmhud khoi dong; log: \(config.logPath ?? defaultLogPath())")
logger.log("HUDInfo reply se la: \(hudInfoString(config)) (type=0x\(String(format: "%02X", config.replyType)), hdr=\(String(format: "%02X", config.replyHdr)))")
signal(SIGPIPE, SIG_IGN)
signal(SIGINT, SIG_IGN)
let sigSrc = DispatchSource.makeSignalSource(signal: SIGINT, queue: .main)
sigSrc.setEventHandler {
    logger.log("Thoat (Ctrl-C)")
    exit(0)
}
sigSrc.resume()
let hud = HudPeripheral(cfg: config, log: logger)
RunLoop.main.run()
