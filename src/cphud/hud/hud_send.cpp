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
#include "client/nh_source.h"
#include "cp_health.h"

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

void nh_log_cb(int lvl, const char *m)
{
    if (lvl == NH_LOG_WARN) LOGW("%s", m); else LOGI("%s", m);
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
    NhSource cp = {"carplay", false, "", 0, 0};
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
            if (have_nav) nh_body_add_nav(cb, cps);
            nh_source_sync(cp, g_cp_active.load(std::memory_order_relaxed), cb, now);
            cp_health_note_flags(guid ? 1 : 0, have_nav ? 1 : 0);
            cp_health_note_source(cp.sent_active ? 1 : 0, cp.last_put);
        } catch (...) {
            LOGE("navhud client: exception swallowed");
            usleep(200 * 1000);
        }
    }
    // Wind down: every source off so the service blanks the HUD.
    nh_source_deactivate(cp);
    return nullptr;
}

void client_start_locked()
{
    if (g_client_up) return;
    g_stop.store(false, std::memory_order_release);
    nh_client_set_log(nh_log_cb);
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
    cp_health_note_next_turn(road_name, turn_side, turn_event, turn_angle, turn_number);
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

void hud_on_distance(int32_t distance_meters, int32_t time_until_seconds,
                     int32_t display_distance, uint32_t display_distance_unit)
{
    cp_health_note_distance(distance_meters, time_until_seconds, display_distance, display_distance_unit);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_snap.distance_dec  = display_distance / 100;   // raw*1000 (proto) -> raw*10 (HUD)
        g_snap.distance_unit = map_distance_unit(display_distance_unit);
        g_snap.time_until    = time_until_seconds;
        g_have_nav = true;
    }
    wake();
}
