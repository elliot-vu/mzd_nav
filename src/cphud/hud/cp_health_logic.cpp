// SPDX-License-Identifier: AGPL-3.0-or-later
#include "cp_health_logic.h"
#include <stdio.h>
#include <string.h>

namespace {

long age_s(long long now, long long t) { return (t <= 0 || now < t) ? -1 : (long)((now - t) / 1000); }

void clean(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c == ';' || c == '\n' || c == '\r' || c == '=' || c < 0x20) ? ' ' : (char)c;
    }
    dst[i] = '\0';
}

} // namespace

size_t cp_health_format(const CpHealth &h, long long now, char *out, size_t cap)
{
    char road[96];
    if (!cap) return 0;
    clean(road, sizeof road, h.road);
    int n = snprintf(out, cap,
        "svc=carplay_so;build=%s;pid=%d;uptime_s=%ld;armed=%d;armed_age_s=%ld;tbt_entity=%d;tbt_age_s=%ld;"
        "session_ends=%u;session_end_age_s=%ld;msgs_8058=%u;msgs_8059=%u;guidance_age_s=%ld;maneuver_age_s=%ld;"
        "guid=%d;have_nav=%d;road=%s;turn_side=%u;turn_event=%u;turn_angle=%d;turn_number=%d;"
        "dist_m=%d;time_until=%d;disp_dist=%d;disp_unit=%u;nav_age_s=%ld;"
        "src_active=%d;src_put_age_s=%ld;src_last_code=%d;put_ok=%u;put_fail=%u",
        h.build ? h.build : "", h.pid, age_s(now, h.load_ms) < 0 ? 0L : age_s(now, h.load_ms),
        h.armed, age_s(now, h.armed_ms), h.tbt_entity, age_s(now, h.tbt_ms),
        h.session_ends, age_s(now, h.session_end_ms), h.msgs_8058, h.msgs_8059,
        age_s(now, h.guidance_ms), age_s(now, h.maneuver_ms),
        h.guid, h.have_nav, road, (unsigned)h.turn_side, (unsigned)h.turn_event, (int)h.turn_angle, (int)h.turn_number,
        (int)h.dist_m, (int)h.time_until, (int)h.disp_dist, (unsigned)h.disp_unit, age_s(now, h.nav_ms),
        h.src_active, age_s(now, h.src_put_ms), h.src_last_code, h.put_ok, h.put_fail);
    if (n < 0) { out[0] = 0; return 0; }
    if ((size_t)n >= cap) { out[cap - 1] = 0; return cap - 1; }
    return (size_t)n;
}

CpRoute cp_health_route(const char *req, size_t len)
{
    const char *nl = (const char *)memchr(req, '\n', len);
    char line[96];
    size_t l;
    if (!nl) return len >= CP_HEALTH_REQ_MAX || len > 200 ? CP_ROUTE_BAD : CP_ROUTE_MORE;
    l = (size_t)(nl - req);
    if (l >= sizeof line) return CP_ROUTE_BAD;
    memcpy(line, req, l);
    line[l] = 0;
    if (l && line[l - 1] == '\r') line[l - 1] = 0;
    if (strncmp(line, "GET ", 4) && strncmp(line, "HEAD ", 5)) {
        return (!strncmp(line, "POST ", 5) || !strncmp(line, "PUT ", 4) || !strncmp(line, "DELETE ", 7) ||
                !strncmp(line, "OPTIONS ", 8)) ? CP_ROUTE_METHOD : CP_ROUTE_BAD;
    }
    {
        const char *p = strchr(line, ' ') + 1;
        size_t pl = 0;
        while (p[pl] && p[pl] != ' ' && p[pl] != '?') pl++;
        if (pl == 7 && !strncmp(p, "/health", 7)) return CP_ROUTE_HEALTH;
    }
    return CP_ROUTE_NOTFOUND;
}
