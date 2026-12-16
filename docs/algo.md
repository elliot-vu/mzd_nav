# Thuật toán match tốc độ + dẫn làn (splimd)

## 1. Dữ liệu (`build_index.py`)

- Mỗi feature GeoJSON = 1 way: `fwd/revMaxSpeed`, geometry LineString, tuỳ chọn `fwd/revLanes` `{node, lane_count, lanes[].directions}`. Bỏ qua `turns`/`to_segment` (không routing, chỉ hiện tốc độ + làn).
- **Speed → VNSL (ver 1)**: các segment với trường `way` = gid tuần tự theo feature (dùng chung cho lanes).
- **Lanes → VNLN ver 3**:
  - Bảng node 28 B: `{lat_e7, lon_e7, bearing_deci (hướng đi VÀO nút), lane_count 2..16, dirs[16]}`.
  - Bảng way-attach 12 B: `{way, fwd_node, rev_node}` sắp tăng theo way (binary search); node ref = -1 hoặc chỉ số node.
- `dirs` bitmask:

| bit | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 |
|---|---|---|---|---|---|---|---|---|
| ý nghĩa | thẳng | trái | phải | chếch trái | chếch phải | quay đầu | gắt trái | gắt phải |

  Ví dụ `0x05` = thẳng + phải.

## 2. Cổng kết nối 300 m (lúc build — chống đường song song)

- Mỗi lane node đi **lùi** qua các way chung đầu mút geometry, với bearing liên tục (|Δ| ≤ ~35°), tích luỹ tối đa 300 m; gán node vào MỌI (way, chiều) thượng nguồn nối thẳng cùng chiều.
- Chỉ suy từ đầu mút chung của geometry, KHÔNG dùng `turns`/`to_segment`.
- Kết quả: một node làn chỉ "thuộc về" đúng nhánh nối thẳng tới nó, không dính sang đường song song cạnh bên.

## 3. Runtime (thread engine, mỗi fix GPS)

a. `splim_match` trên idx speed của `gate_speed_src(source)` (waze→waze, hkt→hkt, vietmap→hkt) → trả `(value, mode, way=gid khớp)`. Map-match không gian theo lưới ô + hysteresis dính segment.

b. Nếu có way khớp và hướng đáng tin (có course và tốc độ ≥ ngưỡng): `lane_lookup_way(way, lat, lon, heading)` — binary search way → thử cả `fwd_node` và `rev_node`, chọn node nằm PHÍA TRƯỚC trong tầm và cùng hướng đi; node ngược chiều nằm sau bị loại (nên không cần cờ chiều). Trả hint `{lane_count, dirs, distance_m}`.

c. Publish:
   - Speed: waze/hkt đẩy value của matcher lên HUD; vietmap KHÔNG đẩy (BLE `vmhud_rx` sở hữu giá trị), matcher chỉ để lấy way gate làn.
   - Lane hint publish qua slot có mutex; stale > 3 s → ẩn. `hud_send` gửi `SetRecommLaneReq` (D-Bus thô) ngay sau Msg2; mất hint/Off → gửi 0 làn.
   - Ẩn/hiện biển: chỉ hiện khi 5 ≤ limit ≤ 200; giá trị cũ > 8 s → ẩn.

## 4. Ghép nguồn

| source | idx speed (match) | idx lanes | speed publish |
|---|---|---|---|
| waze | `vn_speed_waze.idx` | `vn_lanes_waze.idx` | matcher |
| hkt | `vn_speed_hkt.idx` | `vn_lanes_hkt.idx` | matcher |
| vietmap | `vn_speed_hkt.idx` (CHỈ để lấy way gate làn) | `vn_lanes_hkt.idx` | BLE Vietmap |

gid riêng theo từng nguồn → bản lanes PHẢI cùng lần build với idx speed dùng để match.

## 5. Ví dụ kiểm chứng (dữ liệu thật, nguồn hkt)

- Đi hướng ~27° (Đông-Bắc) tới nút `~21.0700, 105.8089`: HUD hiện 60 km/h; khớp way 2228556→2228144 → node#19641 (4 làn: `trái | thẳng+trái | thẳng | thẳng`), dist đếm lùi 165 m→0 rồi tắt, sau đó nút kế tiếp (way 2241446) hiện tiếp.
- Node 2 làn cạnh đó (#19651: `thẳng+phải | phải`, way 2228557/2228558) KHÔNG bị khớp nhầm khi đi hướng này — minh chứng cổng 300 m + khớp hướng hoạt động đúng.
- Kiểm hồi quy tổng hợp: `tools/lane_regression.sh` (way A có node, way U nối trong 300 m, way P song song KHÔNG nối) → đi trên A hiện làn rồi tắt sau nút, đi trên P không hiện làn.

---

Công cụ kiểm trên máy dev: `build/splimd_host <speed.idx> --lanes-track <lanes.idx> --stdin` (đọc NMEA RMC, in `TRACK ... way= lane= dist= count=`); `--lanes <lanes.idx> -v` để xem mũi tên từng làn; `tools/lane_regression.sh` chạy kịch bản tổng hợp.

## 6. Log chẩn đoán khớp làn (lane-match log)

- File trên xe: `/data_persist/splimd/lane_match.log`, xoay sang `.1` khi đạt 256 KB.
- Chỉ bật khi tồn tại file cờ: `touch /data_persist/splimd/lane_log` (engine kiểm lại mỗi 10 s). Không có cờ = không ghi. Bộ cài KHÔNG tự tạo cờ.
- 1 dòng mỗi sự kiện (đổi segment speed khớp, đổi nút làn, hoặc có/mất làn phía trước):

```
t=<epoch> src=<waze|hkt|vietmap> pos=<lat>,<lon> hdg=<độ, -1 nếu không tin cậy> seg=<gid speed đang khớp> lim=<km/h> mode=<0/1/2> ahead=none
t=... mode=<..> ahead=lane dist=<m> seg300=<gid speed tại nút> node=<idx> npos=<lat>,<lon> nbrg=<hướng vào nút> lanes=<n> dirs=<bitmask từng làn, phân tách ':'>
```

- `seg` = way đang khớp; `seg300` = way speed tại nút làn phía trước (so với `seg` để thấy cổng 300 m nối đúng); `dist` = khoảng cách tới nút.
- `dirs` cộng dồn bit: 1 thẳng, 2 trái, 4 phải, 8 chếch trái, 16 chếch phải, 32 quay đầu, 64 gắt trái, 128 gắt phải (vd 5 = thẳng+phải).
- Thu log: menu USB **Save Logs** chép `lane_match.log` và `lane_match.log.1` (nếu có) vào `logs/`.
- Tái tạo cùng định dạng trên máy dev (không xoay file): `build/splimd_host <speed.idx> --lanes-track <lanes.idx> --src <waze|hkt|vietmap> --lane-log <file> --stdin < track.nmea`.

## Giữ nút làn (lane hold)

Khi xe dừng/bò hàng (không có heading tin cậy) hoặc một fix làm hỏng chain, engine KHÔNG bỏ hint ngay mà giữ nút làn cuối cùng (`lane_hold`): khoảng cách tính lại từ vị trí xe; bỏ khi đã qua nút >15 m, xa >350 m, lệch ngang >40 m hoặc hướng lệch >60°. Xe chậm/đỗ: giữ không giới hạn thời gian, chỉ bỏ theo hình học. Lỗi chain/match khi đang chạy: ân hạn 3 s tính từ fix giữ/thành công cuối. Hết hạn thì về `lanes none` như cũ.

Bảo vệ đường song song: lúc lookup thành công engine nhớ các way của chuỗi tới (và gồm) way mang nút. Trong lúc hold, nếu way khớp nằm ngoài tập đó >= 3 fix liên tiếp và xe đã dịch >= 10 m so với điểm bắt đầu hold thì bỏ hold (log `reason=offchain`); way trong chuỗi đặt lại bộ đếm, không có way thì giữ bộ đếm; GPS nhảy tại chỗ (< 10 m) không làm bỏ.
