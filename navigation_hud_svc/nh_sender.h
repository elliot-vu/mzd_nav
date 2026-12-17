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

struct NhSink {
    void *ud;
    int  (*msg1)(void *ud, const NhMsg1 *m);          // 0 = ok
    int  (*msg2)(void *ud, const NhMsg2 *m);          // 0 = ok
    int  (*lanes)(void *ud, const uint8_t b[8]);      // 0 = ok  (SetRecommLaneReq)
    int  (*navisig)(void *ud);                        // 0 = ok  (tmc.NaviSignal=1)
    bool (*hud_absent)(void *ud);
    bool (*nng_running)(void *ud);
    long long (*now_ms)(void *ud);                    // dong ho monotonic
};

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
    bool                   navisig_done;
    long long              last_hb_ms;
    uint16_t               last_nz_splim;
    bool                   yielded;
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
