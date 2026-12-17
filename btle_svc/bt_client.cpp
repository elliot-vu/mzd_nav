// SPDX-License-Identifier: AGPL-3.0-or-later
//
// btle_svc: `vietmap` source of navigation_hud_svc. See bt_client.h. Behaviour moved verbatim from the
// former Vietmap branch of cphud/hud/hud_send.cpp.

#include "bt_client.h"
#include "bt_log.h"
#include "bt_settings.h"
#include "vm_logic.h"
#include "vmhud_rx.h"
#include "splim_util.h"
#include "nh_http.h"

#include <atomic>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <unistd.h>

using namespace hudlogic;

namespace {

const int  kHttpTimeoutMs = 400;
const long kHeartbeatMs   = 2000;   // << service lease (10 s)
const long kRetryMs       = 1000;   // activate retry while the service is down

std::atomic<bool> g_started(false);
std::atomic<bool> g_stop(false);
pthread_t         g_th;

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
    if (ok) LOGI("navhud: service reachable again -> re-sending vietmap source");
    else    LOGW("navhud: service not reachable (%d) -> will retry silently", NH_PORT);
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

void *client_main(void *)
{
    SrcLink vm = {"vietmap", false, "", 0, 0};
    while (!g_stop.load(std::memory_order_relaxed)) {
        usleep(250 * 1000);
        try {  // [STABILITY] no exception may escape this thread
            const long long now = splim_now_ms();
            // Only while enabled && source=vietmap (settings fed by usercfg). Demo: the HUD speed-alert demo
            // (10 km/h) also wins over the BLE limit.
            const bool vm_src = settings_vietmap_active();
            vmhud_rx_tick(vm_src);
            std::string vb;
            bool vm_want = false;
            if (vm_src) {
                const int bl = vmhud_rx_limit();
                const unsigned limit = settings_alertdemo() ? 10u : (unsigned)bl;
                VmhudNav vn = {};
                NaviSnapshot vs = {};
                const bool nav = vmhud_rx_get_nav(&vn) && vm_build_snap(vn, &vs);
                vm_want = limit != 0 || nav;
                char lb[24];
                snprintf(lb, sizeof lb, "&limit=%u", limit);
                vb = lb;
                if (nav) add_nav(vb, vs); else vb += "&clear=nav";
            }
            sync_src(vm, vm_want, vb, now);
        } catch (...) {
            LOGE("navhud client: exception swallowed");
            usleep(200 * 1000);
        }
    }
    deactivate(vm);   // wind down: source off so the service blanks the HUD limit
    return nullptr;
}

} // namespace

void bt_client_start(void)
{
    bool exp = false;
    if (!g_started.compare_exchange_strong(exp, true)) return;
    if (pthread_create(&g_th, nullptr, client_main, nullptr) != 0) {
        g_started.store(false);
        LOGC("navhud: failed to spawn client thread");
        return;
    }
    LOGI("navhud: client thread started (-> 127.0.0.1:%d)", NH_PORT);
}

void bt_client_stop(void)
{
    if (!g_started.load()) return;
    g_stop.store(true, std::memory_order_relaxed);
    pthread_join(g_th, nullptr);
}
