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
static std::atomic<int> g_vm_active(0);
std::atomic<int>  g_source(SPLIM_SRC_HKT);
std::atomic<int>  g_fallback(1);
std::atomic<int>  g_demo(0);

void apply(const UcSettings *u)
{
    if (g_source.load() != u->cfg.source)
        LOGI("settings changed source=%s", splim_source_name(u->cfg.source));
    g_source.store(u->cfg.source);
    g_fallback.store(u->cfg.fallback != 0);
    g_demo.store(u->alertdemo != 0);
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
    snprintf(buf, cap, "svc=btle_svc;pid=%d;uptime_s=%ld;source=%s;fallback=%d;vietmap_active=%d;ble_age_s=%d;limit=%d;demo=%d",
             (int)getpid(), st ? (splim_now_ms() - st) / 1000 : 0, splim_source_name(g_source.load()), g_fallback.load(),
             g_vm_active.load(), vmhud_rx_age_s(), vmhud_rx_limit(), g_demo.load() ? 1 : 0);
    vmhud_rx_health(buf, cap);
}

void *init_main(void *)
{
    UcSettings u;
    const char *via = "usercfg";
    uc_client_fetch(&u, &via);
    apply(&u);
    LOGI("settings (%s) source=%s demo=%d", via, splim_source_name(u.cfg.source), u.alertdemo);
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

void settings_set_vm_active(bool on) { g_vm_active.store(on ? 1 : 0); }

bool settings_alertdemo(void) { return g_demo.load() != 0; }
