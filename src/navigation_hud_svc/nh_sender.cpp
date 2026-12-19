// nh_sender.cpp - xem nh_sender.h. Logic gui giu NGUYEN tu hud_send.cpp (send_one/send_clear/paint_frame/lane_post).
#include "nh_sender.h"

#include <stdio.h>
#include <string.h>
#include <string>

using namespace hudlogic;
using nh::Frame;

static bool lane_nonzero(const uint8_t b[8])
{
    for (int i = 0; i < 8; i++) if (b[i]) return true;
    return false;
}

static bool absent(NhPainter *p) { return p->sink.hud_absent && p->sink.hud_absent(p->sink.ud); }

static bool hud_present(NhPainter *p)
{
    return p->sink.hud_present ? p->sink.hud_present(p->sink.ud) : !absent(p);
}

static bool lane_send(NhPainter *p, const uint8_t b[8])
{
    if (p->sink.lanes(p->sink.ud, b) != 0) return false;
    if (memcmp(b, p->lane_last, 8) != 0)
        nh_logf("lanes TX %u %u %u %u %u %u %u %u", b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    memcpy(p->lane_last, b, 8);
    return true;
}

static void lane_navisig_once(NhPainter *p)
{
    if (p->navisig_done) return;
    if (p->sink.navisig(p->sink.ud, 1) == 0) { p->navisig_done = true; nh_logf("lanes: NaviSignal=1 sent"); }
}

// Snap vs prev -> Msg1(+Msg2). Tra false khi gui loi (log); keepalive gui lai sau.
static bool send_one(NhPainter *p, const NaviSnapshot &cur, const NaviSnapshot &prev, uint16_t splim,
                     bool splim_changed, bool force)
{
    uint8_t &sync_bit = p->sync_bit;
    if (absent(p)) return true;

    bool maneuver_changed = (strncmp(cur.road_name, prev.road_name, sizeof(cur.road_name)) != 0) ||
                            cur.turn_event != prev.turn_event || cur.turn_side != prev.turn_side ||
                            cur.turn_number != prev.turn_number;
    bool distance_changed = maneuver_changed || cur.distance_dec != prev.distance_dec ||
                            cur.distance_unit != prev.distance_unit || cur.turn_angle != prev.turn_angle;
    if (!maneuver_changed && !distance_changed && !splim_changed && !force) return true;

    // Msg2 LUON ghep doi voi Msg1 (mirror native).
    if (maneuver_changed) {
        sync_bit = static_cast<uint8_t>((sync_bit % 7) + 1);
        nh_logf("hud: re-page sync=%u (maneuver ev %u->%u side %u->%u road \"%.24s\"->\"%.24s\")",
                (unsigned)sync_bit, (unsigned)prev.turn_event, (unsigned)cur.turn_event,
                (unsigned)prev.turn_side, (unsigned)cur.turn_side, prev.road_name, cur.road_name);
    }
    char hud_name[sizeof(cur.road_name)];
    normalize_vn(cur.road_name, hud_name, sizeof(hud_name));
    std::string road = hud_name;
    if (road.empty()) road = " ";   // road rong -> ECU ve rac

    const Msg1Fields m1 = build_msg1(cur, splim);
    NhMsg1 d = {};
    d.icon = m1.icon; d.dist = m1.distanceValue; d.unit = m1.distanceUnit;
    d.limit = m1.displaySpeedLimit; d.limit_unit = m1.displaySpeedUnit; d.sync = sync_bit;
    NhMsg2 m2 = { road.c_str(), sync_bit };

    long long now = p->sink.now_ms(p->sink.ud);
    bool splim_news = splim != 0 && splim != p->last_nz_splim;
    if (splim != 0) p->last_nz_splim = splim;
    if ((!force && (distance_changed || splim_news)) || (force && now - p->last_hb_ms >= 30000)) {
        if (force) p->last_hb_ms = now;
        nh_logf("hud TX%s icon=%u dist=%u unit=%u splim=%u sync=%u road=\"%s\"", force ? "(hb)" : "",
                (unsigned)d.icon, (unsigned)d.dist, (unsigned)d.unit, (unsigned)d.limit, (unsigned)d.sync, road.c_str());
    }
    if (p->sink.msg1(p->sink.ud, &d) != 0) { nh_logf("hud_send: SetHUDDisplayMsgReq failed"); return false; }
    if (p->sink.msg2(p->sink.ud, &m2) != 0) { nh_logf("hud_send: SetHUD_Display_Msg2 failed"); return false; }
    p->msg2_sent = true;   // lanes theo ngay sau Msg2
    return true;
}

static bool send_clear(NhPainter *p)
{
    if (absent(p)) return true;
    NhMsg1 d = {};
    if (p->sink.msg1(p->sink.ud, &d) != 0) { nh_logf("hud_send: clear Msg1 failed"); return false; }
    p->sync_bit = static_cast<uint8_t>((p->sync_bit % 7) + 1);
    NhMsg2 m2 = { " ", p->sync_bit };
    if (p->sink.msg2(p->sink.ud, &m2) != 0) { nh_logf("hud_send: clear Msg2 failed"); return false; }
    p->msg2_sent = true;
    nh_logf("hud_send: HUD cleared (blank maneuver + street)");
    return true;
}

// Xoa HOAN TOAN HUD 1 lan roi quen moi trang thai da ve (frame dang active se ve lai ngay sau do).
static bool full_clear(NhPainter *p, const char *why)
{
    if (!send_clear(p)) return false;
    const uint8_t z[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    lane_send(p, z);
    p->sink.navisig(p->sink.ud, 0);
    p->lane_dirty = false;
    p->navisig_done = false;
    memset(&p->prev, 0, sizeof p->prev);
    p->prev_splim = 0;
    p->last_nz_splim = 0;
    p->settle.pend = false;
    p->was_lane_mode = false;
    p->was_vm_nav_mode = false;
    p->last_processed = p->last_processed - 1;
    p->clear_pending = false;
    nh_logf("hud: FULL CLEAR (%s): msg1+msg2+lanes0+limit0+navisig0", why);
    return true;
}

static void reassert(NhPainter *p, uint16_t splim, bool splim_changed)
{
    send_one(p, p->prev, p->prev, splim, splim_changed, /*force=*/true);
}

static void paint_frame(NhPainter *p, const NaviSnapshot &cur, uint32_t seq, uint16_t splim, bool lane_mode,
                        bool vm_nav_mode, bool keep, bool lanes_changed)
{
    const bool splim_changed = (splim != p->prev_splim);
    const bool hold = settle_decide(p->settle, cur, p->prev, p->sink.now_ms(p->sink.ud));
    if (hold) {
        p->last_processed = seq;
        reassert(p, splim, splim_changed);
        p->prev_splim = splim;
        return;
    }
    const bool lane_diff = lane_diff_pred(lane_mode, p->was_lane_mode, cur, p->prev);
    const bool vm_diff = vm_diff_pred(vm_nav_mode, p->was_vm_nav_mode, cur, p->prev);
    if (seq != p->last_processed || splim_changed || p->settle.pend || lane_diff || vm_diff || lanes_changed) {
        p->settle.pend = false;
        send_one(p, cur, p->prev, splim, splim_changed, /*force=*/lanes_changed);
        p->prev = cur;
        p->prev_splim = splim;
        p->last_processed = seq;
    } else if (keep || p->prev_splim != 0 || lane_mode || p->was_lane_mode || vm_nav_mode) {
        reassert(p, splim, false);   // keepalive
    }
}

void nh_painter_init(NhPainter *p, const NhSink &sink)
{
    memset(p, 0, sizeof *p);
    p->sink = sink;
    p->lane_dirty = true;
    p->clear_pending = true;
}

bool nh_painter_yield(NhPainter *p, bool carplay_armed)
{
    return !carplay_armed && p->sink.nng_running && p->sink.nng_running(p->sink.ud);
}

void nh_painter_startup_clear(NhPainter *p, bool carplay_armed)
{
    if (nh_full_clear_due(p->clear_pending, absent(p), nh_painter_yield(p, carplay_armed)))
        full_clear(p, "startup");
    p->was_present = hud_present(p);   // clear khoi dong da tinh: khong coi trang thai hien tai la canh moi
}

void nh_painter_step(NhPainter *p, const Frame &f, uint32_t seq, bool carplay_armed)
{
    {
        const bool ab = absent(p);
        const bool pr = hud_present(p);
        if (nh_present_edge(p->was_present, pr)) p->clear_pending = true;
        p->was_present = pr;
        if (p->was_absent && !ab) {
            // HUD vua xuat hien: quen moi thu da "gui" luc vang mat de ve lai frame hien tai ngay.
            nh_logf("hud: HUD present -> repainting");
            memset(&p->prev, 0, sizeof p->prev);
            p->prev_splim = 0;
            p->navisig_done = false;
            p->settle.pend = false;
            p->msg2_sent = false;
            p->last_processed = seq - 1;
            p->was_lane_mode = false;
            p->was_vm_nav_mode = false;
            p->lane_dirty = true;
        }
        p->was_absent = ab;
    }
    if (nh_painter_yield(p, carplay_armed)) {
        if (!p->yielded) nh_logf("hud: native nav (NNG) running -> yielding HUD");
        p->yielded = true;
        p->lane_dirty = true;
        memset(&p->prev, 0, sizeof p->prev);
        p->prev_splim = 0;
        p->was_vm_nav_mode = false;
        p->last_processed = seq;
        return;
    }
    if (p->yielded) { p->yielded = false; nh_logf("hud: native nav gone -> repainting"); }
    if (nh_full_clear_due(p->clear_pending, absent(p), false)) full_clear(p, "present/restart");

    const bool guid_now    = f.nav_owner == nh::S_CARPLAY;
    const bool vm_nav_mode = f.nav_owner == nh::S_VIETMAP;
    const bool lane_mode   = f.nav_owner == nh::S_LANE;
    const bool lanes_nz    = lane_nonzero(f.lanes);

    if (p->was_lane_mode && guid_now) {
        // CarPlay chiem nav: khong de lai lanes cu; quen frame cua ta de frame CarPlay dau ve ngay (khong settle).
        if (lane_nonzero(p->lane_last)) { uint8_t z[8] = {0, 0, 0, 0, 0, 0, 0, 0}; lane_send(p, z); }
        memset(&p->prev, 0, sizeof p->prev);
        p->was_lane_mode = false;
    }

    const NaviSnapshot blank = {};
    const NaviSnapshot &cur = f.nav_owner == nh::S_NONE ? blank : f.nav;
    const uint16_t splim = f.limit;
    const bool lanes_changed = lanes_nz && memcmp(f.lanes, p->lane_last, sizeof f.lanes) != 0;
    paint_frame(p, cur, seq, splim, lane_mode, vm_nav_mode,
                f.nav_owner != nh::S_NONE || lanes_nz || lane_nonzero(p->lane_last), lanes_changed);

    // Lanes ngay sau Msg2 vua gui.
    if (p->msg2_sent && lanes_nz && !absent(p)) {
        lane_navisig_once(p);
        lane_send(p, f.lanes);
    }
    p->msg2_sent = false;
    // Hop lanes rong (moi ly do: clear/deactive/timeout/doi uu tien/doi nav owner): gui 0 lan tuong minh 1 lan,
    // ke ca khi khung nav khong doi (khong co Msg2) hoac trang thai HUD khong ro (khoi dong/present/yield).
    if (!lanes_nz && !absent(p) && (lane_nonzero(p->lane_last) || p->lane_dirty)) {
        const uint8_t z[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        if (lane_send(p, z)) p->lane_dirty = false;
    } else if (lanes_nz) {
        p->lane_dirty = false;
    }
    p->was_lane_mode = lane_mode;
    p->was_vm_nav_mode = vm_nav_mode;
}

void nh_painter_shutdown(NhPainter *p)
{
    if (lane_nonzero(p->lane_last)) { uint8_t z[8] = {0, 0, 0, 0, 0, 0, 0, 0}; lane_send(p, z); }
    if (!absent(p)) { NhMsg1 d = {}; p->sink.msg1(p->sink.ud, &d); }
}
