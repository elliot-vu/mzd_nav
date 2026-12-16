# iphone_gps — giả lập GPS iPhone qua USB (test HUD CarPlay)

Dùng `pymobiledevice3` để "lái" Vietmap Live trên iPhone dọc một tuyến, test biển giới hạn tốc độ ngay tại bàn.

## Chuẩn bị
- `python3 -m pip install -U pymobiledevice3`
- iPhone: bật **Settings > Privacy & Security > Developer Mode**, cắm USB, bấm "Trust".
- Mount developer disk image: `pymobiledevice3 mounter auto-mount`
- **iOS 17+**: mở terminal khác chạy và giữ: `sudo pymobiledevice3 remote tunneld`.
  Script tự thêm `--tunnel ''` (hoặc `--tunnel UDID` nếu có `--udid`). iOS < 17: thêm `--no-tunnel`.

## Ví dụ (Hà Nội)
```
./fake_gps.py set 21.0285 105.8542
./fake_gps.py route 21.0285,105.8542 21.0330,105.8480 21.0400,105.8400 --speed 50 --loop
./fake_gps.py gpx track.gpx --speed-scale 2
./fake_gps.py nmea track.nmea        # cùng file đưa vào build/splimd_host --stdin
./fake_gps.py --dry --udid XXXX route ...   # chỉ in lệnh
```
`route`/`nmea`/`gpx` dùng GPX có timestamp + `simulate-location play`; Ctrl+C sẽ `clear`.

## Gỡ giả lập
`./fake_gps.py clear` — vị trí giả **giữ nguyên** cho tới khi `clear` hoặc khởi động lại iPhone.
