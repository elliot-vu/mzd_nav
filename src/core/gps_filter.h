/* gps_filter: bộ ổn định GPS đặt TRƯỚC splim_match (tốc độ + làn dùng chung fix đã lọc). C99 thuần,
 * không phụ thuộc thiết bị; caller truyền now_ms. Chống: nhảy lùi, nhảy ngang 1 fix, nhiễu hướng. */
#ifndef GPS_FILTER_H
#define GPS_FILTER_H
#include "splim_types.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Tunables */
#define GPSF_MOVING_MPS      2.5    /* >= : chạy (bật chống nhảy lùi/heading hold) */
#define GPSF_STILL_MPS       1.0    /* <  : đứng yên, pass-through */
#define GPSF_BACK_MIN_M      6.0    /* nhảy lùi tối thiểu bị coi là nhiễu */
#define GPSF_FWD_MAX_M       15.0   /* nhảy tiến quá dự đoán */
#define GPSF_LAT_JUMP_M      4.0    /* lệch ngang > : giới hạn tốc độ dịch ngang */
#define GPSF_LAT_RATE_MPS    1.5    /* tốc độ dịch ngang tối đa của đầu ra */
#define GPSF_PERSIST_MS      3000   /* nhất quán >= : chấp nhận raw (snap) */
#define GPSF_ALPHA           0.5    /* hệ số trộn về raw khi nhất quán */
#define GPSF_DISAGREE_M      50.0   /* lệch lớn kéo dài PERSIST -> reset */
#define GPSF_GAP_MS          3000   /* mất dữ liệu > : reset */
#define GPSF_HDG_JUMP_DEG    30.0   /* heading nhảy > : giữ heading cũ tối đa PERSIST */
#define GPSF_HDG_ALPHA       0.5    /* low-pass heading */

#define GPSF_REJ_BACK  0x01u
#define GPSF_LAT_LIMIT 0x02u
#define GPSF_HDG_HOLD  0x04u
#define GPSF_SNAP      0x08u
#define GPSF_RESET     0x10u
#define GPSF_REJ_FWD   0x20u

typedef struct {
    int    have;
    long   t_ms;
    double lat, lon, hdg, spd;   /* đầu ra gần nhất */
    int    hdg_ok;
    long   lat_t0; int lat_sign; /* persistence ngang (0 = không) */
    long   along_t0;             /* persistence dọc */
    long   dis_t0;               /* lệch lớn */
    long   hdg_t0;               /* heading hold */
} GpsFilter;

void gps_filter_init(GpsFilter *f);
/* Trả cờ GPSF_*. out luôn được điền (lat/lon/crs đã lọc; spd/have_crs giữ của raw). */
unsigned gps_filter_step(GpsFilter *f, long now_ms, const GpsFix *raw, GpsFix *out);

#ifdef __cplusplus
}
#endif
#endif
