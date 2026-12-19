// Host unit test for src/cphud/hud/cp_health_logic.{h,cpp}. Run: make cp_health_test
#include "cp_health_logic.h"
#include <stdio.h>
#include <string.h>

static int g_n = 0, g_fail = 0;
#define CK(c) do { g_n++; if (!(c)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    CpHealth h;
    char out[1536];
    memset(&h, 0, sizeof h);
    h.build = "Jan  1 2026 00:00:00"; h.pid = 77; h.load_ms = 1000; h.armed = 1; h.armed_ms = 5000; h.tbt_entity = 1; h.tbt_ms = 9000;
    h.session_ends = 2; h.session_end_ms = 3000; h.msgs_8058 = 10; h.msgs_8059 = 4; h.guidance_ms = 19000; h.maneuver_ms = 18000;
    h.guid = 1; h.have_nav = 1; snprintf(h.road, sizeof h.road, "Le;Loi\nSt=x");
    h.turn_side = 2; h.turn_event = 5; h.turn_angle = -30; h.turn_number = 1; h.dist_m = 250; h.time_until = 40; h.disp_dist = 25000; h.disp_unit = 2;
    h.nav_ms = 19500; h.src_active = 1; h.src_put_ms = 19800; h.src_last_code = 200; h.put_ok = 8; h.put_fail = 1;
    size_t n = cp_health_format(h, 20000, out, sizeof out);
    CK(n == strlen(out) && n > 100);
    CK(strstr(out, "svc=carplay_so;") == out);
    CK(strstr(out, "pid=77;uptime_s=19;armed=1;armed_age_s=15;tbt_entity=1;tbt_age_s=11;"));
    CK(strstr(out, "session_ends=2;session_end_age_s=17;msgs_8058=10;msgs_8059=4;guidance_age_s=1;maneuver_age_s=2;"));
    CK(strstr(out, "road=Le Loi St x;turn_side=2;turn_event=5;turn_angle=-30;turn_number=1;dist_m=250;"));
    CK(strstr(out, "disp_unit=2;nav_age_s=0;src_active=1;src_put_age_s=0;src_last_code=200;put_ok=8;put_fail=1"));
    CK(!strchr(out, '\n'));
    h.guidance_ms = 0; h.session_end_ms = 0;
    cp_health_format(h, 20000, out, sizeof out);
    CK(strstr(out, "guidance_age_s=-1;") && strstr(out, "session_end_age_s=-1;"));
    CK(cp_health_format(h, 20000, out, 20) == 19 && strlen(out) == 19);     // truncation stays NUL-terminated
    CK(cp_health_format(h, 20000, out, 0) == 0);

    CK(cp_health_route("GET /health HTTP/1.1\r\n", 22) == CP_ROUTE_HEALTH);
    CK(cp_health_route("GET /health?x=1 HTTP/1.0\r\nHost: a\r\n\r\n", 38) == CP_ROUTE_HEALTH);
    CK(cp_health_route("GET /heal", 9) == CP_ROUTE_MORE);
    CK(cp_health_route("GET /healthz HTTP/1.1\r\n", 24) == CP_ROUTE_NOTFOUND);
    CK(cp_health_route("GET / HTTP/1.1\r\n", 16) == CP_ROUTE_NOTFOUND);
    CK(cp_health_route("POST /health HTTP/1.1\r\n", 23) == CP_ROUTE_METHOD);
    CK(cp_health_route("BLAH\r\n", 6) == CP_ROUTE_BAD);
    {
        char big[400];
        memset(big, 'A', sizeof big);
        CK(cp_health_route(big, sizeof big) == CP_ROUTE_BAD);               // no newline, too long
        memcpy(big, "GET /", 5); big[300] = '\n';
        CK(cp_health_route(big, sizeof big) == CP_ROUTE_BAD);               // request line too long
    }
    printf("cp_health_test: %d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
