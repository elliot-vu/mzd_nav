// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Client của `usercfg` dùng chung cho drive_assist_svc và btle_svc:
//  - uc_client_fetch(): GET /settings (1 s); lỗi -> file config (đường mới, rồi cũ); không bao giờ ghi config.
//  - uc_client_listen(): thread nhận callback POST /usercfg-cb trên 127.0.0.1:<cb_port> + thread (tái) đăng ký
//    callback với usercfg (idempotent, 30 s/lần khi đã OK, 2 s khi chưa).
// Chỉ pthread + socket (glibc 2.11 / libstdc++ 6.0.14: không chrono). Log qua con trỏ hàm của bên gọi.

#ifndef USERCFG_UC_CLIENT_H
#define USERCFG_UC_CLIENT_H

#include "usercfg_logic.h"

typedef void (*UcClientApply)(const UcSettings *u);        // gọi từ thread callback/đăng ký
typedef void (*UcClientLog)(char lvl, const char *msg);    // lvl: 'I' | 'W' | 'E'

// true nếu lấy được từ usercfg; false -> *u lấy từ file/defaults, *via = "usercfg"|đường file|"defaults".
bool uc_client_fetch(UcSettings *u, const char **via);

// Spawn 2 thread detached (callback receiver + registration). cb_port: cổng nhận callback loopback.
void uc_client_listen(int cb_port, UcClientApply apply, UcClientLog log);

#endif
