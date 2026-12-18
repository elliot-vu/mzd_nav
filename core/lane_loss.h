/* lane_loss: nhật ký GPS khi mất làn (luôn bật). Vòng đệm 20 fix; khi có sự kiện mất làn ghi
 * EVENT + vòng đệm, rồi ghi tiếp từng fix tối đa 15 s hoặc tới khi lấy lại (REACQ). C99; ghi file
 * qua lane_log_append (nuốt mọi lỗi). Định dạng + cách replay: docs/algo.md; tools/lane_loss_to_nmea.py. */
#ifndef LANE_LOSS_H
#define LANE_LOSS_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define LANE_LOSS_PATH_DEFAULT "/data_persist/hudlogs/lane_loss.log"
#define LANE_LOSS_RING   20
#define LANE_LOSS_TAIL_MS 15000
#define LANE_LOSS_ROTATE 262144u

#define LL_RES_NONE 0
#define LL_RES_OK   1
#define LL_RES_HOLD 2

typedef struct {
    long     t_ms;
    double   lat, lon, spd, crs;     /* raw (crs < 0: không có) */
    double   flat, flon, fcrs;       /* đã lọc */
    unsigned fflags;
    int      trust, res, node, dist;
    unsigned mway;
} LaneLossRec;

typedef struct {
    LaneLossRec ring[LANE_LOSS_RING];
    int  head, n;                    /* head: ô ghi tiếp theo */
    int  active;
    long t_start;
    char path[160];
} LaneLoss;

void lane_loss_init(LaneLoss *l, const char *path);
/* Gọi 1 lần cho MỖI fix mới (sau khi đã có kết quả làn). Ghi ngay khi đang active (REACQ/hết 15 s). */
void lane_loss_push(LaneLoss *l, long epoch, const LaneLossRec *r);
/* Gọi SAU push của cùng fix khi phát hiện mất làn. Đang active -> bỏ qua. */
void lane_loss_event(LaneLoss *l, long epoch, const char *reason, int node, unsigned way);
/* Định dạng 1 dòng F (kết thúc '\n'). */
int  lane_loss_format(char *out, size_t cap, const LaneLossRec *r);

#ifdef __cplusplus
}
#endif
#endif
