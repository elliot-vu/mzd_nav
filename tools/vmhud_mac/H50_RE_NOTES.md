# Ghi chú RE giao thức H50 & DJBT trên Vietmap Live (`tools/vmhud_mac/`)

## Wire format iOS đã đối chiếu (2026-12-18)

Nguồn là `Runner.app/Frameworks/App.framework/App` trong bundle người dùng cung cấp, Vietmap Live 3.4.5 build 179397397. SHA-256 của Mach-O là `d20cc8a75e31657da54899f0ae8f5f8188e99503e3f974e26ada922783aca3da`. Các địa chỉ dưới đây là địa chỉ tĩnh trong Mach-O. Đối chiếu thêm với dữ liệu BLE app gửi trên `9ABC` từ [vmhud_log.txt](vmhud_log.txt).

Khung **app → HUD** sau giải mã AES-128-CBC có dạng `A6 6A | timestamp BE32 | padded_length BE16 | cmd | payload | 0D 0A | 00…`. Trường length tính toàn bộ khung đã làm tròn lên bội số 16. Hàm đóng khung `0x4babd4` ghi phần đệm bằng byte 0. Các ghi chú PKCS7 và handshake plaintext bên dưới thuộc lần điều tra trước. Trong capture, app gửi `FB → FC → 24` và chấp nhận phản hồi mã hóa từ bộ giả lập.

| CMD | Payload theo thứ tự byte | Serializer iOS |
|---|---|---|
| `02` | `limit_kmh, sticky_code_1, sticky_code_2, 01, utf8_byte_count, road_name_utf8…` | `0x4c6030` |
| `03` | Hai bản ghi cảnh báo sắp tới, mỗi bản ghi gồm `alert_code, distance_BE24, speed_limit`. Khi không có cảnh báo, capture ghi 10 byte 0. App chọn bảng mã theo model/firmware. | `0x4c528c` → `0x4c5374` |
| `04` | `remaining_distance_BE24, remaining_hours_mod_24, remaining_minutes_mod_60, progress_percent` | `0x4c4b20`, tên trường percent trong pool `0x43008` |
| `05` | `has_lanes, count, slots[9]`. Khi có làn, mã làn liên tiếp bắt đầu tại `slots[(9-count)/2]` (chia lấy phần nguyên). Mẫu trống là `00 09` và 9 byte 0. | `0x4c4850` |
| `06` | `maneuver_code, distance_to_maneuver_BE24, 01, utf8_byte_count, instruction_utf8…`. Khoảng cách tính bằng mét. Mẫu xóa chỉ đường là `00 00 00 00 01 00`. | `0x4c4f04` |
| `08` | Một byte chế độ hiển thị. Khi có điều hướng, app gửi `03`. Khi xóa điều hướng, app gửi giá trị `H50LeftType` hiện tại. Capture ghi `01` lúc chờ và `03` trước các gói rẽ phải. | `0x4c3f58`, đặt trạng thái ở `0x12b3f48` và `0x12b4938` |

Ở `0x12b4938`, app lấy câu chỉ đường và enum thao tác từ hai đầu vào riêng rồi mới đóng gói. Capture có `20 00 00 C8 01 18 …`, tức icon `turnRight`, 200 m, và 24 byte UTF-8 “Chếch sang bên phải”. CMU chọn glyph theo enum `0x20` (rẽ phải) và dùng chuỗi UTF-8 để hiển thị. Tên đường hiện tại nằm ở `02`.

`06` kết thúc ngay sau chuỗi UTF-8. Không có byte số lối ra, góc rẽ hoặc hướng ra vòng xuyến riêng. Enum iOS xác nhận `0x17` / `0x18` là `roundaboutLeft` / `roundaboutRight`. Với hai mã này, log trên xe đã ghi nhận hướng lối ra thực tế có thể khác tên enum. Mã hiển thị dùng glyph vòng xuyến trung tính cho hai mã này.

### Mã làn H50

Hàm `0x12b6020` đổi mask làn của app thành mã H50. Các tên dưới đây lấy từ bộ chọn SVG cho cùng mask ở `0xc41278–0xc413d4`.

| Mã H50 (thập phân) | Hướng |
|---|---|
| 0 | Trống hoặc không có mã tương ứng |
| 1 / 2 / 3 | Trái / trái + phải / trái + quay đầu trái |
| 4 / 5 / 6 | Phải / thẳng / thẳng + trái |
| 7 / 8 / 9 | Thẳng + trái + phải / thẳng + trái + phải + quay đầu trái / thẳng + trái + quay đầu trái |
| 10 / 11 | Thẳng + phải / thẳng + phải + quay đầu trái |
| 12 / 13 / 14 | Thẳng + quay đầu trái / thẳng + quay đầu phải / quay đầu trái |

Mỗi byte là một mã enum hướng của cả làn. Serializer này không gắn bit chọn làn. Công cụ macOS và USB in các mã làn của `05` và số liệu hành trình của `04` để đối chiếu capture.

## Ghi chú điều tra trước

## Key đã xác nhận (từ mzd_map_hud_full)

Nguồn: `H50WireParameters.bin` (32 bytes) trong `/Users/elliotvu/Downloads/mzd_map_hud_full/vietmap-ble-radio/`

- **AES-128-CBC key**: `Walkiz52832iLock` (16 bytes ASCII)
- **AES-128-CBC IV**: `1234567890ABCDEF` (16 bytes ASCII)
- **PKCS7 padding**

### Handshake protocol
1. App connect → subscribe 0x1234 notify
2. App encrypt 16 bytes challenge → gửi tới 0x9ABC
3. HUD decrypt bằng AES-CBC(key, iv) → 16 bytes plaintext
4. HUD gửi lại plaintext (KHÔNG mã hoá) trên 0x1234
5. App kiểm tra plaintext khớp → handshake thành công
6. Sau handshake: mọi dữ liệu trên 0x9ABC đều AES-CBC encrypted (PKCS7)
7. HUD response trên 0x1234 cũng AES-CBC encrypted

Đã test decrypt thành công 2 phiên:
- Session 1 ciphertext: `8D96E01CCE93DF8D965405FAE4F64E16` → plaintext: `a66a6b1e15af0010fb0d0a0000000000`
- Session 2 ciphertext: `1F63E4215C544D136D94CACB639574C5` → plaintext: `a66a6b1e15bb0010fb0d0a0000000000`

### HUD info
`vietmap-h50` trả lời bằng chuỗi `0.0.0;0.0.0;H50;H50Protocol;` thay vì định dạng `MODEL:H2AS,...` cũ.

### Ghi chú cũ về key "device-derived"
Phân tích Blutter cho thấy `lockDeviceKey` / `lock_hud` nhưng thực tế key là **hằng số cố định** nhúng trong firmware HUD. App side code có thể dẫn xuất key từ serial cho MỤC ĐÍCH KHÁC (pairing), nhưng encryption dùng key cố định trên.

## 1. Hiện trạng cầu nối macOS (`tools/vmhud_mac/`)
- `cb_bridge.m` → `libvm_cb_bridge.dylib` và `vmhud.swift` đã hỗ trợ đầy đủ cả 3 service: `FFE0` (`FFE1`/`FFE2`), `FFF0` (`FFF1`/`FFF2`) và `FFFF` (`9ABC` write / `1234` notify).
- `run_vietmap_mac.sh` hỗ trợ `--name <HUD_NAME>` (`VMHUD_NAME`), `fake_loc_mac.sh` đổi tọa độ GPS trực tiếp trên `Runner` đang chạy.
- `swift tools/vmhud_mac/vmhud.swift --selftest`: **21/21 PASS**.
- **Pending build bên xe CMU**: các thay đổi `CMD 0x00` nav trong `tools/btle_shim/` + `cphud/` vẫn cần chạy `make payload` khi Docker Desktop đang chạy.

## 2. Kết quả RE trong `VIETMAP LIVE.app`
Đường dẫn binary: `/Users/elliotvu/Library/Containers/io.playcover.PlayCover/Applications/vn.vietmap.live.app/Frameworks/`

### Nhánh A — `H50` (`VIETMAP_HUD_H50`, có dữ liệu `laneInfo`)
- **`vietmap_hud_sdk`**:
  - `connectDeviceNativeApi` (`0x24c88`, `isH50Type = true`) dùng trực tiếp CoreBluetooth (không qua `DJBTManager`) với:
    - `SERVICE_UUID = 0000ffff-0000-1000-8000-00805f9b34fb` (`0xFFFF`)
    - `WRITE_UUID = 00009abc-0000-1000-8000-00805f9b34fb` (`0x9ABC`, offset `0x1ac44`)
    - `NOTIFY_UUID = 00001234-0000-1000-8000-00805f9b34fb` (`0x1234`, offset `0x1aca8`)
  - Test thực tế (`--name VIETMAP_HUD_H50 --model H50`): app tìm thấy và kết nối thẳng vào `9ABC`, gửi **16 byte handshake mã hoá**:
    - Lần 1: `8D 96 E0 1C CE 93 DF 8D 96 54 05 FA E4 F6 4E 16`
    - Lần 2: `1F 63 E4 21 5C 54 4D 13 6D 94 CA CB 63 95 74 C5`
    - Sau đó chờ phản hồi trên `1234` trong **10 giây** rồi timeout ("không thể kết nối").
- **`App.framework/App`** (`_kDartIsolateSnapshotData` hash `f71c76320d35b65f1164dbaa6d95fe09`, `ObjectPool` ví dụ `0x112b00080` trong RAM):
  - Slot `ObjectPool`: `sendRoadImageWithPositionX` (`0xb30e8`), `H50` (`0xa1de8`), `H1X` (`0x42a00`), `H1AS` (`0x1f248`), `H2AS` (`0x1f230`), `V2` (`0x1f238`), `V3` (`0x1f240`).
  - Hàm Dart chính:
    - `0x4bd950`: `_modelSecurityVerification`, `_minVersionSecurityVerification`, `_useVerifyEncryptFlow` (caller `0x1660c40`, `H1_FLOW: 10- getHUDInfo`, `queryDeviceInformation`)
    - `0x4bd1e8` / `0x4bd334`: `deviceConnectedCanVerify`, `FAIL_VERIFY_DATA`
    - `0x4ba66c`..`0x4bc5cc`: `querySeri`, `queryVersion`, `queryOBDVersion`, `queryDeviceInformation`
    - `0x4c2c78`: `44444444---------44444444  change _useNewProtocolEncrypt`
    - `0x166811c`: `Input buffer too short`, `decrypt exception `
    - `0x4c4850`: `laneInfo` (dữ liệu làn đường H50; `H50LaneInfoType.` tại `0xb86798`)
    - `0x4c4b20`: `remainInfo` (`_sendRemainInfo`)
    - `0x4c4f04`: `directionInfo` (`_sendDirectionInfo`)
    - `0x4c528c`: `upcomingAlert` (`_sendUpcomingAlert`)
    - `0x4c6030`: `speedLimitAndStick` (`_cSpeedLimit`, `roadName`, `Sent encrypted speed limit:`)
  - Crypto: `AES_CBC_PKCS7Padding` (`0x24c54b0`), `AESMode.` (`0x23e2190`).

### Nhánh B — `DJBTManager` (`0xFFF0` / `0xFFF2` / `0xFFF1`)
- `DJBTManager`: `0x000042a4` scan với `services = nil`; `0x0000bf24`–`0x0000bf3c` lọc tên chứa `"HUD"`.
- `App.framework` `0x4c7cb8`: bảng 12 model `H1V, H1N, H1E, H1AS, MX1S, H1X, V2, V3, H6V, H2AS`; `0x4be294` kiểm tra version tối thiểu: `H1V 1.4.1`, `MX1S 1.1.46`, `V2 1.0.6`, `H6V 1.5.3`.
- Phân nhánh model: `0x4b735c(model, flag)` (giữ `H2AS`, `V2`, `V3`, fallback `H1AS`); `0x409950` / `0x4bc780` / `0x166533c` (nhánh `MX1S`, `V2`, `V3`); `0x4c8d28` (`h50`, `V2`, `V3`); `0x4c9934` (`HUD(BLE)` / `HUD_V3(BLE)`).
- Làn đường nhánh `DJBT`: dùng `laneInfoImageBytes` (`0x19329fc`) → `sendRoadImageWithPositionX` (`0x1932090` → `0x12b5d08` → `-[DJBTManager sendRoadImageWithPositionX:andPositionY:andImageData:]` `0x610c`) — gửi ảnh bitmap.
- Quan sát thực tế:
  - `VIETMAP_S2_HUD` (`HUD_V3`) chỉ gửi `CMD 0x00` / `0x01` / `0x02` (không gửi làn).
  - `vn.vietmap.live.plist` (`flutter.kDeviceStore`, `flutter.kKeyLastDeviceIDConnected`) cache profile cũ nên auto-connect bỏ qua model mới trừ khi **Forget/Quên thiết bị** trong app.
  - `HUD-H1X` và `HUD-H1AS` không hiện trên scan UI (hai tên đã hiện được đều có tiền tố `VIETMAP_` + `HUD`: `VIETMAP_S2_HUD` và `VIETMAP_HUD_H50`).

## 3. Bước tiếp theo cho Claude Code
1. Chạy bridge `VIETMAP_HUD_H50`:
   - `swift tools/vmhud_mac/vmhud.swift --name VIETMAP_HUD_H50 --model H50 --services ffe0,fff0,ffff --with-1804 --bridge 47655`
   - `tools/vmhud_mac/run_vietmap_mac.sh --name VIETMAP_HUD_H50 --no-fakeloc`
2. Dùng Frida hook:
   - `CCCrypt` (`libcommonCrypto.dylib`),
   - `SwiftVietmapHudSdkPlugin.sendBytesData` (`0x24dc4` trong `vietmap_hud_sdk`),
   - `App` `+ 0x4bd950`, `App` `+ 0x166811c`, `App` `+ 0x4c4850`
   để lấy key/IV AES, định dạng handshake `0x9ABC`/`0x1234`, và payload `laneInfo` (test tại `21.035172, 105.793928` có 3–4 làn).
3. Cài handshake + decoder `H50` vào `vmhud.swift` test live trên Mac trước, rồi đưa sang `tools/btle_shim/` + `cphud/` trên CMU.

## RE Android APK bằng blutter (2026-12-13)

**Nguồn:** XAPK `VIETMAP LIVE - MiMi AI 3.4.5 (APKPure)` → `config.arm64_v8a.apk` chứa `libapp.so` (38,732,720 B) + `libflutter.so`. Dart **3.2.0 stable, android_arm64**, snapshot `f71c76320d35b65f1164dbaa6d95fe09`, flags: product null-safety compressed-pointers.

**Công cụ:** blutter (worawit) tự clone+build module khớp Dart 3.2.0. Output: `pp.txt` (dump object pool, 8.2 MB), `asm/*.dart` (2730 file disasm đã gắn tên lớp/hàm obfuscated), `objs.txt`, `blutter_frida.js`.
> Bẫy khi chạy blutter: KHÔNG dùng `python3 -I` (loại thư mục script khỏi sys.path → ModuleNotFoundError module anh em). KHÔNG prepend `/opt/homebrew/bin` vào PATH (che Python pyenv có `requests`). Dùng Python có `requests`+`pyelftools`; cmake/ninja/icu4c@78 từ Homebrew (PKG_CONFIG_PATH icu4c@78). Output nằm trong scratchpad (dễ bị xoá) — build lại bằng `python3 blutter.py <libs_dir> <out_dir>`.
> Cách đọc asm: blutter inline chú thích pool khi load: `ldr xN, [PP, #imm] ; [pp+0xOFFSET] <giá trị>`; offset lớn qua `add xN, PP, #0xNN, lsl #12 ; [pp+0xNNNNN] ...`.

### Luồng verify (class `CGc`, lib `IfE`)
Chuỗi log trong pool (vùng ~`pp+0x42aXX`): `H1_FLOW: 10- getHUDInfo`, `H1_FLOW: 20- verify`, `getHUDInfo`. getHUDInfo trả: `hardwareVersion`, `firmwareVersion`, `protocol`, `obdModel`, `obdVersion`, `evModel`.
Cấu hình verify theo model: `_modelSecurityVerification`, `_minVersionSecurityVerification`, `_useVerifyEncryptFlow` (`pp+0x42b28`), `_versionNeedVerify minVersionStr`, regex `[^0-9.]`. Lỗi: `errorCode` = `FAIL_VERIFY_DATA` (`pp+0x42b10`).
Bảng model/min-version: `H1V`→`1.4.1`, `H6V`, ... `1.1.46`, `1.0.6`, `H2AS`. Log: `44444444---------44444444  change _useNewProtocolEncrypt ` (`pp+0x431b8`).

### Crypto
Pointycastle AES hiện diện: `AES engine not initialised` (`pp+0x7a390`), `PKCS7` (`pp+0xe8e0`), `KeyCipherAlgorithm.` (`pp+0x70d90`). 
⚠️ Chuỗi `AES_CBC_PKCS7Padding` (`pp+0x10b58`) là config của **flutter_secure_storage** (đi cùng `keyCipherAlgorithm`/`RSA_ECB_PKCS1Padding`/`encryptedSharedPreferences`/`storageCipherAlgorithm`), KHÔNG phải handshake HUD.

### Khoá thiết bị (device-locked key)
Vùng `pp+0xfbdXX`: `lock_hud`, `vietmap_lock_hud_device_address`, `_lockDeviceAddress deviceId `/`add new `/`exception `, ` lockDeviceKey ` (`pp+0xfbda8`), `querySeri`. ⇒ Key AES **dẫn xuất từ serial lúc chạy**, không phải hằng số nhúng.

### ~~CHẶN 1~~ — ĐÃ GIẢI QUYẾT
~~Không lấy key bằng phân tích tĩnh~~ → Key lấy được từ `H50WireParameters.bin` trong project `mzd_map_hud_full` (xem mục "Key đã xác nhận" ở đầu file). Key là hằng số cố định `Walkiz52832iLock`, không cần Frida hook.

### CHẶN 2 — làn được gửi dưới dạng ẢNH bitmap, không phải mã hướng
BLE gửi làn bằng: `sendHUDLaneImage`, `genLaneImageWithListBase64`, `sendListRoadImageWithPositionX`, `sendCancleRoadImageWithPositionX`, `roadImageIconId`, `laneInfoImageBytes`, `cancelHUDLaneImage`. App vẫn có cấu trúc làn **nội bộ** (trước khi render ảnh): `MultiLaneInfo(lanes:)`, `LaneInfo(index:)`, `positiveLaneInfo`/`negativeLaneInfo` (+`MaxSpeed`), `MultiLaneInfoDTO`, `LaneInfoDTO(index:)`, `LaneState.receivedNewLaneInfo(laneInfo:, multiLaneInfo:)`, `VMLCommonLaneInfoData(arrowData:, laneInfoData:)`, `updateLaneInfo`. ⇒ Dù giả lập HUD thành công, shim trên xe nhận **ảnh**, không map thẳng sang `SetRecommLaneReq` của Mazda.

### Model thấy trong app
`HUD_V3(BLE)`, `h50`/`H50`, `VIETMAP_S2`, DJBT (`H1V`/`H6V`/`H2AS`, `DJBTSdk`). Theo ghi chú iOS: nhánh DJBT (service `0xFFF0`) gửi ảnh làn **không cần handshake AES**.

### 3 hướng đi tiếp (chưa chọn)
1. **Hook app lấy `MultiLaneInfo`/`LaneState.receivedNewLaneInfo` TRƯỚC khi render ảnh** → lấy mã làn có cấu trúc; bỏ hẳn giả lập HUD BLE, đẩy sang xe qua UDP btle_shim. Né cả crypto lẫn ảnh. (khuyến nghị)
2. **Frida bắt key handshake H50** rồi giả lập H50 đầy đủ; vẫn phải xử lý làn dạng ảnh.
3. **Giả lập DJBT** (không handshake) để app stream ảnh làn, rồi viết bộ decode ảnh→mã làn Mazda.

## H2AS — trọng tâm mới (bỏ H50) (2026-12-13)

RE blutter trên libapp.so (Dart 3.2.0). Từ nay tập trung H2AS, bỏ hướng H50.

- **H2AS là model DJBT**: enum `rBd` (DeviceModelType) `hudH2AS` index 2; nằm trong bảng model DJBT SDK (`BT10/V2/V3/H2AS/H1AS…`). App có 3 protocol: `DJBTSdk`(0), `H50Protocol`(1), `H1NewProtocol`(2) — H2AS đi nhánh DJBT/H1, KHÔNG phải H50.
- **H2AS CÓ gửi làn, nhưng dạng ẢNH**: lệnh `sendHUDLaneImage` + `genLaneImageWithListBase64` + `laneInfoImageBytes`, và `sendListRoadImageWithPositionX`/`sendCancleRoadImageWithPositionX`. Làn được compose thành bitmap/base64 rồi gửi qua BLE — không phải mã hướng làn. (Chặn "lanes-as-images" áp dụng cho cả DJBT/H2AS, không riêng H50.)
- **Điểm H2AS dễ hơn H50 — mã hoá gated theo model+firmware**: luồng `H1_FLOW` (`getHUDInfo`→`verify`→`FAIL_VERIFY_DATA`) bật/tắt qua `_modelSecurityVerification` + `_minVersionSecurityVerification` + `_useVerifyEncryptFlow`. Bảng min-version: H1V `1.4.1`, H6V `1.5.3`… Khác H50 (ép AES-CBC ngay khi kết nối), nhánh DJBT chỉ mã hoá KHI model trong danh sách VÀ firmware ≥ min version. Giả lập H2AS khai **firmware cũ** (dưới min) → `_useVerifyEncryptFlow=false` → gửi **plaintext, né được AES**.
- **Vẫn vướng**: né AES chỉ giúp NHẬN gói; dữ liệu làn vẫn là ẢNH → ra bitmask 8 byte `SetRecommLaneReq` của Mazda thì phải OCR/so khớp ảnh trên CMU (ARMv7, glibc 2.11) → không thực tế. Glyph làn từ tập base64 cố định (input `genLaneImageWithListBase64`) nên template-match về lý thuyết được nhưng mong manh.
- **Hướng khả thi nếu quay lại**: KHÔNG đổi model emulate; hook app ở tầng `MultiLaneInfo` / input của `genLaneImageWithListBase64` (trước khi render ảnh) bằng Frida, lấy cấu trúc làn rồi map sang bitmask Mazda.
- **Chưa lấy được**: giá trị cụ thể của `_modelSecurityVerification` (H2AS có trong list không) và min-version của H2AS — thân hàm verify (closure `CGc`, lib `IfE`, addr 0xf4f89c/0xf508c8) không được blutter dump ra asm. Cần decompile tay trong REA nếu muốn chốt.

## H50 direction codes (CMD 0x06 payload[0]) — full table

Extraction: blutter on libapp.so (Dart 3.2.0) from APKPure XAPK VIETMAP LIVE 3.4.5; enum `H50ManeuverType` = obfuscated class `VGc`, off_8 int = byte sent.

| hex | dec | name |
|---|---|---|
| 0x00 | 0 | none |
| 0x01 | 1 | arrive |
| 0x02 | 2 | departLeft |
| 0x03 | 3 | departRight |
| 0x04 | 4 | departStraight |
| 0x05 | 5 | endOfRoadLeft |
| 0x06 | 6 | endOfRoadRight |
| 0x08 | 8 | forkLeft |
| 0x09 | 9 | forkRight |
| 0x0A | 10 | forkSlightLeft |
| 0x0B | 11 | forkSlightRight |
| 0x0C | 12 | forkStraight |
| 0x0D | 13 | mergeLeft |
| 0x0E | 14 | mergeRight |
| 0x0F | 15 | mergeSlightLeft |
| 0x10 | 16 | mergeSlightRight |
| 0x11 | 17 | mergeStraight |
| 0x17 | 23 | roundaboutLeft |
| 0x18 | 24 | roundaboutRight |
| 0x19 | 25 | roundaboutSharpLeft |
| 0x1A | 26 | roundaboutSharpRight |
| 0x1B | 27 | roundaboutSlightLeft |
| 0x1C | 28 | roundaboutSlightRight |
| 0x1D | 29 | roundaboutStraight |
| 0x1E | 30 | roundaboutUturn |
| 0x1F | 31 | turnLeft |
| 0x20 | 32 | turnRight |
| 0x21 | 33 | turnSharpLeft |
| 0x22 | 34 | turnSharpRight |
| 0x23 | 35 | turnSlightLeft |
| 0x24 | 36 | turnSlightRight |
| 0x25 | 37 | turnStraight |
| 0x27 | 39 | uturn |
| 0x28 | 40 | roadIconLeft |
| 0x29 | 41 | roadIconRight |

Undefined gaps: 0x07, 0x12-0x16, 0x26.

Verified: 6 empirical codes (0x1F left, 0x20 right, 0x25 straight, 0x27 uturn, 0x00 none, 0x06) all match.

### Mapping sang icon HUD Mazda (triển khai 2026-12-14)

Hàm `vm_map_h50_icon()` trong `cphud/hud/hud_send.cpp` biến mã số H50 (`VmhudNav.icon`, = CMD 0x06 payload[0]) thành `turn_event`/`turn_side`/`turn_angle` của hu.proto (side: 1=trái, 2=phải, 3=thẳng; vòng xuyến = event 13, side 2, `turn_angle` theo quy ước iAP2: 0=thẳng, + = chiều kim đồng hồ/phải). Áp dụng khi trường text `turn` rỗng — luôn đúng với nhánh H50, vì `le_gatt.c:h50_on_nav` set `icon=payload[0]` và luôn xoá `turn`.

| H50 code | maneuver | turn_event | turn_side | turn_angle |
|---|---|---|---|---|
| 0x01 arrive | đến đích | 19 DESTINATION | 3 | — |
| 0x02 departLeft | xuất phát trái | 1 DEPART | 1 | — |
| 0x03 departRight | xuất phát phải | 1 DEPART | 2 | — |
| 0x04 departStraight | xuất phát thẳng | 1 DEPART | 3 | — |
| 0x05 endOfRoadLeft | cuối đường rẽ trái | 4 TURN | 1 | — |
| 0x06 endOfRoadRight | cuối đường rẽ phải | 4 TURN | 2 | — |
| 0x08 / 0x0A forkLeft/SlightLeft | nhánh trái | 9 FORK | 1 | — |
| 0x09 / 0x0B forkRight/SlightRight | nhánh phải | 9 FORK | 2 | — |
| 0x0C forkStraight | nhánh thẳng | 14 STRAIGHT | 3 | — |
| 0x0D / 0x0F mergeLeft/SlightLeft | nhập làn trái | 10 MERGE | 1 | — |
| 0x0E / 0x10 mergeRight/SlightRight | nhập làn phải | 10 MERGE | 2 | — |
| 0x11 mergeStraight | nhập làn thẳng | 14 STRAIGHT | 3 | — |
| 0x17 roundaboutLeft | vòng xuyến trái | 13 ROUNDABOUT | 2 | 270 |
| 0x18 roundaboutRight | vòng xuyến phải | 13 | 2 | 90 |
| 0x19 roundaboutSharpLeft | vx gắt trái | 13 | 2 | 225 |
| 0x1A roundaboutSharpRight | vx gắt phải | 13 | 2 | 135 |
| 0x1B roundaboutSlightLeft | vx chếch trái | 13 | 2 | 315 |
| 0x1C roundaboutSlightRight | vx chếch phải | 13 | 2 | 45 |
| 0x1D roundaboutStraight | vx thẳng | 13 | 2 | 0 |
| 0x1E roundaboutUturn | vx quay đầu | 13 | 2 | 180 |
| 0x1F turnLeft | rẽ trái | 4 TURN | 1 | — |
| 0x20 turnRight | rẽ phải | 4 TURN | 2 | — |
| 0x21 turnSharpLeft | rẽ gắt trái | 5 SHARP_TURN | 1 | — |
| 0x22 turnSharpRight | rẽ gắt phải | 5 SHARP_TURN | 2 | — |
| 0x23 turnSlightLeft | rẽ chếch trái | 3 SLIGHT_TURN | 1 | — |
| 0x24 turnSlightRight | rẽ chếch phải | 3 SLIGHT_TURN | 2 | — |
| 0x25 turnStraight | đi thẳng | 14 STRAIGHT | 3 | — |
| 0x27 uturn | quay đầu | 6 U_TURN | 1 (trái, RHT) | — |
| 0x28 roadIconLeft | (chung) trái | 4 TURN | 1 | — |
| 0x29 roadIconRight | (chung) phải | 4 TURN | 2 | — |
| 0x00 none / khác | — | 0 → fallback 14 thẳng | 3 | — |

`turn_event`/`turn_side` sau đó tra `kTurnIcons[event][side-1]` (hoặc `roundabout_icon(angle, side==1?0:1)` cho event 13) ra mã glyph HUD Mazda cuối cùng.

**Bug đã sửa 2026-12-14:** trước đó `vm_build_snap` chỉ map từ text `turn` (luôn rỗng ở nhánh H50) → luôn ra "đi thẳng" (event 14). Chuyến chạy thật xác nhận qua `vmcap.log`: observed `0x1F` (trái), `0x20` (phải), `0x25` (thẳng) với khoảng cách giảm dần 300→0 m. CarPlay/Google Maps dùng `vm_map_turn`/kTurnIcons (đường khác) nên luôn đúng.
