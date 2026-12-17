// Host unit test for navigation_hud_svc/hud_logic.{h,cpp} (HUD wire logic: icons, distance, settle, Msg1). Run: make hud_logic_test
#include "hud_logic.h"

#include <stdio.h>
#include <string.h>

using namespace hudlogic;

static int g_checks = 0, g_fail = 0;
#define CHECK(cond, ...) do { g_checks++; if (cond) { printf("ok   %s\n", #cond); } else { g_fail++; \
    printf("FAIL %s:%d  %s  ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); g_checks++; \
    if (_a == _b) printf("ok   %s == %lld\n", #a, _b); else { g_fail++; \
    printf("FAIL %s:%d  %s = %lld, want %lld\n", __FILE__, __LINE__, #a, _a, _b); } } while (0)
#define CHECK_STR(a, b) do { const char *_a = (a), *_b = (b); g_checks++; \
    if (strcmp(_a, _b) == 0) printf("ok   %s == \"%s\"\n", #a, _b); else { g_fail++; \
    printf("FAIL %s:%d  %s = \"%s\", want \"%s\"\n", __FILE__, __LINE__, #a, _a, _b); } } while (0)

static NaviSnapshot mk(uint32_t ev, uint32_t side, int32_t angle, int32_t dec, uint8_t unit, const char *road = "")
{
    NaviSnapshot s; memset(&s, 0, sizeof s);
    s.turn_event = ev; s.turn_side = side; s.turn_angle = angle;
    s.distance_dec = dec; s.distance_unit = unit;
    snprintf(s.road_name, sizeof s.road_name, "%s", road);
    return s;
}

static void t_roundabout()
{
    // RHT bank 37..48 (side_lr=1), LHT bank 49..60 (side_lr=0). angle -> icon.
    struct { int deg, rht, lht; } t[] = {
        {0, 43, 55}, {90, 40, 52}, {270, 46, 58}, {180, 37, 49},
        {45, 42, 54}, {135, 39, 51}, {225, 48, 60}, {315, 45, 57},
        {360, 43, 55}, {-90, 46, 58}, {345, 44, 56}, {7, 43, 55}, {8, 43, 55},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        CHECK_EQ(roundabout_icon(t[i].deg, 1), t[i].rht);
        CHECK_EQ(roundabout_icon(t[i].deg, 0), t[i].lht);
    }
    // every result stays inside its 12-glyph bank
    for (int d = -720; d <= 720; d += 7) {
        int r = roundabout_icon(d, 1), l = roundabout_icon(d, 0);
        CHECK(r >= 37 && r <= 48 && l >= 49 && l <= 60, "deg=%d r=%d l=%d", d, r, l);
    }
}

static void t_icons()
{
    // Independent copy of the expected table: [event][L,R,other]
    static const uint8_t want[20][3] = {
        {0,0,0}, {35,36,12}, {1,1,1}, {4,5,1}, {2,3,1}, {11,9,1}, {13,10,1}, {2,3,1}, {30,7,1},
        {15,14,1}, {16,17,1}, {0,0,0}, {0,0,0}, {0,0,0}, {1,1,1}, {0,0,0}, {0,0,0}, {0,0,0}, {0,0,0},
        {33,34,8},
    };
    for (uint32_t ev = 0; ev < 20; ev++) {
        if (ev == 13) continue;   // roundabout handled below
        CHECK_EQ(snap_icon(mk(ev, 1, 0, 0, 0)), want[ev][0]);
        CHECK_EQ(snap_icon(mk(ev, 2, 0, 0, 0)), want[ev][1]);
        CHECK_EQ(snap_icon(mk(ev, 3, 0, 0, 0)), want[ev][2]);
        CHECK_EQ(kTurnIcons[ev][0], want[ev][0]);
        CHECK_EQ(kTurnIcons[ev][1], want[ev][1]);
        CHECK_EQ(kTurnIcons[ev][2], want[ev][2]);
    }
    // out-of-range side clamps to the 'unspecified' column
    CHECK_EQ(snap_icon(mk(4, 0, 0, 0, 0)), 1);
    CHECK_EQ(snap_icon(mk(4, 4, 0, 0, 0)), 1);
    CHECK_EQ(snap_icon(mk(4, 99, 0, 0, 0)), 1);
    // event >= 20 -> no glyph
    CHECK_EQ(snap_icon(mk(20, 1, 0, 0, 0)), 0);
    CHECK_EQ(snap_icon(mk(0xFFFFFFFFu, 1, 0, 0, 0)), 0);
    // roundabout: side 1 -> LHT bank, otherwise RHT
    CHECK_EQ(snap_icon(mk(13, 2, 0, 0, 0)), 43);
    CHECK_EQ(snap_icon(mk(13, 2, 90, 0, 0)), 40);
    CHECK_EQ(snap_icon(mk(13, 2, 270, 0, 0)), 46);
    CHECK_EQ(snap_icon(mk(13, 2, 180, 0, 0)), 37);
    CHECK_EQ(snap_icon(mk(13, 1, 0, 0, 0)), 55);
    CHECK_EQ(snap_icon(mk(13, 1, 180, 0, 0)), 49);
    CHECK_EQ(snap_icon(mk(13, 3, 180, 0, 0)), 37);
}

static void t_dist()
{
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 1500, 1)), 150);       // 150.0 m
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 25, 3)), 2500);        // 2.5 km
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 10, 2)), 1610);        // 1.0 mi
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 1000, 4)), 90);        // 100 yd ~ 90 m
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 1000, 5)), 30);        // 100 ft ~ 30 m
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 100, 0)), -1);
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 100, 6)), -1);
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, -50, 1)), 0);          // negative clamps to 0
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, -50, 3)), 0);
    CHECK_EQ(snap_dist_m(mk(4, 1, 0, 0, 1)), 0);
    // lane_dist_m: 0/negative value or unknown unit -> -1
    CHECK_EQ(lane_dist_m(mk(4, 1, 0, 0, 1)), -1);
    CHECK_EQ(lane_dist_m(mk(4, 1, 0, -5, 1)), -1);
    CHECK_EQ(lane_dist_m(mk(4, 1, 0, 100, 0)), -1);
    CHECK_EQ(lane_dist_m(mk(4, 1, 0, 1500, 1)), 150);
    CHECK_EQ(lane_dist_m(mk(4, 1, 0, 25, 3)), 2500);
}

static void t_same()
{
    NaviSnapshot a = mk(4, 1, 0, 100, 1, "Le Loi");
    NaviSnapshot b = a;
    CHECK(same_maneuver(a, b), "identical");
    b.distance_dec = 5; b.distance_unit = 3; b.turn_angle = 77; b.time_until = 9;
    CHECK(same_maneuver(a, b), "distance/angle/time are ignored");
    b = a; b.turn_event = 3;  CHECK(!same_maneuver(a, b), "event");
    b = a; b.turn_side = 2;   CHECK(!same_maneuver(a, b), "side");
    b = a; b.turn_number = 2; CHECK(!same_maneuver(a, b), "number");
    b = a; snprintf(b.road_name, sizeof b.road_name, "Le Lai"); CHECK(!same_maneuver(a, b), "road");
}

static void t_vn()
{
    char o[300];
    struct { const char *in; const char *out; } t[] = {
        {"", ""},
        {"Hanoi", "Hanoi"},
        {"v\xE1\xBB\x81 h\xC6\xB0\xE1\xBB\x9Bng Gia M\xC3\xB4", "v\xC3\xAA h\xC6\xB0\xC6\xA1ng Gia M\xC3\xB4"},   // về hướng Gia Mô
        {"Nguy\xE1\xBB\x85n Tr\xC3\xA3i", "Nguy\xC3\xAAn Tr\xC3\xA3i"},                                              // ễ -> ê, ã (2-byte) kept
        {"\xE1\xBA\xA4\xE1\xBA\xA5", "\xC3\x82\xC3\xA2"},                                      // Ấ ấ
        {"\xE1\xBA\xAE\xE1\xBA\xAF", "\xC4\x82\xC4\x83"},                                      // Ắ ắ
        {"\xE1\xBB\x90\xE1\xBB\x91", "\xC3\x94\xC3\xB4"},                                      // Ố ố
        {"\xE1\xBB\x9A\xE1\xBB\x9B", "\xC6\xA0\xC6\xA1"},                                      // Ớ ớ
        {"\xE1\xBB\xA8\xE1\xBB\xA9", "\xC6\xAF\xC6\xB0"},                                      // Ứ ứ
        {"\xE1\xBA\xBE\xE1\xBA\xBF", "\xC3\x8A\xC3\xAA"},                                      // Ế ế
        {"\xE1\xBA\xA0\xE1\xBA\xA1\xE1\xBA\xA2\xE1\xBA\xA3", "AaAa"},                          // Ạ ạ Ả ả
        {"\xE1\xBA\xBB\xE1\xBA\xB9", "ee"},                                                    // ẻ ẹ
        {"\xE1\xBB\x89\xE1\xBB\x8B\xE1\xBB\x88", "iiI"},                                       // ỉ ị Ỉ
        {"\xE1\xBB\x8F\xE1\xBB\x8D", "oo"},                                                    // ỏ ọ
        {"\xE1\xBB\xA7\xE1\xBB\xA5\xE1\xBB\xA6", "uuU"},                                       // ủ ụ Ủ
        {"\xE1\xBB\xB3\xE1\xBB\xB7\xE1\xBB\xB9\xE1\xBB\xB5\xE1\xBB\xB2", "yyyyY"},             // ỳ ỷ ỹ ỵ Ỳ
        {"\xC4\x91\xC6\xB0", "\xC4\x91\xC6\xB0"},                                              // đư 2-byte pass through
        {"\xCC\x81", "\xCC\x81"},                                                              // combining mark is 2-byte: untouched
        {"\xE2\x82\xAC", "?"},                                                                 // € 3-byte non-VN -> ?
        {"\xE1\xBB\xBA", "?"},                                                                 // U+1EFA unmapped VN-block -> ?
        {"a\xF0\x9F\x98\x80z", "a?z"},                                                         // 4-byte -> ?
        {"a\xFF" "b", "ab"},                                                                   // invalid start byte skipped
        {"a\x80" "b", "ab"},                                                                   // stray continuation skipped
        {"a\xC3", "a"},                                                                        // truncated 2-byte
        {"a\xE1\xBB", "a"},                                                                    // truncated 3-byte
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        size_t n = normalize_vn(t[i].in, o, sizeof o);
        CHECK_STR(o, t[i].out);
        CHECK_EQ(n, strlen(t[i].out));
    }
    // buffer limits
    char s[8]; memset(s, 'X', sizeof s);
    CHECK_EQ(normalize_vn("abcdefghij", s, 4), 3); CHECK_STR(s, "abc");
    memset(s, 'X', sizeof s);
    CHECK_EQ(normalize_vn("ab\xC3\xA1", s, 3), 2); CHECK_STR(s, "ab");          // 2-byte does not fit
    memset(s, 'X', sizeof s);
    CHECK_EQ(normalize_vn("ab\xC3\xA1", s, 4), 2);                              // max=3, di=2 -> 2+2>3 -> break
    memset(s, 'X', sizeof s);
    CHECK_EQ(normalize_vn("a\xC3\xA1", s, 4), 3); CHECK_STR(s, "a\xC3\xA1");     // fits exactly
    memset(s, 'X', sizeof s);
    CHECK_EQ(normalize_vn("x", s, 1), 0); CHECK_EQ(s[0], 0);
    CHECK_EQ(normalize_vn("x", s, 0), 0);
    CHECK_EQ(normalize_vn("x", nullptr, 5), 0);
    memset(s, 'X', sizeof s);
    CHECK_EQ(normalize_vn(nullptr, s, 5), 0); CHECK_EQ(s[0], 0);
}

static void t_settle()
{
    SettleState ss; memset(&ss, 0, sizeof ss);
    const NaviSnapshot prev = mk(4, 1, 0, 100, 1, "A");
    NaviSnapshot cur = mk(4, 2, 0, 100, 1, "A");     // new maneuver (side flipped), distance known
    CHECK(settle_decide(ss, cur, prev, 1000), "t0 hold");
    CHECK(ss.pend && ss.ms == 1000, "pend recorded");
    CHECK(settle_decide(ss, cur, prev, 1349), "349ms hold");
    CHECK(!settle_decide(ss, cur, prev, 1350), "350ms released");
    CHECK(ss.pend, "pend stays until painted");
    // same maneuver (only distance differs) -> clear pend, never hold
    NaviSnapshot same = prev; same.distance_dec = 50;
    CHECK(!settle_decide(ss, same, prev, 1400), "same maneuver");
    CHECK(!ss.pend, "pend cleared");
    // arrives with distance 0: hold until 2500 ms
    cur.distance_dec = 0;
    memset(&ss, 0, sizeof ss);
    CHECK(settle_decide(ss, cur, prev, 5000), "dist0 t0");
    CHECK(settle_decide(ss, cur, prev, 5400), "dist0 400ms still held (350 passed)");
    CHECK(settle_decide(ss, cur, prev, 7499), "dist0 2499 held");
    CHECK(!settle_decide(ss, cur, prev, 7500), "dist0 2500 released");
    // distance appears -> released after 350 ms only
    cur.distance_dec = 80;
    CHECK(!settle_decide(ss, cur, prev, 5400), "distance arrived (same key, age 400)");
    // key change restarts the timer
    memset(&ss, 0, sizeof ss);
    NaviSnapshot c1 = mk(4, 2, 0, 100, 1, "A"), c2 = mk(4, 1, 0, 100, 1, "B");
    CHECK(settle_decide(ss, c1, prev, 100), "c1");
    CHECK(settle_decide(ss, c2, prev, 400), "c2 differs from key -> restart");
    CHECK_EQ(ss.ms, 400);
    CHECK(settle_decide(ss, c2, prev, 749), "c2 349ms");
    CHECK(!settle_decide(ss, c2, prev, 750), "c2 350ms");
    // clock going backwards restarts
    memset(&ss, 0, sizeof ss);
    CHECK(settle_decide(ss, c1, prev, 9000), "t=9000");
    CHECK(settle_decide(ss, c1, prev, 100), "clock went back -> restart");
    CHECK_EQ(ss.ms, 100);
    // blank prev or blank cur never holds
    memset(&ss, 0, sizeof ss);
    NaviSnapshot blank = mk(0, 0, 0, 0, 0);
    CHECK(!settle_decide(ss, c1, blank, 1), "prev blank");
    CHECK(!settle_decide(ss, blank, prev, 1), "cur blank");
    CHECK(!ss.pend, "no pend");
}

static void t_diff()
{
    NaviSnapshot a = mk(4, 1, 0, 100, 1, "R"), b = a;
    CHECK(!lane_diff_pred(true, true, a, b), "identical");
    CHECK(!lane_diff_pred(false, false, a, mk(3, 2, 5, 9, 3, "Z")), "neither mode -> false");
    b = a; b.turn_event = 3;     CHECK(lane_diff_pred(true, false, a, b), "ev");
    b = a; b.distance_dec = 5;   CHECK(lane_diff_pred(false, true, a, b), "dist");
    b = a; b.turn_side = 2;      CHECK(lane_diff_pred(true, true, a, b), "side");
    b = a; b.distance_unit = 3;  CHECK(lane_diff_pred(true, false, a, b), "unit");
    b = a; b.turn_angle = 9;     CHECK(!lane_diff_pred(true, true, a, b), "angle ignored by lane_diff");
    b = a; b.road_name[0] = 'X'; CHECK(!lane_diff_pred(true, true, a, b), "road ignored by lane_diff");
    b = a;
    CHECK(!vm_diff_pred(true, true, a, b), "vm identical");
    b = a; b.turn_event = 3;     CHECK(vm_diff_pred(true, false, a, b), "vm ev");
    b = a; b.turn_side = 2;      CHECK(vm_diff_pred(false, true, a, b), "vm side");
    b = a; b.turn_angle = 9;     CHECK(vm_diff_pred(true, false, a, b), "vm angle");
    b = a; b.distance_dec = 5;   CHECK(vm_diff_pred(true, false, a, b), "vm dist");
    b = a; b.distance_unit = 3;  CHECK(vm_diff_pred(true, false, a, b), "vm unit");
    b = a; b.road_name[0] = 'X'; CHECK(vm_diff_pred(true, false, a, b), "vm road");
    b = a; b.turn_number = 7;    CHECK(!vm_diff_pred(true, true, a, b), "vm number ignored");
    b = a; b.turn_event = 3;     CHECK(!vm_diff_pred(false, false, a, b), "vm neither mode");
}

static void t_msg1()
{
    Msg1Fields f;
    f = build_msg1(mk(0, 0, 0, 0, 0), 0);
    CHECK_EQ(f.icon, 0); CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 0);
    CHECK_EQ(f.displaySpeedLimit, 0); CHECK_EQ(f.displaySpeedUnit, 0);
    // blank frame hides the arrow even with a stale distance/unit
    f = build_msg1(mk(0, 0, 0, 1500, 3), 0);
    CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 0);
    // live maneuver, unknown unit -> unit 1, value kept
    f = build_msg1(mk(4, 2, 0, 0, 0), 0);
    CHECK_EQ(f.icon, 3); CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 1);
    f = build_msg1(mk(4, 1, 0, 1500, 0), 0);
    CHECK_EQ(f.icon, 2); CHECK_EQ(f.distanceValue, 1500); CHECK_EQ(f.distanceUnit, 1);
    f = build_msg1(mk(14, 3, 0, 25, 3), 0);
    CHECK_EQ(f.icon, 1); CHECK_EQ(f.distanceValue, 25); CHECK_EQ(f.distanceUnit, 3);
    f = build_msg1(mk(19, 1, 0, 7, 5), 0);
    CHECK_EQ(f.icon, 33); CHECK_EQ(f.distanceUnit, 5);
    // clamp
    f = build_msg1(mk(4, 1, 0, 70000, 1), 0);
    CHECK_EQ(f.distanceValue, 0xFFFF);
    f = build_msg1(mk(4, 1, 0, 0xFFFF, 1), 0);
    CHECK_EQ(f.distanceValue, 0xFFFF);
    f = build_msg1(mk(4, 1, 0, 0x10000, 1), 0);
    CHECK_EQ(f.distanceValue, 0xFFFF);
    f = build_msg1(mk(4, 1, 0, -300, 1), 0);
    CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 1);
    // event with no glyph but live (>= 20): still unit 1, icon 0
    f = build_msg1(mk(25, 1, 0, 10, 0), 0);
    CHECK_EQ(f.icon, 0); CHECK_EQ(f.distanceUnit, 1); CHECK_EQ(f.distanceValue, 10);
    // roundabout icon
    f = build_msg1(mk(13, 2, 90, 100, 1), 0);
    CHECK_EQ(f.icon, 40);
    // speed limit
    f = build_msg1(mk(0, 0, 0, 0, 0), 50);
    CHECK_EQ(f.displaySpeedLimit, 50); CHECK_EQ(f.displaySpeedUnit, 1);
    f = build_msg1(mk(4, 1, 0, 100, 1), 120);
    CHECK_EQ(f.displaySpeedLimit, 120); CHECK_EQ(f.icon, 2);
}

int main()
{
    t_roundabout(); t_icons(); t_dist(); t_same(); t_vn(); t_settle(); t_diff(); t_msg1();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
