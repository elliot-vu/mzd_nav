/* usercfg_net.h — client HTTP loopback tối thiểu (connect có timeout, SIGPIPE-safe) cho usercfg (đẩy callback)
 * và cho .so (GET /settings, POST /settings/listen). C99, chặn có hạn, không trạng thái. */
#ifndef USERCFG_NET_H
#define USERCFG_NET_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Gửi 1 request tới 127.0.0.1:port. timeout_ms áp cho connect và từng lần send/recv.
 * Trả mã HTTP (>0) và chép body (NUL-terminated, cắt theo cap) vào body, hoặc -1 nếu lỗi/timeout.
 * body có thể NULL. method GET/POST/PUT/DELETE; reqbody có thể NULL. */
int uc_net_call(int port, const char *method, const char *path, const char *reqbody,
                char *body, size_t cap, int timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
