// SPDX-License-Identifier: AGPL-3.0-or-later
#include "bt_settings.h"
#include "bt_log.h"
#include "uc_client.h"
#include "splim_config.h"

#include "vmhud_rx.h"
#include "splim_util.h"

#include <atomic>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>

#ifndef BT_CB_PORT
#define BT_CB_PORT UC_BT_CB_PORT   // 47662: only RECEIVES usercfg callbacks (POST /usercfg-cb)
#endif

namespace {

std::atomic<bool> g_started(false);
std::atomic<int>  g_uc_enabled(1);
std::atomic<int>  g_source(0);
std::atomic<int>  g_demo(0);
std::atomic<int>  g_lanes(1);

void apply(const UcSettings *u)
{
    if (g_uc_enabled.load() != u->cfg.enabled || g_source.load() != u->cfg.source)
        LOGI("settings changed enabled=%d source=%s", u->cfg.enabled, splim_source_name(u->cfg.source));
    g_uc_enabled.store(u->cfg.enabled);
    g_source.store(u->cfg.source);
    g_demo.store(u->alertdemo != 0);
    g_lanes.store(u->cfg.lanes != 0);
}

void ulog(char lvl, const char *msg)
{
    if (lvl == 'E') LOGE("settings: %s", msg);
    else if (lvl == 'W') LOGW("settings: %s", msg);
    else LOGI("settings: %s", msg);
}

std::atomic<long> g_start_ms(0);

// GET /health body (served by the usercfg callback listener on 47662).
void health(char *buf, size_t cap)
{
    long st = g_start_ms.load();
    snprintf(buf, cap, "svc=btle_svc;pid=%d;uptime_s=%ld;enabled=%d;source=%s;vietmap_active=%d;ble_age_s=%d;limit=%d;demo=%d",
             (int)getpid(), st ? (splim_now_ms() - st) / 1000 : 0, g_uc_enabled.load(), splim_source_name(g_source.load()),
             settings_vietmap_active() ? 1 : 0, vmhud_rx_age_s(), vmhud_rx_limit(), g_demo.load() ? 1 : 0);
    vmhud_rx_health(buf, cap);
}

void *init_main(void *)
{
    UcSettings u;
    const char *via = "usercfg";
    uc_client_fetch(&u, &via);
    apply(&u);
    LOGI("settings (%s) enabled=%d source=%s demo=%d", via, u.cfg.enabled, splim_source_name(u.cfg.source), u.alertdemo);
    uc_client_set_health(health);
    uc_client_listen(BT_CB_PORT, apply, ulog);
    return nullptr;
}

} // namespace

void settings_client_start(void)
{
    bool exp = false;
    if (!g_started.compare_exchange_strong(exp, true)) return;
    g_start_ms.store(splim_now_ms());
    pthread_t th;
    if (pthread_create(&th, nullptr, init_main, nullptr) == 0) pthread_detach(th);
    else { g_started.store(false); LOGE("settings: cannot start client thread"); }
}

bool settings_vietmap_active(void)
{
    return g_uc_enabled.load() != 0 && g_source.load() == SPLIM_SRC_VIETMAP;
}

bool settings_alertdemo(void) { return g_demo.load() != 0; }
bool settings_lanes_enabled(void) { return g_lanes.load() != 0; }
