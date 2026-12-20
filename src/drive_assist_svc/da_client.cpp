// SPDX-License-Identifier: AGPL-3.0-or-later
//
// navigation_hud_svc client of drive_assist_svc (see da_client.h). ONE thread, 250 ms tick:
//   * GET /hud/snapshot -> who owns nav / lanes (only used for the Auto Street "lanes wanted" hint),
//   * splim source: speed-limit value of the engine pushed while Vietmap owns the limit too (navhud hides it);
//     activated only when limit != 0 && (fallback || alertdemo),
//   * lane source: RAW lane hint (lane_count, lane_dirs, node_dist). navigation_hud_svc decides which lanes to
//     mark against the winning guidance (carplay/vietmap) or the idle rule; no nav/marks computed here.
// Service down -> silent; once it answers again every source is re-activated and re-sent.
// Heartbeat every 2 s keeps the service-side lease (10 s) alive.

#include "da_client.h"
#include "da_engine.h"
#include "da_log.h"
#include "hudnav_switch.h"
#include "splim_engine_logic.h"
#include "lane_index.h"
#include "splim_config.h"
#include "splim_util.h"
#include "nh_http.h"
#include "client/nh_source.h"

#include <atomic>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <unistd.h>

namespace {

std::atomic<long> g_lanes_wanted_ms(0);
std::atomic<bool> g_started(false);

void nh_log_cb(int lvl, const char *m)
{
    if (lvl == NH_LOG_WARN) LOGW("%s", m); else LOGI("%s", m);
}

// GET /hud/snapshot: nav owner / lanes owner only (the lane DECISION lives in navigation_hud_svc).
// *lanes_shown = any source owns the lane bar (vietmap H50 or ours); *guid = carplay/vietmap guidance owns nav.
bool read_snapshot(bool *lanes_shown, bool *guid)
{
    char resp[1200];
    *lanes_shown = *guid = false;
    if (nh_call("GET", "/hud/snapshot", "", resp, sizeof resp) != 200) return false;
    for (char *line = resp; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            const char *k = line, *v = eq + 1;
            if (!strcmp(k, "nav_owner")) *guid = !strcmp(v, "carplay") || !strcmp(v, "vietmap");
            else if (!strcmp(k, "lanes_owner")) *lanes_shown = strcmp(v, "none") != 0;
        }
        line = nl ? nl + 1 : nullptr;
    }
    return true;
}

// Raw lane hint -> source `lane` body (lane_count / lane_dirs / node_dist). Not the marks: navhud decides.
void add_hint(std::string &b, const LaneHint &h)
{
    char tmp[96];
    int n = snprintf(tmp, sizeof tmp, "&lane_count=%d&lane_dirs=", h.lane_count);
    for (int i = 0; i < LANE_MAX_LANES; i++) n += snprintf(tmp + n, sizeof tmp - n, "%02x", h.dirs[i]);
    snprintf(tmp + n, sizeof tmp - n, "&node_dist=%d", h.distance_m < 0 ? 0 : h.distance_m);
    b += tmp;
}

void *client_main(void *)
{
    char g_lane_logstate[16] = "";
    NhSource ln = {"lane", false, "", 0, 0}, sp = {"splim", false, "", 0, 0};
    for (;;) {
        usleep(250 * 1000);
        try {
            const long long now = splim_now_ms();
            bool lanes_shown, guid;
            read_snapshot(&lanes_shown, &guid);

            // speed limit: keep pushing while Vietmap owns the limit (navhud hides splim then); gated by fallback
            const uint16_t limit = splim_engine_limit();
            char lb[24];
            snprintf(lb, sizeof lb, "&limit=%u", (unsigned)limit);
            nh_source_sync(sp, splim_activate_splim(limit, splim_engine_fallback() != 0, splim_engine_alertdemo()), lb, now);

            // lane guide: send the RAW hint once the layout allows painting (Auto Street/Lane); navhud decides marks.
            LaneHint hint;
            // fallback=0: lanes are still detected (System Health) but not pushed (nor wanted by Auto Street)
            const bool raw = splim_engine_fallback() != 0 && lane_engine_get(&hint);
            const bool ready = hudnav_lanes_ready();
            // Auto Street wants lane layout: a hint close enough to matter (idle frame range) or under guidance,
            // or the HUD already shows lanes (e.g. Vietmap H50).
            if ((raw && (hint.distance_m <= LANE_IDLE_MAX_M || guid)) || lanes_shown)
                g_lanes_wanted_ms.store(now ? now : 1, std::memory_order_release);
            std::string lbody;
            if (raw && ready) {
                add_hint(lbody, hint);
                if (strcmp(g_lane_logstate, "send") != 0) { snprintf(g_lane_logstate, sizeof g_lane_logstate, "send"); LOGI("lanes: raw hint -> navhud node=%d lanes=%d", hint.distance_m, hint.lane_count); }
            } else if (raw) {
                if (strcmp(g_lane_logstate, "notready") != 0) { snprintf(g_lane_logstate, sizeof g_lane_logstate, "notready"); LOGI("lanes: hint held back (autostreet layout not ready)"); }
            } else g_lane_logstate[0] = 0;
            nh_source_sync(ln, raw && ready, lbody, now);
        } catch (...) {
            LOGE("navhud client: exception swallowed");
            usleep(200 * 1000);
        }
    }
    return nullptr;
}

} // namespace

bool hud_lanes_wanted(long now_ms)
{
    long t = g_lanes_wanted_ms.load(std::memory_order_acquire);
    return t != 0 && now_ms - t >= 0 && now_ms - t <= 1500;
}

void da_client_start(void)
{
    bool exp = false;
    if (!g_started.compare_exchange_strong(exp, true)) return;
    pthread_t th;
    nh_client_set_log(nh_log_cb);
    if (pthread_create(&th, nullptr, client_main, nullptr) == 0) {
        pthread_detach(th);
        LOGI("navhud: client thread started (-> 127.0.0.1:%d)", NH_PORT);
    } else {
        g_started.store(false);
        LOGC("navhud: failed to spawn client thread");
    }
}
