/* splim_types.h — kiểu dữ liệu + log callback dùng chung cho core/.
 *
 * core/ là C99 thuần (libc + libm), dùng được cả trong libpatch-blmjcicarplay.so
 * (nối log vào cphud_log) lẫn công cụ host/musl (log ra stderr).
 * Không có biến toàn cục ẩn: mọi trạng thái nằm trong struct do caller giữ. */
#ifndef SPLIM_TYPES_H
#define SPLIM_TYPES_H

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Log callback. level: "I" / "W" / "E". msg đã format xong, không có '\n'.
 * fn == NULL -> bỏ qua log. */
typedef void (*SplimLogFn)(void *ud, const char *level, const char *msg);
typedef struct { SplimLogFn fn; void *ud; } SplimLog;

static inline void splim_logf(const SplimLog *l, const char *level, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    if (!l || !l->fn) return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    l->fn(l->ud, level, buf);
}

/* 1 fix GPS đã chuẩn hoá (đơn vị: độ, m/s, độ so với bắc). */
typedef struct {
    double lat, lon, spd, crs;
    int    have_crs;
} GpsFix;

/* chế độ hiển thị của kết quả map-match */
#define SPLIM_MODE_NONE   0
#define SPLIM_MODE_STEADY 1   /* giới hạn tường minh (maxspeed có thật)   */
#define SPLIM_MODE_BLINK  2   /* giới hạn suy đoán -> nhấp nháy           */

#ifdef __cplusplus
}
#endif
#endif
