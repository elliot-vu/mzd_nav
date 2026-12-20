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
#include "client/nh_source.h"

#include <atomic>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include <unistd.h>

using namespace hudlogic;

namespace {

std::atomic<bool> g_started(false);
std::atomic<bool> g_stop(false);
pthread_t         g_th;

void nh_log_cb(int lvl, const char *m)
{
    if (lvl == NH_LOG_WARN) LOGW("%s", m); else LOGI("%s", m);
}

void *client_main(void *)
{
    NhSource vm = {"vietmap", false, "", 0, 0};
    while (!g_stop.load(std::memory_order_relaxed)) {
        usleep(250 * 1000);
        try {  // [STABILITY] no exception may escape this thread
            const long long now = splim_now_ms();
            // NAV (icon/turn/dist/street) is published whenever the BLE link is up, independent of the speed
            // source. The LIMIT is sent whenever it is non-zero and fresh (alertdemo -> 10 km/h), regardless of
            // the secondary-source settings; limit 0/stale -> clear=limit (never limit=0)
            // so navigation_hud_svc falls back to the splim limit.
            vmhud_rx_tick(true);   // always receive: link/health state must not depend on the speed source
            VmhudNav vn = {};
            NaviSnapshot vs = {};
            const bool received = vmhud_rx_get_nav(&vn);
            const bool nav = received && vm_build_snap(vn, &vs);
            const uint8_t empty_lanes[sizeof vn.lanes] = {};
            const bool have_lanes = received &&
                                    memcmp(vn.lanes, empty_lanes, sizeof vn.lanes) != 0;
            const VmPlan plan = vm_plan(nav, settings_alertdemo(), vmhud_rx_limit());
            std::string vb;
            const bool want = plan.want || have_lanes;
            if (want) {
                vb = vm_limit_part(plan);
                if (nav) nh_body_add_nav(vb, vs); else vb += "&clear=nav";
                if (have_lanes) {
                    char hex[2 * sizeof vn.lanes + 1];
                    for (size_t i = 0; i < sizeof vn.lanes; i++)
                        snprintf(hex + 2 * i, 3, "%02x", static_cast<unsigned>(vn.lanes[i]));
                    vb += "&h50_lanes=";
                    vb += hex;
                } else {
                    vb += "&clear=lanes";
                }
            }
            settings_set_vm_active(want);
            nh_source_sync(vm, want, vb, now);
        } catch (...) {
            LOGE("navhud client: exception swallowed");
            usleep(200 * 1000);
        }
    }
    nh_source_deactivate(vm);   // wind down: source off so the service blanks the HUD limit
    return nullptr;
}

} // namespace

void bt_client_start(void)
{
    bool exp = false;
    if (!g_started.compare_exchange_strong(exp, true)) return;
    nh_client_set_log(nh_log_cb);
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
