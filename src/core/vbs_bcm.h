/* vbs_bcm.h — tốc độ xe thật từ CAN qua com.jci.vbs.bcm::GetCarSpeed (service bus). */
#ifndef VBS_BCM_H
#define VBS_BCM_H
#include "dbus_wire.h"
#ifdef __cplusplus
extern "C" {
#endif
/* km/h (>=0) hoặc -1 nếu lỗi/không có reply. c phải đã dbus_conn_open() tới service socket. */
int vbs_bcm_get_speed_kmh(DbusConn *c);
#ifdef __cplusplus
}
#endif
#endif
