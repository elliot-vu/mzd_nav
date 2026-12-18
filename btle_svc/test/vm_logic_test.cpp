// Host unit test for btle_svc/vm_logic.{h,cpp} (Vietmap BLE -> NaviSnapshot mapping). Run: make vm_logic_test
#include "vm_logic.h"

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

static void t_vm_h50()
{
    struct { int code; uint32_t ev, side; int32_t ang; uint32_t glyph; } t[] = {
        {0x00, 0, 3, 0, 0}, {0x01, 19, 3, 0, 8}, {0x02, 1, 1, 0, 35}, {0x03, 1, 2, 0, 36}, {0x04, 1, 3, 0, 12},
        {0x05, 4, 1, 0, 2}, {0x06, 4, 2, 0, 3}, {0x07, 0, 3, 0, 1}, {0x08, 9, 1, 0, 15}, {0x09, 9, 2, 0, 14},
        {0x0A, 9, 1, 0, 15}, {0x0B, 9, 2, 0, 14}, {0x0C, 14, 3, 0, 1}, {0x0D, 10, 1, 0, 16}, {0x0E, 10, 2, 0, 17},
        {0x0F, 10, 1, 0, 16}, {0x10, 10, 2, 0, 17}, {0x11, 14, 3, 0, 1}, {0x12, 0, 3, 0, 1}, {0x16, 0, 3, 0, 1},
        {0x17, 13, 2, -90, 46}, {0x18, 13, 2, 90, 40}, {0x19, 13, 2, -135, 48}, {0x1A, 13, 2, 135, 39},
        {0x1B, 13, 2, -45, 45}, {0x1C, 13, 2, 45, 42}, {0x1D, 13, 2, 0, 43}, {0x1E, 13, 2, 180, 37},
        {0x1F, 4, 1, 0, 2}, {0x20, 4, 2, 0, 3}, {0x21, 5, 1, 0, 11}, {0x22, 5, 2, 0, 9}, {0x23, 3, 1, 0, 4},
        {0x24, 3, 2, 0, 5}, {0x25, 14, 3, 0, 1}, {0x26, 0, 3, 0, 1}, {0x27, 6, 1, 0, 13}, {0x28, 19, 1, 0, 33},
        {0x29, 19, 2, 0, 34}, {0x2A, 0, 3, 0, 1}, {0xFE, 0, 3, 0, 1}, {-1, 0, 3, 0, 1}, {254, 0, 3, 0, 1},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t ev = 99, side = 99; int32_t ang = 99;
        vm_map_h50_icon(t[i].code, &ev, &side, &ang);
        g_checks++;
        if (ev == t[i].ev && side == t[i].side && ang == t[i].ang) printf("ok   h50 0x%02X -> %u/%u/%d\n", t[i].code & 0xFF, ev, side, ang);
        else { g_fail++; printf("FAIL h50 0x%02X -> %u/%u/%d want %u/%u/%d\n", t[i].code & 0xFF, ev, side, ang, t[i].ev, t[i].side, t[i].ang); }
        VmhudNav nav = {};
        nav.valid = 1;
        nav.icon = t[i].code;
        nav.ndist = 300;
        NaviSnapshot snap;
        const bool active = vm_build_snap(nav, &snap);
        CHECK(active == (t[i].code != 0), "H50 code 0x%02X active=%d", t[i].code & 0xFF, active);
        CHECK_EQ(build_msg1(snap, 0).icon, t[i].glyph);
    }
    // every mapped event is representable in the icon table (index < 20)
    for (int c = 0; c < 256; c++) {
        uint32_t ev, side; int32_t ang;
        vm_map_h50_icon(c, &ev, &side, &ang);
        CHECK(ev < 20 && side >= 1 && side <= 3, "code=%d ev=%u side=%u", c, ev, side);
    }
}

static VmhudNav mkvn(int valid, int icon, uint32_t ndist, const char *street)
{
    VmhudNav v; memset(&v, 0, sizeof v);
    v.valid = valid; v.icon = icon; v.ndist = ndist;
    snprintf(v.street, sizeof v.street, "%s", street);
    return v;
}

static void t_vm_build()
{
    NaviSnapshot s;
    CHECK(!vm_build_snap(mkvn(1, 0x20, 100, ""), nullptr), "null out");
    CHECK(!vm_build_snap(mkvn(0, 0x20, 100, "x"), &s), "invalid");
    CHECK_EQ(s.turn_event, 0);
    CHECK(!vm_build_snap(mkvn(1, 0x20, 0xFFFFFFFFu, "street"), &s), "inactive: no distance");
    CHECK(!vm_build_snap(mkvn(1, 0, 100, ""), &s), "H50 none (0x00) = route ended");
    CHECK(vm_build_snap(mkvn(1, 0x20, 300, "Nguy\xE1\xBB\x85n Tr\xC3\xA3i"), &s), "H50 turnRight");
    CHECK_EQ(s.turn_event, 4); CHECK_EQ(s.turn_side, 2); CHECK_EQ(s.distance_unit, 1); CHECK_EQ(s.distance_dec, 3000);
    CHECK_STR(s.road_name, "Nguy\xE1\xBB\x85n Tr\xC3\xA3i");
    CHECK(vm_build_snap(mkvn(1, 0x20, 200, "Chếch sang bên phải"), &s), "H50 captured turn with slight-right text");
    CHECK_EQ(s.turn_event, 4); CHECK_EQ(s.turn_side, 2); CHECK_EQ(s.distance_dec, 2000);
    CHECK(vm_build_snap(mkvn(1, 0xFE, 300, ""), &s), "unknown nonzero H50 -> straight");
    CHECK_EQ(s.turn_event, 14); CHECK_EQ(s.turn_side, 3); CHECK_STR(s.road_name, "");
    // distance conversion
    struct { uint32_t nd; int32_t dec; int unit; } d[] = {
        {0, 0, 1}, {1, 10, 1}, {999, 9990, 1}, {1000, 10, 3}, {1049, 10, 3}, {1050, 11, 3},
        {2500, 25, 3}, {65535u * 100u - 50u, 65535, 3}, {0xFFFFFFFEu, 0xFFFF, 3}, {5000000u, 50000, 3}, {7000000u, 0xFFFF, 3},
    };
    for (size_t i = 0; i < sizeof d / sizeof d[0]; i++) {
        CHECK(vm_build_snap(mkvn(1, 0x20, d[i].nd, ""), &s), "nd=%u", d[i].nd);
        CHECK_EQ(s.distance_dec, d[i].dec); CHECK_EQ(s.distance_unit, d[i].unit);
    }
}

static void t_vm_plan()
{
    // gate off (source != vietmap or disabled): nav only, never a limit; demo ignored
    VmPlan p = vm_plan(true, false, false, 50);
    CHECK(p.want && !p.send_limit && p.limit == 0, "gate off + nav");
    CHECK_STR(vm_limit_part(p).c_str(), "&clear=limit");
    p = vm_plan(true, false, true, 50);
    CHECK(p.want && !p.send_limit, "demo does not apply without gate");
    p = vm_plan(false, false, false, 50);
    CHECK(!p.want, "gate off + no nav -> inactive even with BLE limit");
    p = vm_plan(false, true, false, 50);
    CHECK(p.want && p.send_limit && p.limit == 50, "gate on limit only");
    CHECK_STR(vm_limit_part(p).c_str(), "&limit=50");
    p = vm_plan(true, true, false, 0);
    CHECK(p.want && p.send_limit && p.limit == 0, "gate on nav, limit 0");
    p = vm_plan(false, true, true, 0);
    CHECK(p.want && p.limit == 10, "demo -> 10");
    p = vm_plan(false, true, false, 0);
    CHECK(!p.want, "gate on, nothing");
}

int main()
{
    t_vm_h50(); t_vm_build(); t_vm_plan();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
