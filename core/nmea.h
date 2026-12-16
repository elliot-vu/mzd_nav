/* nmea.h — parser câu NMEA RMC ($GPRMC / $GNRMC). */
#ifndef NMEA_H
#define NMEA_H

#include "splim_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Parse 1 câu RMC. line bị SỬA (cắt dấu phẩy tại chỗ) — truyền bản sao. Trả 1 nếu fix hợp lệ
 * (status 'A'); out->spd đổi sang m/s. */
int nmea_parse_rmc(char *line, GpsFix *out);

#ifdef __cplusplus
}
#endif
#endif
