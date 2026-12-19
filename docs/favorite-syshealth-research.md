# Nút Favorite mở System Health trên CMU 74.00.324A

## Đường đi của nút Favorite

Bản trích xuất `/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs` là CMU-150 74.00.324A theo `jci/version.ini`. Địa chỉ dưới đây là địa chỉ ảo trong ELF ARM, lấy từ disassembly của radare2.

| Thành phần | Bằng chứng |
| --- | --- |
| `jci/lib/libjciuiamgr.so` | `tuiButtonEventCallback` gọi `TUIMAPPER_MapButton2` tại `0x1b4d0`. |
| `jci/mmui/uia/libjciuiacommon.so` | `UIA_COMMON_Open` đăng ký `UIA_COMMON_ProcessKey` qua `TUIMAPPER_Register2` tại `0x5b40` và đăng ký các hàm kiểm tra nút của FIM tại `0x5b58`. |
| Nhấn ngắn | `UIA_COMMON_ProcessKey` tại `0x4a18` so sánh mã nút với `0x14` rồi kiểm tra `pressType == 0` tại `0x4b50`. Nó gọi `UIA_COMMON_InjectEvent_IntentSystemDisplay` tại `0x4bbc` và `UIA_COMMON_InjectEvent_Activate(..., "favorites")` tại `0x4bd0`. Nhánh này không kiểm tra app đang có focus. |
| Nhấn giữ | Đi qua nhánh riêng từ `0x4bdc`. Ngoài trường hợp Android Auto được bỏ qua, nhánh này đặt cờ beep và trả event `0x1cc` tại `0x4c5c`–`0x4c60`. |
| GUI Mazda | `jci/gui/common/js/Multicontroller.js` xử lý xoay, nghiêng, Select và Back qua DOM. Đường kích hoạt Favorites ở trên chạy trong MMUI. |

## CarPlay nhường màn hình cho Mazda

Trong `jci/mmui/uia/libjciuiacarplay.so`, `UIA_CARPLAY_ContextChangeNotificationCallback` đọc app đang giữ focus và context của nó. Khi chuyển từ `CarPlayUI` sang context native, callback có nhánh xin tài nguyên màn hình tại `0xbba0` và nhánh cập nhật màn hình native tại `0xbc64`. Quyết định phụ thuộc vào trạng thái tài nguyên và nhóm FIM của context đích. Callback nhận kết quả tài nguyên có đường gọi `carplay_dbus_video_stop` tại `0x18ef8` và `0x18f24`. Hàm này gọi `VIDEOCTRL_DeselectDevice` tại `0x125f0` và cập nhật vùng nhận touch tại `0x125f8`.

Trong `libjciuiacommon.so`, bảng `screen_list` gán `CarPlayUI` vào nhóm FIM `0x0a`. Mask của nhánh Favorite trong `FIM_MANAGER_ButtonRulesIsKeyDenied` tại `0xce24` có bit này bằng 0, nên quy tắc stock cho phép nút trong context CarPlay toàn màn hình. Favorites có mục riêng với danh sách context rỗng tại `0x668dc`, nên `FIM_GROUPS_GetFIMGroupLib` trả `0x13` tại `0xbad4`. Nhóm này đi tiếp tới nhánh xin tài nguyên hiển thị của CarPlay, nơi chỉ bỏ qua nhóm `0x14`.

Đây là đường chuyển quyền hiển thị native có sẵn trong firmware. Kết hợp với nhánh `Activate("favorites")`, nó cho thấy cách tận dụng luồng stock để mở System Health khi CarPlay đang chiếm màn hình. Kết quả cụ thể của một lần nhấn Favorite khi đang ở CarPlay, thời điểm video nhường màn hình và việc audio/route tiếp tục cần đo trên CMU thật.

## Cách map trong bộ cài

1. `src/health_svc/favorite_mmui.c` bọc callback của app Common qua `TUIMAPPER_Register2` trong tiến trình `jciMMUI`. Callback vẫn gọi handler gốc và trả lại nguyên kết quả. Khi `key == 0x14`, `pressType == 0` và handler trả `0x74`, hook ghi tín hiệu dùng một lần vào `/tmp`. Bộ cài kiểm tra phiên bản qua menu patcher và đối chiếu hai binary MMUI trước khi thêm preload cho cấu hình có dây và WCP.
2. Sau khi GUI đã ổn định ở `FavoritesRadioTab`, `FavoritesCommTab` hoặc `FavoritesNaviTab`, khối trong `scripts/apps-menu.sh` hỏi `health_svc` có tín hiệu mới không. Endpoint `POST /favorite` tiêu thụ tín hiệu và bỏ tín hiệu quá 5 giây. GUI dùng lại loader System Health nếu template Favorites vẫn giữ focus. Lần mở Favorites từ AM/FM và lần bấm giữ đi theo hành vi stock. Overlay tự đóng khi app, context hoặc sequence đổi.
3. Firmware có `displayedFunction` trong bảng context và gọi `templateDisplayed()` sau khi GUI hoàn tất transition. GUI chỉ kiểm tra vòng đời template. Quyền hiển thị video tiếp tục do MMUI và CarPlay xử lý.

Điểm tích hợp GUI nằm ở `jci/gui/framework/js/BaseApp.js` (dòng 294), `jci/gui/framework/js/GuiFramework.js` (dòng 1603), và `jci/gui/apps/favorites/js/favoritesApp.js` (dòng 284). Hai phần của System Health nằm ở `scripts/apps-menu.sh` và `src/apps/syshealth/syshealth.js`. Back ở màn hình chính System Health hiện đóng overlay và lộ context bên dưới. Nếu đi theo luồng trên thì context đó là Favorites. Quay thẳng sang CarPlay bằng Back là hành vi riêng.

## Kiểm chứng

- `make apps_test` dùng `systemApp.js` stock và mô phỏng transition CarPlay sang Favorites, mở lại trong cùng context và bỏ tín hiệu khi camera lấy focus. Biến thể mzd-tweaks 1.0.1 được bỏ qua nếu thiếu fixture.
- Thử preload ARM với glibc của firmware và mapper giả xác nhận chỉ bấm ngắn tạo tín hiệu, còn callback trả nguyên kết quả stock. `make health_smoke` kiểm tra tín hiệu được đọc một lần và hết hạn đúng. Cài, cài lại và gỡ trên bản sao của cả hai file cấu hình SM trả lại đúng nội dung stock.
- Trên CMU đang đỗ, thử nút stock trước từ Mazda Home và CarPlay fullscreen. Đối chiếu log `MMUI_COMMON` cho `JCI_KEY_FAVORITES: TUIMAPPER_PressType_Short`, log `MMUI_CARPLAY` cho chuyển tài nguyên/video, và context GUI cuối. Khi có shortcut, kiểm tra một lần mở mỗi lần nhấn, vào lại khi đang ở Favorites, trở lại CarPlay bằng điều khiển stock và việc audio/route còn chạy. Kiểm tra thêm nhấn giữ, mở Favorites từ AM/FM, và trường hợp màn hình camera lấy ưu tiên.

SHA-256 của các ELF chính:

```text
libjciuiacommon.so   6158cd79f4b812f9ab361fce4ac5cc4fe97bcf10c3e274ad031e2bf974477d18
libjciuiacarplay.so  b0d009a21655d306e5795d949c02a85c5415a427d803c1b096513dc4d65f2c40
```
