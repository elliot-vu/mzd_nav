// SPDX-License-Identifier: AGPL-3.0-or-later
//
// btle_svc: standalone process (started early by sm.conf) with ALL Vietmap BLE logic: it receives the
// UDP datagrams of libbtle_shim.so (inside `bds`) on 127.0.0.1:47654, maps them to a nav snapshot and
// publishes them to navigation_hud_svc (127.0.0.1:47660) as source `vietmap`. Settings (enabled, source,
// alertdemo) come from usercfg (127.0.0.1:47650; callback on 127.0.0.1:47662). Log: /tmp/btle_svc.log.

#include "single_inst.h"
#include "ld_reexec.h"
#include "bt_client.h"
#include "bt_log.h"
#include "bt_settings.h"
#include "splim_util.h"

#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef BT_LOG_PATH
#define BT_LOG_PATH "/tmp/btle_svc.log"
#endif
#define BT_LOG_MAX (256 * 1024)

static const char *g_logpath = BT_LOG_PATH;
static pthread_mutex_t g_logmu = PTHREAD_MUTEX_INITIALIZER;
static long g_logsz = -1;
static volatile sig_atomic_t g_stop = 0;

static void on_term(int) { g_stop = 1; }

void bt_log(const char *lvl, const char *fmt, ...)
{
    char line[600], path1[600];
    va_list ap;
    int n = snprintf(line, sizeof line, "[%ld] %s ", splim_now_ms() / 1000, lvl);
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
    va_end(ap);
    strcat(line, "\n");
    pthread_mutex_lock(&g_logmu);
    if (g_logsz < 0) { struct stat st; g_logsz = stat(g_logpath, &st) == 0 ? (long)st.st_size : 0; }
    if (g_logsz > BT_LOG_MAX) {
        snprintf(path1, sizeof path1, "%s.1", g_logpath);
        rename(g_logpath, path1);
        g_logsz = 0;
    }
    FILE *f = fopen(g_logpath, "a");
    if (f) { fputs(line, f); fclose(f); g_logsz += (long)strlen(line); }
    pthread_mutex_unlock(&g_logmu);
}

int main(int argc, char **argv)
{
#if !defined(DA_HOST_STUB) && !defined(NH_HOST_STUB) && !defined(BT_HOST_STUB)
    ld_reexec_oem(argv);   // truoc khoa single_inst: can LD_LIBRARY_PATH=/jci/lib cho dlopen OEM
#endif
    for (int i = 1; i + 1 < argc; i += 2)   // host tests only
        if (!strcmp(argv[i], "--log")) g_logpath = argv[i + 1];
    {   /* one instance only: a second copy (restart race, manual start) exits quietly */
        char lk[640];
        snprintf(lk, sizeof lk, "%s.lock", g_logpath);
        if (!single_inst_acquire(lk)) { fprintf(stderr, "already running\n"); return 0; }
    }
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    LOGI("btle_svc start pid=%d", (int)getpid());
    settings_client_start();
    bt_client_start();
    while (!g_stop) sleep(1);
    bt_client_stop();
    LOGI("btle_svc stop");
    return 0;
}
