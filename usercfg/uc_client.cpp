// SPDX-License-Identifier: AGPL-3.0-or-later
// Xem uc_client.h.

#include "uc_client.h"
#include "usercfg_net.h"
#include "splim_config.h"
#include "splim_util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdarg.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef USERCFG_CONFIG_PATH
#define USERCFG_CONFIG_PATH "/data_persist/usercfg/config"
#endif
#ifndef UC_LEGACY_CONFIG_PATH
#define UC_LEGACY_CONFIG_PATH "/data_persist/splimd/config"
#endif

namespace {

UcClientApply g_apply = nullptr;
UcClientLog   g_log = nullptr;
int           g_cb_port = 0;
char          g_cb_url[96] = "";

void logf_(char lvl, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void logf_(char lvl, const char *fmt, ...)
{
    if (!g_log) return;
    char b[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    g_log(lvl, b);
}

UcClientHealth g_health = nullptr;

void *cb_main(void *)   // callback receiver; POST /usercfg-cb only
{
    int fails = 0;
    for (;;) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        bool ok = false;
        if (s >= 0) {
            fcntl(s, F_SETFD, FD_CLOEXEC);
            int one = 1;
            setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            struct sockaddr_in a;
            memset(&a, 0, sizeof a);
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // 127.0.0.1 ONLY
            a.sin_port = htons(static_cast<unsigned short>(g_cb_port));
            ok = bind(s, reinterpret_cast<struct sockaddr *>(&a), sizeof a) == 0 && listen(s, 8) == 0;
            if (!ok) {
                int e = errno;
                if (fails == 0 || fails % 6 == 0)
                    logf_('E', "usercfg cb bind/listen 127.0.0.1:%d failed (%s) -> retry every 10s", g_cb_port, strerror(e));
                fails++;
                close(s);
            }
        }
        if (!ok) { sleep(10); continue; }
        logf_('I', "usercfg callback listening on 127.0.0.1:%d%s", g_cb_port, fails ? " (after failed tries)" : "");
        fails = 0;

        int errs = 0;
        for (;;) {
            int c = accept(s, nullptr, nullptr);
            if (c < 0) {
                if (errno == EINTR || errno == ECONNABORTED) continue;
                if (++errs > 20) break;          // listener broken -> rebind
                usleep(100 * 1000);
                continue;
            }
            errs = 0;
            fcntl(c, F_SETFD, FD_CLOEXEC);
            // A silent client must not wedge the single-threaded accept loop.
            struct timeval tv; tv.tv_sec = 1; tv.tv_usec = 0;
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            tv.tv_sec = 3;
            setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
            static char buf[UC_REQ_MAX + 1];
            static UcHttpReq rq;
            size_t n = 0;
            long deadline = splim_now_ms() + 3000;
            UcHttpState st = UC_HTTP_MORE;
            while (st == UC_HTTP_MORE && n < UC_REQ_MAX && splim_now_ms() < deadline) {
                ssize_t r = recv(c, buf + n, UC_REQ_MAX - n, 0);
                if (r < 0 && errno == EINTR) continue;
                if (r <= 0) break;
                n += static_cast<size_t>(r);
                st = uc_http_parse(buf, n, &rq);
            }
            int code = 400;
            UcSettings u;
            if (st == UC_HTTP_OK) {
                if (strcmp(rq.path, "/health") == 0 && g_health) {
                    if (strcmp(rq.method, "GET") != 0) code = 405;
                    else {
                        char hb[1024], rep[1280];
                        hb[0] = 0;
                        g_health(hb, sizeof hb);
                        size_t rl = uc_http_reply(rep, sizeof rep, 200, hb);
                        if (rl) send(c, rep, rl, MSG_NOSIGNAL);
                        close(c);
                        continue;
                    }
                } else if (strcmp(rq.path, UC_CB_PATH) != 0) code = 404;
                else if (strcmp(rq.method, "POST") != 0) code = 405;
                else if (uc_parse(rq.body, &u)) { if (g_apply) g_apply(&u); code = 200; }
            }
            if (n > 0) {
                char rep[512];
                size_t rl = uc_http_reply(rep, sizeof rep, code, code == 200 ? "ok" : "error");
                if (rl) send(c, rep, rl, MSG_NOSIGNAL);
            }
            close(c);
        }
        close(s);
    }
    return nullptr;
}

void *reg_main(void *)   // keep the callback registered (idempotent on usercfg's side)
{
    for (;;) {
        char body[200];
        int code = uc_net_call(UC_PORT, "POST", "/settings/listen", g_cb_url, body, sizeof body, 1000);
        UcSettings u;
        bool ok = code == 200;
        if (ok && uc_parse(body, &u) && g_apply) g_apply(&u);
        for (int w = 0; w < (ok ? 30000 : 2000); w += 500) usleep(500 * 1000);
    }
    return nullptr;
}

} // namespace

bool uc_client_fetch(UcSettings *u, const char **via)
{
    char body[200];
    memset(u, 0, sizeof *u);
    int code = uc_net_call(UC_PORT, "GET", "/settings", nullptr, body, sizeof body, 1000);
    if (code == 200 && uc_parse(body, u)) { if (via) *via = "usercfg"; return true; }
    const char *p = USERCFG_CONFIG_PATH, *l = UC_LEGACY_CONFIG_PATH;
    const char *v = p;
    if (!splim_config_read(p, &u->cfg) && !splim_config_read(l, &u->cfg)) v = "defaults";
    else if (access(p, F_OK) != 0) v = l;
    if (via) *via = v;
    return false;
}

void uc_client_set_health(UcClientHealth fn) { g_health = fn; }

void uc_client_listen(int cb_port, UcClientApply apply, UcClientLog log)
{
    g_apply = apply; g_log = log; g_cb_port = cb_port;
    snprintf(g_cb_url, sizeof g_cb_url, "url=http://127.0.0.1:%d%s", cb_port, UC_CB_PATH);
    pthread_t cth, rth;
    if (pthread_create(&cth, nullptr, cb_main, nullptr) == 0) pthread_detach(cth);
    else logf_('E', "cannot start usercfg callback thread");
    if (pthread_create(&rth, nullptr, reg_main, nullptr) == 0) pthread_detach(rth);
    else logf_('E', "cannot start usercfg registration thread");
}
