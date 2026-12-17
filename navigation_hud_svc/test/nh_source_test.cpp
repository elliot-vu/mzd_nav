// Host unit test for navigation_hud_svc/client/nh_source (injected transport). Run: make nh_source_test
#include "client/nh_source.h"

#include <stdio.h>
#include <string.h>
#include <string>
#include <vector>

static int g_checks = 0, g_fail = 0;
#define CHECK(cond) do { g_checks++; if (cond) printf("ok   %s\n", #cond); else { g_fail++; \
    printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

static std::vector<std::string> g_calls;   // "METHOD path body"
static int g_active_code = 200, g_put_code = 200, g_deact_code = 200;

static int fake(int, const char *m, const char *p, const char *b, char *, size_t, int)
{
    g_calls.push_back(std::string(m) + " " + p + " " + (b ? b : ""));
    if (!strcmp(p, "/hud/active")) return g_active_code;
    if (!strcmp(p, "/hud/data")) return g_put_code;
    return g_deact_code;
}
static size_t n() { return g_calls.size(); }
static void reset() { g_calls.clear(); g_active_code = g_put_code = g_deact_code = 200; }
static NhSource mk() { NhSource s = {"vietmap", false, "", 0, 0}; return s; }

static int g_logs = 0;
static void logcb(int, const char *) { g_logs++; }

int main()
{
    nh_client_set_transport(fake);
    nh_client_set_log(logcb);

    { // want=false when never active -> nothing sent
        reset(); NhSource s = mk();
        nh_source_sync(s, false, "", 100);
        nh_source_deactivate(s);
        CHECK(n() == 0);
    }
    { // active fails -> retry only after 1 s
        reset(); NhSource s = mk(); g_active_code = -1;
        nh_source_sync(s, true, "&limit=50", 5000);
        CHECK(n() == 1 && !s.sent_active);
        nh_source_sync(s, true, "&limit=50", 5500);
        CHECK(n() == 1);
        g_active_code = 200;
        nh_source_sync(s, true, "&limit=50", 6000);
        CHECK(n() == 3 && s.sent_active);
        CHECK(g_calls[1] == "POST /hud/active source=vietmap");
        CHECK(g_calls[2] == "PUT /hud/data source=vietmap&limit=50");
    }
    { // unchanged body -> PUT only every 2 s; changed body -> immediately
        reset(); NhSource s = mk();
        nh_source_sync(s, true, "&limit=50", 10000);
        CHECK(n() == 2);
        nh_source_sync(s, true, "&limit=50", 10250);
        nh_source_sync(s, true, "&limit=50", 11900);
        CHECK(n() == 2);
        nh_source_sync(s, true, "&limit=50", 12000);
        CHECK(n() == 3);
        nh_source_sync(s, true, "&limit=60", 12250);
        CHECK(n() == 4 && g_calls[3] == "PUT /hud/data source=vietmap&limit=60");
    }
    { // 409 -> re-activate + resend body (after the 1 s retry gate)
        reset(); NhSource s = mk();
        nh_source_sync(s, true, "&limit=50", 20000);
        g_put_code = 409;
        nh_source_sync(s, true, "&limit=70", 20250);
        CHECK(!s.sent_active);
        size_t before = n();
        g_put_code = 200;
        nh_source_sync(s, true, "&limit=70", 20500);   // < 1 s since failure: gated
        CHECK(n() == before);
        nh_source_sync(s, true, "&limit=70", 21300);
        CHECK(n() == before + 2 && g_calls[before] == "POST /hud/active source=vietmap"
              && g_calls[before + 1] == "PUT /hud/data source=vietmap&limit=70" && s.sent_active);
    }
    { // 400 -> same body not resent within heartbeat; stays active
        reset(); NhSource s = mk();
        nh_source_sync(s, true, "&bad=1", 30000);
        g_put_code = 400;
        nh_source_sync(s, true, "&limit=1", 30250);
        size_t before = n();
        CHECK(s.sent_active);
        nh_source_sync(s, true, "&limit=1", 30500);
        nh_source_sync(s, true, "&limit=1", 31000);
        CHECK(n() == before);
        nh_source_sync(s, true, "&limit=2", 31100);   // different body is sent
        CHECK(n() == before + 1);
    }
    { // deactive only when active, then once
        reset(); NhSource s = mk();
        nh_source_sync(s, true, "&limit=50", 40000);
        size_t before = n();
        nh_source_sync(s, false, "", 40250);
        CHECK(n() == before + 1 && g_calls[before] == "POST /hud/deactive source=vietmap" && !s.sent_active);
        nh_source_sync(s, false, "", 40500);
        CHECK(n() == before + 1);
    }
    { // service down/up transitions logged once each
        reset(); g_logs = 0; NhSource s = mk(); g_active_code = -1;
        nh_source_sync(s, true, "", 50000);
        nh_source_sync(s, true, "", 51100);
        CHECK(g_logs == 1);
        g_active_code = 200;
        nh_source_sync(s, true, "", 52200);
        CHECK(g_logs == 2);
    }
    { // nav body builder (urlencoded street)
        hudlogic::NaviSnapshot ns; memset(&ns, 0, sizeof ns);
        ns.turn_event = 3; ns.turn_side = 1; ns.distance_dec = 125; ns.distance_unit = 9;
        strcpy(ns.road_name, "a b");
        std::string b; nh_body_add_nav(b, ns);
        CHECK(b == "&turn_event=3&turn_side=1&turn_angle=0&turn_number=0&dist=125&unit=0&street=a%20b");
    }
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
