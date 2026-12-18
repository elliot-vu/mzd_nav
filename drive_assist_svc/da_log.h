// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Log của drive_assist_svc: /data_persist/hudlogs/drive_assist_svc_YYYYMMDD.log (core/hudlog), mỗi dòng có dấu thời gian.
// Cùng giao diện LOGI/LOGW/LOGE/LOGC mà mã engine/hudnav (chuyển từ .so) đang dùng.

#ifndef DRIVE_ASSIST_DA_LOG_H
#define DRIVE_ASSIST_DA_LOG_H

void da_log(const char *lvl, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define LOGI(fmt, ...) da_log("I", fmt, ##__VA_ARGS__)
#define LOGW(fmt, ...) da_log("W", fmt, ##__VA_ARGS__)
#define LOGE(fmt, ...) da_log("E", fmt, ##__VA_ARGS__)
#define LOGC(fmt, ...) da_log("C", fmt, ##__VA_ARGS__)

#endif
