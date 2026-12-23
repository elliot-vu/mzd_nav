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

a. `splim_match` trên idx speed của `source` (waze→waze, hkt→hkt) → trả `(value, mode, way=gid khớp)`. Map-match không gian theo lưới ô + hysteresis dính segment.

b. Nếu có way khớp và hướng đáng tin (có course và tốc độ ≥ ngưỡng): `lane_lookup_way(way, lat, lon, heading)` — binary search way → thử cả `fwd_node` và `rev_node`, chọn node nằm PHÍA TRƯỚC trong tầm và cùng hướng đi; node ngược chiều nằm sau bị loại (nên không cần cờ chiều). Trả hint `{lane_count, dirs, distance_m}`.

c. Publish:
   - Speed: value của matcher đẩy lên `splim` khi `limit != 0 && fallback`; navigation_hud_svc luôn ưu tiên limit Vietmap (BLE, `btle_svc`) hơn splim, Vietmap limit 0/mất → splim (nếu fallback=1). Matcher luôn chạy để lấy way gate làn; `fallback=0` chỉ ngừng activate `splim`/`lane` sang navhud.
   - Lane hint publish qua slot có mutex; stale > 3 s → ẩn. `hud_send` gửi `SetRecommLaneReq` (D-Bus thô) ngay sau Msg2; mất hint/Off → gửi 0 làn.
   - Ẩn/hiện biển: chỉ hiện khi 5 ≤ limit ≤ 200; giá trị cũ > 8 s → ẩn.

## 4. Ghép nguồn

| source | idx speed (match) | idx lanes | speed publish |
|---|---|---|---|
| waze | `vn_speed_waze.idx` | `vn_lanes_waze.idx` | matcher |
| hkt | `vn_speed_hkt.idx` | `vn_lanes_hkt.idx` | matcher |

Vietmap (BLE) không phải `source`: luôn ưu tiên cao nhất cho limit/làn; `fallback=1` cho phép splim thay khi Vietmap không có limit.

gid riêng theo từng nguồn → bản lanes PHẢI cùng lần build với idx speed dùng để match.

## 5. Ví dụ kiểm chứng (dữ liệu thật, nguồn hkt)

- Đi hướng ~27° (Đông-Bắc) tới nút `~21.0700, 105.8089`: HUD hiện 60 km/h; khớp way 2228556→2228144 → node#19641 (4 làn: `trái | thẳng+trái | thẳng | thẳng`), dist đếm lùi 165 m→0 rồi tắt, sau đó nút kế tiếp (way 2241446) hiện tiếp.
- Node 2 làn cạnh đó (#19651: `thẳng+phải | phải`, way 2228557/2228558) KHÔNG bị khớp nhầm khi đi hướng này — minh chứng cổng 300 m + khớp hướng hoạt động đúng.
- Kiểm hồi quy tổng hợp: `tools/lane_regression.sh` (way A có node, way U nối trong 300 m, way P song song KHÔNG nối) → đi trên A hiện làn rồi tắt sau nút, đi trên P không hiện làn.

---

Công cụ kiểm trên máy dev: `build/splimd_host <speed.idx> --lanes-track <lanes.idx> --stdin` (đọc NMEA RMC, in `TRACK ... way= lane= dist= count=`); `--lanes <lanes.idx> -v` để xem mũi tên từng làn; `tools/lane_regression.sh` chạy kịch bản tổng hợp.

## 6. Log chẩn đoán khớp làn (lane-match log)

- File trên xe: `/data_persist/hudlogs/lane_match_YYYYMMDD.log` (src/core/hudlog, chia phần 1 MB).
- Chỉ bật khi tồn tại file cờ: `touch /data_persist/splimd/lane_log` (engine kiểm lại mỗi 10 s). Không có cờ = không ghi. Bộ cài KHÔNG tự tạo cờ.
- 1 dòng mỗi sự kiện (đổi segment speed khớp, đổi nút làn, hoặc có/mất làn phía trước):

```
t=<epoch> src=<waze|hkt> pos=<lat>,<lon> hdg=<độ, -1 nếu không tin cậy> seg=<gid speed đang khớp> lim=<km/h> mode=<0/1/2> ahead=none
t=... mode=<..> ahead=lane dist=<m> seg300=<gid speed tại nút> node=<idx> npos=<lat>,<lon> nbrg=<hướng vào nút> lanes=<n> dirs=<bitmask từng làn, phân tách ':'>
```

- `seg` = way đang khớp; `seg300` = way speed tại nút làn phía trước (so với `seg` để thấy cổng 300 m nối đúng); `dist` = khoảng cách tới nút.
- `dirs` cộng dồn bit: 1 thẳng, 2 trái, 4 phải, 8 chếch trái, 16 chếch phải, 32 quay đầu, 64 gắt trái, 128 gắt phải (vd 5 = thẳng+phải).
- Thu log: menu USB **Save Logs** chép `lane_match.log` và `lane_match.log.1` (nếu có) vào `logs/`.
- Tái tạo cùng định dạng trên máy dev (không xoay file): `build/splimd_host <speed.idx> --lanes-track <lanes.idx> --src <waze|hkt> --lane-log <file> --stdin < track.nmea`.

## Giữ nút làn (lane hold)

Khi xe dừng/bò hàng (không có heading tin cậy) hoặc một fix làm hỏng chain, engine KHÔNG bỏ hint ngay mà giữ nút làn cuối cùng (`lane_hold`): khoảng cách tính lại từ vị trí xe; bỏ khi nút còn <5 m/đã qua (`LANE_PASS_M`, kể cả xe đỗ tại nút; không còn đuôi `dist=0`), xa >350 m, lệch ngang >40 m hoặc hướng lệch >60°. Xe chậm/đỗ: giữ không giới hạn thời gian, chỉ bỏ theo hình học. Lỗi chain/match khi đang chạy: ân hạn 6 s tính từ fix giữ/thành công cuối. Hết hạn thì về `lanes none` như cũ.

Bảo vệ đường song song: lúc lookup thành công engine nhớ các way của chuỗi tới (và gồm) way mang nút. Trong lúc hold, nếu way khớp nằm ngoài tập đó >= 3 fix liên tiếp và xe đã dịch >= 10 m so với điểm bắt đầu hold thì bỏ hold (log `reason=offchain`); way trong chuỗi đặt lại bộ đếm, không có way thì giữ bộ đếm; GPS nhảy tại chỗ (< 10 m) không làm bỏ.

## GPS filter + lane_loss.log

**Lọc GPS** (`src/core/gps_filter.c`, trước `splim_match`): dự đoán vị trí bằng dead-reckoning (tốc độ, heading đã lọc, dt), tách sai khác raw-dự đoán thành dọc `s` / ngang `c` (mét cục bộ, nhân cos(lat)).
- Lùi: đang chạy (>=2,5 m/s) và `s < -max(6 m, 0,5·v·dt)` -> dùng vị trí dự đoán (`REJ_BACK`); tiến vượt >15 m cũng vậy (`REJ_FWD`). Nhất quán >=3 s -> `SNAP` về raw. Bình thường trộn alpha 0,5.
- Ngang: `|c|>4 m` -> đầu ra chỉ dịch ngang <=1,5 m/s về phía raw (fix đầu tiên của đợt: không dịch) (`LAT_LIMIT`); cùng phía >=3 s -> `SNAP`. `|c|<=4 m` -> theo raw (alpha 0,5) nên đổi làn thật được bám mượt.
- Heading: raw lệch >30° so với heading đã lọc mà vị trí không xác nhận (bearing đường đi) -> giữ heading cũ tối đa 3 s (`HDG_HOLD`); còn lại low-pass 0,5, xử lý vòng 359/0.
- Reset (`RESET`, đi thẳng raw): fix đầu, gap >3 s, lệch >50 m kéo dài >=3 s. Tốc độ <1 m/s: pass-through raw.
- `fl` trong log là hex của các cờ: 01 REJ_BACK, 02 LAT_LIMIT, 04 HDG_HOLD, 08 SNAP, 10 RESET, 20 REJ_FWD.

**lane_loss.log** (luôn bật; `src/core/lane_loss.c`): mỗi fix mới (luôn bật) vào vòng đệm 20 ô. Sự kiện mất làn: `EVENT t=<epoch> ms=<ms> reason=<chain|offchain|none> node=<n> way=<gid>` rồi 20 dòng vòng đệm, sau đó mỗi fix ghi tiếp tới 15 s (`END`) hoặc khi lấy lại làn (`REACQ t= ms= node=`). Sự kiện mới khi đang ghi bị bỏ qua. Dòng fix:
`F ms=<monotonic ms> raw=<lat>,<lon> spd=<m/s> crs=<deg|-1> flt=<lat>,<lon> fcrs=<deg> fl=<hex> trust=<0|1> mway=<gid> res=<ok|hold|none> node=<n> dist=<m>`
Replay: `python3 -I tools/lane_loss_to_nmea.py <log> --event N` in `$GPRMC` (giá trị raw, giờ RMC = ms) cho `splimd_host <speed.idx> --lanes-track <lanes.idx> --stdin` (thêm `--nofilter` để so sánh).


## Chọn làn khi đang dẫn đường (navigation_hud_svc)

- Manoeuvre nằm tại nút làn khi |mdist - node| <= 40 m. Riêng CarPlay, cự ly >=100 m bị làm tròn bậc 100 m (Google Maps) nên khi mdist >=100 và chia hết 100, dung sai là 70 m (50 m làm tròn + 20 m trễ/GPS). Trong dung sai, lý do ghi `ok-maneuver-lanes` cả khi tập làn rẽ trùng tập làn thẳng. Ngoài dung sai: nút trước manoeuvre → làn thẳng; manoeuvre trước nút → 0 làn.
- Làn Vietmap H50 có manoeuvre và cự ly của chính Vietmap: cùng luật trên, node = cự ly đó.
- Làn Vietmap H50 không kèm manoeuvre Vietmap (không biết cự ly nút): dùng nav đang thắng cùng cự ly nút của drive_assist (chỉ khi cùng số làn). mdist chưa biết (và hướng rẽ ánh xạ được) → mọi làn trung tính (22), không làn rẽ, không làn thẳng, vì làn Vietmap có thể còn là của nút trước. Đánh dấu làn rẽ (`ok-maneuver-lanes-h50`) khi: mdist khớp nút theo dung sai VÀ nút trùng cả số làn lẫn hướng từng làn với làn Vietmap; hoặc mdist <=150 m và không vượt quá nút + dung sai (nếu vượt là nút trung gian; phép loại trừ này chỉ cần cùng số làn). Rẽ tại nút mà không làn nào khớp hướng → mọi làn trung tính (22, `h50-neutral`), không gợi ý làn thẳng. Còn lại theo luật idle (làn thẳng).
- Vòng xuyến (turn_event 13): hướng làn theo góc ra (0 = thẳng, + = phải): |góc| <45° thẳng, 45..150° về bên đó, >150° (quay lại) → trái.

## Cự ly dẫn làn

`lane_lookahead_m` = clamp(tốc độ m/s × 22 s, 400, 600) m (không có tốc độ → 400). `LANE_IDLE_MAX_M` (trần hiển thị khung idle, cũng dùng cho Auto Street) = 600 ≥ lookahead tối đa; `lane_hold` giữ nút đã khoá tới `DROP_DIST_M` = 650 m (lookahead tối đa + 50 m).

## Ngưỡng gần nút (LANE_EXACT_M / LANE_PASS_M)

Trong `src/core/lane_index.h`: khoảng cách tới nút làn <10 m (`LANE_EXACT_M`) hiện số mét thật trên HUD (unit 1, dec = m*10), ≥10 m làm tròn 10 m. Nút còn <5 m (`LANE_PASS_M`) coi là đã tới/qua: `lane_lookup*`/`lane_lookup_chain` bỏ nút (không bắt lại → không nhấp nháy, nút kế tiếp được chọn), `lane_hold` trả 0, `lane_idle_frame` trả 0 nên HUD gửi 0 làn và xoá khung như khi mất hint. Lý do mất làn ghi `passed` (`lane_node_passed`) trong lane_loss, phân biệt với `chain`/`none`.
