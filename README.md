# splimd — Giới hạn tốc độ lên HUD Mazda CMU150 (GPS + Waze/HKT + Vietmap)

Đọc **GPS** của xe, tra **giới hạn tốc độ** từ index bản đồ đã trích sẵn (Waze)
và hiện biển số lên HUD CarPlay. Tất cả chạy **trong một tiến trình**: engine và listener
Settings là thread bên trong `libpatch-blmjcicarplay.so` (nạp vào `jciCARPLAY`). Không còn
daemon riêng, không còn autorun.

- Đường **có maxspeed** → hiện **đứng yên**.
- Đường **không có dữ liệu** hoặc suy luận (đường đôi = 60) → **nhấp nháy** (1s hiện / 1s tắt).
- Khớp đường theo **vị trí và hướng** + hysteresis → không nhảy đường khi GPS lệch.
- Dữ liệu cũ > 8s (mất GPS, tắt trong Settings) → biển tự ẩn; chỉ hiện khi 5 ≤ limit ≤ 200.
- Settings của xe có thêm dòng **Secondary source: HKT / Waze** và ô tick **Secondary source enabled** (cấu hình lưu ở
  `/data_persist/usercfg/config`).

## Bố cục repo

| Thư mục | Nội dung |
|---------|----------|
| `src/cphud/` | Mã C++ của `.so` (AGPL, từ `mzd-carplay-hud`) gồm HUD + engine tốc độ |
| `src/core/` | C99 dùng chung: index/map-match, NMEA, LDS GPS, D-Bus, config |
| `tools/` | `lanetest` (dò mã làn HUD, chỉ dùng khi dev, không có trong bộ cài USB), `splimd_host` (test trên máy dev) |
| `scripts/` | `build_index.py`, `settings-row.sh` |
| `installer/` | Bộ cài/gỡ qua USB (`run.sh` + `app/` payload) |

## Vietmap Live BLE

Vietmap luôn ưu tiên cao nhất về limit và làn; `source` chỉ chọn Waze/HKT cho splim. Secondary source enabled (tick): khi Vietmap không có limit/làn thì HUD hiện của Waze/HKT; bỏ tick: chỉ Vietmap (Waze/HKT vẫn match và hiện ở System Health). Dùng giao thức Vietmap Live BLE H50. `libbtle_shim.so` giải mã gói H50 và gửi UDP tới `vmhud_rx`. HUD lấy hướng rẽ từ mã thao tác H50. Luồng này hoạt động độc lập với OCR và tệp `.idx`.

## Dựng index (tùy chọn)

```bash
python3 -I scripts/build_index.py <geojson> --source waze|hkt --speed-out installer/packages/nav/app/data/vn_speed_<nguồn>.idx --lanes-out installer/packages/nav/app/data/vn_lanes_<nguồn>.idx   # mỗi nguồn build 1 lần ra cả tốc độ + làn
```

## Build

```bash
make so        # .so ARMv7 (Docker image hud_osm-m3-builder, glibc 2.11) -> build/so/
make lanetest  # lanetest tĩnh musl (muslcc/x86_64:armv7l-linux-musleabihf)
make host      # splimd_host native để test
make payload   # chép .so + lanetest + settings-row.sh vào installer/packages/nav/app/{bin,scripts,data,...} + checksums.txt (+ installer/lib/checksums.txt)
```

Xe dùng glibc 2.11 / libstdc++ 6.0.14 nên `.so` không được dùng symbol mới hơn
GLIBC_2.4 / GLIBCXX_3.4.11 (không `std::chrono`, `cv.wait_for`).

## Test trên máy dev

```bash
build/splimd_host installer/packages/nav/app/data/vn_speed_waze.idx --check          # validate idx
build/splimd_host installer/packages/nav/app/data/vn_speed_waze.idx --stdin < track.nmea   # in "val=.. mode=.."
```

## Cài lên xe

1. Chép nội dung `installer/` ra USB (giữ nguyên tên file `.up`, `jci-autoupdate`, `run.sh`, `app/`).
2. Cắm USB, chờ menu duy nhất: **Install/Update** | **Uninstall** | **Tools** (Save Logs, Lane Test).
   Install/Update làm trọn một lượt: kiểm tra trước (fail-closed), dọn bản cũ (splimd/autorun), cài/cập nhật
   và hook `.so`, copy index + config vào `/data_persist/splimd`, vá dòng Settings.
3. **Khởi động lại xe** để nạp `.so` mới.

Gỡ: chọn **Uninstall** — gỡ sạch tất cả: khôi phục Settings, gỡ hook, xoá `.so`, backup và
`/data_persist/splimd`, rồi khởi động lại. Khi chạy, nếu không có index,
`.so` vẫn đọc file legacy `/data_persist/splim` (`"<limit> <unixtime>"`) làm phương án dự phòng.
