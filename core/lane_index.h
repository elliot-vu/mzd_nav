/* lane_index.h — chỉ mục làn đường tại nút (vn_lanes_<nguồn>.idx) + tra cứu "sắp tới nút có làn".
 *
 * Định dạng (little-endian): header 12B { "VNLN", u32 ver=2, u32 count } (ver3: header 16B + u32 way_count, thêm bảng way 12B { u32 way, i32 fwd, i32 rev } sau nút) + count bản ghi 28B
 * { i32 lat_e7, i32 lon_e7, u16 bearing_deci_deg, u8 lane_count, u8 rsv, u8 dirs[16] }.
 * dirs[i] = bitmask hướng của làn i tính từ TRÁI (i = 0): LANE_D_* bên dưới.
 *
 * lane_index_open đọc file vào bộ nhớ (trần 4 MB) và KIỂM TRA CHẶT mọi trường; file hỏng/cắt cụt
 * bị từ chối, không bao giờ làm sập jciCARPLAY. lane_lookup chỉ làm việc trên mảng đã validate. */
#ifndef LANE_INDEX_H
#define LANE_INDEX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LANE_MAX_FILE   (8u * 1024u * 1024u)
#define LANE_MAX_LANES  16

#define LANE_D_STRAIGHT     0x01
#define LANE_D_LEFT         0x02
#define LANE_D_RIGHT        0x04
#define LANE_D_SLIGHT_LEFT  0x08
#define LANE_D_SLIGHT_RIGHT 0x10
#define LANE_D_UTURN        0x20
#define LANE_D_SHARP_LEFT   0x40
#define LANE_D_SHARP_RIGHT  0x80

/* hướng đi tiếp theo cần đánh dấu */
#define LANE_MAN_STRAIGHT     0
#define LANE_MAN_LEFT         1
#define LANE_MAN_RIGHT        2
#define LANE_MAN_SLIGHT_LEFT  3
#define LANE_MAN_SLIGHT_RIGHT 4
#define LANE_MAN_UTURN        5

/* Cự ly dẫn làn theo tốc độ: clamp(spd_mps * SEC, MIN, MAX); have_speed=0 -> MIN (sàn 300 m). */
#define LANE_LOOKAHEAD_SEC   22.0
#define LANE_LOOKAHEAD_MIN_M 300.0
#define LANE_LOOKAHEAD_MAX_M 550.0
double lane_lookahead_m(double speed_mps, int have_speed);

typedef struct {
    double   lat, lon;      /* độ */
    uint16_t bearing_d;     /* 0.1 độ, 0..3599: hướng đi VÀO nút */
    uint8_t  lane_count;    /* 2..16 */
    uint8_t  dirs[LANE_MAX_LANES];   /* bitmask LANE_D_* mỗi làn, làn >= lane_count = 0 */
} LaneNode;

/* ver3: bảng gắn way -> nút (fwd/rev), -1 = không có; sắp tăng dần theo way */
typedef struct { uint32_t way; int32_t fwd_node, rev_node; } LaneWay;

typedef struct {
    LaneNode *nodes;        /* malloc */
    uint32_t  count;
    LaneWay  *ways;         /* malloc, NULL nếu ver2 */
    uint32_t  way_count;
    int       ver;          /* 2 hoặc 3 */
} LaneIndex;

/* trạng thái khoá nút (giữ qua các fix) */
typedef struct {
    int  locked;            /* chỉ số nút đang khoá, -1 = không */
    long last_move_ms;      /* lần cuối có hướng tin cậy (cho ngưỡng đứng yên 60 s) */
} LaneState;

typedef struct {
    int     lane_count;
    uint8_t dirs[LANE_MAX_LANES];
    int     distance_m;     /* còn lại tới nút (>= 0) */
} LaneHint;

/* 0 = OK, -1 = lỗi (err mô tả, có thể NULL). ix không đổi nếu lỗi. */
int  lane_index_open(LaneIndex *ix, const char *path, char *err, size_t errcap);
/* Validate buffer thô (dùng bởi open; export để test). Trả 0 nếu hợp lệ. */
int  lane_index_parse(LaneIndex *ix, const uint8_t *buf, size_t len, char *err, size_t errcap);
void lane_index_close(LaneIndex *ix);

void lane_state_init(LaneState *st);

/* have_heading: hướng tin cậy (tốc độ >= SPLIM_MIN_SPEED_HDG). 1 = có hint (*out điền), 0 = không. */
int  lane_lookup(const LaneIndex *ix, double lat, double lon, double heading_deg,
                 int have_heading, LaneState *st, LaneHint *out);

/* ver3: như lane_lookup nhưng chỉ xét nút gắn với `way` (fwd/rev). 1 = có hint. */
int  lane_lookup_way(const LaneIndex *ix, uint32_t way, double lat, double lon, double heading_deg,
                     int have_heading, LaneState *st, LaneHint *out);

/* Khoảng cách tới nút làn: < LANE_EXACT_M hiện số mét thật (không làm tròn 10 m);
 * < LANE_PASS_M coi như đã tới/qua nút -> bỏ nút (không bắt lại, hold bỏ ngay, tắt làn). */
#define LANE_EXACT_M 10
#define LANE_PASS_M  5

#define LANE_POLY_MAX_PTS 128
/* Runtime: tra làn theo polyline đường phía trước (bám đường cong).
 * plat/plon = polyline (độ), [0] = hình chiếu xe; ext_* = hướng kéo dài qua mút cuối.
 * Chọn nút gần nhất theo arc dọc đường, vuông góc tới polyline <= ngưỡng, cùng chiều. 1 = có hint. */
int lane_lookup_poly(const LaneIndex *ix, const double *plat, const double *plon, int npts,
                     double car_lat, double car_lon, double ext_dx, double ext_dy,
                     double heading_deg, int have_heading, LaneState *st, LaneHint *out);

/* Giữ (hold) nút `node` đang dùng khi lookup hỏng tạm thời (dừng xe, mất chain). Trả 0 (bỏ) nếu nút
 * không hợp lệ, đã tới/qua (along < LANE_PASS_M = 5 m), xa > 350 m, lệch ngang > 40 m, hoặc (có heading) hướng lệch > 60°.
 *  */
int lane_hold(const LaneIndex *ix, int node, double lat, double lon, double heading_deg,
              int have_heading, LaneHint *out);

/* Bảo vệ hold: bỏ hold khi xe sang đường song song (way khớp ngoài chuỗi way tới nút >= 3 fix liên tiếp
 * VÀ xe đã di chuyển >= 10 m từ chỗ bắt đầu hold). Thuần C, không cấp phát. */
#define LANE_HOLD_WAYS 48
typedef struct {
    uint32_t ways[LANE_HOLD_WAYS];
    int      n;
    double   lat0, lon0;
    int      have0;
    int      mism;
} LaneHoldGuard;
/* 1 nếu nút `node` đã tới/qua so với xe (along < LANE_PASS_M); dùng để ghi lý do mất làn "passed". */
int lane_node_passed(const LaneIndex *ix, int node, double lat, double lon);

void lane_hold_guard_init(LaneHoldGuard *g);
void lane_hold_guard_set_chain(LaneHoldGuard *g, const uint32_t *ways, int n);  /* n bị chặn LANE_HOLD_WAYS */
void lane_hold_guard_start(LaneHoldGuard *g, double lat, double lon);           /* gọi khi bắt đầu hold */
int  lane_hold_guard_step(LaneHoldGuard *g, int have_mway, uint32_t mway, double lat, double lon); /* 1 giữ, 0 bỏ */

/* ver3: chọn nút làn gắn với CHUỖI way phía trước (splim_way_chain).
 * ways[i]/end_lat[i]/end_lon[i]/cum_m[i], i=0..n-1. Lấy nút (fwd/rev) nằm ĐÚNG mút cuối way
 * (snap <= 8 m), cự ly (0, LOOKAHEAD], gần nhất. out_way (nullable) = way mang nút. 1 = có hint. */
int lane_lookup_chain(const LaneIndex *ix,
                      const uint32_t *ways, const double *end_lat, const double *end_lon,
                      const double *cum_m, int n, int have_heading, double lookahead_m,
                      LaneState *st, LaneHint *out, uint32_t *out_way);

/* ---- DEMO: lớp hint giả (không cần GPS) để thử trên xe ----
 * Chu kỳ 20 s: 10 s đầu hint giả, khoảng cách 300 m -> 0 tuyến tính; 10 s sau không hint.
 * Mỗi chu kỳ một bố cục làn ngẫu nhiên (2..7 làn, >= 1 làn đi thẳng). */
#define LANE_DEMO_CYCLE_MS  20000L
#define LANE_DEMO_ACTIVE_MS 10000L
typedef struct {
    uint32_t rng;
    long     cycle;        /* chu kỳ hiện tại, -1 = chưa có */
    int      new_layout;   /* 1 ngay sau khi vừa sinh bố cục mới (caller đọc rồi tự xoá) */
    LaneHint hint;         /* bố cục của chu kỳ hiện tại */
} LaneDemo;
void lane_demo_init(LaneDemo *d, uint32_t seed);
/* t_ms = ms từ lúc bật demo. 1 = có hint (*out), 0 = không. */
int  lane_demo_step(LaneDemo *d, long t_ms, LaneHint *out);

/* ---- DEMO theo manoeuvre CarPlay (có tuyến): nút giả = chính manoeuvre kế tiếp ----
 * Bố cục ngẫu nhiên LUÔN có >= 1 làn khớp `man`; giữ nguyên cho cùng manoeuvre (key),
 * sinh lại khi key đổi hoặc khoảng cách nhảy lên > 60 m. mdist > 300 / man < 0 -> 0 hint; mdist < 0 (chưa biết) = 0 m (sắp tới), không sinh lại bố cục khi biết<->chưa biết. */
#define LANE_DEMO_MAN_MAX_M 300
typedef struct {
    LaneDemo d;            /* rng + hint */
    int      key;          /* định danh manoeuvre (icon), -1 = chưa có */
    int      last_dist;
    int      have_layout;
} LaneManDemo;
void lane_mandemo_init(LaneManDemo *m, uint32_t seed);
int  lane_mandemo_step(LaneManDemo *m, int man, int key, int mdist_m, LaneHint *out);

/* Bitmask làn (bit i = làn i từ trái) cần đánh dấu cho hướng `man` (LANE_MAN_*).
 * slight_* không có làn khớp -> dùng left/right. 0 = không có làn khớp. */
unsigned lane_select(const uint8_t dirs[LANE_MAX_LANES], int count, int man);

/* Chọn làn đánh dấu cho hint khi có/không có CarPlay guidance.
 *  guid=0            -> không có dẫn đường: hướng theo lane_idle_man(h) (thẳng nếu có làn thẳng; không thì hướng rẽ chung của MỌI làn; không có -> 0 làn).
 *  guid=1, !has_man  -> (chưa có manoeuvre) làn đi thẳng.
 *  guid=1, mdist_m<0 (chưa biết): nút<=300 m và có làn khớp man -> làn man (man<0 -> làn thẳng), nút>300 m -> 0.
 *  guid=1, mdist < node-40 -> 0 (rẽ xảy ra trước nút: không liên quan).
 *  demo=1 (hint giả; mdist<0 coi như 0): không bao giờ trả 0 khi có guidance: |mdist-node|<=40 và có làn khớp -> làn manoeuvre, còn lại làn đi thẳng.
 *  |mdist - node| <= 40 -> manoeuvre CarPlay nằm TẠI nút: man (LANE_MAN_*; <0 = không ánh xạ được, vd bùng binh -> làn thẳng, KHÔNG ẩn).
 *  mdist > node+40 -> nút nằm trước manoeuvre, tuyến đi qua: làn đi thẳng. */
unsigned lane_marks_for(const LaneHint *h, int guid, int has_man, int man, int mdist_m, int demo);

/* Hướng mũi tên khi KHÔNG có dẫn đường (LANE_MAN_* hoặc -1 = không hiện).
 * lane_count<2 -> -1; có làn LANE_D_STRAIGHT -> THẲNG; không thì lớp đầu tiên mà MỌI làn đều có bit:
 * RIGHT(R|SHARP_R) -> PHẢI; LEFT(L|SHARP_L) -> TRÁI; mọi-phải(R|SHARP_R|SLIGHT_R) -> CHẾCH PHẢI;
 * mọi-trái(L|SHARP_L|SLIGHT_L) -> CHẾCH TRÁI; UTURN -> QUAY ĐẦU; còn lại -1. */
int lane_idle_man(const LaneHint *h);

/* 8 byte cho SetRecommLaneReq: làn đánh dấu = 1, còn lại = 22, không làn = 0.
 * count > 7 -> cửa sổ 7 làn chứa mọi làn đánh dấu (nếu được, nếu không thì căn giữa).
 * marks == 0 hoặc count < 2 -> toàn 0. Trả số làn hiển thị. */
int lane_hud_bytes(int count, unsigned marks, uint8_t out[8]);

/* Khung "làn rảnh" (không dẫn đường): logic thuần cho hud_send. Chỉ vẽ khi nút làn trong
 * LANE_IDLE_MAX_M phía trước, có hướng mũi tên (lane_idle_man >= 0) và lane_select != 0. */
#define LANE_IDLE_MAX_M 300
typedef struct {
    int      man;            /* LANE_MAN_* (lane_idle_man) */
    uint32_t turn_event;     /* mã sự kiện rẽ HUD: thẳng 14, trái/phải 4, chếch 3, quay đầu 6 */
    uint32_t turn_side;      /* 1 trái, 2 phải, 3 thẳng */
    int32_t  distance_dec;   /* khoảng cách làm tròn 10 m: <1000 m -> m*10 (unit 1); else (m+50)/100 (unit 3) */
    uint8_t  distance_unit;
    unsigned marks;          /* lane_select(h->dirs, count, man) */
} LaneIdleFrame;
/* 1 = khung làn rảnh phải vẽ (điền *out); 0 = không (out về 0). */
int lane_idle_frame(const LaneHint *h, LaneIdleFrame *out);

#ifdef __cplusplus
}
#endif
#endif
