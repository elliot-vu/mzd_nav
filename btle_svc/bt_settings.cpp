// SPDX-License-Identifier: AGPL-3.0-or-later
#include "bt_settings.h"
#include "bt_log.h"
#include "uc_client.h"
#include "splim_config.h"

#include <atomic>
#include <pthread.h>

#ifndef BT_CB_PORT
#define BT_CB_PORT UC_BT_CB_PORT   // 47662: only RECEIVES usercfg callbacks (POST /usercfg-cb)
#endif

namespace {

std::atomic<bool> g_started(false);
std::atomic<int>  g_uc_enabled(1);
std::atomic<int>  g_source(0);
std::atomic<int>  g_demo(0);

void apply(const UcSettings *u)
{
    g_uc_enabled.store(u->cfg.enabled);
    g_source.store(u->cfg.source);
    g_demo.store(u->alertdemo != 0);
}

void ulog(char lvl, const char *msg)
{
    if (lvl == 'E') LOGE("settings: %s", msg);
    else if (lvl == 'W') LOGW("settings: %s", msg);
    else LOGI("settings: %s", msg);
}

void *init_main(void *)
{
    UcSettings u;
    const char *via = "usercfg";
    uc_client_fetch(&u, &via);
    apply(&u);
    LOGI("settings (%s) enabled=%d source=%s demo=%d", via, u.cfg.enabled, splim_source_name(u.cfg.source), u.alertdemo);
    uc_client_listen(BT_CB_PORT, apply, ulog);
    return nullptr;
}

} // namespace

void settings_client_start(void)
{
    bool exp = false;
    if (!g_started.compare_exchange_strong(exp, true)) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, init_main, nullptr) == 0) pthread_detach(th);
    else { g_started.store(false); LOGE("settings: cannot start client thread"); }
}

bool settings_vietmap_active(void)
{
    return g_uc_enabled.load() != 0 && g_source.load() == SPLIM_SRC_VIETMAP;
}

bool settings_alertdemo(void) { return g_demo.load() != 0; }
