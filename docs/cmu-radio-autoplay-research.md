# Tắt radio tự phát khi khởi động CMU 74.00.324A

**Mục tiêu hiện tại.** Chặn CMU khôi phục radio khi nguồn đang phát trước lúc tắt ACC hoặc reboot là radio. Người dùng vẫn có thể chọn đài. Package dùng `LD_PRELOAD` trong `jciMMUI` để can thiệp qua symbol của firmware. Từ bản 3.1, package chặn cả hai đường: nguồn active của Last Mode và việc firmware tự chọn radio làm nguồn dự phòng khi nguồn khác vắng mặt hoặc ngắt kết nối. Radio chỉ phát khi người dùng chọn.

Bản ELF sửa sẵn cạnh firmware chỉ thay nhánh lưu Last Mode khi WCP có thể kết nối và một nhánh fallback sau reconnect. Đối chiếu tĩnh cho thấy bản đó vẫn giữ đường khôi phục trực tiếp một nguồn FM đã sẵn sàng lúc boot. Vì vậy, nó chưa đáp ứng đầy đủ yêu cầu tắt radio tự phát khi nguồn cuối là FM.

## Phạm vi

- Artifact chính là `/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs`. [jci/version.ini](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/version.ini:4) ghi `MAZ_CMU-150_74.00.324`, flavor `cmu150_ADR`, patch `A`.
- Phạm vi gồm AM/FM và các nguồn radio được nhận diện trong Last Mode. Hành vi mong đợi là yên lặng khi lần khôi phục đầu phiên nhắm tới radio, phát bình thường khi người dùng chọn đài, và giữ hành vi khởi động hiện có của các nguồn khác.
- Bằng chứng là phân tích tĩnh các ELF ARM EABI5 bằng radare2, đối chiếu byte bằng Python và kiểm tra cấu hình đi kèm. REA MCP/CLI không được cung cấp trong phiên này. Địa chỉ trong báo cáo là VA của ELF. VA trùng offset file ở các vị trí code và chuỗi được liệt kê trong bảng diff. Phân tích chưa có log từ CMU thật.

## Luồng chọn nguồn audio khi khởi động

| Bước | Bằng chứng trong `jci/mmui/uia/libjciuiasystem.so` |
| --- | --- |
| Nạp UIA System | Cả [sm.conf](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm.conf:156) và [sm_WCP.conf](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm_WCP.conf:157) khởi chạy `jciMMUI`. [mmui_config.xml](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/mmui/mmui_config.xml:35) cấu hình `UIA_SYSTEM_Open` từ ELF này. |
| Đọc Last Mode | `UIA_SYSTEM_InitGui` gọi `UIA_SYSTEM_VBS_AM_GetLastMode` tại `0xf564`. Wrapper gọi `VBS_AM_GetLastMode` tại `0x34678`. Phản hồi GetLastMode trả byte trạng thái. Dữ liệu nguồn đến ở callback riêng `UIA_SYSTEM_VBS_AM_LastModeStatus_cb` tại `0x33b2c`, được chuyển sang tên nguồn UIA rồi đi vào event tại `0x34264`. Các log tại `0x6842c` và `0x68460` mô tả fallback FM cho nguồn previous hoặc last broadcast không hợp lệ. |
| Nhận Last Mode đầu phiên GUI | `UIA_SYSTEM_OnNotifyLastModeState` tại `0x1675c` xác thực event, kiểm tra cờ tại `0x16794–0x1679c`, rồi truyền ba trường active, previous và last broadcast vào `UIA_SYSTEM_AudioSourceManager_setLastModeStack` tại `0x16828`. Cờ được xóa ở `0x16894`. Handler tiếp tục gửi trạng thái volume cho các UIA tại `0x16914` hoặc `0x1698c`. |
| Khôi phục trực tiếp | `setLastModeStack` tra ba nguồn theo tên và gọi `UIA_SYSTEM_AudioStack_restore` tại `0x3c388`. Khi đủ điều kiện và nguồn sẵn sàng, nó gọi `UIA_SYSTEM_Application_activate_audio` tại `0x3c444`. Hàm này đi qua `UIA_SYSTEM_Application_activate` tại `0x395c0` cho đường thông thường. |
| Nguồn chưa sẵn sàng | `setLastModeStack` có đường gọi `waitForReconnect` tại `0x3c4a8`. Callback availability có đường gọi `activate` tại `0x3c860`. Khi hết hạn reconnect, callback gọi `activatePrevious(1)` tại `0x3bde8` trên đường fallback. `activatePrevious` thử nguồn previous có sẵn trước, rồi last broadcast tại `0x3b3d8–0x3b40c`, và có đường gọi `activate` tại `0x3b910`. |
| Chọn nguồn thủ công | `uiaSystem_SelectApplication` gọi `UIA_SYSTEM_AudioSourceManager_selectApp` tại `0xe2a8`. Đường chọn app hợp lệ và sẵn sàng gọi `activate` tại `0x3bb38`. Đây là lý do đặt điều kiện tại event Last Mode thay vì tại hàm `activate` dùng chung. |

### Hành vi stock với `NONE`

`setLastModeStack` so sánh tên nguồn active với chuỗi `NONE` ở `0x3c2a4–0x3c2b8`. Khi khớp, nó đặt `audioNone = 1` tại `0x3c2c8` và dùng đối tượng CarPlay làm giá trị active nội bộ trước khi khôi phục stack. Log stock tại `0x6a8c8` ghi `Replace audio app to CARPLAY, active audio source is NONE`. Cờ `audioNone` làm nhánh tại `0x3c3c0–0x3c3d0` bỏ qua kích hoạt trực tiếp. Trong callback availability, nhánh tại `0x3c7ec–0x3c804` cũng dùng cờ này để bỏ qua kích hoạt với mã trạng thái `2`. Cần kiểm tra thêm các mã availability khác và tác động lên luồng kết nối CarPlay thật.

Ở cấp cấu hình, tìm `autoplay`, `audiooff`, `audionone`, `lastmode` trong các XML thuộc `jci/settings/configurations` không ra kết quả. [blm_radio-system.xml](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/settings/configurations/blm_radio-system.xml:1) chứa tần số, band, HD và metadata đài. [SourceMatrix.lua](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/am/SourceMatrix.lua:23) định nghĩa cách phân xử nguồn đã yêu cầu audio. Trong các vị trí được kiểm tra, quyết định khôi phục nguồn nằm ở MMUI System.

## Đối chiếu ELF sửa sẵn

Bản tham chiếu có sẵn tại `/Users/elliotvu/workspace/retrofit/cmu-no-radio-autoplay/payload/libjciuiasystem.so`. Cả hai ELF dài 674.047 byte. So sánh toàn bộ file cho thấy các byte thay đổi chỉ nằm trong bốn vùng bên dưới.

| Vị trí | Thay đổi quan sát được | Tác dụng và giới hạn |
| --- | --- | --- |
| `0x35284` | `ldr r4, [r3, 0x14]` thành `ldr r4, [r3]` trong `UIA_SYSTEM_VBS_AM_SetLastMode`. Bảng tại VA `0x8a6f0` chứa con trỏ tới `NONE` ở offset `0` và `fmradio` ở offset `0x14`. Active được truyền vào `VBS_AM_SetLastMode` ở `0x354e0–0x354ec`. | Nhánh WCP có thể kết nối ghi `NONE` vào active thay cho FM. Phạm vi là nhánh lưu cụ thể này, nên một Last Mode FM đã tồn tại vẫn có thể được khôi phục trực tiếp. |
| `0x687bd–0x687dc` | Log đổi từ `Change last active source to FM!.` sang `Save NONE for last active source.`. | Phù hợp với thay đổi khi lưu. |
| `0x3bde4` | Đối số của `activatePrevious` đổi từ `1` sang `3` trong callback hết hạn reconnect. | Đánh dấu đường gọi fallback của timer. Timer có thể chạy sau reconnect ngoài giai đoạn khởi động. |
| `0x3b498–0x3b4df` | Tận dụng vùng code log. Nếu đối số là `3`, đổi nó về `1`, rồi so candidate với đối tượng `fmradio`. Nếu trùng, gọi `UIA_SYSTEM_WaitTimer_stop`, xóa con trỏ `current` và `previous` tại `0x8bd34` và `0x8bd38`, rồi trả `0`. | Chặn candidate FM tại đúng đường fallback đó. Điều kiện so riêng FM, nên AM/DAB/SAT nằm ngoài điều kiện này. Giá trị trả `0` cũng bỏ qua đoạn `popPrevious` và `deactivate` mà callback chỉ thực hiện khi kết quả bằng `1`. Cần kiểm tra trạng thái audio/UI nếu dùng cách này. |

SHA-256 dùng để tái lập đối chiếu.

```text
stock    32431c6b74c8ba531fcc10c50748075416e0f7dc1a3f903f182d816a0f3f5fc2
payload  a822c3e8d18b08db826e0dd5ffc82a0eb1c03936101b32048d082b4287652a13
```

## So sánh với tắt hẳn radio

| Lựa chọn | Phạm vi sửa |
| --- | --- |
| Chỉ phát khi người dùng chọn | Phân biệt yêu cầu chủ động với khôi phục và fallback tự động. Bao phủ Last Mode, reconnect hết hạn và các event chọn lại last broadcast. Giữ AM/FM và các nguồn radio có mặt trên xe dùng được từ menu và Favorites. |
| Tắt hẳn ở tầng chọn nguồn | Một chính sách đơn giản hơn về hành vi: từ chối radio ở cả đường tự động lẫn thủ công. Để sản phẩm hoàn chỉnh cần đồng bộ trạng thái nguồn trong Entertainment, Favorites và các đường chọn đài khác, đồng thời xử lý Last Mode cũ để CMU có trạng thái audio hợp lệ khi bật. Chưa xác định được một điểm chung bao phủ mọi đường kích hoạt. |
| Dừng dịch vụ radio | `jciMMUI` và `dmserver` đều khai báo phụ thuộc `jciRadio` trong cả cấu hình thường và WCP. Đổi `autorun` hay bỏ binary radio có thể ảnh hưởng đến khởi động MMUI và trình quản lý thiết bị. [sm.conf](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm.conf:156), [sm_WCP.conf](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm_WCP.conf:157) |

Chặn tự phát là thay đổi ít ảnh hưởng hơn trên firmware này. Chưa tìm thấy công tắc stock tắt toàn bộ radio trong phần cấu hình đã kiểm tra.

## Bản thử sửa mã ARM trong RAM

Bản 2.0 xác minh SHA-256 của ELF stock lúc cài. Khi `jciMMUI` nạp `libjciuiasystem.so`, hook `dlopen` kiểm tra bố cục ELF và byte tại các vùng mã rồi áp dụng đoạn mã ARM trong RAM trước `UIA_SYSTEM_Open`. Phiên bản này phụ thuộc vào build firmware do dùng địa chỉ lệnh cố định.

1. Event Last Mode đầu phiên đi qua điểm gọi `0x16828`. Patch truyền `NONE` nếu tên nguồn active là `amradio`, `fmradio`, `dab`, `satradio` hoặc `xmaudio`. Hai trường `previous` và `lastBroadcast` vẫn được truyền vào hàm stock, sau đó event tiếp tục áp dụng trạng thái volume và context.
2. Khi tìm nguồn thay thế, patch loại radio ở hai phép kiểm tra trong `activatePrevious` (`0x3b3dc`, `0x3b3f8`) và ba phép kiểm tra trong `UIA_SYSTEM_AudioStack_getFirstAvailableSource` (`0x3a398`, `0x3a3bc`, `0x3a3d8`). Event tự chọn last broadcast đi qua bộ lọc tại `0x3dd18`. Nguồn hiện hành trong phiên và đường chọn đài chủ động vẫn dùng logic stock.
3. Các đoạn mã mới dùng lại vùng log chẩn đoán trong ELF, nên một số dòng chi tiết của handler Last Mode và đường reconnect sẽ vắng mặt. Mã patch ARM của bản 2.0 nằm tại `tools/radio_patch/radio.s` trong commit `c3e1e6c`.

## Vì sao bản 3.0 không đủ

Bản 3.0 chỉ đổi active thành `NONE` ở MỘT callback LastModeStatus (lần đầu sau `GetLastMode`) và không đụng tới mã UIA. Đối chiếu lại firmware cho thấy radio vẫn tự bật qua các đường sau:

- Nguồn cuối là USB/Bluetooth/CarPlay nhưng thiết bị vắng mặt: `setLastModeStack` gọi `waitForReconnect`, hết hạn thì `reconnectTimerExpired` → `activatePrevious` → previous hoặc last broadcast. `UIA_SYSTEM_VBS_AM_LastModeStatus_cb` ép previous và last broadcast về `fmradio` khi chúng không hợp lệ, nên đường này gần như luôn kết thúc ở FM.
- `UIA_SYSTEM_AudioStack_getFirstAvailableSource` và event tự chọn last broadcast (`0x3dd18`) cũng chọn radio.
- Tín hiệu LastModeStatus đến trước `GetLastMode` hoặc đến lần thứ hai (đăng ký lại) đi qua nguyên trạng.

`UIA_SYSTEM_OnNotifyLastModeState` chỉ gọi `setLastModeStack` khi cờ khôi phục đầu phiên đang bật, nên đổi active radio → `NONE` cho mọi tín hiệu không làm tắt đài người dùng đang nghe.

## Cơ chế của Radio Autoplay 3.1

Bản 3.1 kết hợp hai lớp trong cùng một preload của `jciMMUI`. [Mã preload](../tools/radio_patch/preload.c)

1. **Hook LastModeStatus.** Bọc `VBS_AM_LastModeStatus_enable`; với callback thuộc `libjciuiasystem.so`, MỌI tín hiệu có active là `AM`, `FM`, `DAB` hoặc `XM` đều được đổi thành `NONE`. Previous, last broadcast và current giữ nguyên. Lớp này dựa trên ABI, không phụ thuộc địa chỉ lệnh.
2. **Vá mã ARM trong RAM.** Ngay khi UIA đăng ký callback (trước tín hiệu đầu tiên), preload áp 10 vùng vá của bản 2.0 (`radio.s` → `patch_data.h`, sinh bằng `build.py`): loại radio khỏi `activatePrevious`, `getFirstAvailableSource`, đường hết hạn reconnect và event last broadcast. Mỗi vùng được so byte với bản stock 74.00.324A trước khi ghi; lệch bất kỳ byte nào, bố cục ELF khác, hay `mprotect` lỗi → không ghi gì, chỉ còn lớp 1 (fail-soft, không làm sập `jciMMUI`). Một luồng theo dõi áp bản vá nếu thấy UIA đã nạp 2 s mà chưa đăng ký callback (tối đa 120 s). File ELF trên đĩa không đổi.

Bộ cài so md5 của `libjciuiasystem.so` trên xe với bản stock và chỉ GHI LOG kết quả (`full protection` hoặc `WARNING ... only the Last Mode hook will be active`); không từ chối cài.

### Đọc `radio_*.log`

Preload ghi vào `/data_persist/hudlogs/radio_YYYYMMDD.log` (hoặc `radio_nodate.log`, trần 256 KB, tối đa 40 dòng LastModeStatus mỗi lần khởi động); Save Logs của package Mazda HUD chép thư mục này.

| Dòng | Ý nghĩa |
| --- | --- |
| `hook 3.1 loaded pid=.. comm=jciMMUI` | Preload đã được nạp. Không có dòng này = `LD_PRELOAD` không có hiệu lực (kiểm `sm.conf`). |
| `enable: LastModeStatus subscriber wrapped result=..` | UIA đã đăng ký qua hook. Không có = UIA không gọi symbol này qua PLT. |
| `patch=ok regions=10 trigger=enable|watcher` | Bản vá RAM đã áp. |
| `patch=skipped reason=layout|string|mismatch offset=0x..|partial|mprotect` | Không vá (firmware khác bản stock); chỉ còn lớp hook. |
| `LastModeStatus #n status=.. active=FM prev=.. broadcast=.. current=.. -> active=NONE` | Một tín hiệu radio đã bị đổi. `-> active=` trùng giá trị cũ = không đổi. |
| `GetLastMode requested result=..` | UIA đã hỏi Last Mode. |

Nếu log đủ `patch=ok` và `-> active=NONE` mà FM vẫn kêu lúc bật máy, tiếng đến từ VIP/TAU trước MMUI; cần truy tiếp ngoài MMUI.

## Radio Autoplay 3.2: chặn từ phía VIP (CHƯA kiểm chứng trên xe)

**Hiện tượng.** Bản 3.1 hiệu quả khi nguồn cuối là CarPlay, nhưng khi nguồn cuối là FM thì radio vẫn phát sau ACC tắt/bật, thậm chí qua reboot CMU.

**Nguyên nhân (suy ra từ firmware, chưa xác nhận trên xe).** Bộ dò FM và ampli do VIP điều khiển, không phải CMU. VIP tự giữ/khởi động FM (nó lưu last mode và có nguồn hiện hành riêng). MMUI nhận `active=NONE` nên không bao giờ bảo VIP rời FM; phía CMU không còn gì bật FM nhưng VIP vẫn phát.

**Hai lớp mới** (cùng preload `jciMMUI`, fail-soft, không đổi những gì chuyển cho UIA):

1. `VBS_AM_SetLastMode` được bọc: nếu `active` là AM/FM/DAB/XM thì lưu `NONE` (prev/broadcast giữ nguyên), để VIP không còn lưu radio làm last mode. Nguồn khác đi qua nguyên trạng. Không resolve được symbol thật thì trả `-1`.
2. Dừng radio lúc khởi động: `GetLastMode` của MMUI ghi nhớ `conn` và bật cờ chờ. Tín hiệu LastModeStatus kế tiếp tiêu thụ cờ (nguyên tử, tối đa một lần cho mỗi `GetLastMode`); nếu `active` hoặc `currentSource` là radio, hook gọi `VBS_AM_SourceSelect(conn, "CMUMEDIA", "NONE", "NONE", <radio>, "NONE", "NONE", noop_cb, NULL)` (bất đồng bộ, như stock khi media CMU tiếp quản từ FM). Radio tắt = `currentSource` nếu là radio, không thì `active`. Không có `GetLastMode` trước, hoặc cả hai không phải radio: không gọi (cờ vẫn bị tiêu thụ).

**Dòng log mới** trong `radio_*.log` (có giới hạn số dòng):

| Dòng | Ý nghĩa |
| --- | --- |
| `hook 3.2 loaded pid=..` | Phiên bản hook. |
| `SetLastMode #n active=FM prev=.. broadcast=.. -> active=NONE` | Đã đổi radio thành NONE trước khi gửi cho VIP (tối đa 20 dòng/tiến trình). |
| `boot radio stop: SourceSelect on=CMUMEDIA off=FM rc=N` | Đã yêu cầu VIP rời radio; `rc` là mã trả về của lệnh gọi. |
| `boot radio stop: skipped(no symbol\|no connection) off=..` | Không gọi được (thiếu symbol hoặc conn). |

**Cần thử trên xe:** "đang phát FM -> tắt ACC -> bật ACC" và "đang phát FM -> reboot CMU". Lưu ý: LẦN KHỞI ĐỘNG ĐẦU SAU KHI CÀI vẫn có thể nghe FM một lúc cho tới khi MMUI lên, vì VIP còn giữ FM làm last mode từ trước bản cập nhật và âm thanh sớm của VIP có trước MMUI. Nếu FM vẫn phát ở các lần sau, gửi `radio_*.log` qua Save Logs (xem `current=` trong các dòng LastModeStatus, và các dòng `boot radio stop` / `SetLastMode`).

**Kiểm thử máy chủ:** `tools/radio_patch/verify_hook.sh` (`runtime_probe boot`) kiểm SetLastMode radio -> NONE và nguồn khác nguyên trạng; dừng radio chạy đúng một lần sau `GetLastMode` với đúng đối số khi `active` hoặc `current` là radio; không chạy khi thiếu `GetLastMode`, khi `GetLastMode` lỗi, hoặc khi không phải radio. `tests/test_radio_package.sh` kiểm .so dựng sẵn xuất `VBS_AM_SetLastMode` và mang chuỗi 3.2.

## Cài và gỡ trên CMU

Giải nén [cmu-radio-autoplay-symbol-package.zip](../build/cmu-radio-autoplay-symbol-package.zip) vào thư mục gốc của bộ cài đa package hiện có. Sau khi giải nén, package nằm ở `packages/radio/`.

1. Mở bộ cài đa package trên xe đang đỗ. Ở trang đầu, chọn **Radio Autoplay** (ID `radio`), rồi chọn **Install** hoặc **Update**. Bộ cài thêm `/data_persist/radio-autoplay/libno_radio_autoplay.so` vào `LD_PRELOAD` của `jciMMUI` trong cả `sm.conf` và `sm_WCP.conf`. Các preload hiện có tiếp tục nằm trong danh sách.
2. Khởi động lại CMU ở màn hình hoàn tất để `jciMMUI` nạp preload. Trước lần khởi động kiểm tra, chọn FM thủ công và xác nhận đài đang phát. Thực hiện ca reboot và ca tắt ACC trong bảng dưới.
3. Muốn hoàn nguyên, mở lại **Radio Autoplay**, chọn **Uninstall**, rồi khởi động lại. Package gỡ thư viện preload radio và đường dẫn của nó khỏi hai cấu hình `jciMMUI`. Lặp ca FM để so với hành vi trước khi cài.

Log cài, cập nhật và gỡ nằm cạnh bộ cài trong thư mục `logs/`, theo tên `radio-install.log`, `radio-update.log` và `radio-uninstall.log`. Log lúc chạy của hook nằm ở `/data_persist/hudlogs/radio_*.log` (xem bảng trên). Khi ghi kết quả thử, kèm nguồn đang phát ngay trước reboot, loại reboot hoặc chu kỳ ACC, trạng thái Bluetooth/CarPlay và thời điểm nghe âm thanh đầu tiên.

## Ma trận kiểm chứng trên CMU

| Ca thử | Điều kiện đạt |
| --- | --- |
| Tắt ACC khi đang nghe FM/AM, chờ CMU tắt hẳn rồi bật lại. Lặp với DAB/SAT nếu có. | Radio không phát từ lúc bật ACC đến khi người dùng chọn nguồn. Entertainment và Favorites mở được. Chọn đài thủ công phát đúng và điều chỉnh âm lượng được. |
| Reboot CMU khi nguồn cuối là FM, rồi thử ACC ngắn và cold boot | Xác định lần nào nhận Last Mode đầu phiên. Ghi lại thời điểm có audio so với `GetLastMode` và `setLastModeStack`. |
| Khởi động với USB hoặc Bluetooth, cả khi thiết bị hiện diện và vắng mặt | Thiết bị hiện diện: nguồn đó phát như stock. Thiết bị vắng mặt: sau khi hết hạn chờ (reconnect) CMU yên lặng, KHÔNG tự chuyển sang FM. Log có `patch=ok`. |
| CarPlay có dây, WCP tự kết nối, và ngắt/kết nối lại sau khi hệ thống đã lên | Vào được CarPlay, nghe media được khi chọn. Sau khi ngắt kết nối CMU không tự bật radio (trừ khi radio là nguồn người dùng đã chọn trước đó trong phiên). |
| Chọn FM thủ công, chuyển sang nguồn khác rồi quay lại FM trong cùng phiên | Radio phát lại bình thường. Cờ No Audio và trạng thái nguồn trên giao diện cập nhật đúng. |
| Kiểm tra tiếng giao diện, chỉ đường và cuộc gọi khi CMU đang yên lặng ở Mazda Home | Các đường audio khác vẫn hoạt động theo cấu hình xe. |
| Đang nghe FM đã chọn thủ công, phát chỉ đường hoặc nhận cuộc gọi rồi kết thúc | Xác nhận hành vi khôi phục nguồn hiện hành sau gián đoạn tạm thời giống firmware stock. |
| Gỡ package, reboot và lặp ca FM stock | Xác nhận preload radio đã gỡ và đối chiếu hành vi khởi động ban đầu. SHA-256 của ELF stock giữ đúng qua cả cài và gỡ. |

Các dấu mốc nên thu là `last mode audio stack received from VIP`, `UIA_SYSTEM_AudioSourceManager_setLastModeStack`, `Replace audio app to CARPLAY, active audio source is NONE`, `activate_audio`, và `reconnectTimerExpired`. Nếu tiếng FM xuất hiện trước khi MMUI nhận Last Mode, ưu tiên truy tiếp đường audio từ VIP/TAU vì điểm can thiệp trong MMUI có thể đến muộn.

## Build lại package và tái lập phân tích tĩnh

`make payload` build lại hook Radio Autoplay cùng các gói khác và cập nhật checksum cho bộ cài. Nếu chỉ cần build radio, chạy `make radio_hook` rồi `make checksums`.

Chạy từ thư mục rootfs đã giải nén. Các lệnh mở file để đọc.

```sh
elf=jci/mmui/uia/libjciuiasystem.so
shasum -a 256 "$elf"
r2 -Nq -A -c 'axt @ sym.UIA_SYSTEM_VBS_AM_GetLastMode; axt @ sym.UIA_SYSTEM_AudioSourceManager_setLastModeStack; axt @ sym.activatePrevious; q' "$elf"
r2 -Nq -c 'pd 10 @ 0x1681c; pd 10 @ 0x3c2a4; pd 10 @ 0x3c3bc; pd 8 @ 0x3c43c; q' "$elf"
r2 -Nq -c 'pd 12 @ 0x35270; pd 26 @ 0x3b478; pd 11 @ 0x3bde0; ps @ 0x687ac; q' "$elf"
```

Với bản 2.0, các nhánh ARM đã qua kiểm thử ở hai địa chỉ nạp bằng Unicorn. Chương trình thử trong Docker chroot dùng glibc ARM stock nạp ELF thật và xác nhận byte tại điểm gọi đã đổi trước khi gọi `UIA_SYSTEM_Open`.

Với bản 3.1 (`make radio_verify RADIO_ROOTFS=<rootfs>`):

- `tools/radio_patch/verify_patch.sh`: `build.py` sinh lại `patch_data.h` từ ELF stock + `radio.s` và so trùng byte với file trong repo; `verify.py` chạy các điểm gọi đã vá bằng Unicorn ở hai địa chỉ nạp.
- `tools/radio_patch/verify_hook.sh`: chạy trong chroot rootfs thật (QEMU user, glibc ARM stock) cho cả bản build thử lẫn payload. Với UIA/VBS mô phỏng: AM/FM/DAB/XM → `NONE` ở mọi tín hiệu (trước/sau `GetLastMode`, sau đăng ký lại), nguồn khác và callback ngoài MMUI giữ nguyên. Với `libjciuiasystem.so` THẬT: 10 vùng chuyển stock → đã vá qua cả `enable` lẫn luồng theo dõi; bản lệch 1 byte không bị ghi gì. Cuối cùng kiểm các dòng log.
- `tests/test_radio_package.sh`: vòng đời package, gồm ca md5 UIA lạ (vẫn cài, có cảnh báo).

Chưa kiểm được ngoài xe: quyền trang R-X sau khi vá (QEMU user không lộ mapping guest trong `/proc/self/maps`), hành vi âm thanh thật, và liệu VIP/TAU có phát trước MMUI. Cần chạy ma trận trên CMU thật.
