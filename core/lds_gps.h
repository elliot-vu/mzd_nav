/* lds_gps.h — vị trí từ dịch vụ GPS gốc của xe: com.jci.lds.data::GetPosition (D-Bus). */
#ifndef LDS_GPS_H
#define LDS_GPS_H

#include <stdint.h>
#include "dbus_wire.h"
#include "splim_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LDS_RETRY_MS 2000   /* chờ giữa 2 lần thử nối lại D-Bus */

typedef struct {
    DbusConn   bus;
    char       sock_path[128];
    long       last_try_ms;     /* 0 = chưa thử */
    int        err_logged;      /* chỉ log D-Bus error 1 lần cho tới khi thành công */
    SplimLog   log;
} LdsGps;

void lds_gps_init(LdsGps *g, const char *sock_path, SplimLog log);
void lds_gps_close(LdsGps *g);
int  lds_gps_connected(const LdsGps *g);

/* Giải mã body GetPosition (>= 72 byte). 1 = fix hợp lệ, 0 = chưa có fix. Hàm thuần (test được). */
int  lds_gps_decode(const uint8_t *body, uint32_t blen, GpsFix *out);

/* 1 = có fix hợp lệ (out đã điền), 0 = chưa fix, -1 = lỗi/không nối được
 * (tự đóng kết nối; lần gọi sau chờ LDS_RETRY_MS rồi nối lại). now_ms = đồng hồ monotonic. */
int  lds_gps_get(LdsGps *g, long now_ms, GpsFix *out);

#ifdef __cplusplus
}
#endif
#endif
