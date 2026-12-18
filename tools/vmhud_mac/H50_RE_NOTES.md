# Ghi chú RE giao thức H50 & DJBT trên Vietmap Live (`tools/vmhud_mac/`)

## Lấy capture H50 trên xe

Trong bộ cài USB, chọn **Save Logs** rồi lấy `logs/vmcap.log` và `logs/vmcap.log.1` nếu có. Shim ghi vào `/data_persist/btle_shim/vmcap.log` và xoay ở 2 MiB. Mỗi dòng có thời điểm nhận (Unix giây), mã lệnh, độ dài payload và toàn bộ payload dạng hex sau giải mã. Capture ghi cả handshake và lệnh chưa biết. Trong một kết nối, shim bỏ qua payload giống hệt lần đã ghi gần nhất của cùng mã lệnh. Thay đổi khoảng cách, lượt xóa làn và lượt gửi lại dữ liệu sau khi thay đổi đều có thể đối chiếu theo thứ tự dòng.

## Wire format iOS đã đối chiếu (2026-12-18)

Nguồn là `Runner.app/Frameworks/App.framework/App` trong bundle người dùng cung cấp, Vietmap Live 3.4.5 build 179397397. SHA-256 của Mach-O là `d20cc8a75e31657da54899f0ae8f5f8188e99503e3f974e26ada922783aca3da`. Các địa chỉ dưới đây là địa chỉ tĩnh trong Mach-O. Đối chiếu thêm với dữ liệu BLE app gửi trên `9ABC` từ [vmhud_log.txt](vmhud_log.txt).

Khung **app → HUD** sau giải mã AES-128-CBC có dạng `A6 6A | timestamp BE32 | padded_length BE16 | cmd | payload | 0D 0A | 00…`. Trường length tính toàn bộ khung đã làm tròn lên bội số 16. Hàm đóng khung `0x4babd4` ghi phần đệm bằng byte 0. Các ghi chú PKCS7 và handshake plaintext bên dưới thuộc lần điều tra trước. Trong capture, app gửi `FB → FC → 24` và chấp nhận phản hồi mã hóa từ bộ giả lập.

| CMD | Payload theo thứ tự byte | Serializer iOS |
|---|---|---|
| `02` | `limit_kmh, sticky_code_1, sticky_code_2, 01, utf8_byte_count, road_name_utf8…` | `0x4c6030` |
| `03` | Hai bản ghi cảnh báo sắp tới, mỗi bản ghi gồm `alert_code, distance_BE24, speed_limit`. Khi không có cảnh báo, capture ghi 10 byte 0. App chọn bảng mã theo model/firmware. | `0x4c528c` → `0x4c5374` |
| `04` | `remaining_distance_BE24, remaining_hours_mod_24, remaining_minutes_mod_60, progress_percent` | `0x4c4b20`, tên trường percent trong pool `0x43008` |
| `05` | `has_lanes, slot_count, slots[9]`. iOS 3.4.5 ghi `slot_count = 9` cho cả gói có làn lẫn gói trống. Nếu app có N làn, nó đặt mã vào các ô liên tiếp bắt đầu tại `slots[(9-N)/2]` (chia lấy phần nguyên). Mẫu trống là `00 09` và 9 byte 0. | `0x4c4850` |
| `06` | `maneuver_code, distance_to_maneuver_BE24, 01, utf8_byte_count, instruction_utf8…`. Khoảng cách tính bằng mét. Mẫu xóa chỉ đường là `00 00 00 00 01 00`. | `0x4c4f04` |
| `08` | Một byte chế độ hiển thị. Khi có điều hướng, app gửi `03`. Khi xóa điều hướng, app gửi giá trị `H50LeftType` hiện tại. Capture ghi `01` lúc chờ và `03` trước các gói rẽ phải. | `0x4c3f58`, đặt trạng thái ở `0x12b3f48` và `0x12b4938` |

Ở `0x12b4938`, app lấy câu chỉ đường và enum thao tác từ hai đầu vào riêng rồi mới đóng gói. Capture có `20 00 00 C8 01 18 …`, tức icon `turnRight`, 200 m, và 24 byte UTF-8 “Chếch sang bên phải”. CMU chọn glyph theo enum `0x20` (rẽ phải) và dùng chuỗi UTF-8 để hiển thị. Tên đường hiện tại nằm ở `02`.

`06` kết thúc ngay sau chuỗi UTF-8. Mã thao tác chọn loại icon vòng xuyến, còn góc hình học và số thứ tự lối ra không có trường riêng. Xem [bảng glyph Mazda](#h50-direction-codes-cmd-0x06-payload0) bên dưới.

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

Dịch vụ BLE chuyển 9 ô hướng H50 sang HUD sender qua trường `h50_lanes`. HUD sender chuyển các ô thành dữ liệu hiển thị và ưu tiên làn H50 hợp lệ hơn làn từ SPLIM, độc lập với nguồn mũi tên chỉ đường. Bộ chuyển đổi bỏ các ô zero ngoài cùng (không thể phân biệt phần đệm với hướng chưa biết ở hai đầu), giữ thứ tự và ô zero ở giữa. HUD tô các làn cho phép thao tác H50 hiện tại; khi không xác định được hướng phù hợp, HUD hiện các làn ở trạng thái trung tính. HUD hiện tối đa 7 làn. Gói xóa làn, gói xóa chỉ đường hoặc mất kết nối trả quyền hiển thị về nguồn làn SPLIM nếu có.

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

## H50 direction codes (CMD 0x06 payload[0])

Đối chiếu lại trên iOS 3.4.5. Hàm `0x12b4a0c` lập bảng chuyển đổi bằng pool `0x10ac98–0x10aec0`. Ba kiểu `arrive_left`, `arrive_right` và `arrive_straight` cùng lấy đối tượng mã `0x01` ở pool `0x10acd0`. Hàm `0x4c4fe0` đọc giá trị enum để đặt vào byte đầu payload `0x06`. Bảng byte khớp với kết quả Blutter trước đây trên Android 3.4.5.

Riêng `0x19`, hai lệnh tại `0x12b4dfc` và `0x12b4e10` nạp cặp key/value của bảng từ `pp+0x10ae68` và `pp+0x10ae70`. Key enum `VFc` có chuỗi `roundabout_sharp_left` và index nội bộ `0x1f`. Value enum `zHc` có trường mã `0x19` ở offset đối tượng `0x18` (`0x17` khi đọc từ con trỏ Dart có tag). Serializer đọc trường mã này tại `0x4c4fe0` để ghi `payload[0]`. IPA có asset `direction_roundabout_sharp_left.png` trong cả hai bộ giao diện sáng và tối.

Ảnh `direction_roundabout_left.png` và `direction_roundabout_right.png` trong `flutter_assets/lib/assets/hud/directions/light/` vẽ mũi tên ra trái và phải tương ứng. Capture trên xe ghi mã "roundabout_right" (`0x18`) ở 500 m trong lúc người lái nhớ bản đồ chỉ lối ra trái. Payload chứa đủ 28 byte chữ mà app gửi, kết thúc ở “Tại vòng xuyến, đi the”. Ảnh đi kèm xác nhận hình của icon, còn lối ra trên tuyến này chưa xác minh được từ log. HUD dùng glyph Mazda 46 cho `0x17` (trái) và 40 cho `0x18` (phải), theo mã H50 nhận được. `road_icon_left.png` và `road_icon_right.png` trong `flutter_assets/lib/assets/hud/` vẽ ghim vị trí bên đường. Mazda dùng glyph điểm đến cùng phía 33/34 để biểu diễn gần nhất.

### Vì sao bản đồ và H50 có thể chọn hướng khác nhau

Trong nhánh route kiểu Mapbox của app iOS, `PrimaryRouteProgress` mang ba giá trị dùng để chọn icon H50. Hàm dựng progress ghi `modifier` vào offset `0x1f` từ maneuver của step (`0x1d2bb8–0x1d2cd4`), `degrees` vào offset `0x3f` từ `bannerInstructions[].primary.degrees` (`0x1d2a64–0x1d2d00`), và `exits` vào offset `0x4f` bằng cách parse **chuỗi `step.exits`** thành số nguyên (`0x1d2be8–0x1d2d10`). Tên các trường tương ứng được đối chiếu với `PrimaryRouteProgress.toString` tại `0xe7bbc0`, `MapboxStep.toString` tại `0xe7d5b0` và parser thuộc tính banner tại `0x1c5708`.

- Nhánh H50 lấy `primary.degrees` từ banner đầu tiên của step (`0x1d2abc` gọi hàm lấy phần tử đầu hoặc null ở `0xf9c6c`, rồi đọc primary và degrees tại `0x1d2ad0–0x1d2ae4`). Nó dựng tên ảnh từ `type` và `modifier`. Với loại vòng xuyến/rotary, app chỉ thay hậu tố bằng bảng góc khi `degrees > 0` **và** `PrimaryRouteProgress.exits > 0` (`0x1706888–0x1706974`). `step.exits` thiếu, parse lỗi hoặc cho số không dương khiến H50 giữ `modifier` gốc. Hàm `0x5ed4b4` đổi tên ảnh thành enum, chuẩn hóa `rotary` thành `roundabout`, rồi bảng tại `0x12b4a0c` cho mã H50.
- Bảng góc `SWt` tại `0x1fab8c` dùng chuỗi `uturn, sharp_right, right, slight_right, straight, slight_left, left, sharp_left, uturn`. Vòng lặp tại `0x170684c` chọn hậu tố `right` khi (80° < góc < 100°), ra `0x18`, và `left` khi (260° < góc < 280°), ra `0x17`. Giá trị `degrees` của app dùng mốc 180° cho hướng đi thẳng qua vòng xuyến.
- Nhánh dựng icon bản đồ duyệt các `primary` trong `step.bannerInstructions`, giữ góc khác null gặp sau cùng và đổi thành số nguyên (`0x1f9754–0x1f97cc`, `0x1f991c–0x1f9980`). Nó truyền giá trị đó qua đối số `dnv` tại `0x1f989c`. Hàm tạo closure `0x1573534` lưu `dnv` vào context ở `+0x27` (`0x1573560–0x157358c`, `0x1573604–0x1573608`). Nhánh icon vòng xuyến `0x1fa088` đọc góc từ context này (`0x1fa164–0x1fa184`), kiểm tra khác `-1`, rồi đổi góc nguyên thành Double qua `0x15083b8` trước khi tra cùng bảng `SWt`. Trường `step.maneuver.exit` là trường khác, được parser ghi ở offset `+0x37` của đối tượng maneuver tại `0x1c5378`.

Hai trường hợp tái tạo được từ điều kiện trong mã app. Nếu hai nhánh cùng lấy góc 270°, nhưng `step.exits` thiếu và `modifier = right`, bản đồ chọn trái, H50 giữ phải và gửi `0x18`. Nếu cùng step có hai banner lần lượt 90° và 270°, với `step.exits` dương, H50 dùng banner đầu ra `0x18`, còn bản đồ dùng góc sau ra trái. Với cùng góc hợp lệ 270° và `step.exits` dương, nhánh H50 sẽ gửi `0x17`.

`/Volumes/SANDISK/logs/vmcap.log` có 15 khung CMD `06`. Sáu khung vòng xuyến đều có payload giống từng byte (`0x18`, 500 m, cùng 28 byte câu chỉ dẫn), gồm khung tại giây 78 ở dòng 83. Các khung không giữ `modifier`, `step.exits` hay danh sách banner. Bản sao dữ liệu app có sẵn được lấy ngày 15/12, trước log trên xe ngày 18/12. Chưa có dữ liệu route đúng chuyến để xác định trường hợp nào đã chạy.

#### Kiểu dữ liệu của `exits` và `degrees` trong IPA

- Parser `MapboxStep` đọc đúng khóa cấp step `exits` ở `0x1c47d8`, kiểm tra kiểu `String?` tại `0x1c4818`, rồi lưu đối tượng ở `+0x3f` tại `0x1c4f40`. Giá trị JSON dạng chuỗi như `"3"` được parse tiếp khi tạo progress tại `0x1d2be8–0x1d2c00`. Giá trị JSON dạng số như `3` đi qua kiểm tra kiểu; mã parser tại đây không ép số thành chuỗi.
- `maneuver.exit` do parser khác đọc ở `0x1c52c4` và lưu tại `0x1c5378`. Nhánh tạo progress lấy `step.exits` trực tiếp, không đọc `maneuver.exit` để điền thay. Vì vậy, một step có `"maneuver":{"exit":3}` nhưng thiếu `"exits":"3"` vẫn có thể giữ `modifier` cho H50.
- Parser của `bannerInstructions[].primary` đọc khóa `degrees` ở `0x1c5838`, kiểm tra kiểu `num?` và lưu tại `+0x1f` ở `0x1c5a0c`. H50 nhận góc đã đổi thành Double khi tạo progress, còn nhánh icon bản đồ đổi góc banner sang số nguyên trước khi tra bảng. Với giá trị 90° hoặc 270°, khác biệt kiểu số không làm đổi hướng.
- IPA còn có nhánh dựng map dữ liệu step từ một mô hình tuyến nội bộ (`0x1c9560 → 0x1c9c38`). Nhánh này đưa cùng trường lối ra vào `maneuver.exit` và, với maneuver loại vòng xuyến, ghi thêm `step.exits` dạng chuỗi nếu có giá trị (`0x1c9f88–0x1ca07c`). Nó dựng danh sách một banner (`0x1ca350–0x1ca3cc`) với `primary.degrees = null` (`0x1ca5fc–0x1ca604`). Nếu dữ liệu đi qua đúng nhánh dựng này và không được bổ sung góc sau đó, H50 phải chọn theo `modifier`. Capture BLE chưa xác định được tuyến đi qua nhánh dựng nào.

#### Nguồn giá trị `bannerInstructions[].primary.degrees`

Đối chiếu các tham chiếu trực tiếp tới khóa `degrees` (`pp+0x16040`) và `bannerInstructions` (`pp+0x15f08`) trong Dart AOT của IPA 3.4.5.

| Nhánh | Cách xử lý giá trị góc |
|---|---|
| Parser route kiểu Mapbox | Đọc mảng `bannerInstructions` tại `0x1c4b1c`, đọc `primary` tại `0x1c54f4–0x1c5564`, rồi đọc `degrees` từ map đầu vào tại `0x1c5838` và gán vào model tại `0x1c5a0c`. Parser giữ giá trị số có sẵn trong JSON đầu vào. |
| Parser route thứ hai | Đọc mảng banner tại `0x144ac50` và trường `degrees` tại `0x144b464`. Giá trị đọc được được lưu vào đối tượng tại `0x144b620`. Serializer tương ứng đọc trường này tại `0xf7aa60` và chép vào map tại `0xf7aa64`. |
| Dựng banner từ mô hình tuyến nội bộ | Gán trực tiếp `null` cho khóa `degrees` tại `0x1ca604`. |
| Nhánh dựng banner khác trong `0x13537xx` | Gán trực tiếp `null` tại `0x13537e0`. |
| Xuất model sang map hoặc log | `0x1a3474–0x1a3480` đọc lại trường trong model banner. `0x1d3144–0x1d3158` xuất giá trị đã có trong `PrimaryRouteProgress`. |

Trong các nhánh Dart đã rà, giá trị góc khác null đến từ dữ liệu route đầu vào. Chưa thấy nhánh tự tính góc từ geometry, `bearing_before`/`bearing_after`, hay `maneuver.exit` để điền vào banner còn thiếu. Với luồng Vietmap online, điểm tạo request `POST /v20/place/Route` nằm ở `0x155cfe0–0x155d030`; static RE không xác nhận nội dung phản hồi của chuyến trong log.

Trong luồng online này, `0x155cb08` gọi hàm gửi request `0x155cf30`. Sau khi nhận kết quả, `0x155cc44` chuyển dữ liệu phản hồi sang `0x155cd2c`. Hàm đó xử lý payload bằng callback `0x1c7e10`, rồi gọi `0x1c7b74` để lấy map có khóa `routes`. Nếu map bọc trong `data`, hàm đi xuống lớp đó (`0x1c7cb4`, `0x1c7d04–0x1c7d44`). Dữ liệu route kiểu Mapbox hỗ trợ trường tùy chọn `routes[].legs[].steps[].bannerInstructions[].primary.degrees` dưới dạng số. IPA chứng minh client đọc trường khi có trong payload. Chưa tìm được response thực của endpoint này trong các capture có sẵn để xác nhận backend đã điền trường. Tài liệu [Route v4 công khai](https://maps.vietmap.vn/docs/map-api/route-version/route-v4/) mô tả endpoint riêng `GET /api/route/v4`, với cấu trúc `paths[].instructions`.

### Lấy góc để gửi sang Mazda

- Điểm đọc trực tiếp từ nhánh icon bản đồ là `App+0x1fa434`. Ở đây `x0` là đối tượng Dart `Double` chứa góc đã chọn; lệnh `ldur d0, [x0, #7]` đọc giá trị trước khi tra bảng hình vòng xuyến. Nhánh này bỏ qua giá trị `-1`. Để lấy số liệu cùng thời điểm app chuẩn bị gửi H50, điểm `App+0x170647c` có `PrimaryRouteProgress` trong `x3`. Trường `x3+0x3f` trỏ tới `Double` nullable, còn khoảng cách tới thao tác ở `x3+0x27`. Hai điểm này nằm trong vùng mã Dart giống từng byte giữa IPA và bản PlayCover cài trên Mac.
- Có điểm đọc native ổn định theo selector khi chạy CarPlay: `-[CarPlayMethodChannel2 setCarManeuverManeuver:error:]` tại `0x46940` trong `vietmap_live_navigation_plugin.framework`. Đối số `FLTCarPlayCarManeuver_Args` có getter `degrees` tại `0x86d0`. Phiên bản này gán ảnh cho `CPManeuver` tại `0x46290`. Hàm `toCPManeuver` không đọc `degrees` để đặt góc riêng vào maneuver. Cần đọc đối số trước bước dựng `CPManeuver` nếu dùng đường này.
- Đổi hệ quy chiếu bằng `turn_angle = 180 - degrees` theo modulo 360, với event `13` và side `2` cho Việt Nam. Mazda đã có trường `turn_angle` trong giao diện nội bộ và chọn glyph theo bước 30°. Chạy `build_msg1()` trên host cho `degrees=90/180/270` lần lượt ra glyph `40/43/46`. Góc `270°` tương ứng lối ra 9 giờ, góc HUD `-90°`, glyph `46`.
- H50 stock vẫn chỉ gửi mã thao tác và câu chỉ dẫn. Để sử dụng giá trị góc trên CMU, cần lấy nó trên thiết bị chạy Vietmap rồi ghép vào cùng snapshot của thao tác, qua kênh riêng hoặc nguồn điều hướng cung cấp `turn_angle`. Endpoint HUD hiện tại chỉ lắng nghe loopback trên CMU. Chưa có capture runtime của góc ở chuyến 500 m và chưa có cầu nối gửi góc từ thiết bị sang xe.

### Kiểm tra trường góc trên dây BLE

Hàm `0x12b4938` tạo model chỉ đường với ba trường: khoảng cách ở `+0x07`, chuỗi ở `+0x0f` và enum H50 ở `+0x17` (`0x12b4998–0x12b49a8`). Nó giữ kết quả sau khi đã chọn icon. Giá trị `degrees` từ `PrimaryRouteProgress` không vào model. Serializer `0x4c4f04` ghi enum vào byte đầu (`0x4c4fe0–0x4c5010`), ghi khoảng cách BE24 (`0x4c5038–0x4c5088`), ghi Dart Smi `2` tức byte literal `01` (`0x4c50f8–0x4c50fc`), rồi ghi độ dài và toàn bộ chuỗi UTF-8 (`0x4c5100–0x4c51b0`). Đến `0x4c51c0`, builder chung đóng khung `06` với CRLF và đệm zero. Không có byte tùy chọn sau text.

Capture tại giây `78` bắt đầu bằng `18 00 01 F4 01 1C`. Đây là mã `0x18`, 500 mét, literal `01` và đúng 28 byte UTF-8. Toàn bộ 15 payload `06` trong bộ log này đều khớp `payload_len = 6 + utf8_byte_count` và byte thứ năm đều bằng `01`.

Rà các closure điều hướng ở `0x4c4620` và các điểm gọi trực tiếp builder `0x4babd4` trong Dart AOT của iOS 3.4.5. Các lệnh đi cùng `06` gồm `02` tốc độ/tên đường, `03` cảnh báo, `04` hành trình còn lại, `05` làn, `08` chế độ hiển thị và `50` tốc độ GPS (`0x12b6238`). `07` là luồng gửi ảnh, có điểm đóng gói riêng ở `0x4bb8f8` và `0x165fce0`. Capture này không có lệnh `07`. Không tìm thấy lệnh gửi góc số trong luồng điều hướng H50 đã rà. Thông tin gần nhất trên dây là loại mũi tên đã được lượng tử hóa trong enum `06`.

#### Từ trường `degrees` đến characteristic H50

1. Dart đọc góc `Double` tại `App+0x17064ac–0x17064c8` và tính chỉ số vùng góc tại `0x1706820–0x1706874`. Với loại vòng xuyến và điều kiện `degrees > 0 && parsed_exits > 0`, app lấy hậu tố từ `SWt` và dựng tên ảnh (`0x1706888–0x1706974`). Khi điều kiện góc không đạt, nó lấy tên ảnh đã dựng từ `modifier` tại `0x1706988`.
2. `0x1706ac0` gọi `0x5ed4b4` để đổi tên ảnh thành enum icon `VFc`. Hàm này bỏ tiền tố `direction_`, bỏ đuôi `.png` và chuẩn hóa `rotary` thành `roundabout`. Lời gọi tại `0x1706ae0` đưa enum, câu chỉ dẫn, tên đường và khoảng cách qua dispatcher `0x5ed440`. Với H50, đích là `0x12b4938` (dispatch table slot 10071). Hàm này gọi bảng `0x12b4a0c` để đổi `VFc` sang enum mã BLE `zHc`, rồi lưu vào model tại `0x12b49a8`.
3. Serializer `0x4c4f04` lấy mã `zHc` ở `0x4c4fe0` và đặt vào byte `0` của payload `06`. Builder đóng khung tại `0x4c51c0` và đưa khung vào hàng đợi tại `0x4c5224`. Nhánh gửi qua Flutter method channel gọi `sendBytesData` tại `0x4ba40c–0x4ba418`.
4. Trong binary native của `vietmap_hud_sdk.framework`, handler chuyển `FlutterStandardTypedData` thành `Data` và chuyển vào `sendBytesData(data:)` (`0x24268–0x24298`). Nhánh H50 ở `0x24ef0–0x24f30` giữ nguyên byte và gọi CoreBluetooth `writeValue:forCharacteristic:type:` một lần, với phản hồi. Characteristic ghi là `9ABC` trong service `FFFF`. Nhánh discovery lưu characteristic ghi tại `0x29230` sau khi so UUID ở `0x292c8–0x292f0`. Characteristic `1234` bật notify tại `0x29354`. Các địa chỉ native là offset trong Mach-O của SDK.

Với góc trong miền 0–360° của Vietmap, khi qua điều kiện ở bước 1, ranh giới vùng góc trong IPA cho các mã sau. Dấu ngoặc vuông bao gồm đầu mút.

| `degrees` | Hậu tố | `payload[0]` |
|---|---|---|
| (0°, 10°) hoặc (350°, 360°] | `uturn` | `0x1E` |
| [10°, 80°] | `sharp_right` | `0x1A` |
| (80°, 100°) | `right` | `0x18` |
| [100°, 170°] | `slight_right` | `0x1C` |
| (170°, 190°) | `straight` | `0x1D` |
| [190°, 260°] | `slight_left` | `0x1B` |
| (260°, 280°) | `left` | `0x17` |
| [280°, 350°] | `sharp_left` | `0x19` |

Ví dụ với `degrees = 270`, `parsed_exits = 3`, khoảng cách 500 m và cùng chuỗi 28 byte như trong log, payload sẽ bắt đầu `17 00 01 F4 01 1C`. Gói thực ghi `18 00 01 F4 01 1C`, khớp với cả trường hợp góc dùng để tra nằm trong (80°, 100°) và trường hợp app giữ `modifier = right`.

#### Dấu vết chọn góc hoặc modifier trong các gói H50 khác

Nhánh lấy hậu tố theo góc và nhánh giữ tên ảnh theo modifier hội tụ tại `App+0x170698c`. Sau đó cùng gọi `0x5ed440` tại `0x1706ae0` với enum icon, câu chỉ dẫn, tên đường và khoảng cách. Lời gọi tiếp theo tại `0x1706aec` chỉ truyền đối tượng giao thức. Không có đối số ghi lại nhánh đã chọn. Serializer `0x4c4f04` đưa cả hai kết quả qua cùng khóa chống gửi trùng `directionInfo` tại `0x4c51d0–0x4c51dc`.

- `02`, `03`, `04`, `05` và `08` lần lượt mang tên đường/tốc độ, cảnh báo, hành trình còn lại, mã làn và chế độ hiển thị. Bộ tạo từng payload lấy các trường tương ứng của giao thức, không nhận cờ từ nhánh chọn icon. Mã làn có thể gợi ý hướng của làn nhưng không xác định nhánh chọn icon hay thứ tự lối ra đã dùng.
- `07` đóng gói mảnh ảnh tại `0x4bb8f8` hoặc `0x165fce0`. Luồng này chuyển dữ liệu ảnh và thông tin mảnh, không có trường báo icon được chọn theo góc hay modifier. `50` là tốc độ GPS.
- Trong `vmcap.log`, ngoài các lệnh điều hướng trên còn có `23` payload rỗng (`0x12b8f4c`), và `0A`, `0D`, `A1` từ hàm cấu hình HUD `0x12af5c4` (độ sáng, hệ số hiệu chỉnh tốc độ GPS và âm lượng tương ứng). Capture có 6 payload vòng xuyến giống nhau, đều `0x18` ở 500 m. Không có khung `07` hoặc `50` trong capture này.

Ví dụ, với cùng trạng thái HUD, khoảng cách và text, `degrees=90` cùng `parsed_exits=3` và `degrees=270` cùng `parsed_exits=null, modifier=right` đều tạo một enum `roundabout_right`. Các byte của CMD `06` giống nhau. Để quan sát trực tiếp nhánh đã chạy, điểm quyết định nằm tại `0x1706888–0x1706898` trong app.

#### Capture trên iPhone ngày 18/12 lúc 15:35

Vietmap Live iOS 3.4.5 build 179397397 nhận vị trí mô phỏng `21.046074, 105.802790` qua `VMLocationEngine`. Hook Frida chỉ đọc dữ liệu. Cùng phiên hướng dẫn, trace ở `0x170647c` đọc `type=roundabout`, `modifier=right`, `degrees=296`, `PrimaryRouteProgress.exits=null` và khoảng cách 300 m. Nhánh fallback tại `0x1706988` nhận giá trị exits đã chuẩn hóa thành 0, còn nhánh vẽ bản đồ đọc 296° ở `0x1fa434`. Serializer tại `0x4c4fe0` cho `0x18`; dongle USB cũng nhận đúng CMD `06` với `0x18`, 300 m và text “Tại vòng xuyến, đi the” lúc 15:35:12.628. Theo bảng góc, 296° thuộc vùng `sharp_left` (`0x19`) khi điều kiện về exits đạt.

Capture này xác nhận app đã bỏ góc và giữ modifier ở lần chạy 300 m. Hook đọc `exits` sau parse, chưa thấy giá trị JSON gốc để phân biệt trường bị thiếu với chuỗi không parse được. Capture BLE 500 m trước đó vẫn thiếu dữ liệu nội bộ của app.

Trong SDK này, điểm gọi trực tiếp `writeValue:forCharacteristic:type:` còn lại ở `0xb8b0` thuộc block của `-[DJBTManager sendResultData:]`. Nó ghi một lát cắt của `currentSendingData` và được dùng cho nhánh DJBT. Đây là phạm vi đối chiếu các điểm ghi trực tiếp trong SDK HUD của IPA 3.4.5.

### Bảng ánh xạ đầy đủ trong IPA 3.4.5

Bảng gồm 36 khóa enum `VFc` và mã enum H50 `zHc` mà hàm `App+0x12b4a0c` nạp từ object pool. Mã hex là byte `payload[0]` của CMD `0x06`. Dòng `0x00` là giá trị mặc định mà hàm trả về khi tra bảng không có kết quả (`App+0x12b4f18–0x12b4f1c`). Cột glyph ghi kết quả ở phía HUD khi gọi `build_msg1().icon` sau `vm_build_snap()`.

| Mã BLE | Tên trong IPA | Pool khóa | Pool mã | Glyph Mazda |
|---|---|---|---|---:|
| `0x00` | Mặc định (none) | — | `pp+0x43010` | 0 |
| `0x01` | `arrive_left` | `pp+0x10acc8` | `pp+0x10acd0` | 8 |
| `0x01` | `arrive_right` | `pp+0x10acd8` | `pp+0x10acd0` | 8 |
| `0x01` | `arrive_straight` | `pp+0x10ace0` | `pp+0x10acd0` | 8 |
| `0x02` | `depart_left` | `pp+0x10ac98` | `pp+0x10aca0` | 35 |
| `0x03` | `depart_right` | `pp+0x10aca8` | `pp+0x10acb0` | 36 |
| `0x04` | `depart_straight` | `pp+0x10acb8` | `pp+0x10acc0` | 12 |
| `0x05` | `end_of_road_left` | `pp+0x10ad88` | `pp+0x10ad90` | 2 |
| `0x06` | `end_of_road_right` | `pp+0x10ad98` | `pp+0x10ada0` | 3 |
| `0x08` | `fork_left` | `pp+0x10ace8` | `pp+0x10acf0` | 15 |
| `0x09` | `fork_right` | `pp+0x10ad08` | `pp+0x10ad10` | 14 |
| `0x0A` | `fork_slight_left` | `pp+0x10acf8` | `pp+0x10ad00` | 15 |
| `0x0B` | `fork_slight_right` | `pp+0x10ad18` | `pp+0x10ad20` | 14 |
| `0x0C` | `fork_straight` | `pp+0x10ad28` | `pp+0x10ad30` | 1 |
| `0x0D` | `merge_left` | `pp+0x10ad38` | `pp+0x10ad40` | 16 |
| `0x0E` | `merge_right` | `pp+0x10ad58` | `pp+0x10ad60` | 17 |
| `0x0F` | `merge_slight_left` | `pp+0x10ad48` | `pp+0x10ad50` | 16 |
| `0x10` | `merge_slight_right` | `pp+0x10ad68` | `pp+0x10ad70` | 17 |
| `0x11` | `merge_straight` | `pp+0x10ad78` | `pp+0x10ad80` | 1 |
| `0x17` | `roundabout_left` | `pp+0x10ae48` | `pp+0x10ae50` | 46 |
| `0x18` | `roundabout_right` | `pp+0x10ae78` | `pp+0x10ae80` | 40 |
| `0x19` | `roundabout_sharp_left` | `pp+0x10ae68` | `pp+0x10ae70` | 48 |
| `0x1A` | `roundabout_sharp_right` | `pp+0x10ae98` | `pp+0x10aea0` | 39 |
| `0x1B` | `roundabout_slight_left` | `pp+0x10ae58` | `pp+0x10ae60` | 45 |
| `0x1C` | `roundabout_slight_right` | `pp+0x10ae88` | `pp+0x10ae90` | 42 |
| `0x1D` | `roundabout_straight` | `pp+0x10aea8` | `pp+0x10aeb0` | 43 |
| `0x1E` | `roundabout_uturn` | `pp+0x10aeb8` | `pp+0x10aec0` | 37 |
| `0x1F` | `turn_left` | `pp+0x10adc8` | `pp+0x10add0` | 2 |
| `0x20` | `turn_right` | `pp+0x10adf8` | `pp+0x10ae00` | 3 |
| `0x21` | `turn_sharp_left` | `pp+0x10ade8` | `pp+0x10adf0` | 11 |
| `0x22` | `turn_sharp_right` | `pp+0x10ae18` | `pp+0x10ae20` | 9 |
| `0x23` | `turn_slight_left` | `pp+0x10add8` | `pp+0x10ade0` | 4 |
| `0x24` | `turn_slight_right` | `pp+0x10ae08` | `pp+0x10ae10` | 5 |
| `0x25` | `turn_straight` | `pp+0x10ae28` | `pp+0x10ae30` | 1 |
| `0x27` | `uturn` | `pp+0x10ae38` | `pp+0x10ae40` | 13 |
| `0x28` | `roadIconLeft` | `pp+0x10ada8` | `pp+0x10adb0` | 33 |
| `0x29` | `roadIconRight` | `pp+0x10adb8` | `pp+0x10adc0` | 34 |

Các mã `0x07`, `0x12–0x16` và `0x26` không xuất hiện trong bảng ánh xạ này.

Verified: 6 empirical codes (0x1F left, 0x20 right, 0x25 straight, 0x27 uturn, 0x00 none, 0x06) all match.

### Đối chiếu với binary Mazda trong `mzd_map_hud_full`

Phân tích tĩnh hai ELF ARM trong bộ cài, địa chỉ bên dưới là địa chỉ ảo ELF.

- `vietmap-ble-radio/vietmap-h50` chuyển payload CMD `06` đã giải mã vào parser `0x14198` từ `0x13d80–0x13d94`. Parser yêu cầu đúng `6 + payload[5]` byte và đọc mã hướng, khoảng cách BE24, byte đơn vị và chuỗi chỉ dẫn. Đường ghi `h50-route.state` ở `0x13ae0–0x13b48` giữ khoảng cách ở `+0x0c`, mã hướng ở `+0x10`, đơn vị ở `+0x11` và chuỗi ở `+0x14`. Hai byte `+0x12..+0x13` được ghi zero. Bản ghi dài 276 byte và không có trường góc.
- `cp-hud-mod/libpatch-blmjcicarplay.so` đọc bản ghi ở `0x5084`. Nhánh BLE tại `0x452c–0x4560` dùng mã hướng trừ 1 làm chỉ số cho ba bảng tại `0x6db0` (góc), `0x6d0c` (event) và `0x6c68` (side). Mọi mã vòng xuyến dùng event 13, side 2. Hàm tại `0x5720–0x578c` chọn glyph theo `(180 - góc) mod 360` rồi làm tròn theo bước 30°.
- Nhánh CarPlay đọc góc ở offset `+0x346` của bản tin guidance đã giải mã `0x8059` dài ít nhất 840 byte. Lệnh `ldrsh` tại `0x3a00` đọc số nguyên LE 16 bit có dấu, rồi chuẩn hóa theo modulo 360. Trường này tương ứng với `junctionElementExitAngle` trong `cphud/nav.cpp`. Chưa xác minh Vietmap điền góc này khi chạy CarPlay.

| Mã H50 | Góc gán cứng trong bộ Mazda | Glyph của bộ Mazda |
|---|---:|---:|
| 0x17 | −90° | 46 |
| 0x18 | +90° | 40 |
| 0x19 | −135° | 48 |
| 0x1A | +135° | 39 |
| 0x1B | −45° | 45 |
| 0x1C | +45° | 42 |
| 0x1D | 0° | 43 |
| 0x1E | 180° | 37 |

Với gói `0x18` ở 500 m trong log, bảng của bộ Mazda cho glyph 40 (3 giờ). Lối ra 9 giờ tương ứng góc −90° và glyph 46. Giá trị +90° trong nhánh BLE đến từ bảng của Mazda.
