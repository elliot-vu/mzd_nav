// SPDX-License-Identifier: AGPL-3.0-or-later
//
// nh_source - shared client side of navigation_hud_svc's source-link protocol (127.0.0.1:NH_PORT).
// Used by the .so (carplay), drive_assist_svc (lane, splim) and btle_svc (vietmap). Contains NO HUD-wire
// code: only HTTP calls + the per-source active/heartbeat/retry state machine + the nav body builder.
//
// Threading: each process uses ONE client thread, so NhSource objects are owned by that thread and need
// no lock. The process-wide "service up/down" flag is std::atomic. nh_client_set_log / set_transport are
// meant to be called once before the client thread starts.
#ifndef NH_SOURCE_H
#define NH_SOURCE_H

#include <stddef.h>
#include <string>

#include "hud_logic.h"   // hudlogic::NaviSnapshot (data contract only; no wire code compiled)

enum { NH_LOG_INFO = 0, NH_LOG_WARN = 1 };

const int  NH_HTTP_TIMEOUT_MS = 400;
const long NH_HEARTBEAT_MS    = 2000;   // << service lease (10 s)
const long NH_RETRY_MS        = 1000;   // activate retry while the service is down

struct NhSource {
    const char *name;          // "carplay" | "vietmap" | "lane" | "splim"
    bool        sent_active;
    std::string last_body;
    long long   last_put;
    long long   last_try;
};

// Same signature as nh_http_call(); default = nh_http_call. Tests inject a fake. nullptr restores default.
typedef int (*NhTransport)(int port, const char *method, const char *path, const char *reqbody,
                           char *body, size_t cap, int timeout_ms);
void nh_client_set_transport(NhTransport t);

// Log sink (level NH_LOG_*, preformatted message). nullptr = silent.
void nh_client_set_log(void (*fn)(int level, const char *msg));

// PUT /hud/data outcome counters of this process (read-only diagnostics, e.g. the .so health endpoint).
struct NhClientStats { unsigned put_ok; unsigned put_fail; int last_put_code; };   // last: 0 none, -1 network
void nh_client_stats(NhClientStats *out);

// One HTTP call to the service; tracks up/down transitions (logged once each). resp/cap optional.
int nh_call(const char *method, const char *path, const std::string &body, char *resp = nullptr, size_t cap = 0);

// want=false -> deactive (only if active); else ensure active and `body` (without the source= prefix,
// may be empty) is current. Active retried <=1/s; unchanged body re-sent only every 2 s (heartbeat);
// 409/net error -> re-activate + resend; 400 -> logged, same body not resent.
void nh_source_sync(NhSource &s, bool want, const std::string &body, long long now_ms);
void nh_source_deactivate(NhSource &s);

// Append "&turn_event=..&street=<urlencoded road_name>".
void nh_body_add_nav(std::string &b, const hudlogic::NaviSnapshot &s);

#endif
