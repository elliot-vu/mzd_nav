/* lane_log: nhật ký chẩn đoán khớp làn đường, 1 dòng / sự kiện.
 * Bộ định dạng DÙNG CHUNG cho .so (engine) và tools/splimd_host để 2 bên ra dòng giống hệt nhau. C99. */
#ifndef LANE_LOG_H
#define LANE_LOG_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define LANE_LOG_PATH_DEFAULT "/data_persist/hudlogs/lane_match.log"

typedef struct {
    long        epoch;       /* time(NULL) giây */
    const char *src;         /* "waze"/"hkt"/"vietmap" */
    double      lat, lon;    /* vị trí hiện tại (độ) */
    int         hdg;         /* hướng đi (độ), -1 nếu không tin cậy */
    unsigned    seg;         /* gid speed segment đang match (0 = không) */
    int         lim, mode;   /* giới hạn + mode (0 none,1 steady,2 blink) */
    int         have_lane;   /* 0/1 */
    int         dist_m;      /* còn lại tới nút */
    unsigned    seg300;      /* gid speed segment TẠI nút (probe match ở toạ độ nút); 0 = không */
    int         node_idx;    /* chỉ số node làn */
    double      nlat, nlon;  /* toạ độ nút */
    double      nbrg;        /* hướng vào nút (độ) */
    int         lanes;       /* số làn 2..16 */
    unsigned char dirs[16];  /* bitmask LANE_D_* mỗi làn từ trái */
} LaneLogRec;

/* Định dạng 1 dòng (kết thúc '\n') vào out; trả độ dài (có thể bị cắt theo cap). */
int  lane_log_format(char *out, size_t cap, const LaneLogRec *r);
/* Ghi nối (append) line vào path; nếu file >= rotate_at byte thì rename path->path".1" rồi tạo mới.
 * Bền: mọi lỗi bị nuốt, không bao giờ ném/sập. rotate_at==0: không xoay. */
void lane_log_append(const char *path, const char *line, size_t rotate_at);
/* như trên, thêm tiền tố giờ UTC+7 trước mỗi dòng */
void lane_log_append_ts(const char *path, const char *text, size_t rotate_at);

#ifdef __cplusplus
}
#endif
#endif
