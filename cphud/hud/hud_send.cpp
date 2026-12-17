// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Adapted from headunit (https://github.com/Trevelopment/headunit),
// licensed under GNU AGPL v3.
// See NOTICE.md at the repo root for the full attribution.
//
// HUD CLIENT module. Since the navigation_hud_svc refactor the .so NO LONGER talks to the HUD
// (no OEM D-Bus, no Msg1/Msg2/lanes here): the standalone process `navigation_hud_svc`
// (127.0.0.1:47660, see navigation_hud_svc/nh_merge.h) owns the HUD wire. This file only turns the
// .so's data producer into the `carplay` source of that service (CarPlay turn-by-turn, nav.cpp/devmgr_shim
// callbacks -> hud_on_*). The speed-limit engine and the lane guide live in the separate process
// `drive_assist_svc` (sources `splim` and `lane`); Vietmap BLE lives in `btle_svc` (source `vietmap`).
// ONE async client thread (+ a 250 ms ticker) serialises all HTTP; producers (OEM msgrcv / D-Bus
// callback threads) only write a tiny mutex-protected snapshot / set an atomic and never block on
// the network. Service down -> silent; once it answers again every source is re-activated and
// re-sent (any failed / 409 request clears `sent_active`). A heartbeat every 2 s keeps the
// service-side lease (10 s) alive.

#include "../patch.h"
#include "hud_send.h"
#include "cp_logic.h"    // pure logic (unit-tested): map_distance_unit
#include "hud_logic.h"   // NaviSnapshot (navigation_hud_svc contract; -Inavigation_hud_svc)
#include "splim_util.h"
#include "nh_http.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <pthread.h>
#include <unistd.h>

// Defined in nav.cpp: flags nav emit-dedup/selection state for reset (msgrcv thread owns it).
extern "C" void nav_request_reset(void);

using namespace hudlogic;

namespace {

const int  kHttpTimeoutMs = 400;
const long kHeartbeatMs   = 2000;   // << service lease (10 s)
const long kRetryMs       = 1000;   // activate retry while the service is down
const long kClearDelayMs  = 1500;   // [ANTI-FLICKER] TBT off must persist this long before carplay deactive

// ---- CarPlay producer state (hud_on_* write, client thread reads) ------------------------------
std::mutex           g_mu;
NaviSnapshot         g_snap        = {};
bool                 g_have_nav    = false;   // >=1 nav field written since (re)activate
std::atomic<bool>    g_guid{false};           // maneuver live (== old g_have_guidance)
std::atomic<bool>    g_cp_active{false};      // carplay source wanted active
std::atomic<bool>    g_clear_req{false};      // TBT off (debounced in client thread)
std::atomic<bool>    g_fullclear_req{false};  // session gone

std::condition_variable g_cv;
std::mutex              g_cv_mu;
std::atomic<uint32_t>   g_wake{0};
std::atomic<uint32_t>   g_tick{0};
std::atomic<bool>       g_stop{false};

pthread_t g_client_thread = 0, g_ticker_thread = 0;
bool      g_client_up = false;
std::mutex g_start_mu;

void wake()
{
    g_wake.fetch_add(1, std::memory_order_relaxed);
    g_cv.notify_one();
}

long long mono_ms() { return splim_now_ms(); }

// ---- request bodies ---------------------------------------------------------------------------
void add_nav(std::string &b, const NaviSnapshot &s)
{
    char tmp[200];
    snprintf(tmp, sizeof tmp, "&turn_event=%u&turn_side=%u&turn_angle=%d&turn_number=%d&dist=%d&unit=%u&street=",
             (unsigned)(s.turn_event & 255u), (unsigned)(s.turn_side & 255u), (int)s.turn_angle, (int)s.turn_number,
             (int)(s.distance_dec < 0 ? 0 : s.distance_dec), (unsigned)(s.distance_unit > 5 ? 0 : s.distance_unit));
    b += tmp;
    char enc[1100];
    nh_url_encode(s.road_name, enc, sizeof enc);
    b += enc;
}

// ---- per-source HTTP sync ---------------------------------------------------------------------
struct SrcLink {
    const char *name;
    bool        sent_active;
    std::string last_body;
    long long   last_put;
    long long   last_try;
};

bool g_svc_up = true;   // log transitions only (client thread)

void svc_note(bool ok)
{
    if (ok == g_svc_up) return;
    g_svc_up = ok;
    if (ok) LOGI("navhud: service reachable again -> re-sending all sources");
    else    LOGW("navhud: service not reachable (47660) -> will retry silently");
}

int call(const char *method, const char *path, const std::string &body)
{
    char resp[256];
    int code = nh_http_call(NH_PORT, method, path, body.c_str(), resp, sizeof resp, kHttpTimeoutMs);
    svc_note(code > 0);
    return code;
}

void deactivate(SrcLink &l)
{
    if (!l.sent_active) return;
    l.sent_active = false;
    l.last_body.clear();
    call("POST", "/hud/deactive", std::string("source=") + l.name);
}

// want=false -> deactive; else make sure active and `body` (without the source= prefix, may be empty) is current.
void sync_src(SrcLink &l, bool want, const std::string &body, long long now)
{
    if (!want) { deactivate(l); return; }
    if (!l.sent_active) {
        if (l.last_try != 0 && now - l.last_try < kRetryMs) return;
        l.last_try = now;
        if (call("POST", "/hud/active", std::string("source=") + l.name) != 200) return;
        l.sent_active = true;
        l.last_body.clear();
        l.last_put = 0;
    }
    if (body.empty()) return;
    if (body == l.last_body && now - l.last_put < kHeartbeatMs) return;
    int code = call("PUT", "/hud/data", std::string("source=") + l.name + body);
    if (code == 200) { l.last_body = body; l.last_put = now; }
    else if (code == 409 || code < 0) { l.sent_active = false; l.last_try = now; }   // lease lost / service restarted
    else { l.last_body = body; l.last_put = now; LOGW("navhud: PUT %s rejected (%d)", l.name, code); }
}

// ---- client loop ------------------------------------------------------------------------------
void *ticker_main(void *)
{
    while (!g_stop.load(std::memory_order_relaxed)) {
        usleep(250 * 1000);
        g_tick.fetch_add(1, std::memory_order_relaxed);
        g_cv.notify_one();
    }
    return nullptr;
}

void carplay_deactivate_local()
{
    {
        std::lock_guard<std::mutex> lk(g_mu);
        memset(&g_snap, 0, sizeof g_snap);
        g_have_nav = false;
    }
    g_guid.store(false, std::memory_order_relaxed);
    nav_request_reset();   // so a re-started route re-emits even stationary/same-route
}

void *client_main(void *)
{
    SrcLink cp = {"carplay", false, "", 0, 0};
    uint32_t seen_wake = 0, seen_tick = 0;
    long long clear_since = 0;
    while (!g_stop.load(std::memory_order_relaxed)) {
        {
            std::unique_lock<std::mutex> lk(g_cv_mu);
            g_cv.wait(lk, [&]() {
                return g_stop.load(std::memory_order_relaxed) || g_wake.load(std::memory_order_relaxed) != seen_wake ||
                       g_tick.load(std::memory_order_relaxed) != seen_tick;
            });
            seen_wake = g_wake.load(std::memory_order_relaxed);
            seen_tick = g_tick.load(std::memory_order_relaxed);
        }
        if (g_stop.load(std::memory_order_relaxed)) break;
        try {  // [STABILITY] no exception may escape this thread
            const long long now = mono_ms();

            // --- CarPlay clears (TBT off debounced, session gone immediate)
            if (g_fullclear_req.exchange(false, std::memory_order_relaxed)) {
                LOGI("hud: CarPlay session gone -> carplay source deactive");
                g_clear_req.store(false, std::memory_order_relaxed);
                g_cp_active.store(false, std::memory_order_relaxed);
                carplay_deactivate_local();
            }
            if (g_clear_req.load(std::memory_order_relaxed)) {
                if (clear_since == 0 || now < clear_since) clear_since = now;
                if (now - clear_since >= kClearDelayMs) {
                    g_clear_req.store(false, std::memory_order_relaxed);
                    clear_since = 0;
                    LOGI("hud: CarPlay TBT off (still connected) -> carplay nav off");
                    g_cp_active.store(false, std::memory_order_relaxed);
                    carplay_deactivate_local();
                }
            } else clear_since = 0;

            // --- carplay source
            NaviSnapshot cps; bool have_nav;
            { std::lock_guard<std::mutex> lk(g_mu); cps = g_snap; have_nav = g_have_nav; }
            const bool guid = g_guid.load(std::memory_order_relaxed);
            std::string cb;
            if (have_nav) add_nav(cb, cps);
            sync_src(cp, g_cp_active.load(std::memory_order_relaxed), cb, now);
        } catch (...) {
            LOGE("navhud client: exception swallowed");
            usleep(200 * 1000);
        }
    }
    // Wind down: every source off so the service blanks the HUD.
    deactivate(cp);
    return nullptr;
}

void client_start_locked()
{
    if (g_client_up) return;
    g_stop.store(false, std::memory_order_release);
    if (pthread_create(&g_client_thread, nullptr, client_main, nullptr) != 0) {
        LOGC("navhud: failed to spawn client thread");
        return;
    }
    g_client_up = true;
    if (pthread_create(&g_ticker_thread, nullptr, ticker_main, nullptr) != 0)
        LOGC("navhud: failed to spawn ticker (updates still event-driven)");
    LOGI("navhud: client thread started (-> 127.0.0.1:%d)", NH_PORT);
}

} // namespace

// === Lifecycle ================================================================================

// CarPlay armed (devmgr_shim arm_navi): carplay source active (ends the service's boot-mode NNG yield).
void hud_send_start(void)
{
    std::lock_guard<std::mutex> lk(g_start_mu);
    g_cp_active.store(true, std::memory_order_relaxed);
    client_start_locked();
    wake();
}

void hud_send_stop(void)
{
    std::lock_guard<std::mutex> lk(g_start_mu);
    if (!g_client_up) return;
    g_stop.store(true, std::memory_order_release);
    g_cp_active.store(false, std::memory_order_relaxed);
    g_guid.store(false, std::memory_order_relaxed);
    g_cv.notify_all();
    pthread_join(g_client_thread, nullptr);
    pthread_join(g_ticker_thread, nullptr);
    g_client_up = false;
    g_client_thread = g_ticker_thread = 0;
    LOGI("navhud: client stopped");
}

// TBT off (HMI D-Bus thread): only a flag; the client thread debounces and deactivates.
void hud_request_clear(void)
{
    g_clear_req.store(true, std::memory_order_relaxed);
    wake();
}

void hud_cancel_clear(void)
{
    if (g_clear_req.exchange(false, std::memory_order_relaxed))
        LOGI("hud: TBT back to CarPlay before clear delay -> clear cancelled (no flicker)");
}

void hud_request_fullclear(void)
{
    g_fullclear_req.store(true, std::memory_order_relaxed);
    wake();
}

// === Producer side (SDK / msgrcv thread, never blocks on network) =============================

void hud_on_status(uint32_t status)
{
    if (status != 1u) {
        g_guid.store(false, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            memset(&g_snap, 0, sizeof g_snap);
            g_have_nav = false;
        }
    } else {
        g_guid.store(true, std::memory_order_relaxed);
        g_cp_active.store(true, std::memory_order_relaxed);
    }
    wake();
}

void hud_on_next_turn(const char *road_name, uint32_t turn_side, uint32_t turn_event,
                      int32_t turn_angle, int32_t turn_number)
{
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (road_name) {
            // Smart UTF-8 truncation: don't cut mid multi-byte sequence.
            const size_t max = sizeof(g_snap.road_name) - 1;
            size_t n = strnlen(road_name, max + 1);
            if (n > max) {
                n = max;
                while (n > 0 && (static_cast<unsigned char>(road_name[n]) & 0xC0) == 0x80) n--;
            }
            memcpy(g_snap.road_name, road_name, n);
            g_snap.road_name[n] = '\0';
        } else {
            g_snap.road_name[0] = '\0';
        }
        g_snap.turn_side   = turn_side;
        g_snap.turn_event  = turn_event;
        g_snap.turn_angle  = turn_angle;
        g_snap.turn_number = turn_number;
        g_have_nav = true;
    }
    g_guid.store(true, std::memory_order_relaxed);
    g_cp_active.store(true, std::memory_order_relaxed);
    wake();
}

void hud_on_distance(int32_t /*distance_meters*/, int32_t time_until_seconds,
                     int32_t display_distance, uint32_t display_distance_unit)
{
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_snap.distance_dec  = display_distance / 100;   // raw*1000 (proto) -> raw*10 (HUD)
        g_snap.distance_unit = map_distance_unit(display_distance_unit);
        g_snap.time_until    = time_until_seconds;
        g_have_nav = true;
    }
    wake();
}
