// nh_sender.h - bo ve frame HUD (port tu cphud/hud/hud_send.cpp): settle, sync_bit, Msg1+Msg2 ghep doi,
// lanes ngay sau Msg2, keepalive, nhuong NNG. Khong OEM/D-Bus/thread: dich gui qua NhSink (de test host).
#ifndef NH_SENDER_H
#define NH_SENDER_H

#include <stdint.h>
#include "nh_merge.h"

#ifndef NH_KEEPALIVE_MS
#define NH_KEEPALIVE_MS 500   // chu ky gui lai frame cuoi (HUD ECU khong age-out); native ~2 Hz
#endif

// Embedder (main.cpp / test) dinh nghia.
extern "C" void nh_logf(const char *fmt, ...);

struct NhMsg1 { uint32_t icon; uint16_t dist; uint8_t unit; uint16_t limit; uint8_t limit_unit; uint8_t sync; };
struct NhMsg2 { const char *name; uint8_t sync; };

// Trang thai HUD tu GetHUDStatus: reply 0 som luc boot (VBS/HUD chua san sang) KHONG duoc chot "vang mat".
enum NhHudState { NH_HUD_UNKNOWN = 0, NH_HUD_PRESENT = 1, NH_HUD_ABSENT = 2 };
#define NH_HUD_ABSENT_MIN_UPTIME_S 60
// Ap 1 reply (status 0 = khong HUD) vao trang thai hien tai. PRESENT la chot (khong quay lai); ABSENT chi khi
// uptime >= 60 s; truoc do coi nhu UNKNOWN (van gui). Reply != 0 luon -> PRESENT.
static inline NhHudState nh_hud_status_update(NhHudState cur, int reply, long long uptime_s)
{
    if (cur == NH_HUD_PRESENT) return cur;
    if (reply != 0) return NH_HUD_PRESENT;
    return uptime_s >= NH_HUD_ABSENT_MIN_UPTIME_S ? NH_HUD_ABSENT : NH_HUD_UNKNOWN;
}
// Con can hoi lai khong (chua xac nhan co mat).
static inline bool nh_hud_should_poll(NhHudState cur, long long now_ms, long long last_poll_ms, long long period_ms)
{
    return cur != NH_HUD_PRESENT && (now_ms - last_poll_ms >= period_ms || now_ms < last_poll_ms);
}

struct NhSink {
    void *ud;
    int  (*msg1)(void *ud, const NhMsg1 *m);          // 0 = ok
    int  (*msg2)(void *ud, const NhMsg2 *m);          // 0 = ok
    int  (*lanes)(void *ud, const uint8_t b[8]);      // 0 = ok  (SetRecommLaneReq)
    int  (*navisig)(void *ud, uint8_t v);             // 0 = ok  (tmc.NaviSignal=v)
    bool (*hud_absent)(void *ud);
    bool (*nng_running)(void *ud);
    long long (*now_ms)(void *ud);                    // dong ho monotonic
    bool (*hud_present)(void *ud);                    // NULL = coi (!hud_absent) la present
};

// Full clear (Msg1 rong + Msg2 + 0 lan + limit 0 + NaviSignal 0): dung 1 lan moi su kien
// (khoi dong/restart service, HUD absent|unknown -> present). Ham thuan de test.
static inline bool nh_present_edge(bool was_present, bool present) { return present && !was_present; }
static inline bool nh_full_clear_due(bool pending, bool hud_absent, bool yielding)
{
    return pending && !hud_absent && !yielding;
}

struct NhPainter {
    NhSink                 sink;
    hudlogic::NaviSnapshot prev;
    uint8_t                sync_bit;
    uint32_t               last_processed;
    uint16_t               prev_splim;
    bool                   was_lane_mode, was_vm_nav_mode;
    hudlogic::SettleState  settle;
    bool                   msg2_sent;
    uint8_t                lane_last[8];
    bool                   lane_dirty;   // HUD lanes state unknown (startup/present/yield) -> send one explicit 0-lane
    bool                   navisig_done;
    long long              last_hb_ms;
    uint16_t               last_nz_splim;
    bool                   yielded;
    bool                   was_absent;   // chuyen absent->present: ve lai ngay
    bool                   was_present;  // canh unknown/absent -> present
    bool                   clear_pending;// can full clear (khoi dong / canh present)
};

void nh_painter_init(NhPainter *p, const NhSink &sink);
// Boot-mode: nhuong HUD cho NNG khi chua co CarPlay arm.
bool nh_painter_yield(NhPainter *p, bool carplay_armed);
// Goi 1 lan sau khi ket noi OEM xong: xoa HUD con sot (neu khong nhuong NNG).
void nh_painter_startup_clear(NhPainter *p, bool carplay_armed);
// 1 vong: frame da giai quyet + so thu tu (tang moi khi frame doi) + co "keepalive tick".
void nh_painter_step(NhPainter *p, const nh::Frame &f, uint32_t seq, bool carplay_armed);
// Tat service: lanes ve 0 + frame trong.
void nh_painter_shutdown(NhPainter *p);

#endif
