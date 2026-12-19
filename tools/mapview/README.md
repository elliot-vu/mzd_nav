# mapview — bản đồ debug matcher tốc độ + làn

Công cụ dev cục bộ: bấm lên bản đồ để xem engine khớp segment tốc độ và nút làn
thế nào. Backend gọi đúng `splim_match` / `lane_lookup_way` của engine qua
`splimd_host --query --stdin`.

## Yêu cầu
- `make host` (tạo `build/splimd_host`).
- Idx trong `installer/packages/nav/app/data/`: `vn_speed_hkt.idx` + `vn_lanes_hkt.idx` (mặc định),
  và `vn_speed_waze.idx` + `vn_lanes_waze.idx` nếu có. Nguồn nào thiếu 1 trong 2 file thì bị bỏ qua.

## Chạy
```
python3 -I tools/mapview/server.py        # từ gốc repo
```
Mở http://127.0.0.1:8787. Tuỳ chọn: `--port`, `--host-bin`, `--hkt-speed/--hkt-lanes`, `--waze-speed/--waze-lanes`.

## Cách dùng
- **2 điểm (có hướng)** (mặc định): bấm lần 1 = vị trí xe (A), lần 2 = điểm phía trước (B);
  hướng = bearing A→B.
- **1 điểm (không hướng)**: mỗi lần bấm match ngay, không có hướng.
- Chọn nguồn (hkt/waze) ở bảng góc phải; chi tiết hiện trong khung thông tin.

## Màu
- Xanh dương: way tốc độ khớp.
- Cam: way tại nút làn (seg300).
- Đỏ: nút làn (tooltip = số làn, khoảng cách, hướng từng làn trái→phải).
- Tím: vị trí xe (+ mũi tên hướng).

## Lưu ý
- Chỉ bind loopback (127.0.0.1), chỉ dùng khi dev. Không nhúng được thành artifact
  vì cần backend đọc idx. Trang cần Internet để tải Leaflet và tile OSM.
