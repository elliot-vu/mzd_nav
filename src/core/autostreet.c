/* autostreet.c — xem autostreet.h. */
#include "autostreet.h"

void as_init(AutoStreet *s){
    s->switched = 0; s->engaged = 0; s->tgt_done = 0; s->lane_ok = 0; s->need_read = 0;
    s->last_write_ms = -1; s->hold_until_ms = 0; s->ready_at_ms = 0;
    s->retries = 0; s->backoff_until_ms = 0;
    s->ev = AS_EV_NONE; s->ev_cur = s->ev_want = s->ev_retry = 0;
    s->mode = AS_MODE_HUD; s->bad_since_ms = -1; s->ev_idle = 0;
}

int as_set_mode(AutoStreet *s, int m){
    if (m != AS_MODE_SETTINGS && m != AS_MODE_HUD) return s->mode == m;
    if (!s->switched) s->mode = m;
    return s->mode == m;
}

void as_resume(AutoStreet *s, int mode){
    if (mode == AS_MODE_SETTINGS || mode == AS_MODE_HUD) s->mode = mode;
    s->switched = 1; s->engaged = 1; s->tgt_done = 0; s->lane_ok = 0;
}

void as_reset(AutoStreet *s){
    s->switched = 0; s->engaged = 0; s->tgt_done = 0; s->lane_ok = 0; s->retries = 0;
}

/* Đã đạt/hướng tới đích: cập nhật cờ + state_op. `wrote` = 1 nếu vừa ghi (ready sau AS_READY_MS), 0 = skip (ready ngay). */
static void reach(AutoStreet *s, long now, int target, int wrote, int *op){
    s->tgt_done = target;
    if (target == AS_LANE) {
        if (!s->switched) *op = 1;
        s->switched = 1; s->lane_ok = 1;
        s->ready_at_ms = wrote ? now + AS_READY_MS : now;
    } else {
        if (s->switched) *op = -1;
        s->switched = 0; s->lane_ok = 0;
    }
}

int as_step(AutoStreet *s, long now, int active, int hint, int cur, int *state_op){
    long settle = s->mode == AS_MODE_SETTINGS ? AS_SETTLE1_MS : AS_SETTLE_MS;
    int in_window = s->last_write_ms >= 0 && (now - s->last_write_ms) < settle;
    int dwell_ok = s->last_write_ms < 0 || (now - s->last_write_ms) >= AS_DWELL_MS;
    int target;
    *state_op = 0; s->need_read = 0; s->ev = AS_EV_NONE;

    if (!active) {
        if (!s->switched) { s->engaged = 0; s->tgt_done = 0; s->retries = 0; return 0; }   /* tắt: không đụng gì */
        target = AS_STREET;                                                               /* đang giữ 3 -> ghi 4 một lần */
    } else {
        if (hint) { s->hold_until_ms = now + AS_HOLD_MS; s->engaged = 1; }
        target = (hint || now < s->hold_until_ms) ? AS_LANE : AS_STREET;
    }
    if (in_window) return 0;                                  /* getter chưa phản ánh lần ghi vừa rồi */

    if (cur < 1 || cur > 4) {                                 /* cần getter mới trước khi quyết định */
        if (s->tgt_done != target) s->need_read = 1;
        return 0;
    }
    if (cur == target) {
        s->bad_since_ms = -1;
        if (s->tgt_done != target) {                          /* đã sẵn đích: KHÔNG ghi */
            s->ev = AS_EV_SKIP; s->ev_cur = cur; s->ev_want = target;
            reach(s, now, target, 0, state_op);
        }
        s->retries = 0;
        return 0;
    }
    /* getter != đích: ghi (lần đầu) hoặc gửi lại (đã hướng tới đích mà getter lệch) */
    if (!dwell_ok || now < s->backoff_until_ms) return 0;
    if (target == AS_STREET && s->tgt_done == AS_STREET) {     /* idle: getter lệch 4 -> debounce */
        if (s->bad_since_ms < 0) s->bad_since_ms = now;
        if (now - s->bad_since_ms < AS_IDLE_DEBOUNCE_MS) return 0;
        s->ev_idle = 1;
    } else { s->ev_idle = 0; s->bad_since_ms = -1; }
    if (s->tgt_done == target) {
        if (s->retries >= AS_ENFORCE_MAX) {
            s->backoff_until_ms = now + AS_BACKOFF_MS;
            s->retries = 0;
            s->ev = AS_EV_BACKOFF; s->ev_cur = cur; s->ev_want = target; s->ev_retry = AS_ENFORCE_MAX;
            return 0;
        }
        s->retries++;
        s->ev = AS_EV_ENFORCE; s->ev_cur = cur; s->ev_want = target; s->ev_retry = s->retries;
    } else {
        s->retries = 0;
    }
    s->last_write_ms = now;
    reach(s, now, target, 1, state_op);
    return target;
}

int as_lanes_ready(const AutoStreet *s, long now, int active){
    if (!active) return 1;
    return s->lane_ok && now >= s->ready_at_ms;
}
