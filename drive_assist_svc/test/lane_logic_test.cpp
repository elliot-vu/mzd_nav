// Host unit test for drive_assist_svc/lane_logic.{h,cpp} (lane-vs-arrow decision). Run: make lane_logic_test
#include "lane_logic.h"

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

static void t_lane_man()
{
    struct { uint32_t icon; int man; } t[] = {
        {1, LANE_MAN_STRAIGHT}, {2, LANE_MAN_LEFT}, {11, LANE_MAN_LEFT}, {3, LANE_MAN_RIGHT}, {9, LANE_MAN_RIGHT},
        {4, LANE_MAN_SLIGHT_LEFT}, {15, LANE_MAN_SLIGHT_LEFT}, {16, LANE_MAN_SLIGHT_LEFT}, {30, LANE_MAN_SLIGHT_LEFT},
        {5, LANE_MAN_SLIGHT_RIGHT}, {14, LANE_MAN_SLIGHT_RIGHT}, {17, LANE_MAN_SLIGHT_RIGHT}, {7, LANE_MAN_SLIGHT_RIGHT},
        {10, LANE_MAN_UTURN}, {13, LANE_MAN_UTURN},
        {0, -1}, {8, -1}, {12, -1}, {33, -1}, {35, -1}, {40, -1}, {43, -1}, {255, -1},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) CHECK_EQ(lane_man_from_icon(t[i].icon), t[i].man);
}

static LaneHint mkhint(int count, int node_m, const uint8_t *dirs)
{
    LaneHint h; memset(&h, 0, sizeof h);
    h.lane_count = count; h.distance_m = node_m;
    for (int i = 0; i < count; i++) h.dirs[i] = dirs[i];
    return h;
}

static void t_lane_desired()
{
    const uint8_t d3[3] = {LANE_D_LEFT, LANE_D_STRAIGHT, LANE_D_STRAIGHT | LANE_D_RIGHT};
    const uint8_t dstr[3] = {LANE_D_STRAIGHT, LANE_D_STRAIGHT, LANE_D_STRAIGHT};
    uint8_t out[8]; const char *why; char info[256];
    LaneHint h = mkhint(3, 100, d3);
    NaviSnapshot none = mk(0, 0, 0, 0, 0);
    auto nz = [&](const uint8_t *b) { for (int i = 0; i < 8; i++) if (b[i]) return true; return false; };

    lane_desired_calc(false, none, h, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-idle"); CHECK(nz(out), "idle lanes painted");
    CHECK(strstr(info, "guid=0") != nullptr, "info=%s", info);

    lane_desired_calc(true, none, h, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-straight-noman"); CHECK(nz(out), "straight lanes");

    // maneuver at the node (md=100 == node) -> lane for the turn
    NaviSnapshot left = mk(4, 1, 0, 1000, 1);
    lane_desired_calc(true, left, h, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-maneuver-lanes");
    CHECK(strstr(info, "guid=1 icon=2 man=1 mdist=100 node=100 lanes=3") != nullptr, "info=%s", info);
    CHECK_EQ(out[0], 1);   // leftmost lane marked (non-marked lanes = 22)
    CHECK(out[1] != 1, "second lane not marked");

    // maneuver far beyond the node -> keep straight lanes
    lane_desired_calc(true, mk(4, 1, 0, 3000, 1), h, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-straight-lanes"); CHECK(nz(out), "lanes");

    // turn happens before the node -> nothing
    lane_desired_calc(true, mk(4, 1, 0, 200, 1), h, out, &why, info, sizeof info);
    CHECK_STR(why, "maneuver-before-node"); CHECK(!nz(out), "all zero");

    // distance unknown (0 value) with a lane for the turn -> shown, reason nodist
    lane_desired_calc(true, mk(4, 1, 0, 0, 1), h, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-maneuver-lanes-nodist"); CHECK(nz(out), "lanes");

    // distance unknown but no lane serves the turn -> no lanes
    LaneHint hs = mkhint(3, 100, dstr);
    lane_desired_calc(true, mk(4, 1, 0, 0, 1), hs, out, &why, info, sizeof info);
    CHECK_STR(why, "no-matching-lane-nodist"); CHECK(!nz(out), "all zero");

    // unmappable maneuver (roundabout icon) -> straight lanes, not hidden
    lane_desired_calc(true, mk(13, 2, 90, 1000, 1), h, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-straight-unmapped-man"); CHECK(nz(out), "lanes");
    CHECK(strstr(info, "icon=40 man=-1") != nullptr, "info=%s", info);

    // at the node but no lane serves the turn
    lane_desired_calc(true, mk(4, 1, 0, 1000, 1), hs, out, &why, info, sizeof info);
    CHECK(!nz(out) ? strcmp(why, "no-matching-lane") == 0 : 1, "why=%s", why);

    // < 2 lanes -> no bytes
    LaneHint h1 = mkhint(1, 100, dstr);
    lane_desired_calc(false, none, h1, out, &why, info, sizeof info);
    CHECK(!nz(out), "single lane");
    CHECK_STR(why, "no-matching-lane");

    // info buffer truncation is safe
    char tiny[8];
    lane_desired_calc(true, left, h, out, &why, tiny, sizeof tiny);
    CHECK_EQ(strlen(tiny), 7);
}

int main()
{
    t_lane_man(); t_lane_desired();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
