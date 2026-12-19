// SPDX-License-Identifier: AGPL-3.0-or-later
// See cp_health.h. Device ABI: no std::chrono / condition_variable::wait_for; pthread + atomics only.
#include "../patch.h"
#include "cp_health.h"
#include "cp_health_logic.h"
#include "client/nh_source.h"
#include "splim_util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
CpHealth        g_h;
bool            g_init = false;
bool            g_started = false;

void ensure_init_locked()
{
    if (g_init) return;
    memset(&g_h, 0, sizeof g_h);
    g_h.build = __DATE__ " " __TIME__;
    g_h.pid = (int)getpid();
    g_h.load_ms = splim_now_ms();
    g_h.tbt_entity = -1;
    g_init = true;
}

struct Lock {
    Lock() { pthread_mutex_lock(&g_mu); ensure_init_locked(); }
    ~Lock() { pthread_mutex_unlock(&g_mu); }
};

void serve_one(int c)
{
    char req[CP_HEALTH_REQ_MAX + 1];
    size_t len = 0;
    CpRoute r = CP_ROUTE_MORE;
    while (r == CP_ROUTE_MORE && len < CP_HEALTH_REQ_MAX) {
        ssize_t n = recv(c, req + len, CP_HEALTH_REQ_MAX - len, 0);
        if (n <= 0) return;                      // timeout (3 s) / closed
        len += (size_t)n;
        req[len] = 0;
        r = cp_health_route(req, len);
    }
    char body[1536], out[2048];
    int st = 200;
    body[0] = 0;
    switch (r) {
    case CP_ROUTE_HEALTH: {
        CpHealth h;
        pthread_mutex_lock(&g_mu);
        ensure_init_locked();
        h = g_h;
        pthread_mutex_unlock(&g_mu);
        h.pid = (int)getpid();
        cp_health_format(h, splim_now_ms(), body, sizeof body);
        break;
    }
    case CP_ROUTE_NOTFOUND: st = 404; break;
    case CP_ROUTE_METHOD:   st = 405; break;
    default:                st = 400; break;
    }
    int n = snprintf(out, sizeof out,
                     "HTTP/1.1 %d %s\r\nContent-Type: text/plain\r\nAccess-Control-Allow-Origin: *\r\n"
                     "Content-Length: %u\r\nConnection: close\r\n\r\n%s",
                     st, st == 200 ? "OK" : st == 404 ? "Not Found" : st == 405 ? "Method Not Allowed" : "Bad Request",
                     (unsigned)strlen(body), body);
    if (n > 0) send(c, out, (size_t)n, MSG_NOSIGNAL);
}

void *server_main(void *)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { LOGW("health: socket failed (%d) - endpoint off", errno); return nullptr; }
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(CP_HEALTH_PORT);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 4) != 0) {
        LOGW("health: bind/listen 127.0.0.1:%d failed (%d) - endpoint off", CP_HEALTH_PORT, errno);
        close(s);
        return nullptr;
    }
    LOGI("health: listening on 127.0.0.1:%d", CP_HEALTH_PORT);
    for (;;) {
        int c = accept(s, nullptr, nullptr);
        if (c < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            if (errno == EMFILE || errno == ENFILE || errno == ENOMEM) { usleep(200 * 1000); continue; }
            LOGW("health: accept error %d - endpoint off", errno);
            break;
        }
        struct timeval tv;
        tv.tv_sec = 3; tv.tv_usec = 0;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        try { serve_one(c); } catch (...) {}
        close(c);
    }
    close(s);
    return nullptr;
}

} // namespace

void cp_health_start(void)
{
    try {
        pthread_t th;
        pthread_mutex_lock(&g_mu);
        ensure_init_locked();
        bool already = g_started;
        g_started = true;
        pthread_mutex_unlock(&g_mu);
        if (already) return;
        if (pthread_create(&th, nullptr, server_main, nullptr) == 0) pthread_detach(th);
        else LOGW("health: failed to spawn listener thread");
    } catch (...) {}
}

void cp_health_note_armed(void) { Lock l; g_h.armed = 1; g_h.armed_ms = splim_now_ms(); }
void cp_health_note_tbt(int e) { Lock l; g_h.tbt_entity = e; g_h.tbt_ms = splim_now_ms(); }
void cp_health_note_session_end(void) { Lock l; g_h.session_ends++; g_h.session_end_ms = splim_now_ms(); }

void cp_health_note_msg(uint32_t type)
{
    Lock l;
    if (type == 0x8058) { g_h.msgs_8058++; g_h.guidance_ms = splim_now_ms(); }
    else if (type == 0x8059) { g_h.msgs_8059++; g_h.maneuver_ms = splim_now_ms(); }
}

void cp_health_note_next_turn(const char *road, uint32_t side, uint32_t event, int32_t angle, int32_t number)
{
    Lock l;
    if (road) { strncpy(g_h.road, road, sizeof g_h.road - 1); g_h.road[sizeof g_h.road - 1] = 0; } else g_h.road[0] = 0;
    g_h.turn_side = side; g_h.turn_event = event; g_h.turn_angle = angle; g_h.turn_number = number;
    g_h.nav_ms = splim_now_ms();
}

void cp_health_note_distance(int32_t dist_m, int32_t time_until, int32_t disp, uint32_t unit)
{
    Lock l;
    g_h.dist_m = dist_m; g_h.time_until = time_until; g_h.disp_dist = disp; g_h.disp_unit = unit;
    g_h.nav_ms = splim_now_ms();
}

void cp_health_note_flags(int guid, int have_nav) { Lock l; g_h.guid = guid; g_h.have_nav = have_nav; }

void cp_health_note_source(int active, long long put_ms)
{
    NhClientStats st;
    nh_client_stats(&st);
    Lock l;
    g_h.src_active = active;
    g_h.src_put_ms = put_ms;
    g_h.src_last_code = st.last_put_code;
    g_h.put_ok = st.put_ok;
    g_h.put_fail = st.put_fail;
}
