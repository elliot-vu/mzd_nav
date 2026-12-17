// SPDX-License-Identifier: AGPL-3.0-or-later
// See nh_source.h. Device ABI: no std::chrono, only std::atomic.

#include "nh_source.h"
#include "hud_logic.h"
#include "nh_http.h"

#include <atomic>
#include <stdio.h>
#include <string.h>

namespace {

NhTransport g_transport = nullptr;
void      (*g_log)(int, const char *) = nullptr;
std::atomic<bool> g_svc_up(true);   // log transitions only
std::atomic<unsigned> g_put_ok(0), g_put_fail(0);
std::atomic<int> g_put_code(0);

void note(bool ok)
{
    if (ok == g_svc_up.load(std::memory_order_relaxed)) return;
    g_svc_up.store(ok, std::memory_order_relaxed);
    if (!g_log) return;
    if (ok) g_log(NH_LOG_INFO, "navhud: service reachable again -> re-sending all sources");
    else {
        char m[96];
        snprintf(m, sizeof m, "navhud: service not reachable (%d) -> will retry silently", NH_PORT);
        g_log(NH_LOG_WARN, m);
    }
}

}  // namespace

void nh_client_set_transport(NhTransport t) { g_transport = t; }
void nh_client_stats(NhClientStats *o)
{
    o->put_ok = g_put_ok.load(std::memory_order_relaxed);
    o->put_fail = g_put_fail.load(std::memory_order_relaxed);
    o->last_put_code = g_put_code.load(std::memory_order_relaxed);
}
void nh_client_set_log(void (*fn)(int, const char *)) { g_log = fn; }

int nh_call(const char *method, const char *path, const std::string &body, char *resp, size_t cap)
{
    char tmp[256];
    if (!resp) { resp = tmp; cap = sizeof tmp; }
    int code = (g_transport ? g_transport : nh_http_call)(NH_PORT, method, path, body.c_str(), resp, cap,
                                                          NH_HTTP_TIMEOUT_MS);
    note(code > 0);
    return code;
}

void nh_source_deactivate(NhSource &l)
{
    if (!l.sent_active) return;
    l.sent_active = false;
    l.last_body.clear();
    nh_call("POST", "/hud/deactive", std::string("source=") + l.name);
}

void nh_source_sync(NhSource &l, bool want, const std::string &body, long long now)
{
    if (!want) { nh_source_deactivate(l); return; }
    if (!l.sent_active) {
        if (l.last_try != 0 && now - l.last_try < NH_RETRY_MS) return;
        l.last_try = now;
        if (nh_call("POST", "/hud/active", std::string("source=") + l.name) != 200) return;
        l.sent_active = true;
        l.last_body.clear();
        l.last_put = 0;
    }
    if (body.empty()) return;
    if (body == l.last_body && now - l.last_put < NH_HEARTBEAT_MS) return;
    int code = nh_call("PUT", "/hud/data", std::string("source=") + l.name + body);
    g_put_code.store(code, std::memory_order_relaxed);
    if (code == 200) g_put_ok.fetch_add(1, std::memory_order_relaxed); else g_put_fail.fetch_add(1, std::memory_order_relaxed);
    if (code == 200) { l.last_body = body; l.last_put = now; }
    else if (code == 409 || code < 0) { l.sent_active = false; l.last_try = now; }   // lease lost / service restarted
    else {
        l.last_body = body; l.last_put = now;
        if (g_log) {
            char m[96];
            snprintf(m, sizeof m, "navhud: PUT %s rejected (%d)", l.name, code);
            g_log(NH_LOG_WARN, m);
        }
    }
}

void nh_body_add_nav(std::string &b, const hudlogic::NaviSnapshot &s)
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
