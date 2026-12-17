// SPDX-License-Identifier: AGPL-3.0-or-later
//
// navigation_hud_svc client of drive_assist_svc (see da_client.h). ONE thread, 250 ms tick:
//   * GET /hud/snapshot -> CarPlay guidance (nav_owner==carplay) + the painted maneuver,
//   * splim source: speed-limit value of the engine (never when source=vietmap: btle_svc owns that),
//   * lane source: idle frame nav fields + lane bytes (same decisions as the former in-.so lane_compute).
// Service down -> silent; once it answers again every source is re-activated and re-sent.
// Heartbeat every 2 s keeps the service-side lease (10 s) alive.

#include "da_client.h"
#include "da_engine.h"
#include "da_log.h"
#include "hudnav_switch.h"
#include "../navigation_hud_svc/hud_logic.h"
#include "lane_logic.h"
#include "lane_index.h"
#include "splim_config.h"
#include "splim_util.h"
#include "nh_http.h"

#include <atomic>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <unistd.h>

using namespace hudlogic;

namespace {

const int  kHttpTimeoutMs = 400;
const long kHeartbeatMs   = 2000;
const long kRetryMs       = 1000;

std::atomic<long> g_lanes_wanted_ms(0);
std::atomic<bool> g_started(false);

struct SrcLink {
    const char *name;
    bool        sent_active;
    std::string last_body;
    long long   last_put;
    long long   last_try;
};

bool g_svc_up = true;

void svc_note(bool ok)
{
    if (ok == g_svc_up) return;
    g_svc_up = ok;
    if (ok) LOGI("navhud: service reachable again -> re-sending all sources");
    else    LOGW("navhud: service not reachable (47660) -> will retry silently");
}

int call(const char *method, const char *path, const std::string &body, char *resp = nullptr, size_t cap = 0)
{
    char tmp[256];
    if (!resp) { resp = tmp; cap = sizeof tmp; }
    int code = nh_http_call(NH_PORT, method, path, body.c_str(), resp, cap, kHttpTimeoutMs);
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
    else if (code == 409 || code < 0) { l.sent_active = false; l.last_try = now; }
    else { l.last_body = body; l.last_put = now; LOGW("navhud: PUT %s rejected (%d)", l.name, code); }
}

void add_nav(std::string &b, const NaviSnapshot &s)
{
    char tmp[200];
    snprintf(tmp, sizeof tmp, "&turn_event=%u&turn_side=%u&turn_angle=%d&turn_number=%d&dist=%d&unit=%u&street=",
             (unsigned)(s.turn_event & 255u), (unsigned)(s.turn_side & 255u), (int)s.turn_angle, (int)s.turn_number,
             (int)(s.distance_dec < 0 ? 0 : s.distance_dec), (unsigned)(s.distance_unit > 5 ? 0 : s.distance_unit));
    b += tmp;
}

void add_lanes(std::string &b, const uint8_t l[8])
{
    char tmp[40];
    snprintf(tmp, sizeof tmp, "&lanes=%02x%02x%02x%02x%02x%02x%02x%02x", l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7]);
    b += tmp;
}

bool lane_nonzero(const uint8_t b[8])
{
    for (int i = 0; i < 8; i++) if (b[i]) return true;
    return false;
}

// GET /hud/snapshot: guid = CarPlay guidance owns the nav fields; *cp = that maneuver.
// Service unreachable / malformed -> guid=false, blank.
bool read_snapshot(NaviSnapshot *cp)
{
    char resp[1200];
    memset(cp, 0, sizeof *cp);
    if (call("GET", "/hud/snapshot", "", resp, sizeof resp) != 200) return false;
    bool guid = false;
    for (char *line = resp; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            const char *k = line, *v = eq + 1;
            if (!strcmp(k, "nav_owner")) guid = !strcmp(v, "carplay");
            else if (!strcmp(k, "turn_event")) cp->turn_event = (uint32_t)strtoul(v, nullptr, 10);
            else if (!strcmp(k, "turn_side")) cp->turn_side = (uint32_t)strtoul(v, nullptr, 10);
            else if (!strcmp(k, "turn_angle")) cp->turn_angle = atoi(v);
            else if (!strcmp(k, "turn_number")) cp->turn_number = atoi(v);
            else if (!strcmp(k, "dist")) cp->distance_dec = atoi(v);
            else if (!strcmp(k, "unit")) cp->distance_unit = (uint8_t)atoi(v);
        }
        line = nl ? nl + 1 : nullptr;
    }
    if (!guid) memset(cp, 0, sizeof *cp);
    return guid;
}

// ---- lane source ------------------------------------------------------------------------------
const char *g_lane_logreason = "";
void lane_log_reason(const char *reason, const char *info)
{
    if (strcmp(reason, g_lane_logreason) == 0) return;
    g_lane_logreason = reason;
    LOGI("lanes: %s %s", reason, info ? info : "");
}

struct LaneOut {
    bool         want;
    bool         mode;       // idle frame (nav fields) is ours
    NaviSnapshot snap;
    uint8_t      lanes[8];
};

void lane_compute(bool guid, const NaviSnapshot &painted_cp, LaneOut *out)
{
    memset(out, 0, sizeof *out);
    LaneHint hint;
    const bool raw = lane_engine_get(&hint);
    const bool ready = hudnav_lanes_ready();   // Auto Street/Lane layout allows painting
    if (raw && ready && !guid) {
        LaneIdleFrame f;
        if (lane_idle_frame(&hint, &f)) {
            out->mode = true;
            out->snap.turn_event = f.turn_event;
            out->snap.turn_side = f.turn_side;
            out->snap.distance_unit = f.distance_unit;
            out->snap.distance_dec = f.distance_dec;
        }
    }
    const NaviSnapshot &painted = guid ? painted_cp : out->snap;
    const bool have_hint = raw && ready;
    char info[256]; info[0] = 0;
    if (raw) {
        snprintf(info, sizeof info, "guid=%d node=%d lanes=%d", guid ? 1 : 0, hint.distance_m, hint.lane_count);
        if (!ready) lane_log_reason("lanes-not-ready(autostreet)", info);
        uint8_t wb[8]; const char *wr = "";
        lane_desired_calc(guid, painted, hint, wb, &wr, info, sizeof info);
        if (lane_nonzero(wb)) { long t = splim_now_ms(); g_lanes_wanted_ms.store(t ? t : 1, std::memory_order_release); }
        if (have_hint && (guid || out->mode)) {
            memcpy(out->lanes, wb, 8);
            lane_log_reason(wr, info);
        } else if (have_hint) {
            lane_log_reason("no-guidance-no-lanemode", info);
        }
    } else g_lane_logreason = "";
    out->want = out->mode || lane_nonzero(out->lanes);
}

void *client_main(void *)
{
    SrcLink ln = {"lane", false, "", 0, 0}, sp = {"splim", false, "", 0, 0};
    for (;;) {
        usleep(250 * 1000);
        try {
            const long long now = splim_now_ms();
            NaviSnapshot cps;
            const bool guid = read_snapshot(&cps);

            // speed limit (never while source=vietmap: btle_svc owns it)
            const uint16_t limit = splim_engine_limit();
            const bool vm_src = splim_engine_source() == SPLIM_SRC_VIETMAP;
            char lb[24];
            snprintf(lb, sizeof lb, "&limit=%u", (unsigned)limit);
            sync_src(sp, !vm_src && limit != 0, lb, now);

            // lane guide
            LaneOut lo;
            lane_compute(guid, cps, &lo);
            std::string lbody;
            if (lo.mode) add_nav(lbody, lo.snap); else lbody += "&clear=nav";
            add_lanes(lbody, lo.lanes);
            sync_src(ln, lo.want, lbody, now);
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
    if (pthread_create(&th, nullptr, client_main, nullptr) == 0) {
        pthread_detach(th);
        LOGI("navhud: client thread started (-> 127.0.0.1:%d)", NH_PORT);
    } else {
        g_started.store(false);
        LOGC("navhud: failed to spawn client thread");
    }
}
