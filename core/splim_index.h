/* splim_index.h — chỉ mục lưới ô vn_speed.idx (mmap) + map-matcher.
 *
 * Định dạng: header 64B (magic "VNSL", ver u16=1, ...), cell dir (12B/ô: key i32,
 * start u32, count u32, sắp tăng theo key), mảng segid u32, mảng segment 22B.
 * splim_index_open KIỂM TRA CHẶT cấu trúc file; splim_match kiểm tra biên từng
 * lần truy cập -> file idx hỏng/cắt cụt không bao giờ làm sập jciCARPLAY. */
#ifndef SPLIM_INDEX_H
#define SPLIM_INDEX_H

#include <stddef.h>
#include <stdint.h>
#include "splim_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t *base; size_t len;
    double lat0, lon0, cell;
    uint32_t ncols, nrows, ncells, nsegrefs, nsegs;
    const uint8_t *cells;   /* ncells * 12B */
    const uint8_t *segids;  /* nsegrefs * 4B (đọc bằng memcpy, không giả định căn) */
    const uint8_t *segs;    /* nsegs * 22B */
} SplimIndex;

#define SPLIM_WAY_MAX_PTS 128
typedef struct {
    int    n;                                          /* số điểm; [0] = hình chiếu xe lên đường, thứ tự tiến */
    double lat[SPLIM_WAY_MAX_PTS], lon[SPLIM_WAY_MAX_PTS];
    double ext_dx, ext_dy;                             /* đơn vị (đông,bắc) kéo dài qua mút cuối; 0,0 nếu không */
} SplimWayPath;
/* Gom polyline của `way` quanh (lat,lon) theo ô lưới (KHÔNG quét toàn index), nối theo hình học,
 * xếp theo chiều đi (course), lấy phần phía trước xe tới ~max_m mét + hướng kéo dài.
 * Cần have_hdg. 0 = có path (out điền, n>=2), -1 = không. Chỉ đọc trong biên, không bao giờ sập. */
int splim_way_forward(const SplimIndex *ix, uint32_t way,
                      double lat, double lon, double course, int have_hdg,
                      double max_m, SplimWayPath *out);

#define SPLIM_CHAIN_MAX 48
typedef struct {
    int      n;                               /* số bước; [0] = mút cuối way0 phía trước */
    uint32_t way[SPLIM_CHAIN_MAX];            /* way của mỗi bước */
    double   end_lat[SPLIM_CHAIN_MAX];        /* mút phía trước đạt được (độ) */
    double   end_lon[SPLIM_CHAIN_MAX];
    double   cum_m[SPLIM_CHAIN_MAX];          /* cự ly từ xe tới mút đó dọc chuỗi */
} SplimChain;
/* Đi đồ thị TIẾN: từ way khớp, theo các segment NỐI ĐẦU MÚT CHUNG tiếp tục theo hướng đi,
 * nối tối đa ~max_m mét qua nhiều way. Cần have_hdg. 0 = có chuỗi (out điền, n>=1), -1 = không.
 * Chỉ đọc theo ô lưới + trong biên; không bao giờ làm sập. */
int splim_way_chain(const SplimIndex *ix, uint32_t way0,
                    double lat, double lon, double course, int have_hdg,
                    double max_m, SplimChain *out);

/* trạng thái khớp (giữ qua các fix) — mỗi luồng/engine tự giữ 1 bản */
typedef struct {
    int64_t cur_way;        /* way đang bám (-1 = chưa có)  */
    int64_t pending_way;    /* ứng viên đang chờ đủ streak  */
    int     pending_cnt;
} SplimMatchState;

/* Mở + validate. 0 = OK, -1 = lỗi (err nhận mô tả, có thể NULL). ix không đổi nếu lỗi. */
int  splim_index_open(SplimIndex *ix, const char *path, char *err, size_t errcap);
void splim_index_close(SplimIndex *ix);

void splim_match_init(SplimMatchState *ms);

/* map-match 1 fix -> *out_val (km/h) + *out_mode (SPLIM_MODE_*). */
void splim_match(const SplimIndex *ix, SplimMatchState *ms,
                 double lat, double lon, double course, int have_hdg,
                 int *out_val, int *out_mode, uint32_t *out_way);
/* out_way (nullable): id way khớp (0 nếu không khớp). */

/* ngưỡng "tin hướng" dùng bởi caller: dưới tốc độ này (m/s) KHÔNG tin hướng */
#define SPLIM_MIN_SPEED_HDG 2.5

#ifdef __cplusplus
}
#endif
#endif
