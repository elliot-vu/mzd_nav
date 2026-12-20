/* autostreet.h — máy trạng thái chuyển bố cục HUD Navigation: Lane+TBT(3) <-> Street+TBT(4).
 *
 * THUẦN (không I/O, không đồng hồ): caller đưa vào thời gian `now` (ms), trạng thái bật/tắt,
 * có hint làn hay không và giá trị CHudNavigation vừa đọc được (fresh, 0 = chưa biết/cũ); hàm trả về giá trị
 * cần GHI (0 = không ghi). Dùng chung cho .so (drive_assist_svc/hudnav_switch.cpp) và splimd_host (mô phỏng).
 *
 * Quy tắc (đơn giản, KHÔNG có base / phát hiện "người dùng đổi" / điều kiện base==4):
 *  - Cần làn (hint) -> đích = 3 ngay. Hết hint -> giữ 3 thêm AS_HOLD_MS rồi đích = 4.
 *  - Trước MỖI lần ghi phải có giá trị getter mới (cur != 0). Nếu cur == đích -> KHÔNG ghi (AS_EV_SKIP, "skip (already X)").
 *    cur == 0 -> need_read=1: caller đọc lại getter (chờ ngắn) rồi gọi as_step lại.
 *  - Sau khi đã hướng tới đích (ghi hoặc skip), nếu getter lệch đích (ngoài cửa sổ settle) -> gửi lại cùng cách kiểm.
 *    Tối đa AS_ENFORCE_MAX lần gửi lại liên tiếp rồi nghỉ AS_BACKOFF_MS.
 *  - Hai lần ghi cách nhau >= AS_DWELL_MS.
 *  - active == 0 (autostreet=0 / không còn hint làn được đẩy): nếu đang giữ 3 thì ghi 4 một lần (cùng cách kiểm) rồi dừng hẳn.
 *  - active, chưa từng cần làn: đích = 4 ngay (boot ở 3 -> ghi 4 một lần; đã 4 -> skip). Đã ở 4 mà getter lệch
 *    (bên ngoài/echo) liên tục >= AS_IDLE_DEBOUNCE_MS khi không hint -> ghi lại 4 (cùng throttle/retry/backoff). */
#ifndef AUTOSTREET_H
#define AUTOSTREET_H

#ifdef __cplusplus
extern "C" {
#endif

#define AS_STREET     4      /* CHudNavigation: Street+TBT */
#define AS_LANE       3      /* CHudNavigation: Lane+TBT   */
#define AS_DWELL_MS   3000   /* tối thiểu giữa 2 lần ghi (throttle) */
#define AS_HOLD_MS    2000   /* giữ 3 sau khi hint hết */
#define AS_READY_MS   1000   /* sau khi ghi 3, chờ rồi mới cho gửi làn */
#define AS_SETTLE_MS  2000   /* sau khi ghi: bỏ qua giá trị đọc (chưa áp dụng) */
#define AS_SETTLE1_MS 3000   /* như trên nhưng cho mode 1 (registry: getter đổi theo lần ghi, trễ hơn) */
#define AS_ENFORCE_MAX 5     /* số lần gửi lại liên tiếp tối đa */
#define AS_BACKOFF_MS 60000  /* nghỉ sau khi hết lượt gửi lại */
#define AS_IDLE_DEBOUNCE_MS 3000 /* getter lệch 4 liên tục >= ngần này (khi không có hint, đã từng ở 4) mới ghi lại */
#define AS_EV_NONE    0
#define AS_EV_SKIP    1      /* không ghi vì getter đã = đích (ev_cur) */
#define AS_EV_ENFORCE 2      /* lần ghi vừa rồi là gửi lại (ev_cur/ev_want/ev_retry) */
#define AS_EV_BACKOFF 3      /* vừa bỏ cuộc, nghỉ AS_BACKOFF_MS */
#define AS_MODE_SETTINGS 1   /* autostreet=1: ghi registry (ExtSet) -> getter đổi theo lần ghi của ta */
#define AS_MODE_HUD      2   /* autostreet=2: VBS thẳng tới HUD -> registry không đổi theo lần ghi; getter chỉ để đối chiếu */

typedef struct {
    int  switched;        /* 1 = ta đã đặt 3 và chưa xác nhận về 4 (state file tồn tại) */
    int  engaged;         /* 1 = đã từng cần làn trong phiên active này -> từ đó quản lý đích 3/4 */
    int  tgt_done;        /* đích (3/4) đã ghi/skip gần nhất, 0 = chưa */
    int  lane_ok;         /* 1 = bố cục 3 đã đặt (cho phép gửi làn sau ready_at_ms) */
    int  need_read;       /* as_step đặt = 1 nếu cần getter mới trước khi quyết định */
    long last_write_ms;   /* -1 = chưa ghi */
    long hold_until_ms;
    long ready_at_ms;
    int  retries;         /* số lần gửi lại liên tiếp */
    long backoff_until_ms;
    int  ev, ev_cur, ev_want, ev_retry;   /* sự kiện của lần as_step vừa rồi (để caller log) */
    long bad_since_ms;    /* -1 = getter đang = đích; else thời điểm bắt đầu lệch 4 (debounce idle) */
    int  ev_idle;         /* ev_enforce thuộc nhánh idle (đích 4 khi không hint) */
    int  mode;            /* AS_MODE_*: cách ghi đang dùng (chỉ đổi khi !switched, qua as_set_mode) */
} AutoStreet;

void as_init(AutoStreet *s);

/* Đổi phương pháp ghi. Chỉ có hiệu lực khi !switched (đang giữ 3 thì phải khôi phục bằng phương pháp cũ trước).
 * Trả 1 nếu mode hiện tại == m sau lời gọi. */
int as_set_mode(AutoStreet *s, int m);

/* Sau crash: state file còn -> coi như đang giữ 3 bằng phương pháp `mode`; as_step sẽ đảm bảo 4 (hoặc 3 nếu đang cần làn). */
void as_resume(AutoStreet *s, int mode);

/* Bỏ cuộc (không đọc được getter): quên trạng thái giữ 3. */
void as_reset(AutoStreet *s);

/* active: autostreet!=0 && lanes != 0. hint: có hint làn. cur: giá trị CHudNavigation mới đọc (<= ~1 s)
 * (1..4; 0 = không biết/cũ/đọc lỗi). *state_op: +1 = cần lưu state file (vừa chuyển sang 3),
 * -1 = cần xoá (đã đặt 4), 0 = không đổi. Trả về giá trị cần ghi, 0 = không. */
int as_step(AutoStreet *s, long now, int active, int hint, int cur, int *state_op);

/* 1 = HUD sender được phép gửi làn: bố cục 3 đã đặt và đã qua ~1 s (hoặc đã sẵn 3 -> ngay). */
int as_lanes_ready(const AutoStreet *s, long now, int active);

#ifdef __cplusplus
}
#endif
#endif
