// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Log of btle_svc: /tmp/btle_svc.log (rotates to .1 past a cap), every line timestamped.
// Same LOGI/LOGW/LOGE/LOGC interface as drive_assist_svc/da_log.h.

#ifndef BTLE_SVC_BT_LOG_H
#define BTLE_SVC_BT_LOG_H

void bt_log(const char *lvl, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

#define LOGI(fmt, ...) bt_log("I", fmt, ##__VA_ARGS__)
#define LOGW(fmt, ...) bt_log("W", fmt, ##__VA_ARGS__)
#define LOGE(fmt, ...) bt_log("E", fmt, ##__VA_ARGS__)
#define LOGC(fmt, ...) bt_log("C", fmt, ##__VA_ARGS__)

#endif
