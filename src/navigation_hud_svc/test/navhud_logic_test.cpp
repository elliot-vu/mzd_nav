// Test host cho navigation_hud_svc: nh_http (parse/form), nh_merge (uu tien/409/400/lease), nh_sender (painter).
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <vector>
#include <string>
#include "nh_http.h"
#include "nh_merge.h"
#include "nh_sender.h"

static int g_fail = 0, g_n = 0;
#define CK(c) do { g_n++; if (!(c)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

extern "C" void nh_logf(const char *, ...) {}

static int call(nh::State *s, const char *m, const char *p, const char *b, long long now, char *out = NULL)
{
    char buf[2600]; bool ch;
    int c = nh::handle(s, m, p, b, now, buf, sizeof buf, &ch);
    if (out) strcpy(out, buf);
    return c;
}

static void test_http()
{
    NhHttpReq rq;
    const char *r1 = "PUT /hud/data HTTP/1.1\r\nHost: x\r\ncontent-length: 11\r\n\r\nsource=lane";
    CK(nh_http_parse(r1, strlen(r1), &rq) == NH_HTTP_OK);
    CK(!strcmp(rq.method, "PUT") && !strcmp(rq.path, "/hud/data") && !strcmp(rq.body, "source=lane"));
    CK(nh_http_parse(r1, strlen(r1) - 3, &rq) == NH_HTTP_MORE);
    const char *bad = "GARBAGE\r\n\r\n";
    CK(nh_http_parse(bad, strlen(bad), &rq) == NH_HTTP_BAD);
    const char *big = "PUT /x HTTP/1.1\r\nContent-Length: 99999\r\n\r\n";
    CK(nh_http_parse(big, strlen(big), &rq) == NH_HTTP_BAD);
    size_t pos = 0; char k[16], v[64];
    const char *body = "a=b%20c&d=e+f";
    CK(nh_form_next(body, &pos, k, sizeof k, v, sizeof v) == 1 && !strcmp(k, "a") && !strcmp(v, "b c"));
    CK(nh_form_next(body, &pos, k, sizeof k, v, sizeof v) == 1 && !strcmp(k, "d") && !strcmp(v, "e f"));
    CK(nh_form_next(body, &pos, k, sizeof k, v, sizeof v) == 0);
}

static void test_vietmap_nav_only()
{
    // vietmap nav without a limit (clear=limit) must NOT hide splim limit; nav priority carplay > vietmap > lane
    nh::State s; nh::init(&s, 10000);
    nh::Frame f;
    CK(call(&s, "POST", "/hud/active", "source=splim", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=splim&limit=50", 0) == 200);
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=limit&turn_event=3&dist=3000&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_VIETMAP && f.limit_owner == nh::S_SPLIM && f.limit == 50);
    CK(call(&s, "POST", "/hud/active", "source=lane", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=100", 0) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_VIETMAP && f.nav.turn_event == 3 && f.lanes_owner == nh::S_LANE && f.limit_owner == nh::S_SPLIM);
    CK(call(&s, "POST", "/hud/active", "source=carplay", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=5&dist=900&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_CARPLAY && f.limit_owner == nh::S_SPLIM);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&limit=40", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit_owner == nh::S_VIETMAP && f.limit == 40);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=limit", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit_owner == nh::S_SPLIM && f.limit == 50);
}

static void test_limit_priority()
{
    // limit: vietmap > splim; limit 0 = no data (does not own the limit); vietmap gone -> splim; none -> 0
    nh::State s; nh::init(&s, 10000);
    nh::Frame f;
    CK(call(&s, "POST", "/hud/active", "source=splim", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=splim&limit=60", 0) == 200);
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&limit=40", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit_owner == nh::S_VIETMAP && f.limit == 40);              // vietmap 40 beats splim 60
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&limit=0", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit_owner == nh::S_SPLIM && f.limit == 60);                // vietmap 0 -> splim 60
    CK(call(&s, "POST", "/hud/deactive", "source=vietmap", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit_owner == nh::S_SPLIM && f.limit == 60);                // vietmap gone -> splim
    CK(call(&s, "PUT", "/hud/data", "source=splim&limit=0", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit_owner == nh::S_NONE && f.limit == 0);                  // both none -> 0, nobody owns it
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&limit=0", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit_owner == nh::S_NONE && f.limit == 0);                  // vietmap 0 + splim 0
}

static void test_merge()
{
    nh::State s; nh::init(&s, 10000);
    nh::Frame f;
    CK(call(&s, "PUT", "/hud/data", "source=carplay&dist=5", 0) == 409);
    CK(call(&s, "POST", "/hud/active", "source=bogus", 0) == 400);
    CK(call(&s, "GET", "/nope", "", 0) == 404);
    CK(call(&s, "GET", "/hud/active", "", 0) == 405);
    CK(call(&s, "OPTIONS", "/hud/data", "", 0) == 204);
    CK(call(&s, "POST", "/hud/active", "source=splim", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=splim&turn_event=2", 0) == 400);
    CK(call(&s, "PUT", "/hud/data", "source=splim&limit=999", 0) == 400);
    CK(call(&s, "PUT", "/hud/data", "source=splim&limit=50", 0) == 200);
    nh::resolve(s, &f);
    CK(f.limit == 50 && f.limit_owner == nh::S_SPLIM && f.nav_owner == nh::S_NONE);
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 1) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&limit=40&turn_event=3&dist=3000&unit=1", 1) == 200);
    nh::resolve(s, &f);
    CK(f.limit == 40 && f.limit_owner == nh::S_VIETMAP && f.nav_owner == nh::S_VIETMAP);
    CK(call(&s, "POST", "/hud/active", "source=carplay", 2) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=4&turn_side=2&dist=3000&unit=1&street=Hi", 2) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_CARPLAY && f.nav.turn_event == 4 && f.limit_owner == nh::S_VIETMAP);
    CK(s.carplay_armed);
    // H50 lane slots and SPLIM HUD bytes are published independently.
    CK(call(&s, "PUT", "/hud/data", "source=carplay&lanes=0100000000000000", 2) == 400);
    CK(call(&s, "POST", "/hud/active", "source=lane", 2) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=lane&lanes=01", 2) == 400);
    CK(call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=100", 2) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_LANE && f.nav_owner == nh::S_CARPLAY);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&turn_side=2&h50_lanes=00000606050a000000", 2) == 200);
    nh::resolve(s, &f);
    const uint8_t h50_right[] = {22, 22, 22, 1, 0, 0, 0, 0};
    CK(f.lanes_owner == nh::S_VIETMAP && f.nav_owner == nh::S_CARPLAY &&
       memcmp(f.lanes, h50_right, sizeof h50_right) == 0);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&h50_lanes=000000000000000000", 2) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_LANE);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&h50_lanes=00000606050a000000", 2) == 200);
    // deactive vietmap -> limit ve splim
    CK(call(&s, "POST", "/hud/deactive", "source=vietmap", 3) == 200);
    nh::resolve(s, &f);
    CK(f.limit == 50 && f.limit_owner == nh::S_SPLIM && f.lanes_owner == nh::S_LANE);
    // lease: carplay khong het han, nguon khac het han
    CK(!nh::expire(&s, 2500));
    CK(nh::expire(&s, 20000));
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_CARPLAY && f.limit_owner == nh::S_NONE && f.lanes_owner == nh::S_NONE);
    // input hop le toan phan: loi 1 truong -> khong ap dung truong nao
    CK(call(&s, "PUT", "/hud/data", "source=carplay&dist=1&unit=9", 20000) == 400);
    nh::resolve(s, &f);
    CK(f.nav.distance_dec == 3000);
    // snapshot
    char out[2600];
    CK(call(&s, "GET", "/hud/snapshot", "", 20000, out) == 200 && strstr(out, "nav_owner=carplay") && strstr(out, "street=Hi"));
    // per-source raw data
    char big[2600];
    CK(call(&s, "GET", "/hud/sources", "", 21000, big) == 200 && strstr(big, "carplay.active=1") &&
       strstr(big, "carplay.age_ms=") && strstr(big, "carplay.street=Hi") && strstr(big, "vietmap.active=0") &&
       strstr(big, "splim.active=0") && strstr(big, "lane.lanes=0000000000000000"));
    CK(call(&s, "POST", "/hud/sources", "", 21000) == 405);
}

static void test_full_clear_logic()
{
    CK(nh_present_edge(false, true) && !nh_present_edge(true, true) && !nh_present_edge(true, false) && !nh_present_edge(false, false));
    CK(nh_full_clear_due(true, false, false));
    CK(!nh_full_clear_due(false, false, false) && !nh_full_clear_due(true, true, false) && !nh_full_clear_due(true, false, true));
}

// ---- painter
struct Rec { std::vector<std::string> ev; bool absent; bool nng; long long now; };
static int s_m1(void *u, const NhMsg1 *m) { char b[128]; snprintf(b, sizeof b, "m1 %u %u %u %u s%u", m->icon, m->dist, m->unit, m->limit, m->sync); ((Rec *)u)->ev.push_back(b); return 0; }
static int s_m2(void *u, const NhMsg2 *m) { char b[300]; snprintf(b, sizeof b, "m2 %s s%u", m->name, m->sync); ((Rec *)u)->ev.push_back(b); return 0; }
static int s_ln(void *u, const uint8_t *l) { char b[64]; snprintf(b, sizeof b, "ln %u", l[0]); ((Rec *)u)->ev.push_back(b); return 0; }
static int s_ns(void *u, uint8_t v) { ((Rec *)u)->ev.push_back(v ? "ns" : "ns0"); return 0; }
static bool s_ab(void *u) { return ((Rec *)u)->absent; }
static bool s_ng(void *u) { return ((Rec *)u)->nng; }
static long long s_now(void *u) { return ((Rec *)u)->now; }

static int count(const Rec &r, const char *prefix)
{
    int n = 0;
    for (size_t i = 0; i < r.ev.size(); i++) if (r.ev[i].compare(0, strlen(prefix), prefix) == 0) n++;
    return n;
}

static void test_full_clear_events()
{
    Rec r; r.absent = false; r.nng = false; r.now = 100000;
    NhSink sk = { &r, s_m1, s_m2, s_ln, s_ns, s_ab, s_ng, s_now, NULL };
    NhPainter p; nh_painter_init(&p, sk);
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    call(&s, "POST", "/hud/active", "source=vietmap", 0);
    call(&s, "PUT", "/hud/data", "source=vietmap&limit=40&turn_event=3&dist=100&unit=1", 0);
    nh::resolve(s, &f);
    nh_painter_startup_clear(&p, false);   // clear truoc, roi step ve frame active
    CK(r.ev.size() == 4 && r.ev[3] == "ns0");
    r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "m1 0 0 0 0") == 0 && count(r, "m1") >= 1);   // khung active hien lai sau clear
    nh_painter_step(&p, f, 2, false);
    r.ev.clear(); nh_painter_step(&p, f, 2, false);
    CK(count(r, "ns0") == 0);                                   // khong spam clear
    // absent -> present: dung 1 full clear roi ve lai
    r.absent = true; nh_painter_step(&p, f, 2, false);
    r.absent = false; r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "ns0") == 1);
    CK(r.ev.size() >= 5 && r.ev[0].compare(0, 8, "m1 0 0 0") == 0 && r.ev[3] == "ns0" && r.ev[4].compare(0, 2, "m1") == 0);
    r.ev.clear(); nh_painter_step(&p, f, 2, false);
    CK(count(r, "ns0") == 0);
    // chua co HUD luc khoi dong: khong gui, cho present roi clear dung 1 lan
    Rec r2; r2.absent = true; r2.nng = false; r2.now = 100000;
    NhSink sk2 = { &r2, s_m1, s_m2, s_ln, s_ns, s_ab, s_ng, s_now, NULL };
    NhPainter p2; nh_painter_init(&p2, sk2);
    nh_painter_startup_clear(&p2, false);
    CK(r2.ev.empty());
    nh::resolve(s, &f);
    nh_painter_step(&p2, f, 2, false);
    CK(r2.ev.empty());
    r2.absent = false;
    nh_painter_step(&p2, f, 2, false);
    CK(count(r2, "ns0") == 1);
}

static void test_painter()
{
    Rec r; r.absent = false; r.nng = false; r.now = 100000;
    NhSink sk = { &r, s_m1, s_m2, s_ln, s_ns, s_ab, s_ng, s_now, NULL };
    NhPainter p; nh_painter_init(&p, sk);
    nh_painter_startup_clear(&p, false);
    CK(r.ev.size() == 4 && r.ev[0] == "m1 0 0 0 0 s0" && r.ev[1].compare(0, 2, "m2") == 0 && r.ev[2] == "ln 0" && r.ev[3] == "ns0");

    nh::State s; nh::init(&s, 10000); nh::Frame f;
    call(&s, "POST", "/hud/active", "source=lane", 0);
    call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=200", 0);
    nh::resolve(s, &f);
    r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    // Msg1, Msg2 roi NaviSignal roi lanes (lanes ngay sau Msg2)
    CK(r.ev.size() >= 4);
    if (r.ev.size() >= 4) { CK(r.ev[0].compare(0, 2, "m1") == 0 && r.ev[1].compare(0, 2, "m2") == 0 && r.ev[2] == "ns" && r.ev[3] == "ln 1"); }
    // keepalive: frame khong doi -> van gui lai
    r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "m1") == 1 && count(r, "m2") == 1);
    CK(count(r, "ns") == 0);
    // sync_bit chi tang khi maneuver doi
    call(&s, "PUT", "/hud/data", "source=lane&node_dist=150", 0);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 3, false);
    CK(r.ev.size() >= 2 && r.ev[0].find(" s2") != std::string::npos);
    // HUD vang: khong gui
    r.absent = true; r.ev.clear();
    nh_painter_step(&p, f, 3, false);
    CK(r.ev.empty());
    r.absent = false;
    // NNG chay va CarPlay chua arm -> nhuong (khong gui)
    r.nng = true; r.ev.clear();
    nh_painter_step(&p, f, 4, false);
    CK(r.ev.empty());
    r.nng = false;
    // carplay chiem nav: lanes ve 0
    call(&s, "POST", "/hud/active", "source=carplay", 1);
    call(&s, "PUT", "/hud/data", "source=carplay&turn_event=5&turn_side=2&dist=500&unit=1", 1);
    call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=200", 1);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 5, true);
    CK(count(r, "ln 0") >= 1);
    // owner -> none: Msg1 trong
    call(&s, "POST", "/hud/deactive", "source=carplay", 2);
    call(&s, "POST", "/hud/deactive", "source=lane", 2);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 6, true);
    nh_painter_step(&p, f, 6, true);
    CK(count(r, "m1 0 0 0 0") >= 1);
    nh_painter_shutdown(&p);
}

static void test_lane_clear()
{
    Rec r; r.absent = false; r.nng = false; r.now = 100000;
    NhSink sk = { &r, s_m1, s_m2, s_ln, s_ns, s_ab, s_ng, s_now, NULL };
    NhPainter p; nh_painter_init(&p, sk);
    nh_painter_startup_clear(&p, false);
    CK(count(r, "ln 0") == 1);   // startup: explicit 0 lanes (HUD may keep lanes from previous run)
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    call(&s, "POST", "/hud/active", "source=vietmap", 0);
    call(&s, "PUT", "/hud/data", "source=vietmap&turn_event=2&turn_side=1&dist=2000&unit=1", 0);
    call(&s, "POST", "/hud/active", "source=lane", 0);
    call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=200", 0);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "ln 1") >= 1);
    // lanes cleared while vietmap keeps nav: frame unchanged, still must send 0 lanes once
    call(&s, "PUT", "/hud/data", "source=lane&clear=lanes", 1);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "ln 0") == 1);
    r.ev.clear(); nh_painter_step(&p, f, 2, false);
    CK(count(r, "ln") == 0);
    // lane source deactivated (timeout path) while lanes shown
    call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=200", 2);
    nh::resolve(s, &f); nh_painter_step(&p, f, 3, false); nh_painter_step(&p, f, 3, false);
    CK(r.ev.size() > 0);
    call(&s, "POST", "/hud/deactive", "source=lane", 3);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 3, false);
    CK(count(r, "ln 0") == 1);
}

static void test_hud_status()
{
    CK(nh_hud_status_update(NH_HUD_UNKNOWN, 0, 8) == NH_HUD_UNKNOWN);      // reply 0 som: chua chot
    CK(nh_hud_status_update(NH_HUD_UNKNOWN, 0, 59) == NH_HUD_UNKNOWN);
    CK(nh_hud_status_update(NH_HUD_UNKNOWN, 0, 60) == NH_HUD_ABSENT);
    CK(nh_hud_status_update(NH_HUD_UNKNOWN, 1, 8) == NH_HUD_PRESENT);
    CK(nh_hud_status_update(NH_HUD_ABSENT, 1, 90) == NH_HUD_PRESENT);
    CK(nh_hud_status_update(NH_HUD_PRESENT, 0, 200) == NH_HUD_PRESENT);    // da chot co mat
    CK(nh_hud_should_poll(NH_HUD_UNKNOWN, 5000, 0, 5000));
    CK(!nh_hud_should_poll(NH_HUD_UNKNOWN, 4999, 0, 5000));
    CK(nh_hud_should_poll(NH_HUD_ABSENT, 10000, 0, 5000));
    CK(!nh_hud_should_poll(NH_HUD_PRESENT, 99999, 0, 5000));

    // absent -> present: ve lai frame hien tai ngay (du prev da cap nhat luc vang)
    Rec r; r.absent = true; r.nng = false; r.now = 100000;
    NhSink sk = { &r, s_m1, s_m2, s_ln, s_ns, s_ab, s_ng, s_now, NULL };
    NhPainter p; nh_painter_init(&p, sk);
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    call(&s, "POST", "/hud/active", "source=lane", 0);
    call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=200", 0);
    nh::resolve(s, &f);
    nh_painter_step(&p, f, 2, false);
    nh_painter_step(&p, f, 2, false);
    CK(r.ev.empty());
    r.absent = false;
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "m1") >= 1 && count(r, "m2") >= 1);
    CK(count(r, "ns0") == 1 && count(r, "ns") == 2 && count(r, "ln 1") >= 1);
}

// ---- lane decision (moved from drive_assist lane_logic_test) + guidance sources
static hudlogic::NaviSnapshot mk(uint32_t ev, uint32_t side, int32_t angle, int32_t dec, uint8_t unit)
{
    hudlogic::NaviSnapshot n; memset(&n, 0, sizeof n);
    n.turn_event = ev; n.turn_side = side; n.turn_angle = angle; n.distance_dec = dec; n.distance_unit = unit;
    return n;
}
static LaneHint mkhint(int count, int node_m, const uint8_t *dirs)
{
    LaneHint h; memset(&h, 0, sizeof h);
    h.lane_count = count; h.distance_m = node_m;
    for (int i = 0; i < count; i++) h.dirs[i] = dirs[i];
    return h;
}
static bool nzb(const uint8_t *b) { for (int i = 0; i < 8; i++) if (b[i]) return true; return false; }
static int icon_ev(uint32_t icon, uint32_t *side)   // find (turn_event, side) giving a Mazda icon
{
    for (uint32_t e = 1; e < 20; e++) for (uint32_t sd = 1; sd <= 3; sd++) {
        hudlogic::NaviSnapshot n = mk(e, sd, 0, 100, 1);
        if (hudlogic::snap_icon(n) == icon) { *side = sd; return (int)e; }
    }
    return -1;
}

static void test_lane_decide()
{
    using namespace hudlogic;
    struct { uint32_t icon; int man; } t[] = {
        {1, LANE_MAN_STRAIGHT}, {2, LANE_MAN_LEFT}, {11, LANE_MAN_LEFT}, {3, LANE_MAN_RIGHT}, {9, LANE_MAN_RIGHT},
        {4, LANE_MAN_SLIGHT_LEFT}, {15, LANE_MAN_SLIGHT_LEFT}, {16, LANE_MAN_SLIGHT_LEFT}, {30, LANE_MAN_SLIGHT_LEFT},
        {5, LANE_MAN_SLIGHT_RIGHT}, {14, LANE_MAN_SLIGHT_RIGHT}, {17, LANE_MAN_SLIGHT_RIGHT}, {7, LANE_MAN_SLIGHT_RIGHT},
        {10, LANE_MAN_UTURN}, {13, LANE_MAN_UTURN},
        {0, -1}, {8, -1}, {12, -1}, {33, -1}, {35, -1}, {40, -1}, {43, -1}, {255, -1},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) CK(lane_man_from_icon(t[i].icon) == t[i].man);

    const uint8_t d3[3] = {LANE_D_LEFT, LANE_D_STRAIGHT, LANE_D_STRAIGHT | LANE_D_RIGHT};
    const uint8_t dstr[3] = {LANE_D_STRAIGHT, LANE_D_STRAIGHT, LANE_D_STRAIGHT};
    const char *why = "";
    LaneHint h = mkhint(3, 100, d3), hs = mkhint(3, 100, dstr);
    LaneGuide none = lane_guide_from_nav(false, mk(0, 0, 0, 0, 0));
    CK(!none.present);
    CK(lane_decide(h, none, &why) == 6u && !strcmp(why, "ok-idle"));               // idle: straight lanes
    // maneuver (left) at the node -> left lane only
    LaneGuide left = lane_guide_from_nav(true, mk(4, 1, 0, 1000, 1));
    CK(left.present && left.man == LANE_MAN_LEFT && left.mdist == 100);
    CK(lane_decide(h, left, &why) == 1u && !strcmp(why, "ok-maneuver-lanes"));
    // maneuver +-40 m around the node
    LaneGuide l130 = lane_guide_from_nav(true, mk(4, 1, 0, 1300, 1));
    CK(lane_decide(h, l130, &why) == 1u && !strcmp(why, "ok-maneuver-lanes"));
    LaneGuide l141 = lane_guide_from_nav(true, mk(4, 1, 0, 1410, 1));
    CK(lane_decide(h, l141, &why) == 6u && !strcmp(why, "ok-straight-lanes"));      // beyond node+40 -> straight
    // maneuver far beyond the node -> straight lanes
    CK(lane_decide(h, lane_guide_from_nav(true, mk(4, 1, 0, 3000, 1)), &why) == 6u && !strcmp(why, "ok-straight-lanes"));
    // turn happens before the node -> nothing
    CK(lane_decide(h, lane_guide_from_nav(true, mk(4, 1, 0, 200, 1)), &why) == 0u && !strcmp(why, "maneuver-before-node"));
    // unknown distance
    CK(lane_decide(h, lane_guide_from_nav(true, mk(4, 1, 0, 0, 1)), &why) == 1u && !strcmp(why, "ok-maneuver-lanes-nodist"));
    CK(lane_decide(hs, lane_guide_from_nav(true, mk(4, 1, 0, 0, 1)), &why) == 0u && !strcmp(why, "no-matching-lane-nodist"));
    // arrival (unmapped man) -> straight lanes, not hidden
    LaneGuide arr = lane_guide_from_nav(true, mk(19, 2, 0, 1000, 1));
    CK(arr.present && arr.man == -1);
    CK(lane_decide(h, arr, &why) == 6u && !strcmp(why, "ok-straight-unmapped-man"));
    // roundabout: the exit angle picks the lanes (dedicated right lane), icon unchanged
    const uint8_t drb[3] = {LANE_D_LEFT, LANE_D_STRAIGHT, LANE_D_RIGHT};
    LaneHint hrb = mkhint(3, 100, drb);
    const struct { int deg; unsigned marks; } rb[] = {
        {90, 4u}, {45, 4u}, {150, 4u}, {-270, 4u}, {450, 4u}, {270, 1u}, {-90, 1u}, {-45, 1u}, {180, 1u}, {-180, 1u},
        {151, 1u}, {0, 2u}, {44, 2u}, {-44, 2u}, {360, 2u} };
    for (size_t i = 0; i < sizeof rb / sizeof rb[0]; i++) {
        const NaviSnapshot n = mk(13, 2, rb[i].deg, 1000, 1);
        const LaneGuide g = lane_guide_from_nav(true, n);
        CK(g.icon == snap_icon(n) && lane_decide(hrb, g, &why) == rb[i].marks);
    }
    // at the node but no lane serves the turn
    CK(lane_decide(hs, lane_guide_from_nav(true, mk(4, 1, 0, 1000, 1)), &why) == 0u && !strcmp(why, "no-matching-lane"));

    // USER RULE: slight-right at 1 km, lane node at 200 m -> STRAIGHT lanes (Vietmap or CarPlay alike)
    uint32_t sd = 0; int ev = icon_ev(5, &sd);
    CK(ev > 0);
    if (ev > 0) {
        const uint8_t d4[4] = {LANE_D_LEFT, LANE_D_STRAIGHT, LANE_D_STRAIGHT, LANE_D_SLIGHT_RIGHT | LANE_D_RIGHT};
        LaneHint h4 = mkhint(4, 200, d4);
        LaneGuide sr1k = lane_guide_from_nav(true, mk((uint32_t)ev, sd, 0, 10000, 1));
        CK(sr1k.man == LANE_MAN_SLIGHT_RIGHT && sr1k.mdist == 1000);
        CK(lane_decide(h4, sr1k, &why) == 6u && !strcmp(why, "ok-straight-lanes"));
        // same maneuver at the node (+-40) -> the slight-right lane
        LaneGuide sr200 = lane_guide_from_nav(true, mk((uint32_t)ev, sd, 0, 2000, 1));
        CK(lane_decide(h4, sr200, &why) == 8u && !strcmp(why, "ok-maneuver-lanes"));
    }

    // H50: guidance + known distance -> decision; no distance -> idle rule (straight)
    LaneHint hh = mkhint(3, -1, d3);
    CK(lane_decide_h50(hh, left, -1, false, &why) == 1u && !strcmp(why, "ok-maneuver-lanes-h50"));
    hh.distance_m = 100;
    CK(lane_decide_h50(hh, left, -1, false, &why) == 1u);
    // idle: no straight lane but every lane turns right -> right arrow lanes
    const uint8_t dr[2] = {LANE_D_RIGHT, LANE_D_RIGHT};
    LaneHint hr = mkhint(2, -1, dr);
    CK(lane_decide_h50(hr, none, -1, false, &why) == 3u);

    // drive_assist node confirms the turn only with the same directions; it excludes on count alone
    LaneHint hu = mkhint(3, -1, d3);
    LaneGuide l300 = lane_guide_from_nav(true, mk(4, 1, 0, 3000, 1));
    CK(lane_decide_h50(hu, l300, 280, true, &why) == 1u && !strcmp(why, "ok-maneuver-lanes-h50"));
    CK(lane_decide_h50(hu, l300, 280, false, &why) == 6u && !strcmp(why, "ok-idle"));
    CK(lane_decide_h50(hu, l130, 50, false, &why) == 6u && !strcmp(why, "ok-idle"));
    CK(lane_decide_h50(hu, left, -1, false, &why) == 1u && !strcmp(why, "ok-maneuver-lanes-h50"));
    // unknown guidance distance -> neutral, with or without a node; unmapped maneuver keeps the idle rule
    LaneGuide nodist = lane_guide_from_nav(true, mk(4, 1, 0, 0, 1));
    CK(lane_decide_h50(hu, nodist, -1, false, &why) == 0u && !strcmp(why, "no-matching-lane-nodist"));
    CK(lane_decide_h50(hu, nodist, 100, true, &why) == 0u);
    CK(lane_decide_h50(hu, lane_guide_from_nav(true, mk(19, 2, 0, 0, 1)), -1, false, &why) == 6u);
}

static void test_lane_resolve()
{
    const char *H = "lane_count=3&lane_dirs=02010500000000000000000000000000";   // L | S | S+R
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    CK(call(&s, "POST", "/hud/active", "source=lane", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=zz", 0) == 400);
    CK(call(&s, "PUT", "/hud/data", "source=lane&turn_event=2", 0) == 400);          // nav fields no longer accepted
    CK(call(&s, "PUT", "/hud/data", (std::string("source=lane&") + H + "&node_dist=150").c_str(), 0) == 200);
    nh::resolve(s, &f);
    // idle: lane owns nav (idle frame) and straight lanes marked: {22,1,1}
    CK(f.lanes_owner == nh::S_LANE && f.nav_owner == nh::S_LANE && !strcmp(f.lane_reason, "ok-idle"));
    CK(f.lanes[0] == 22 && f.lanes[1] == 1 && f.lanes[2] == 1);
    // Vietmap guidance: left at 150 m (= node) -> only lane 0
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=limit&turn_event=4&turn_side=1&dist=1500&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_VIETMAP && f.lane_guid == 1 && !strcmp(f.lane_reason, "ok-maneuver-lanes"));
    CK(f.lanes[0] == 1 && f.lanes[1] == 22 && f.lanes[2] == 22);
    // Vietmap left at 1 km, node 150 m -> straight lanes
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&turn_event=4&turn_side=1&dist=10000&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(!strcmp(f.lane_reason, "ok-straight-lanes") && f.lanes[0] == 22 && f.lanes[1] == 1 && f.lanes[2] == 1);
    // maneuver before the node -> no lanes (owner none)
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&turn_event=4&turn_side=1&dist=500&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_NONE && !strcmp(f.lane_reason, "maneuver-before-node") && !nzb(f.lanes));
    // CarPlay wins nav -> CarPlay icon drives the decision
    CK(call(&s, "POST", "/hud/active", "source=carplay", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=4&turn_side=1&dist=1500&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_CARPLAY && f.lanes[0] == 1 && f.lanes[1] == 22);
    // hint goes stale -> lanes gone
    CK(nh::expire(&s, 3500));
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_NONE);
}

static void test_lane_h50()
{
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    // slots 6,6,5,10 = S+L, S+L, S, S+R: all lanes go straight; slots 1,5,10 = L, S, S+R
    const char *H50 = "h50_lanes=000001050a00000000";
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    // no Vietmap maneuver (no nav) -> idle rule: straight lanes, never all-22
    CK(call(&s, "PUT", "/hud/data", (std::string("source=vietmap&clear=nav&") + H50).c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_VIETMAP && f.lane_count == 3 && f.lanes[0] == 22 && f.lanes[1] == 1 && f.lanes[2] == 1);
    // with Vietmap left at 100 m, own distance = node -> left lane
    CK(call(&s, "PUT", "/hud/data", (std::string("source=vietmap&turn_event=4&turn_side=1&dist=1000&unit=1&") + H50).c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lanes[0] == 1 && f.lanes[1] == 22 && f.lanes[2] == 22);
    // winning CarPlay nav (right, far from node) overrides Vietmap's maneuver for the decision
    CK(call(&s, "POST", "/hud/active", "source=carplay", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=4&turn_side=2&dist=5000&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_CARPLAY && f.lanes_owner == nh::S_VIETMAP && f.lanes[0] == 22 && f.lanes[1] == 1 && f.lanes[2] == 1);
    // marks == 0 (no lane for the turn) -> neutral 22, not zero/all-marked
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&turn_event=4&turn_side=1&dist=1000&unit=1&h50_lanes=000001010000000000", 0) == 200);   // L, S? slots 1,1 = L, L
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=4&turn_side=2&dist=1000&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_VIETMAP && f.lanes[0] == 22 && f.lanes[1] == 22 && f.lanes[2] == 0);
}

// On-car case: CarPlay Google Maps "turn right" (distance rounded to 100 m) with lanes L|S, S, S|R.
static void put_nav(nh::State *s, const char *src, int side, int m)
{
    char b[128];
    snprintf(b, sizeof b, "source=%s&turn_event=4&turn_side=%d&dist=%d&unit=1", src, side, m * 10);
    CK(call(s, "PUT", "/hud/data", b, 0) == 200);
}
static void put_hint(nh::State *s, int node_m)
{
    char b[128];
    snprintf(b, sizeof b, "source=lane&lane_count=3&lane_dirs=03010500000000000000000000000000&node_dist=%d", node_m);
    CK(call(s, "PUT", "/hud/data", b, 0) == 200);
}
static bool lanes3(const nh::Frame &f, int a, int b, int c) { return f.lanes[0] == a && f.lanes[1] == b && f.lanes[2] == c; }

static void test_lane_rounded()
{
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    CK(call(&s, "POST", "/hud/active", "source=lane", 0) == 200);
    CK(call(&s, "POST", "/hud/active", "source=carplay", 0) == 200);
    const int t[][2] = { {300, 329}, {300, 252}, {200, 241}, {200, 200}, {200, 155}, {200, 145}, {100, 137}, {90, 86}, {10, 10} };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        put_nav(&s, "carplay", 2, t[i][0]); put_hint(&s, t[i][1]);
        nh::resolve(s, &f);
        CK(f.lanes_owner == nh::S_LANE && lanes3(f, 22, 22, 1));
    }
    put_nav(&s, "carplay", 2, 500); put_hint(&s, 200);
    nh::resolve(s, &f);
    CK(lanes3(f, 1, 1, 1));
    // Vietmap distances are exact: tolerance stays 40 m
    CK(call(&s, "POST", "/hud/deactive", "source=carplay", 0) == 200);
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    put_nav(&s, "vietmap", 2, 200); put_hint(&s, 155);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_VIETMAP && lanes3(f, 1, 1, 1));
}

// Vietmap H50 lanes S|L, S, S|R without a Vietmap maneuver, CarPlay guiding right.
static void test_lane_h50_carplay()
{
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=nav&h50_lanes=000006050a00000000", 0) == 200);
    nh::resolve(s, &f);                       // no CarPlay nav -> straight
    CK(f.lanes_owner == nh::S_VIETMAP && lanes3(f, 1, 1, 1));
    CK(call(&s, "POST", "/hud/active", "source=carplay", 0) == 200);
    put_nav(&s, "carplay", 2, 10);            // no hint
    nh::resolve(s, &f);
    CK(lanes3(f, 22, 22, 1) && !strcmp(f.lane_reason, "ok-maneuver-lanes-h50"));
    put_nav(&s, "carplay", 2, 0);             // distance unknown -> neutral
    nh::resolve(s, &f);
    CK(lanes3(f, 22, 22, 22) && !strcmp(f.lane_reason, "h50-neutral"));
    CK(call(&s, "POST", "/hud/active", "source=lane", 0) == 200);
    const int t[][2] = { {100, 127}, {100, 137}, {200, 155} };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        put_nav(&s, "carplay", 2, t[i][0]); put_hint(&s, t[i][1]);
        nh::resolve(s, &f);
        CK(f.lanes_owner == nh::S_VIETMAP && lanes3(f, 22, 22, 1));
    }
    put_nav(&s, "carplay", 2, 500);
    nh::resolve(s, &f);
    CK(lanes3(f, 1, 1, 1));
    put_nav(&s, "carplay", 2, 100); put_hint(&s, 20);   // intermediate junction before the turn
    nh::resolve(s, &f);
    CK(lanes3(f, 1, 1, 1));
}

// On-car 2026-12-23 19:24: CarPlay right at 80 m while Vietmap still sends S|L, S, S; S, S, R follows 8 s later.
static void test_lane_h50_no_match()
{
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=nav&h50_lanes=000000060505000000", 0) == 200);
    CK(call(&s, "POST", "/hud/active", "source=carplay", 0) == 200);
    put_nav(&s, "carplay", 2, 500);           // turn still far -> straight
    nh::resolve(s, &f);
    CK(lanes3(f, 1, 1, 1) && !strcmp(f.lane_reason, "ok-idle"));
    put_nav(&s, "carplay", 2, 80);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_VIETMAP && lanes3(f, 22, 22, 22) && !strcmp(f.lane_reason, "h50-neutral"));
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=nav&h50_lanes=000000050504000000", 0) == 200);
    put_nav(&s, "carplay", 2, 30);
    nh::resolve(s, &f);
    CK(lanes3(f, 22, 22, 1) && !strcmp(f.lane_reason, "ok-maneuver-lanes-h50"));
    // roundabout angle through the API, negative value included
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=13&turn_side=2&turn_angle=90&dist=300&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(lanes3(f, 22, 22, 1));
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=13&turn_side=2&turn_angle=-90&dist=300&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.lane_man == LANE_MAN_LEFT && lanes3(f, 22, 22, 22));
}

// On-car 2026-12-23 21:18: node A (01 01 01 05) then roundabout node B (02 05 05 05), CarPlay roundabout to the right.
static void test_lane_h50_two_nodes()
{
    const char *RB = "source=carplay&turn_event=13&turn_side=2&turn_angle=90&unit=1&dist=";
    const char *NODE_B = "source=lane&lane_count=4&lane_dirs=02050505000000000000000000000000&node_dist=";
    const char *NODE_A = "source=lane&lane_count=4&lane_dirs=01010105000000000000000000000000&node_dist=";
    nh::State s; nh::init(&s, 10000); nh::Frame f;
    CK(call(&s, "POST", "/hud/active", "source=vietmap", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=nav&h50_lanes=00000505050a000000", 0) == 200);
    CK(call(&s, "POST", "/hud/active", "source=carplay", 0) == 200);
    // case 1: distance unknown -> neutral, not node A's right lane
    CK(call(&s, "PUT", "/hud/data", (std::string(RB) + "0").c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lane_man == LANE_MAN_RIGHT && f.lane_mdist == -1 && f.lane_marks == 0);
    CK(f.lanes_owner == nh::S_VIETMAP && f.lane_count == 4 && lanes3(f, 22, 22, 22) && f.lanes[3] == 22);
    CK(!strcmp(f.lane_reason, "h50-neutral"));
    // case 2: hint already at node B (280 m), Vietmap still sends node A -> straight, not the right lane
    CK(call(&s, "POST", "/hud/active", "source=lane", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", (std::string(NODE_B) + "280").c_str(), 0) == 200);
    CK(call(&s, "PUT", "/hud/data", (std::string(RB) + "3000").c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_VIETMAP && f.lane_marks == 0xfu && !strcmp(f.lane_reason, "ok-idle"));
    CK(lanes3(f, 1, 1, 1) && f.lanes[3] == 1);
    // same count and directions within tolerance -> turn lanes
    CK(call(&s, "PUT", "/hud/data", (std::string(NODE_A) + "280").c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lane_marks == 0x8u && !strcmp(f.lane_reason, "ok-maneuver-lanes-h50"));
    CK(lanes3(f, 22, 22, 22) && f.lanes[3] == 1);
    // different directions, 130 m with node at 50 m -> intermediate junction
    CK(call(&s, "PUT", "/hud/data", (std::string(NODE_B) + "50").c_str(), 0) == 200);
    CK(call(&s, "PUT", "/hud/data", (std::string(RB) + "1300").c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lane_marks == 0xfu && !strcmp(f.lane_reason, "ok-idle"));
    // 100 m, no node with the same lane count -> turn lanes
    CK(call(&s, "PUT", "/hud/data", "source=lane&lane_count=3&lane_dirs=01010500000000000000000000000000&node_dist=20", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", (std::string(RB) + "1000").c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lane_marks == 0x8u && !strcmp(f.lane_reason, "ok-maneuver-lanes-h50"));
    // case 3: drive_assist lanes at node B, right set equals straight set -> labelled as the maneuver
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&h50_lanes=000000000000000000", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", (std::string(NODE_B) + "270").c_str(), 0) == 200);
    CK(call(&s, "PUT", "/hud/data", (std::string(RB) + "3000").c_str(), 0) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_LANE && f.lane_man == LANE_MAN_RIGHT && f.lane_mdist == 300 && f.lane_node == 270);
    CK(f.lane_marks == 0xeu && !strcmp(f.lane_reason, "ok-maneuver-lanes"));
}

int main()
{
    test_http(); test_merge(); test_vietmap_nav_only(); test_limit_priority(); test_painter(); test_full_clear_logic(); test_full_clear_events(); test_lane_clear(); test_hud_status(); test_lane_decide(); test_lane_resolve(); test_lane_h50(); test_lane_rounded(); test_lane_h50_carplay(); test_lane_h50_no_match(); test_lane_h50_two_nodes();
    printf("navhud_logic_test: %d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
