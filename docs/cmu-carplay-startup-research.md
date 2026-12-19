# Khởi động CarPlay trên Mazda Connect CMU 74.00.324A ADR

Phân tích tĩnh trên rootfs CMU-150 đã trích xuất. Xe dùng cả dây và không dây, và có lúc CarPlay lên chậm dù iPhone đã cắm trước khi bật ACC. Việc cần đo đầu tiên là độ trễ từ lúc bật ACC đến khi CMU sẵn sàng nhận iPhone qua USB. Hiện chưa có phiên SSH hoặc log từ CMU thật để đo từng chặng. Chưa sửa firmware, cấu hình trên xe hay recipe.

## Đường khởi động có dây

Hai cấu hình stock có cùng đồ thị phụ thuộc service. Theo chiều khởi động trước → sau, đường USB là `usb_drivers → jciUSBMGR → mfid → devicemanager → jciCARPLAY`. `usb_drivers` công bố `/var/run/usb_driver_ready`. `mfid` còn chờ `jciBCA`, dù iPhone kết nối qua dây. `jciBCA` cần `stage_bt`, `bds`, `dmserver`, `jciPA` và `settings`; `stage_bt` chờ `stage_3` và `emmc_mount`. `stage_3` chờ `jciMMUI`, còn `jciMMUI` và `dmserver` đều phụ thuộc `jciRadio`. Nhánh song song `mdnsd → carplayd` cũng phải sẵn sàng trước `jciCARPLAY`. Giữ các dependency này cho tới khi có timeline trên xe. [USB và mDNS](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm_WCP.conf:240), [jciCARPLAY](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm_WCP.conf:289), [jciBCA](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm_WCP.conf:383)

Địa chỉ dưới đây là VA ELF trong `/jci/carplay/blmjcicarplay.so`, dùng để đối chiếu symbol của bản stock.

| Mốc | Bằng chứng tĩnh |
| --- | --- |
| Device Manager nhận thiết bị | `vUSBMGRDevAttachedClb` tại `0x3da78` trong `/jci/devicemanager/libdevicemanager.so`. |
| CMU nhận trạng thái cổng USB | `UsbManager::UsbmgrUsbPortStatusSignalCallback` tại `0x16f9f0`. |
| Ô tô có thể bắt đầu phiên USB | `DeviceStateMachine::CanStartUsbSession` tại `0xf2d80` kiểm tra trạng thái phiên. Có event cổng USB vẫn cần qua điều kiện của state machine. |
| Thiết bị được kích hoạt | `CarPlaySMList::DeviceActivated` tại `0x134e8c`. |
| Kết quả tạo phiên | `CARPLAY_SetSessionCreateStatusSignal` tại `0x85dec`. |
| Tài nguyên màn hình sẵn sàng | `Mmui::SendScreenResourceReadySignal` tại `0xa4514` và `CARPLAY_ScreenResourceReadySignal` tại `0x8510c`. Đo thêm khung hình đầu tiên trên màn hình để phân biệt tài nguyên sẵn sàng với hình đã hiển thị. |

Khi đã cắm từ trước ACC, có hai giả thuyết cần tách bằng log. Nếu event USB tới muộn hơn `jciCARPLAY`, đo tiếp USB driver và nhận thiết bị. Nếu event tới sớm nhưng tạo phiên muộn, đối chiếu thời điểm state machine đủ điều kiện và các event retry. Những giá trị `ping_timeout`, `save_timeout` và `stop_timeout` trong SM mô tả giám sát hoặc dừng service, chưa có bằng chứng chúng là thời gian chờ trước khi kết nối.

## Đường không dây và phần optimizer đã làm

Đường cấp Wi-Fi stock chạy qua `stage_wifi → start_wifi → NMS_svc → blm_nms_svc`. `start_wifi` còn chờ `start_network`, nạp module, bật `wlan0` và tạo `/var/run/start_wifi_ready`. `stage_wifi` là script đánh dấu stage, phụ thuộc sẵn sàng của `stage_3` và Aha trong cấu hình stock. `stage_bt`, `stage_ir` và `stage_3` cũng chỉ có shebang. `stage_vr` có sleep 5 giây nhưng chính nó chờ `jciCARPLAY`, nên sleep này không trì hoãn khởi động service CarPlay. [SM wireless](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/sm/sm_WCP.conf:603), [script Wi-Fi](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/jci/scripts/start_wifi.sh:50)

Trong ELF CarPlay, `Nms::Wifi_Client_IPAddress_Check` tại `0xab684` gọi `BLM_NMS_GetInterfaceList` tại `0xab75c`. Đây là dấu mốc để truy kiểm tra IP sau khi Wi-Fi sẵn sàng. Chưa đo được thời lượng chặng này hoặc thời gian từ phát hiện iPhone đến tạo phiên không dây.

Recipe hiện có tắt 14 service, gồm TV/DVD/CD/DAB/SiriusXM, ứng dụng internet radio, traffic, offboard và kapture. Chạy bộ chỉnh cấu hình lên bản stock chỉ để xem diff cho ra 24 chỉnh sửa trên mỗi file. Nó đã đổi dependency Aha sang `stage_ir` cho `stage_wifi`, `stage_vr` và `stage_gap2`. Nó cũng gỡ dependency CD khỏi `jciMMUI`. Vì vậy lợi ích khởi động tiềm năng của việc bỏ Aha/CD đã nằm trong optimizer hiện tại. Cần biết optimizer thực sự đang bật trên xe trước khi quy chậm cho hai nhánh này. [Recipe đang dùng](/Users/elliotvu/Downloads/hud_osm/installer/packages/optimizer/recipe)

## Còn gì có thể tắt

| Nhóm | Đánh giá |
| --- | --- |
| `aap_service` và `jciAAPA` | Ứng viên A/B số một nếu xe không dùng Android Auto. Trong hai XML, chỉ `jciAAPA` phụ thuộc trực tiếp `aap_service`, và không service nào phụ thuộc trực tiếp `jciAAPA`. `aap_service` chạy cùng affinity CPU với `carplayd`. Có thể giảm cạnh tranh tài nguyên lúc boot, nhưng chưa có số đo. `blmjcicarplay.so` vẫn có đường `TerminateAASession`, nên cần thử cold boot cả dây/không dây, đổi transport và sleep/wake trước khi chốt. |
| Nhạc USB, Bluetooth media, SMS Mazda | `jciUSBM` có consumer `jciVUI`, `jciUSBMS` còn dùng bởi `jciITTS`. `jciBTMUSIC` và `jciMSG` không có consumer cứng trong SM, nhưng việc tắt sẽ mất tính năng native tương ứng và đồ thị không bao phủ kết nối runtime. Xếp sau Android Auto, chỉ khảo sát nếu đo cho thấy có cạnh tranh CPU hoặc I/O. |
| Navigation Mazda | `NNG` đã có `autorun=no` stock, còn `jcinavi` có thể phục vụ tính năng khác. Việc không dùng bản đồ Mazda chưa đủ để tắt `jciLDS` hoặc service thời gian; HUD hiện dùng dữ liệu LDS. |
| Các service dùng chung | Giữ USB manager, `mfid`, `devicemanager`, `bds`, `dmserver`, `jciBCA`, Wi-Fi/NMS, `jciRadio`, audio và resource manager, `jciMMUI`, camera lùi `jciBUCPSA` và `jciVideoctrl`. `jciCDRP` trông như service phụ nhưng binary có lớp cấp resource USB/BT/Wi-Fi CarPlay và cấu hình conflict; chưa có căn cứ tắt. |

## Đo A/B trên xe

Dùng cùng iPhone, cáp, cổng USB, trạng thái khóa màn hình và thời gian chờ sau khi tắt ACC. Quay video từ trước lúc bật ACC hoặc cắm cáp để có chung mốc. Ghi 5 lần cold boot mỗi ca, tách warm reconnect riêng; so median và dải min–max vì tình trạng chậm chỉ xuất hiện một số lần.

| Ca | Thao tác và cách đọc |
| --- | --- |
| A. Cắm sẵn trước ACC | Mô phỏng trường hợp chậm. Đo ACC → USB ready → `jciCARPLAY` ready → kết quả tạo session → khung hình đầu. |
| B. Cắm sau khi Mazda Home hiện | Đo từ lúc cắm đến session và khung hình. Cũng ghi ACC → Mazda Home để so khoảng chờ CMU với A. |
| C. Có dây, wireless được cô lập tạm thời | Nếu iPhone tự vào WCP rồi chuyển sang USB ở A/B, lặp lại bằng cách tạm dừng wireless trên iPhone trong một lượt đo, rồi bật lại. Giữ ca cấu hình dùng cả hai như thực tế để so tác động. |
| D. Chỉ wireless | Rút cáp, giữ thiết bị đã pair. Đo ACC → BT sẵn sàng → Wi-Fi ready → kết quả session → khung hình để so phần chung với A. |
| E. Thử giảm tải Android Auto | Chỉ sau baseline, thử một biến duy nhất. Lặp A và D với cấu hình thử và hoàn nguyên nếu không có cải thiện đo được hoặc sai hành vi. |

**Save Logs** hiện có thể lấy `diag.log` và log CarPlay bridge. Những log này hỗ trợ đối chiếu nhưng chưa chắc có timestamp OEM của USB/VBS, readiness hoặc screen-resource. Cấu hình syslog stock chuyển log đang chạy tới `/jci/tools/process-log /var/log/running_log/ 512` và ghi log lỗi vào `/data_persist/log/error_logs/`. Cần xác nhận xe hiện bật thu log, các chặng cần đo có phát log, và log của lần boot đó còn lưu. Nếu thiếu, dùng timeline video để so A/B và lấy log boot OEM trước khi chọn điểm tối ưu. Hiện chưa có bằng chứng để bỏ state gate, giảm timeout hay đẩy Bluetooth/Wi-Fi lên trước các dependency stock. [syslog-ng.conf](/Users/elliotvu/workspace/retrofit/extracted/rootfs1upd/rootfs/etc/syslog-ng.conf:183)

## Ghi mốc tự động với CarPlay Boot Timing

CarPlay Boot Timing là package riêng. Bộ ghi chạy trong cả hai lượt đo để chi phí quan sát giống nhau. Nó ghi hai mốc theo cùng đồng hồ monotonic kể từ khi hệ điều hành khởi động.

| Mốc | Nguồn dữ liệu |
| --- | --- |
| USB ready | Lần đầu bộ ghi thấy `/var/run/usb_driver_ready` do script stock tạo. Chu kỳ kiểm tra 100 ms. Mốc này đo USB stack sẵn sàng và chưa xác nhận iPhone đã được nhận. |
| Khung hình CarPlay đầu | Hook chỉ nạp vào `carplayd` ghi nhận khung hình CarPlay đã giải mã đầu tiên tại video sink. Mốc xảy ra trước khi panel thực sự quét khung hình. |

1. Trên CMU đang đỗ, cài **CarPlay Boot Timing**. Nếu đã cài **CarPlay USB Startup**, gỡ package đó để lấy baseline. Cắm cáp trước ACC rồi boot để lấy mốc có dây. Với wireless, rút cáp và lặp lại sau khi CMU đã tắt hẳn.
2. Mở **CarPlay Boot Timing → Save Logs** để lưu baseline. Log có nhãn `baseline` hoặc `cpusb_installed` và các mốc thời gian tính bằng mili giây. Bộ ghi quan sát trong 180 giây và ghi rõ mốc còn thiếu nếu hết thời gian chờ.
3. Bật **CarPlay USB Startup**, giữ **CarPlay Boot Timing** đã cài, rồi lặp hai ca với cùng iPhone, cáp và cổng USB. So mốc USB ready, mốc khung hình đầu và khoảng cách giữa hai mốc ở từng ca. Lặp vài lần nếu tình trạng chậm chỉ xảy ra thỉnh thoảng.
4. **Save Logs** lưu lần ghi hiện tại và lần trước nếu chúng tồn tại, vào một thư mục riêng bên dưới `logs/carplay-boot.*/` trên USB. Xuất log trước mỗi lần thay đổi cấu hình để giữ đủ bản đo. Gỡ **CarPlay Boot Timing** khi đã đo xong. Các file timing đã ghi vẫn được giữ để xuất lại.

`0 ms` là mốc đồng hồ kernel và có thể lệch so với lúc người dùng bật ACC. Có thể dùng video để đo riêng ACC → khung hình nhìn thấy trên màn hình.
