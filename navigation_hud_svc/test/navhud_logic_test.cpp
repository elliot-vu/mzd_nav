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
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&clear=limit&turn_event=3&dist=100&unit=1", 0) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_VIETMAP && f.limit_owner == nh::S_SPLIM && f.limit == 50);
    CK(call(&s, "POST", "/hud/active", "source=lane", 0) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=lane&turn_event=9&dist=300&unit=1&lanes=0102030405060708", 0) == 200);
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
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&limit=40&turn_event=3&dist=100&unit=1", 1) == 200);
    nh::resolve(s, &f);
    CK(f.limit == 40 && f.limit_owner == nh::S_VIETMAP && f.nav_owner == nh::S_VIETMAP);
    CK(call(&s, "POST", "/hud/active", "source=carplay", 2) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=carplay&turn_event=5&dist=900&unit=1&street=Hi", 2) == 200);
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_CARPLAY && f.nav.turn_event == 5 && f.limit_owner == nh::S_VIETMAP);
    CK(s.carplay_armed);
    // H50 lane slots and SPLIM HUD bytes are published independently.
    CK(call(&s, "PUT", "/hud/data", "source=carplay&lanes=0100000000000000", 2) == 400);
    CK(call(&s, "POST", "/hud/active", "source=lane", 2) == 200);
    CK(call(&s, "PUT", "/hud/data", "source=lane&lanes=01", 2) == 400);
    CK(call(&s, "PUT", "/hud/data", "source=lane&lanes=0102030405060708", 2) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_LANE && f.lanes[0] == 1 && f.lanes[7] == 8 && f.nav_owner == nh::S_CARPLAY);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&turn_side=2&h50_lanes=00000606050a000000", 2) == 200);
    nh::resolve(s, &f);
    const uint8_t h50_right[] = {22, 22, 22, 1, 0, 0, 0, 0};
    CK(f.lanes_owner == nh::S_VIETMAP && f.nav_owner == nh::S_CARPLAY &&
       memcmp(f.lanes, h50_right, sizeof h50_right) == 0);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&h50_lanes=000000000000000000", 2) == 200);
    nh::resolve(s, &f);
    CK(f.lanes_owner == nh::S_LANE && f.lanes[7] == 8);
    CK(call(&s, "PUT", "/hud/data", "source=vietmap&h50_lanes=00000606050a000000", 2) == 200);
    // deactive vietmap -> limit ve splim
    CK(call(&s, "POST", "/hud/deactive", "source=vietmap", 3) == 200);
    nh::resolve(s, &f);
    CK(f.limit == 50 && f.limit_owner == nh::S_SPLIM && f.lanes_owner == nh::S_LANE);
    // lease: carplay khong het han, nguon khac het han
    CK(!nh::expire(&s, 5000));
    CK(nh::expire(&s, 20000));
    nh::resolve(s, &f);
    CK(f.nav_owner == nh::S_CARPLAY && f.limit_owner == nh::S_NONE && f.lanes_owner == nh::S_NONE);
    // input hop le toan phan: loi 1 truong -> khong ap dung truong nao
    CK(call(&s, "PUT", "/hud/data", "source=carplay&dist=1&unit=9", 20000) == 400);
    nh::resolve(s, &f);
    CK(f.nav.distance_dec == 900);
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
    call(&s, "PUT", "/hud/data", "source=lane&turn_event=2&turn_side=1&dist=2000&unit=1&lanes=0400000000000000", 0);
    nh::resolve(s, &f);
    r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    // Msg1, Msg2 roi NaviSignal roi lanes (lanes ngay sau Msg2)
    CK(r.ev.size() >= 4);
    if (r.ev.size() >= 4) { CK(r.ev[0].compare(0, 2, "m1") == 0 && r.ev[1].compare(0, 2, "m2") == 0 && r.ev[2] == "ns" && r.ev[3] == "ln 4"); }
    // keepalive: frame khong doi -> van gui lai
    r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "m1") == 1 && count(r, "m2") == 1);
    CK(count(r, "ns") == 0);
    // sync_bit chi tang khi maneuver doi
    call(&s, "PUT", "/hud/data", "source=lane&dist=1900", 0);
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
    call(&s, "PUT", "/hud/data", "source=lane&lanes=0000000000000000", 1);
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
    call(&s, "PUT", "/hud/data", "source=lane&lanes=0400000000000000", 0);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "ln 4") >= 1);
    // lanes cleared while vietmap keeps nav: frame unchanged, still must send 0 lanes once
    call(&s, "PUT", "/hud/data", "source=lane&clear=lanes", 1);
    nh::resolve(s, &f); r.ev.clear();
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "ln 0") == 1);
    r.ev.clear(); nh_painter_step(&p, f, 2, false);
    CK(count(r, "ln") == 0);
    // lane source deactivated (timeout path) while lanes shown
    call(&s, "PUT", "/hud/data", "source=lane&lanes=0400000000000000", 2);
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
    call(&s, "PUT", "/hud/data", "source=lane&turn_event=2&turn_side=1&dist=2000&unit=1&lanes=0400000000000000", 0);
    nh::resolve(s, &f);
    nh_painter_step(&p, f, 2, false);
    nh_painter_step(&p, f, 2, false);
    CK(r.ev.empty());
    r.absent = false;
    nh_painter_step(&p, f, 2, false);
    CK(count(r, "m1") >= 1 && count(r, "m2") >= 1);
    CK(count(r, "ns0") == 1 && count(r, "ns") == 2 && count(r, "ln 4") >= 1);
}

int main()
{
    test_http(); test_merge(); test_vietmap_nav_only(); test_painter(); test_full_clear_logic(); test_full_clear_events(); test_lane_clear(); test_hud_status();
    printf("navhud_logic_test: %d checks, %d failed\n", g_n, g_fail);
    return g_fail ? 1 : 0;
}
