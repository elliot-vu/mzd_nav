# Nguồn "vmhud": CMU giả làm BLE `VIETMAP_S2_HUD`

**Mục tiêu:** Vietmap Live trên iPhone kết nối BLE tới CMU như tới HUD Vietmap thật, rồi gửi CMD 01. Byte `p[7]` là giới hạn tốc độ, đưa vào splim engine.
Không cần bật chỉ đường. Thuần phần mềm (không ESP32, không phần cứng thêm).

## 1. Giao thức (đã bắt từ iPhone thật bằng `tools/vmhud_mac`)
- **Lọc tên khi quét:** tên phải chứa "HUD" và bắt đầu bằng `VIETMAP_S2` hoặc `VIETMAP_M2_` → dùng `VIETMAP_S2_HUD`.
- **Service:** FFF0 (FFF1 = notify, FFF2 = write). Quảng bá thêm FFE0 (và 1804) như bản Mac.
- **Frame:**

  | Phần | Giá trị |
  |---|---|
  | Magic | `A5 5A 37 C3` |
  | `len` | u32 BE (tổng độ dài) |
  | `time` | u32 (unix) |
  | `cmd` | u8 |
  | `payload` | tuỳ lệnh |
  | Đuôi | 8 byte (không kiểm) |

- **Handshake:**
  1. App subscribe FFF1.
  2. App gửi 0x0E `GET_HUD_INFO` hai lần.
  3. Ta trả notify (frame cmd C3): `MODEL:HUD_V3,HW:1.0,FW:1.0.0,PROTOCOL:1.6,OBDV:OBD_1.0,SID:0001`.
- **Các lệnh cấu hình app gửi sau handshake:** 0x13, 0x0A, 0x0D, 0x0B, 0x10, 0x11, 0x33 (ngưỡng 70/300/180?). Bỏ qua được.
- **CMD 01 (8 byte):**
  - `p[0..2]` = khoảng cách camera 24 bit (100000 = không có).
  - `p[6]` = ? (thấy 100).
  - **`p[7]` = LIMIT km/h** (đã thấy 50, đúng với app).
- **CMD 00 NAV:**
  - `p[0]` = icon (FE = không có).
  - `p[1..4]` = khoảng cách (FFFFFFFF = không có).
  - `p[5..6]` = độ dài tên (BE), sau đó là tên đường UTF-8.
  - Byte cuối có thể là tốc độ.
- **CMD 02:** heartbeat kèm tốc độ.
- **Popup "Không đọc được thông tin OBD"** hiện ra vì ta không trả OBD. Vô hại.
- **Việc để sau:** kiểm độ chính xác dữ liệu (`p[6]`, LIMIT khi đổi đường, byte cuối NAV).

## 2. Phát hiện về ngăn xếp BT của CMU150
- **Phần cứng và đường nối:**
  - `bds` + `/jci/lib/libbluego.so` (bluesdk/iAnywhere) điều khiển chip **TI WL1283** trực tiếp qua **`/dev/ttymxc3`**.
  - Giao thức HCI dạng H4, 115200 rồi lên 3 Mbps, `tistsupport=false`.
  - Không có BlueZ, không có hci0. Module `bluetooth.ko` có nạp nhưng không ai dùng.
- **`BdsConfiguration.xml`** có `uartsnifferenable` → `/tmp/hci_btsnoop.log` (bắt HCI thụ động, hữu ích khi chẩn đoán).
- **Toàn bộ `BLUEGO_Le*` là stub:**
  - `BLUEGO_LeScanStart` luôn trả 4 (không hỗ trợ); `LeWrite*` cũng trả lỗi.
  - Tức là **không có LE host stack** nào. Phải tự làm L2CAP CID 4 / ATT / GATT.
- **I/O của `libbluego`** chỉ dùng `open`/`read`/`write`/`select`/`tcsetattr` → chèn được bằng LD_PRELOAD.
- **`TI128x_INIT.bts`** không có lệnh 0xFD5B (TI VS LE enable). Opcode có trong script: fd06 fd09 fd1c fd58 fd71-76 fd80 fd82 fd87 fd97 fddc fe37 fe38 ff01 ff05 ff83.
  → **Chưa biết firmware có làm được LE peripheral không. Phải probe trên xe.**
- **`sm_WCP.conf`:** `bds` có `reset_board="yes" retry_count="30"`, khởi động bằng `-interface dbus -wcp` (có CarPlay không dây).
  → Nếu shim làm sập bds thì **có thể reset board**. Shim bắt buộc phải fail-safe.

## 3. Kế hoạch
### Bước 1: Probe shim (đang làm)
Mã nằm ở `src/btle_shim/`. Sản phẩm là `libbtle_shim.so`, LD_PRELOAD vào `bds`.
- **Proxy UART:**
  - Hook `open("/dev/ttymxc3")`: shim mở UART thật, trả cho bds một đầu của `socketpair`.
  - Một thread proxy chuyển dữ liệu hai chiều và parse luồng H4.
- **Termios:** hook `tcsetattr`/`tcgetattr`/`tcflush`/`tcdrain`/`ioctl`/`cfset*` trên fd đó, chuyển sang fd UART thật.
- **Log:** ghi tóm tắt HCI (opcode/event) vào `/tmp/btle_shim.log`, có giới hạn dung lượng.
- **Chèn lệnh đọc thông tin** khi bds rảnh (không có lệnh đang chờ, đã qua init):
  - Read_Local_Version (0x1001);
  - Read_Local_Supported_Features (0x1003, bit LE = 38);
  - LE_Read_Local_Supported_Features (0x2003);
  - LE_Read_Buffer_Size (0x2002).

  Command Complete/Status của các lệnh này bị nuốt lại, không chuyển cho bds.
- **An toàn:** parse lệch hoặc gặp lỗi bất kỳ → chuyển sang passthrough vĩnh viễn. Không bao giờ làm sập bds.
- **Build:** m3-toolchain (gcc 4.9.1, glibc 2.11), symbol ≤ GLIBC_2.4 (dùng pthread, không `-lrt`).
- **Test host:** đưa luồng H4 tổng hợp qua parser.
- **Cài thử:** script thêm `<environ_var LD_PRELOAD>` cho `bds` trong `sm_WCP.conf` (có backup, gỡ được) rồi reboot. Sau đó Save Logs.

### Bước 2: BLE peripheral (nếu chip có LE)
- **Quảng bá:** `LE_Set_Random_Address` (random static), adv params, adv data (flags + tên `VIETMAP_S2_HUD` + UUID FFF0/FFE0), scan response, adv enable.
- **Sửa lệnh của bds:** nếu `Set_Event_Mask` của bds không bật bit 61 (LE Meta) thì OR thêm.
- **Lọc khỏi luồng gửi bds:**
  - mọi LE Meta event;
  - ACL của handle LE;
  - entry của handle LE trong Number_Of_Completed_Packets;
  - Disconnection_Complete của handle LE.
- **GATT server tối giản:**
  - các request ATT: Exchange MTU, Read By Group Type, Read By Type, Find Information, Find By Type Value, Read;
  - Write / Write Command lên FFF2, ghi CCCD;
  - notify qua FFF1;
  - SMP: Pairing Not Supported.
- **Xử lý frame:** 0x0E → trả HUDInfo; CMD 01 → lấy LIMIT. Khi mất kết nối thì quảng bá lại.

### Bước 3: Tích hợp
- **Đưa LIMIT sang `.so` jciCARPLAY:** shim gửi UDP loopback (hoặc file `/tmp`), phía `.so` gọi `splim_engine_publish_external()`. Giữ nguyên hợp đồng atomic (cũ > 8 s → ẩn).
- **Config:** thêm `source=vmhud`, row Settings, `settings-row.sh`.
- **Bộ cài:** `installer/run.sh` cài/gỡ hook LD_PRELOAD cho bds (backup `sm*.conf` vào `/data_persist/btle_shim/backup/`); trạng thái ở `/data_persist/btle_shim/` (`btle_off`, `btle_crash`). `btle_crash` = bộ đếm sập: +1 mỗi lần bds khởi động, reset 0 khi LE setup xong +2 s (`btle_healthy_rule`, dự phòng 120 s); sau reset, handler SIGSEGV/BUS/ILL/FPE/ABRT (async-signal-safe) ghi lại strike nếu bds sập thật; ≥3 → PASSTHROUGH; Install xoá file này. (Bộ `installer_btle/` riêng đã bỏ.)

## 4. Rủi ro
- **Hỏng BT điện thoại / CarPlay không dây** nếu proxy lỗi.
- **Buffer ACL dùng chung:** nếu `LE_Read_Buffer_Size` trả 0 thì gói của shim tiêu credit mà bds không biết. Cách giảm: ít gói, mỗi lúc chỉ 1 gói đang chờ.
- **Reset board** do `reset_board=yes`.
- **iOS nhầm định danh** với thiết bị classic đã ghép đôi nếu dùng địa chỉ public → dùng random static.
- **Firmware WL1283 có thể không hỗ trợ LE** → khi đó hướng thuần phần mềm thất bại.

## 5. Trạng thái
- [x] Giải mã bộ lọc và giao thức, giả lập trên Mac (iPhone kết nối OK, LIMIT=50).
- [x] RE ngăn xếp BT của CMU (kết quả ở mục 2).
- [x] Bước 1: probe shim: mã xong (`btle_core`/`le_gatt`/`vmhud_proto` + `shim.c`), `make btle_test` (ASan/UBSan + fuzz) pass, `make btle_shim` build, `make payload` chép `libbtle_shim.so` vào `installer/app/`. **Chưa chạy trên xe.**
- [ ] Bước 2, Bước 3.
- [ ] Commit (`tools/vmhud_mac`, OCR fb1, ... vẫn chưa commit).
