// SPDX-License-Identifier: AGPL-3.0-or-later
//
// .so (CarPlay) pure logic of the read-only health endpoint (GET /health on 127.0.0.1:47663):
// snapshot struct -> `k=v;k=v` text, and request-line routing. No sockets, threads or clocks (host-tested).
#ifndef CPHUD_CP_HEALTH_LOGIC_H
#define CPHUD_CP_HEALTH_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#ifndef CP_HEALTH_PORT
#define CP_HEALTH_PORT 47663
#endif
#define CP_HEALTH_REQ_MAX 2048

struct CpHealth {
    const char *build;          // e.g. __DATE__ " " __TIME__
    int         pid;
    long long   load_ms;        // when the .so was loaded (monotonic ms)
    int         armed;          // StartNaviRouteGuidence issued
    long long   armed_ms;       // 0 = never
    int         tbt_entity;     // -1 unknown, 0 none, 1 carplay, 2 native
    long long   tbt_ms;
    unsigned    session_ends;   // SessionDeactive count
    long long   session_end_ms;
    unsigned    msgs_8058, msgs_8059;
    long long   guidance_ms, maneuver_ms;   // last 0x8058 / 0x8059 (0 = never)
    int         guid;           // maneuver live
    int         have_nav;
    char        road[96];
    uint32_t    turn_side, turn_event;
    int32_t     turn_angle, turn_number;
    int32_t     dist_m, time_until, disp_dist;
    uint32_t    disp_unit;
    long long   nav_ms;         // last hud_on_next_turn / hud_on_distance
    int         src_active;     // carplay source active on navigation_hud_svc (as the client believes)
    long long   src_put_ms;     // last successful PUT (0 = never)
    int         src_last_code;  // last PUT result (0 none, -1 network)
    unsigned    put_ok, put_fail;
};

// Writes `k=v;...` (no ';' or newline inside values; road sanitised). Returns bytes (excluding NUL).
size_t cp_health_format(const CpHealth &h, long long now_ms, char *out, size_t cap);

enum CpRoute { CP_ROUTE_MORE = 0, CP_ROUTE_HEALTH = 1, CP_ROUTE_NOTFOUND = 2, CP_ROUTE_METHOD = 3, CP_ROUTE_BAD = 4 };
// Looks at the (possibly partial) request bytes: decides once the request line is complete.
CpRoute cp_health_route(const char *req, size_t len);

#endif
