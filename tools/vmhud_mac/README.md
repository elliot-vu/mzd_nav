# vmhud_mac - giả lập "VIETMAP HUD" trên macOS (BLE peripheral)

Mục đích: nghiên cứu giao thức trên thiết bị của chính bạn. Mac quảng bá BLE tên
"VIETMAP HUD" (mặc định quảng bá **FFE0 + FFF0**; FFE0 nhiều khả năng là service thật mà app quét), app Vietmap Live (iPhone) kết nối và mọi byte app ghi vào
bất kỳ characteristic nào (FFE1/FFE2/FFF1/FFF2) được log, kể cả byte thô không giải mã được (có giải mã khung, kiểm CRC). Khi app hỏi thông tin HUD (CMD 0x0E), Mac trả
`MODEL:..,HW:..,FW:..,PROTOCOL:..,OBDV:..,SID:..` qua notify trên characteristic đã subscribe (ưu tiên cùng service với nơi app ghi).

## Chạy
```
cd tools/vmhud_mac
swift vmhud.swift              # cần Xcode Command Line Tools
swift vmhud.swift --selftest   # tự kiểm tra, không cần Bluetooth
swift vmhud.swift --help
```
Tuỳ chọn: `--name`, `--model`, `--hw`, `--fw`, `--proto`, `--obdv`, `--sid`, `--reply-type 0x0E`,
`--reply-hdr c3|c5`, `--tail <16 hex>`, `--ack-hb`, `--log <file>`,
`--services ffe0,fff0` (mặc định; `--services fff0` = hành vi cũ), `--with-1804` (thêm service 1804 TX Power, 2A07 = 0).
Mỗi characteristic (FFE1/FFE2, FFF1/FFF2) đều bật read/write/writeWithoutResponse/notify vì chưa rõ vai trò.
`--cycle [GIÂY]` (mặc định 20; kèm `--start N`) xoay vòng 32 profile quảng bá (8 tên x 4 danh sách service), in `=== PROFILE n/32 ... ===`: cứ bấm **Thử lại** liên tục trên điện thoại, ghi lại số PROFILE đang hiện khi thiết bị xuất hiện; nếu nó hiện và kết nối thì xoay vòng tự dừng, giữ nguyên profile đó (log `CONNECTED during PROFILE n`).
Log ghi ra màn hình và `vmhud_log.txt` cạnh script. Dừng bằng Ctrl-C.

## Cấp quyền Bluetooth cho Terminal
Script chạy dưới Terminal nên **Terminal** phải có quyền Bluetooth:
System Settings > Privacy & Security > Bluetooth > bật Terminal (hoặc iTerm/VS Code nếu
dùng). Lần chạy đầu macOS sẽ hỏi quyền; nếu log báo `unauthorized`/`DENIED` thì bật tay rồi
chạy lại. Bluetooth của Mac phải bật.

## Kết nối với app
1. Chạy script, chờ log "Dang quang ba".
2. Trên iPhone mở Vietmap Live > màn hình kết nối HUD, quét và chọn thiết bị HUD. **Buộc thoát (force-quit) Vietmap Live trước khi quét lại** để app không dùng kết quả quét cũ.
3. Log phải hiện `SUBSCRIBE FFE1/FFF1`, rồi `WRITE FFE2/FFF2` (CMD 0x0E), `HUDInfo reply`, sau đó
   heartbeat CMD 2 mỗi ~7 giây.

**Nên đổi tên Mac có chứa "HUD" hoặc chạy `swift vmhud.swift --name HUD-H1X`** (LightBlue thấy "HUD-H1X" nhưng app chưa liệt kê, nên đã thêm FFE0).

Nếu không thấy thiết bị: iPhone có thể hiện tên máy Mac thay vì tên quảng bá. App chỉ nhận
thiết bị có tên (viết hoa) chứa "HUD", nên tạm đổi tên Mac có chứa "HUD" (System Settings >
General > Sharing hoặc About > Name, ví dụ "Mac HUD"), rồi tắt/bật lại Bluetooth (và đóng/mở
lại màn hình quét trong app).

## Kế hoạch test
1. **Kết nối**: ghép như trên, kiểm tra log có CMD 0x0E và heartbeat; nếu app báo kết nối
   thất bại, thử đổi `--model/--fw/--proto/--reply-type` hoặc `--reply-hdr`.
2. **Chạy tự do không có lộ trình** (free drive): đi bộ hoặc lái xe qua biển giới hạn tốc
   độ, hoặc dùng chế độ giả lập của app; theo dõi dòng `CAMERA type=.. dist=..m LIMIT=.. km/h`
   và `POSSIBLE SPEED LIMIT` trong log.
3. **Gửi lại** file `vmhud_log.txt`.
