# Changelog

Mỗi package trong bộ cài USB có version riêng. Bản mới nhất nằm trên cùng.

## Mazda HUD (`nav`)

### 1.8 - 2026-12-23
_Chưa chạy thử trên xe._
- Sửa: CarPlay chưa gửi cự ly tới chỗ rẽ mà HUD đã đánh dấu làn rẽ theo làn Vietmap của ngã đứng trước. Nay các làn hiện trung tính cho tới khi có cự ly.
- Sửa: vừa qua một ngã, làn cũ của Vietmap bị ghép với ngã kế tiếp chỉ vì cùng số làn. Nay phải trùng cả hướng từng làn.
- Sửa: log chẩn đoán ghi "làn thẳng" khi thật ra HUD đang chỉ làn rẽ (làn trên HUD không đổi).

### 1.7 - 2026-12-23
_Chạy trên xe 23/12/2026, chuyến khoảng 10 phút, 1 lần rẽ phải và 1 vòng xuyến đúng; chưa có lần rẽ trái nào._
- Sửa: sắp tới chỗ rẽ mà làn Vietmap không có làn nào cho hướng rẽ đó, HUD gợi ý đi thẳng. Nay các làn hiện trung tính, không làn nào được đánh dấu.
- Sửa: ở vòng xuyến, làn được chọn theo góc của lối ra: gần thẳng thì làn thẳng, lệch phải/trái thì làn phải/trái, quay lại thì làn trái.

### 1.6 - 2026-12-22
_Log trên xe ngày 2026-12-23 cho thấy hai lỗi làn dưới đây đã hết ở các đoạn đã kiểm tra._
- Sửa: khi gần tới chỗ rẽ, làn nhảy qua lại giữa rẽ, thẳng và tắt, do Google Maps làm tròn cự ly tới 100 m. Nay làn bám theo dẫn đường CarPlay tới tận chỗ rẽ.
- Sửa: làn từ Vietmap không theo dẫn đường đang chạy khi Vietmap không gửi cự ly riêng.
- Thêm: thẻ HUD trong System Health vẽ hướng các làn của Vietmap.

### 1.5 - 2026-12-21
- Đổi: ô chọn "Secondary source enabled" trong Settings nằm bên phải, giống các dòng có sẵn của Mazda.

### 1.4 - 2026-12-21
- Đổi: System Health hiện Auto street là "On" thay cho số chế độ.
- Đổi: dòng "Secondary source enabled" dùng ô chọn thay cho dấu tích.

### 1.3 - 2026-12-20
- Đổi: khi không dẫn đường, làn hiện sớm hơn: cách nút 400-600 m tùy tốc độ (trước là 300-550 m).
- Đổi: làn đang hiện được giữ với nút cách tới 650 m.

### 1.2 - 2026-12-20
- Bỏ: chế độ Demo (10 km/h) của Speed Limit Alert. Còn lại Off, Visual và Audio & Visual.

### 1.1 - 2026-12-20
- Đổi: tốc độ giới hạn và làn của Vietmap luôn được ưu tiên. HKT hoặc Waze là nguồn phụ, mặc định HKT.
- Thêm: mục "Secondary source enabled" để bật/tắt nguồn phụ.
- Bỏ: các lựa chọn Off, Vietmap và bật/tắt làn. Cài đặt cũ được tự chuyển sang kiểu mới.
- Đổi: các dòng trong System Health theo cách chọn nguồn mới.
- Đổi: font và dấu phân cách của bộ cài.

### 1.0 - 2026-12-20
- Thêm: bộ cài hiện version của từng package và cho biết có bản mới, đã mới nhất hay trên xe đang mới hơn USB.
- Sửa: bấm Reboot now / Reboot later có phản hồi ngay.
- Bỏ: hai package `cptime` và `cpusb`.

## CMU Service Optimizer (`optimizer`)

### 1.1 - 2026-12-19
- Thêm: Save Logs, chép log và trạng thái của package ra USB.

### 1.0 - 2026-12-19
- Đổi: tách thành package riêng, cài và gỡ độc lập với Mazda HUD. Package tắt 14 service không dùng của CMU.

## Radio Autoplay (`radio`)

### 3.3 - 2026-12-19
- Thêm: Save Logs, chép log radio và trạng thái của package ra USB.

### 3.2 - 2026-12-19
- Sửa (lúc phát hành chưa kiểm chứng trên xe): radio vẫn tự phát sau khi tắt/bật ACC hoặc reboot nếu nguồn cuối là FM. Nay xe không lưu radio làm nguồn cuối, và radio được dừng một lần lúc khởi động.

### 3.1 - 2026-12-19
- Sửa: radio vẫn tự bật khi nguồn cuối là USB, Bluetooth hoặc CarPlay nhưng thiết bị không có mặt. Radio không còn được tự chọn làm nguồn dự phòng.
- Thêm: log `radio_*.log` để chẩn đoán.
- Thêm: bộ cài cảnh báo khi gặp phiên bản phần mềm giao diện CMU chưa biết.

### 3.0 - 2026-12-19
- Đổi: cách chặn không còn phụ thuộc vào đúng một bản build firmware.
- Đổi: chỉ chặn việc phát lại radio lúc khởi động. Phần chặn radio làm nguồn dự phòng tạm bỏ, có lại ở 3.1.

### 2.0 - 2026-12-19
- Đổi: package không còn sửa file gốc của Mazda, chỉ can thiệp trong bộ nhớ khi CMU chạy.

### 1.0 - 2026-12-19
- Thêm: package ngăn radio tự phát khi CMU khởi động. Vẫn chọn đài bằng tay được. Dành cho firmware 74.00.324A.
