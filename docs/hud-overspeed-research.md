# Nghiên cứu vòng cảnh báo quá tốc độ trên HUD Mazda

Cập nhật ngày 2026-12-17. Đã đối chiếu video, mã bộ test và firmware CMU 74.00.324. Đã xác nhận trên xe đích có vòng cảnh báo và một đợt ba tiếng bíp với biển 10 km/h do USB test gửi.

## Hành vi cần tái hiện

Trong đoạn giây 5–8 của [video CX‑5 Premium 2024](/Users/elliotvu/Downloads/POV%20-%20Mazda%20CX5%20Premium%202024%20d%C3%B9ng%20Android%20Box%20%C4%91%C6%B0a%20Vietmap%20Live%2C%20Google%20Maps%20hi%E1%BB%83n%20th%E1%BB%8B%20HUD%20%20%23NKNAUTO.mp4), các khung hình trước khi chuyển cảnh cho thấy số 50 vẫn hiện khi xe hiển thị 51–52 km/h. Viền ngoài nở nhẹ và chuyển sang màu hổ phách. Video minh họa hiệu ứng cần đạt, nhưng không xác định nguồn tín hiệu kích hoạt. [Tài liệu Mazda CX‑5 2024](https://www.mazdausa.com/static/manuals/2024/cx-5/contents/05280103.html) mô tả vùng quanh biển chớp ba lần rồi sáng cố định nếu xe tiếp tục vượt ngưỡng.

## Bằng chứng từ firmware

Firmware nằm ở `/Users/elliotvu/workspace/retrofit/extracted`. `versions.ini` ghi `74.00.324`. Các đường dẫn trong bảng tính từ `rootfs1upd/rootfs/jci/`. Địa chỉ là địa chỉ ảo trong ELF do radare2 báo.

| Tệp | Kết quả kiểm tra tĩnh |
| --- | --- |
| `nng/ux/jci_mazda_api.zip` | Lua bytecode trong `ui_jci_mazda/common/ui/jci_mazda_api.lua` chứa `sc_GetSpeedLimitInfo` và `GuidanceChangedForHUD`. Các observer trong `jci_mazda_api_obs.ui` theo dõi cấu hình biển, chế độ cảnh báo và ngưỡng. |
| `navi/svcjcinavi.so` | `NNGAPISERVERGUIDANCE_GuidanceChangedForHUD_Handler` ở `0x5cc54` gọi `NAVI_SendHUDGuidaceDataToVBS`. Hàm này ghi giới hạn tại `0x5bf48` và mã đơn vị tại `0x5bf5c`. `thUpdateGuidanceChangeToHUD` gọi `VBS_NAVI_SetHUDDisplayMsgReq` tại `0x53070`. |
| `vbs/modules/libjcimod_navigation.so` | `VBS_NAVI_SetHUDDisplayMsgReq_svc` ở `0x4f00` đọc các trường rồi đóng gói để chuyển tiếp. D-Bus dùng struct `(uqyqyy)` gồm biểu tượng chỉ đường, khoảng cách, đơn vị khoảng cách, giới hạn, đơn vị giới hạn và `text_ID3` dùng để đồng bộ. Chưa thấy trường riêng cho quá tốc độ, màu hoặc kích thước viền trong frame này. |
| `settings/configurations/blm_settings-system.xml`, `vbs/modules/libjcimod_settings.so` | Nhóm `SpeedLimitInformation` có `SpeedSignHUD`, `SpeedLimitCaution`, `CautionSpeed` và các mục theo loại HUD. Cấu trúc phản hồi cấu hình HEC có `SpLmt_OnOff`, `SpLmt_Caution`, `SpLmt_SpLvl`. API `com.jci.navi2NNG` cũng khai báo các getter hiển thị biển, chế độ cảnh báo và ngưỡng vượt tính theo km/h. |

`SetTSRNavigationSignal` là một đường riêng. Struct `(ybby)` chứa mã quốc gia, cờ có dữ liệu dẫn đường, cờ khu dân cư và phân loại đường. `TSR_HUD_BehaviorToNNG` ở `0x6971c` trong `svcjcinavi.so` chọn hành vi theo tổ hợp loại xe, HUD và TSR. Cần đối chiếu cấu hình trên xe đích nếu NNG gốc và mod cho kết quả khác nhau.

Giả thuyết cần kiểm chứng là cụm đồng hồ/HUD nhận giới hạn từ đường dẫn đường, so với tốc độ xe theo cấu hình cảnh báo và tự vẽ vòng. Phân tích CMU chưa xác định được ECU nào thực hiện phép so sánh hoặc dựng animation, điều kiện chính xác để biển do mod gửi được dùng cho cảnh báo, hay thời lượng và biên độ hiệu ứng.

### Cài đặt phải kiểm tra trước khi thử

- `SpeedLimitInformation/SpeedLimitCaution` là chế độ **Speed Limit Alert**. Trong `gui/apps/vehsettings/js/vehsettingsApp.js`, mục này gửi `SetSLC` với `SLC_Off`, `SLC_Sign` hoặc `SLC_Sign_Buzzer`, tương ứng **Off**, **Visual** và **Audio & Visual**. Firmware cũng có mục `SpeedLimitCautionCHUD` cho biến thể CHUD. [Mô tả các chế độ trong tài liệu Mazda CX‑5 2024](https://www.mazdausa.com/static/manuals/2024/cx-5/contents/05282902.html)
- `SpeedLimitInformation/CautionSpeed` là **Alert Threshold**, có các mức **+0**, **+5** và **+10 km/h**. `SpeedSignHUD` là cài đặt hiển thị biển riêng. Một xe có thể hiện biển 10 nhưng không chạy vòng hoặc còi Mazda khi **Speed Limit Alert** đang **Off**.
- Chưa đọc trạng thái thực tế trên xe đích. Bộ USB hiện tự đặt **Audio & Visual** và **+0** cho đường cài đặt CX‑5, rồi đọc lại qua `com.jci.settings.Get_Settings_S16` trước khi gửi biển. Hàm `dump_hud_settings` trong [installer chính](../installer/run.sh#L165) cũng đọc được các trường S16 này nếu cần đối chiếu log.

Đường ghi cấu hình của Mazda khi người dùng đổi mục này:

| Giao diện | Registry S16 | Selector HEC trong bảng của BLM Settings |
| --- | --- | --- |
| **Speed Limit Alert** `Off / Visual / Audio & Visual` | `SpeedLimitCaution = 1 / 2 / 3` | `0x69` |
| **Speed Limit Alert** trên nhánh CHUD | `SpeedLimitCautionCHUD = 1 / 2 / 3` | `0x6d` |
| **Alert Threshold** `+0 / +5 / +10 km/h` | `CautionSpeed = 1 / 2 / 3` | `0x6a` |

- Sự kiện GUI `SetSLC` và `SetCautionSpeed` đi tới `Blm_Set_SLC` (`0x2930c`) và `Blm_Set_CautionSpeed` (`0x297d4`) trong `mmui/uia/libjciuiavehsettings.so`. Hai hàm chuyển lựa chọn sang giá trị registry. Nhánh CHUD gọi setter của `SpeedLimitCautionCHUD` và setter `SpeedLimitCaution_Disable`.
- `lib/libjcisettings_client.so` chuyển các setter sang `SETTINGS_Client_ExtSet_S16`. Trong `settings/svcjciblmsettings.so`, `BLM_SETTINGS_VBS_CreateFunctionsCorrespondingList` đăng ký từng key với `VBS_SETTINGS_SetHECCustomizeRequest1`, getter `GetHECCustomizeStatus2` và callback phản hồi riêng. Các cụm đăng ký bắt đầu lần lượt ở `0xb817c`, `0xb830c` và `0xb83d4`. Đây là ba selector cấu hình HEC, khác với giá trị S16 trong registry.
- Khi nhánh đồng bộ NNG được bật, `svcjcinavi.so` còn chuyển thay đổi đến NNG qua `SetSpeedLimitCaution` (`0x66934`) và `SetSpeedLimitCautionSpeed` (`0x66e7c`). NNG nhận mode theo bitmask API và ngưỡng quy đổi theo tốc độ, nên không dùng trực tiếp cách mã hóa `1/2/3` của registry cho cả hai.

Đây là bằng chứng tĩnh rằng mục của Mazda có đường xuống HEC. Chưa thu bản tin thực tế trên xe đích để xác nhận HEC chấp nhận biển do USB gửi làm đầu vào cảnh báo.

### Nơi lưu cấu hình và nơi so tốc độ

- **Nguồn cấu hình Mazda** là registry của CMU, nhóm `com/jci/blm/settings/SpeedLimitInformation`. Trong `svcjciblmsettings.so`, `settings_GenericSet_resp_cb` gọi `SetRegistry` ở `0x534c4`. Đường đồng bộ từ VBS cũng có nhánh S16 trong `BLM_SETTINGS_Set_VBS_Vehicle_NotificationSingle` gọi `SetRegistry_S16` ở `0xbdddc` và phát OnChange. Hai key có setter/getter riêng cho HEC như trên. Chưa xác định được chỗ lưu bền vững bên trong ECU HEC.
- **NNG có phép so sánh riêng cho cảnh báo trên bản đồ.** Khi `jci.show_speeding_setting_menu` tắt, các observer của NNG dùng mode Mazda để cập nhật `warning.speedlimit_warning_visual` và `warning.speedlimit_warning_voice`, và dùng ngưỡng Mazda để cập nhật `warning.speedwarn_alt_tolerance` và `warning.speedwarn_tolerance`. Trong `data.zip` → `navigatemap.lua`, bytecode hàm `sc_GetAdvancedSpeedLimitPhase` (dòng nguồn 852–860) trả pha 0 khi chưa vượt giới hạn, pha 1 khi đã vượt nhưng còn trong dung sai, và pha 2 khi vượt cả dung sai. `navigatemap.ui:151–183` dùng pha đó để vẽ biển trên bản đồ. Khi menu cảnh báo riêng của NNG hiện, hai observer bỏ qua đồng bộ để menu NNG điều khiển các model của nó.
- **Vòng HUD có đường dữ liệu riêng.** Frame HUD đã truy vết mang giá trị biển và đơn vị. Cấu hình mode/ngưỡng đi xuống HEC qua đường customization riêng. Cấu trúc này phù hợp với giả thuyết cảnh báo HUD được xử lý ở phía xe. Firmware CMU chưa cho thấy mã phép so tốc độ để kích vòng trên ECU và chưa xác nhận cụm xử lý dùng biển do mod gửi.
- **Speed Alarm đặt tay** có hai key riêng là `Vehicle/SpeedAlarm` và `Vehicle/SpeedAlarmPrev`. Giao diện gửi `SetSpeedAlarmOnOff` và `SetSpeedAlarm`, và `Blm_Set_SpeedAlarmCAN` gọi `SETTINGS_Client_ExtSet_SpeedAlarm`. Tài liệu Mazda mô tả chức năng này cảnh báo khi vượt tốc độ đặt sẵn và có thể hiện trên cụm đồng hồ. Chưa có bằng chứng cần ghi các key đó để bật vòng quanh biển giới hạn trên HUD. [Tài liệu CX‑5 về Vehicle Speed Alarm](https://owners-manual.mazda.com/gen/en/cx-5/cx-5_8gj7eo18b/contents/05020454.html)

### Navigation → Settings → Warning Settings

Các file dưới đây nằm trong thư mục `nng/` của firmware. Các bản tương ứng trong `nng_twn/` có cùng nội dung theo SHA‑256.

| Mục | Tác dụng trong NNG |
| --- | --- |
| **Alert Points**, **Speed Cameras** | `ux/speedcam.zip` thêm các dòng vào menu qua `speedcam_mods.ui`. Các handler trong bytecode `speedcam.lua` ghi `warning.speedcam_visualtype_<id>` và `warning.speedcam_soundtype_<id>` theo nhóm điểm. Ví dụ điểm cảnh báo có thể là khu trường học hoặc đoạn giao đường sắt. |
| **Warn For Cameras → Only when speeding** | Bytecode `speedcam.lua` dòng nguồn 189–215 mã hóa 0 là tắt, 1 là chỉ khi quá tốc độ, 2 là luôn cảnh báo khi tiếp cận. Chế độ Visual chỉ bật trường hình ảnh. Audio and Visual bật cả hai. `speedcam_mods.ui:2` yêu cầu có camera hiện tại hợp lệ và dùng `navigation.curr_speedcam.need_overspeed_warn` để chặn phần hình ảnh khi chế độ là 1. Đây là điều kiện cho camera sắp tiếp cận. |
| **Speeding** | `data.zip` → `setting.ui:61`; handler `setting.lua` dòng nguồn 308–320 ghi `warning.speedlimit_warning_visual` và `warning.speedlimit_warning_voice`. Boolean lần lượt là tắt/tắt, bật/tắt, hoặc bật/bật cho Off, Visual Only và Audio and Visual. `navigatemap.ui:151–183` dùng pha cảnh báo để đổi sprite, màu chữ và nền biển trên màn hình bản đồ. |
| **Speed Limit → Only when speeding** | `setting.ui:62,74–76` đổi `lua.speedWarningAlwaysVisibleChk`. `navigatemap.ui:56–57` dùng nó cùng `warning.driveralert.near_speed_limit` để quyết định khi nào vẽ biển trên bản đồ. Điều kiện nội bộ là `near_speed_limit`; chưa xác định chính xác ngưỡng của model đó. Đây là một mục khác với **Warn For Cameras**. |

**Speeding** và **Speed Limit** chỉ hiện khi `jci.show_speeding_setting_menu` bật. `svcjcinavi.so` chọn cờ theo tổ hợp HUD/TSR/loại xe trong `TSR_HUD_BehaviorToNNG`, rồi gửi `SetShowSpeedingSettingMenu` tại `0x2a6f4`. Khi menu nội bộ bị ẩn, observer `sc_setSpeedLimitCaution` và `sc_setSpeedLimitCautionSpeed` trong `ux/jci_mazda_api.zip` lấy cấu hình Mazda đưa vào các model cảnh báo của NNG. Bytecode `jci_mazda_api.lua` dòng nguồn 1617–1640 xác nhận chế độ `Visual`/`Audio` và ngưỡng đi theo hướng CMU → NNG ở nhánh này.

Đường gửi HUD trong cùng bytecode dùng `sc_GetSpeedLimitInfo` (dòng nguồn 399–420) đọc giới hạn đường hợp lệ hoặc giới hạn có điều kiện và đưa giá trị cùng đơn vị vào `GuidanceChangedForHUD` (dòng nguồn 422–477). Hàm lấy giới hạn không đọc chế độ camera hay cờ cảnh báo hình/tiếng của menu NNG. Chưa thấy đường từ các nút **Warning Settings** này đến một lệnh bật vòng HUD.

Nhánh `EDistanceUnit.MeterKm` của `sc_GetSpeedLimitInfo` nạp mã đơn vị **3** trong Lua bytecode của bản firmware đã đọc. Nhánh chuyển sang mph nạp **2**. `svcjcinavi.so` chuyển trường đơn vị từ callback HUD vào frame VBS. Bản USB dùng unit **3** kèm thiết lập tự động đã được thử trên xe, nhưng người thử không thấy biển hoặc nghe âm báo và chưa có log để xác định bước lỗi. Bản chẩn đoán quay về unit **1** của mod đang hiển thị được biển, và tiếp tục gửi biển khi không xác minh được cấu hình Mazda.

[Hướng dẫn của Mount Gravatt Mazda](https://www.mountgravattmazda.com.au/blog/tips-n-tricks/activating-speed-camera-and-alert-point-notifications/) mô tả **Warn For Cameras** và xác nhận cảnh báo camera phụ thuộc vào vị trí có trong dữ liệu bản đồ.

## Mod và bộ test hiện tại

- [build_msg1](../cphud/hud/hud_logic.cpp#L504) trước đây gán giới hạn và đơn vị về 0 ở tick lẻ khi quá tốc độ. Bản mod mới gửi nguyên giá trị giới hạn và mã đơn vị 1 để Mazda xử lý cảnh báo.
- [splim_engine](../drive_assist_svc/da_engine.cpp#L599) đã bỏ phần so tốc độ CAN để nhấp nháy và phát bíp riêng. Nhịp ẩn biển từ map matcher khi giới hạn chỉ là suy đoán vẫn được giữ.
- Bộ USB cũ thử các giá trị cố định 50/80/5, đổi giới hạn 50 ↔ 0 và đổi mã đơn vị 1 ↔ 2. Tên bước gọi unit 2 là của NNG. Cần xác nhận giá trị thực trên xe đích bằng bản tin gốc.
- [Bộ USB hiện tại](</Users/elliotvu/Downloads/hud_osm/installer_hudtest/Huong dan.txt>) thử đặt `CautionSpeed=1` và `SpeedLimitCaution=3` qua `Set_Settings_S16` rồi đọc lại. `key_actions` lần lượt là `0x006a0204` và `0x00690204`. Bản chẩn đoán gửi **10 km/h** với unit **1** trong sáu phút kể cả khi dịch vụ Settings không xác nhận được chế độ cảnh báo. Nó cố khôi phục cấu hình trước khi gửi biển nếu một thao tác ghi lỗi giữa chừng và giữ bản sao ở `/data_persist/hudtest-mazda.restore` nếu khôi phục thất bại. Log ghi kết quả Setup, phản hồi VBS và được cập nhật ra USB ngay khi bắt đầu, mỗi hai giây khi có dữ liệu mới và khi kết thúc. Đã build ARM, kiểm checksum và giả lập lỗi đọc, lỗi ghi, cùng đường khôi phục. Kết quả trên xe được ghi ở phần bên dưới. [Mã nguồn bộ test](/Users/elliotvu/Downloads/hud_osm/tools/hudsigntest.c)

## Bước tiếp theo

Log lượt dùng payload `159be3ffe948a90a2c80f7d97cfba3f7` xác nhận `CautionSpeed=1` (+0) và `SpeedLimitCaution` ban đầu bằng 1 (Off). Lệnh đặt Audio & Visual trả `236` (`0xEC`). Bảng `SETTINGS_ErrorStringArray` trong `libjcisettings_client.so` ánh xạ mã đó tới trạng thái yêu cầu đã được gửi sang bus Settings. Lần đọc ngay sau đó trả `SpeedLimitCaution=3`, nhưng installer chỉ chấp nhận mã 100 cho setter nên đi vào nhánh khôi phục và gửi yêu cầu trả về Off **trước** khi gửi biển 10. HUD trả 100. Log dừng tại phản hồi HUD, nên chưa biết trạng thái cuối cùng của việc khôi phục. Lượt này không kiểm chứng được tiếng báo khi Audio & Visual được duy trì. Cần xử lý mã 236 như trạng thái đã gửi và chờ readback trước khi quyết định giữ hay khôi phục cấu hình.

Payload `dafc2e42377498a8433f9857bbe9bff0` đã sửa setter để nhận `236` và đọc lại tối đa 10 lần, cách nhau 300 ms. Getter vẫn yêu cầu `100`. Cùng cơ chế đọc lại áp dụng khi khôi phục cấu hình gốc. Đã thử bằng mock với cả trường hợp áp dụng chậm và trường hợp giá trị không đổi hết thời gian chờ. Đã cập nhật và kiểm tra checksum trên USB `NO NAME`. Log trên xe xác nhận setter trả `236`, getter đọc được `SpeedLimitCaution=3` với `status=100`, ngưỡng +0 được xác nhận và dịch vụ HUD trả `status=100`. Người thử thấy animation trên HUD và nghe một đợt ba tiếng bíp. Hành vi đó phù hợp với chế độ Audio & Visual theo tài liệu CX‑5 2024. Chưa xác nhận trên xe thời điểm đủ điều kiện kích hoạt đợt mới sau khi tốc độ giảm. Log có dòng `hudsigntest exit=3` xen trước phản hồi HUD và không có dòng xác nhận khôi phục, nên chưa kết luận được trạng thái cài đặt sau lượt thử. Người dùng đã hủy thử nghiệm Speed Alarm đặt tay. [Tài liệu cảnh báo quá tốc độ CX‑5 2024](https://www.mazdausa.com/static/manuals/2024/cx-5/contents/05282902.html)

Log lượt chạy trên USB cho thấy biển unit 1 được chấp nhận (`SetHUDDisplayMsgReq reply status=100`). Bus service không có tên `com.jci.settings`, còn bus HMI trả `Get_Settings_S16` với đủ 12 byte và `status=100`. Bản test cũ đã nhầm `100` thành lỗi nên thoát nhánh cấu hình trước khi gửi setter. Đã sửa theo mã thành công thực tế `0x64` và kiểm tra luồng ghi, đọc lại và khôi phục bằng mock trả về mã này. Installer cập nhật `hudtest_log.txt` trên USB ngay khi bắt đầu và mỗi hai giây nếu log có thêm dữ liệu, rồi ghi bản cuối khi tiến trình kết thúc.

1. Cắm USB khi xe đứng yên, kiểm tra biển 10 xuất hiện và đối chiếu log `Mazda: Audio & Visual, threshold +0 verified`. Dòng này xác nhận giá trị đọc lại từ Settings.
2. [Installer chính](../installer/run.sh#L166) áp dụng Audio & Visual / +0 khi Install hoặc Update bằng cùng hai key đã thử. Setter chấp nhận 100 hoặc 236 và chờ getter xác nhận. Installer lưu giá trị gốc cho lần Uninstall, với điều kiện giá trị hiện tại còn khớp giá trị do installer đặt. Đã mô phỏng lượt cài, đọc lại trễ, gỡ và khôi phục khi ghi lỗi. Chưa xác nhận bản mod cài đầy đủ trên xe.

Tiêu chí xác nhận là số giới hạn vẫn đọc được xuyên suốt, vòng hổ phách xuất hiện khi vượt ngưỡng, và quay về trạng thái bình thường khi hết cảnh báo.

## Mục Speed Limit Alert trong HUD Settings

Bộ cài cho firmware 74.00.324A thêm mục **Settings > AD-Disp > Speed Limit Alert**. Mỗi lần vào tab, listener đọc trực tiếp `SpeedLimitInformation/SpeedLimitCaution` của CX-5 qua Settings D-Bus. Màn hình hiển thị **Off**, **Visual**, **Audio & Visual** hoặc **Unavailable** nếu dịch vụ chưa trả trạng thái. Mỗi lần chọn sẽ chuyển vòng **Off → Visual → Audio & Visual → Demo → Off** dựa trên chế độ đọc được từ xe. Sau khi ghi, UI hiển thị giá trị đọc lại từ xe. Mã 236 chỉ xác nhận lệnh đã được gửi tới VBS. Mục này không ghi `CautionSpeed`. Lần cài đầu vẫn đặt ngưỡng +0 và Audio & Visual như bản đã thử, các lần cập nhật giữ chế độ Mazda hiện tại.

Đã vá thử JS gốc đúng checksum và kiểm tra cú pháp. Mock UI kiểm tra đọc khi mở tab, hiển thị ba chế độ, chặn bấm lặp lúc đang ghi và hiển thị Unavailable khi mất dịch vụ. Mock D-Bus kiểm tra mã 236 đến trước readback, lỗi ghi và trường hợp dịch vụ không sẵn sàng. Menu mới chưa được kiểm tra trực tiếp trên xe.

**Demo** chỉ bật sau khi đọc được Audio & Visual từ Mazda. HUD dùng giới hạn 10 km/h từ trạng thái tạm trong tiến trình, trong khi nguồn dữ liệu thực vẫn cập nhật bình thường. Bấm tiếp sẽ ngắt giá trị thử ngay cả khi dịch vụ Mazda không phản hồi. Khi dịch vụ hoạt động, lần bấm đó chuyển chế độ Mazda sang Off. Demo không ghi ngưỡng vượt tốc độ hoặc cấu hình nguồn dữ liệu.
