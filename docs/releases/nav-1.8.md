# Mazda HUD 1.8 - 2026-12-23

## Tóm tắt
Bản sửa làn khi đang dẫn đường: tránh đánh dấu làn rẽ sớm một ngã khi làn Vietmap còn là của ngã trước.

## Có gì mới / đã sửa
- Trước đây, lúc CarPlay mới bắt đầu dẫn đường và chưa gửi cự ly, HUD có thể chỉ làn rẽ theo làn Vietmap của ngã đứng trước vòng xuyến. Nay các làn hiện trung tính (không làn nào được đánh dấu) cho tới khi có cự ly.
- Trước đây, vừa qua một ngã, làn cũ của Vietmap được coi là của ngã kế tiếp chỉ vì cùng số làn. Nay dữ liệu bản đồ của ngã kế tiếp phải trùng cả số làn lẫn hướng từng làn mới được dùng để xác nhận.
- Log chẩn đoán ghi đúng lý do là "làn rẽ" khi tập làn rẽ trùng với tập làn thẳng. Làn trên HUD không đổi.

## Cách cập nhật
Chép bộ cài vào USB, cắm vào xe, mở package Mazda HUD rồi chọn Update. Xe cần reboot sau khi cài.

## Đã kiểm tra
- Trên máy phát triển: test logic và ghép nguồn của navigation_hud_svc (310 kiểm tra, không lỗi), gồm ba tình huống lấy từ log xe của bản 1.7; hud_logic_test và smoke test của navigation_hud_svc.
- Không chạy bộ test đầy đủ và test bộ cài.
- Chưa chạy thử trên xe.

## Hạn chế còn biết
- Sau khi rẽ, làn Vietmap cũ có thể còn hiện khoảng 3 giây.
- Ở ngã mà hướng làn trong bản đồ khác với Vietmap (ví dụ bản đồ ghi chếch phải, Vietmap ghi rẽ phải), làn rẽ chỉ được đánh dấu khi còn cách chỗ rẽ 150 m trở lại.
