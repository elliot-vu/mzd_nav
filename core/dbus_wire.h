/* dbus_wire.h — client D-Bus tối thiểu qua unix socket (không libdbus).
 *
 * Đủ để: nối socket, AUTH EXTERNAL (fallback ANONYMOUS), Hello, gửi method call
 * (kèm chữ ký + body đã marshal sẵn) và đọc reply tương ứng. Dùng cho
 * com.jci.lds.data::GetPosition (splim engine) và com.jci.vbs.navi.* (lanetest).
 *
 * Mỗi DbusConn là trạng thái riêng của caller; không có biến toàn cục. Không dùng
 * chung 1 DbusConn giữa nhiều luồng khi chưa tự khoá. */
#ifndef DBUS_WIRE_H
#define DBUS_WIRE_H

#include <stddef.h>
#include <stdint.h>
#include "splim_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int       fd;       /* -1 = chưa nối */
    uint32_t  serial;
    SplimLog  log;      /* có thể {NULL,NULL} */
} DbusConn;

void dbus_conn_init(DbusConn *c, SplimLog log);

/* Nối + AUTH + Hello. timeout_s áp cho recv/send. 0 = OK, -1 = lỗi
 * (lý do ghi qua log nếu có; errno của connect() giữ nguyên cho caller). */
int  dbus_conn_open(DbusConn *c, const char *sock_path, int timeout_s);
void dbus_conn_close(DbusConn *c);

/* Gửi method call. sig = chữ ký body ("" / NULL nếu không có body), body đã marshal
 * (căn từ offset 0 của body), iface có thể NULL. 0 = OK, -1 = lỗi ghi/quá cỡ. */
int  dbus_send_call(DbusConn *c, const char *dest, const char *path, const char *iface,
                    const char *member, const char *sig,
                    const uint8_t *body, uint32_t blen, uint32_t *out_serial);

/* Đọc tới khi gặp reply cho want_ser (bỏ qua signal/khác). Body chép vào body[body_cap]
 * (bị cắt nếu dài hơn), *out_len = độ dài thật. Với D-Bus error: err nhận tên lỗi.
 * Trả: 0 = method return, -2 = D-Bus error, -1 = lỗi socket/giao thức/timeout. */
int  dbus_read_reply(DbusConn *c, uint32_t want_ser, uint8_t *body, size_t body_cap,
                     uint32_t *out_len, char *err, size_t errcap);

/* send + read_reply trong 1 lần. */
int  dbus_call_sync(DbusConn *c, const char *dest, const char *path, const char *iface,
                    const char *member, const char *sig,
                    const uint8_t *body, uint32_t blen,
                    uint8_t *rbody, size_t rcap, uint32_t *rlen, char *err, size_t errcap);

#ifdef __cplusplus
}
#endif
#endif
