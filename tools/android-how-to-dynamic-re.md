# Hướng dẫn RE động app Android (emulator arm64 + Frida)

## 1. Đã cài gì, ở đâu
- Android SDK: `~/Library/Android/sdk` (platform-tools, emulator, cmdline-tools, android-34, image `google_apis;arm64-v8a`).
- AVD `re34` (Pixel 6, API 34, google_apis, không Play Store → `adb root` chạy được).
- JDK temurin 21; frida 17.30.1 (pyenv), objection 1.12.5 (pipx), apktool, jadx/jadx-gui, mitmproxy/mitmweb (brew).
- frida-server: `~/re-tools/android/frida-server-17.30.1-android-arm64` (PHẢI trùng version `frida --version`).
- Công cụ: `~/re-tools/android/are.sh`; script Frida: `~/re-tools/android/scripts/{ssl_unpin,trace_ble,native_libs}.js`.

## 2. Quick start
```sh
eval "$(~/re-tools/android/are.sh env)"
~/re-tools/android/are.sh boot            # WRITABLE=1 để -writable-system
~/re-tools/android/are.sh install app.apk # hoặc thư mục split / .xapk / .apks
~/re-tools/android/are.sh frida           # đẩy + chạy frida-server
~/re-tools/android/are.sh spawn com.foo.app ~/re-tools/android/scripts/ssl_unpin.js
~/re-tools/android/are.sh logcat com.foo.app
```
Lấy tên package: `adb shell pm list packages | grep foo`.

## 3. Phân tích tĩnh trước
- `jadx-gui app.apk` đọc Java/Kotlin; tìm chuỗi UUID, "Gatt", "write", URL.
- `apktool d app.apk -o out` lấy smali, manifest, resources.
- Native lib: `unzip -l app.apk | grep '\.so'` (thư mục `lib/arm64-v8a/`).
- Flutter: có `libflutter.so` + `libapp.so` → logic nằm ở Dart AOT trong `libapp.so`; dùng blutter / reFlutter (skill `reversing-flutter-apps`). Java chỉ là vỏ.
- React Native: `assets/index.android.bundle` (Hermes bytecode hoặc JS) → skill `reversing-react-native-apps`.
- Xamarin/Unity: `assemblies/*.dll`, `libil2cpp.so` + `global-metadata.dat`.

## 4. Động: frida / objection
```sh
frida-ps -U                      # liệt kê tiến trình
frida -U -f com.foo.app -l scripts/ssl_unpin.js     # spawn (Frida 17: bỏ --no-pause)
frida -U -n "Tên app" -l x.js    # attach
objection -g com.foo.app explore
  android sslpinning disable
  android hooking list classes
  android hooking watch class com.foo.Bar
  android hooking watch class_method com.foo.Bar.baz --dump-args --dump-return
frida-trace -U -f com.foo.app -j '*Gatt*!write*'
frida-trace -U -f com.foo.app -i 'open'      # hàm native
```
Ghi chú Frida 17: `Module.findExportByName` tĩnh đã bị bỏ → dùng `Module.getGlobalExportByName(...)` hoặc `Process.getModuleByName('x.so').getExportByName(...)` (xem `native_libs.js`).

## 5. Bắt traffic (mitmproxy)
```sh
mitmweb --listen-port 8080
~/re-tools/android/are.sh proxy on 8080     # emulator thấy host qua 10.0.2.2
~/re-tools/android/are.sh cert              # CA hệ thống (xem 7)
~/re-tools/android/are.sh proxy off
```
App pin cert: thêm `ssl_unpin.js`. App bỏ qua proxy hệ thống (Flutter, một số lib native) → cần reFlutter hoặc hook socket/`iptables` redirect.

## 6. BLE
- Emulator KHÔNG có Bluetooth thật → app BLE (như Vietmap HUD) không kết nối được thiết bị.
- Cách làm: (a) máy Android thật đã root (Magisk + frida-server cùng version) rồi `trace_ble.js`; (b) trên emulator dùng Frida giả lớp GATT (hook `BluetoothGatt`/callback trả dữ liệu giả) để xem app xử lý ra sao.
- `trace_ble.js` log `writeCharacteristic`, `writeDescriptor`, `setCharacteristicNotification`, `onCharacteristicChanged/Read` (UUID + hex), và filter của `startScan`.
- Liên quan RE Vietmap: bản Android bổ sung cho nhánh iOS/macOS đã ghi ở `tools/vmhud_mac/H50_RE_NOTES.md` (H50 service `0xFFFF`, handshake AES-CBC; DJBT `0xFFF0`). Với Android, jadx tìm `vietmap_hud_sdk`, còn Dart nằm trong `libapp.so`.

## 7. Lib native & app chỉ có trên Play Store
- Lib chỉ có ARM64 chạy được trên emulator arm64 này (ưu điểm Apple Silicon, không cần translation x86).
- App chỉ có trên Play Store (image không có Play): lấy APK từ máy thật `are.sh pull <package> outdir` (kéo đủ split) rồi `are.sh install outdir/`; hoặc dùng bộ split `.apks/.xapk`.

## 8. Xử lý sự cố
- `Failed to spawn: unable to find process`: sai package, hoặc frida-server chưa chạy; kiểm `frida-ps -U`, chạy lại `are.sh frida`.
- Lỗi giao thức/`server version`: lệch version frida host vs server; `are.sh frida` có cảnh báo. Tải lại server đúng `frida --version`.
- `adb root` thất bại: image `google_apis_playstore` không cho root; dùng image `google_apis`.
- Cert không được tin trên Android 14: CA hệ thống nằm ở APEX `/apex/com.android.conscrypt/cacerts`; `are.sh cert` mount lại vào namespace zygote + app. Không bền sau reboot, app đang chạy cần mở lại. Cách đơn giản hơn: `ssl_unpin.js`.
- App phát hiện root/Frida/emulator: xem skill `bypassing-root-jailbreak-detection` (và `bypassing-mobile-pinning`); đổi tên frida-server, đổi port, hook check `Build.*`.
- Emulator treo: xem `~/re-tools/android/emulator.log`; boot lại với `-no-snapshot-save` (đã mặc định).

## 8b. Sự thật đã kiểm chứng
1. Frida 17: bridge `Java` chỉ có sẵn khi chạy script qua CLI `frida -U -f pkg -l x.js` (đã test: `JAVA_OK sdk=34` trên re34). Dùng Python API `create_script` thô sẽ báo `ReferenceError: 'Java' is not defined` -> phải bundle bằng `frida-compile` + `frida-java-bridge`.
2. Chạy không tty: `frida ... -q -t 6 --kill-on-exit < /dev/null`.
3. objection (pipx) đã ép `frida==17.30.1` cho khớp server (`pipx inject --force objection frida==<ver>`). Khi nâng frida phải nâng cả 3: frida pyenv, venv objection, frida-server.
4. `frida-ps -U` không tty có thể in traceback `select ... negative integer` nhưng vẫn liệt kê: vô hại.
5. macOS không có lệnh `timeout`.

## 9. Dọn dẹp / gỡ
```sh
avdmanager delete avd -n re34
pipx uninstall objection
brew uninstall apktool jadx mitmproxy
pip uninstall frida frida-tools   # trong pyenv python
rm -rf ~/re-tools/android
# SDK (nếu không dùng nữa): rm -rf ~/Library/Android/sdk ~/.android
```
