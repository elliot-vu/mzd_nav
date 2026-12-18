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

static void t_tolower()
{
    char o[64];
    struct { const char *in; const char *out; } t[] = {
        {"ABC xyz", "abc xyz"},
        {"\xC3\x80", "\xC3\xA0"},                    // À -> à
        {"\xC3\x97", "\xC3\x97"},                    // × untouched
        {"\xC4\x82", "\xC4\x83"},                    // Ă -> ă
        {"\xC4\x90", "\xC4\x91"},                    // Đ -> đ
        {"\xC4\xA8", "\xC4\xA9"},                    // Ĩ -> ĩ
        {"\xC5\xA8", "\xC5\xA9"},                    // Ũ -> ũ
        {"\xC6\xA0", "\xC6\xA1"},                    // Ơ -> ơ
        {"\xC6\xAF", "\xC6\xB0"},                    // Ư -> ư
        {"\xE1\xBB\x9C", "\xE1\xBB\x9D"},            // Ờ -> ờ (3-byte even code point)
        {"\xE1\xBB\x9D", "\xE1\xBB\x9D"},            // ờ stays
        {"\xE2\x82\xAC", "\xE2\x82\xAC"},            // € untouched
        {"\xF0\x9F\x98\x80", "\xF0\x9F\x98\x80"},    // 4-byte copied
        {"a\xFF" "b", "a\xFF" "b"},                  // invalid copied raw
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        utf8_tolower(t[i].in, o, sizeof o);
        CHECK_STR(o, t[i].out);
    }
    utf8_tolower(nullptr, o, sizeof o); CHECK_STR(o, "");
}

struct TurnCase { const char *turn; uint32_t ev, side; int32_t angle; };

static void t_vm_turn()
{
    static const TurnCase t[] = {
        {"", 0, 3, 0},
        {"Quay \xC4\x91\xE1\xBA\xA7u b\xC3\xAAn tr\xC3\xA1i", 6, 1, 0},          // Quay đầu bên trái
        {"Quay \xC4\x91\xE1\xBA\xA7u ph\xE1\xBA\xA3i", 6, 2, 0},                  // Quay đầu phải
        {"U-Turn", 6, 1, 0},
        {"make a u-turn to the right", 6, 2, 0},
        {"V\xC3\xB2ng ng\xC6\xB0\xE1\xBB\xA3" "c", 6, 1, 0},                      // Vòng ngược
        {"V\xC3\xA0o v\xC3\xB2ng xuy\xE1\xBA\xBFn r\xE1\xBA\xBD tr\xC3\xA1i", 13, 2, 270},   // Vào vòng xuyến rẽ trái
        {"V\xC3\xB2ng xoay ph\xE1\xBA\xA3i", 13, 2, 90},                          // Vòng xoay phải
        {"B\xC3\xB9ng binh quay", 13, 2, 180},
        {"Roundabout", 13, 2, 0},
        {"Roundabout, turn LEFT", 13, 2, 270},
        {"R\xE1\xBA\xBD g\xE1\xBA\xAFt tr\xC3\xA1i", 5, 1, 0},                   // Rẽ gắt trái
        {"R\xE1\xBA\xBD g\xE1\xBA\xAFt ph\xE1\xBA\xA3i", 5, 2, 0},               // Rẽ gắt phải
        {"Sharp Left", 5, 1, 0}, {"sharp right", 5, 2, 0},
        {"Ch\xE1\xBA\xBF" "ch tr\xC3\xA1i", 3, 1, 0},                             // Chếch trái
        {"Ch\xE1\xBA\xBF" "ch ph\xE1\xBA\xA3i", 3, 2, 0},
        {"Slight left", 3, 1, 0}, {"Keep left", 3, 1, 0}, {"Slight right", 3, 2, 0}, {"KEEP RIGHT", 3, 2, 0},
        {"\xC4\x90i l\xE1\xBB\x91i ra b\xC3\xAAn ph\xE1\xBA\xA3i", 8, 2, 0},      // Đi lối ra bên phải
        {"Ra kh\xE1\xBB\x8F" "i cao t\xE1\xBB\x91" "c", 8, 3, 0},                 // Ra khỏi cao tốc
        {"Take the exit on the left", 8, 1, 0}, {"Exit", 8, 3, 0},
        {"Nh\xE1\xBA\xADp l\xC3\xA0n tr\xC3\xA1i", 10, 1, 0},                     // Nhập làn trái
        {"Merge right", 10, 2, 0}, {"merge", 10, 3, 0},
        {"\xC4\x90\xE1\xBA\xBFn n\xC6\xA1i", 19, 3, 0},                           // Đến nơi
        {"\xC4\x90\xC3\xA3 \xC4\x91\xE1\xBA\xBFn n\xC6\xA1i, b\xC3\xAAn ph\xE1\xBA\xA3i", 19, 2, 0},
        {"Your destination is on the left", 19, 1, 0}, {"Arrive", 19, 3, 0},
        {"\xC4\x90\xC3\xADn" "h", 14, 3, 0},                                       // not "đích" -> falls to default straight
        {"\xC4\x91\xC3\xADn" "h \xC4\x91\xC3\xADn" "h", 14, 3, 0},
        {"R\xE1\xBA\xBD tr\xC3\xA1i", 4, 1, 0},                                   // Rẽ trái
        {"R\xE1\xBA\xBD ph\xE1\xBA\xA3i", 4, 2, 0},
        {"Turn left", 4, 1, 0}, {"Turn Right", 4, 2, 0},
        {"\xC4\x90i th\xE1\xBA\xB3ng", 14, 3, 0},                                 // Đi thẳng
        {"Ti\xE1\xBA\xBFp t\xE1\xBB\xA5" "c", 14, 3, 0},                          // Tiếp tục
        {"Continue straight", 14, 3, 0},
        {"something unknown", 14, 3, 0},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t ev = 99, side = 99; int32_t ang = 99;
        vm_map_turn(t[i].turn, &ev, &side, &ang);
        g_checks++;
        if (ev == t[i].ev && side == t[i].side && ang == t[i].angle) printf("ok   vm_map_turn \"%s\" -> %u/%u/%d\n", t[i].turn, ev, side, ang);
        else { g_fail++; printf("FAIL vm_map_turn \"%s\" -> %u/%u/%d want %u/%u/%d\n", t[i].turn, ev, side, ang, t[i].ev, t[i].side, t[i].angle); }
    }
    uint32_t ev = 99; vm_map_turn(nullptr, &ev, nullptr, nullptr); CHECK_EQ(ev, 0);
    uint32_t sd = 99; int32_t an = 99; vm_map_turn("Turn left", nullptr, &sd, &an); CHECK_EQ(sd, 1); CHECK_EQ(an, 0);
    // text longer than the 128-byte lower buffer does not overflow
    char big[400]; memset(big, 'a', sizeof big - 1); big[sizeof big - 1] = 0;
    ev = 99; vm_map_turn(big, &ev, nullptr, nullptr); CHECK_EQ(ev, 14);
}

static void t_vm_h50()
{
    struct { int code; uint32_t ev, side; int32_t ang; } t[] = {
        {0x00, 0, 3, 0}, {0x01, 19, 3, 0}, {0x02, 1, 1, 0}, {0x03, 1, 2, 0}, {0x04, 1, 3, 0},
        {0x05, 4, 1, 0}, {0x06, 4, 2, 0}, {0x07, 0, 3, 0}, {0x08, 9, 1, 0}, {0x09, 9, 2, 0},
        {0x0A, 9, 1, 0}, {0x0B, 9, 2, 0}, {0x0C, 14, 3, 0}, {0x0D, 10, 1, 0}, {0x0E, 10, 2, 0},
        {0x0F, 10, 1, 0}, {0x10, 10, 2, 0}, {0x11, 14, 3, 0}, {0x12, 0, 3, 0}, {0x16, 0, 3, 0},
        {0x17, 13, 2, 0}, {0x18, 13, 2, 0}, {0x19, 13, 2, 225}, {0x1A, 13, 2, 135},
        {0x1B, 13, 2, 315}, {0x1C, 13, 2, 45}, {0x1D, 13, 2, 0}, {0x1E, 13, 2, 180},
        {0x1F, 4, 1, 0}, {0x20, 4, 2, 0}, {0x21, 5, 1, 0}, {0x22, 5, 2, 0}, {0x23, 3, 1, 0},
        {0x24, 3, 2, 0}, {0x25, 14, 3, 0}, {0x26, 0, 3, 0}, {0x27, 6, 1, 0}, {0x28, 4, 1, 0},
        {0x29, 4, 2, 0}, {0x2A, 0, 3, 0}, {0xFE, 0, 3, 0}, {-1, 0, 3, 0}, {254, 0, 3, 0},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t ev = 99, side = 99; int32_t ang = 99;
        vm_map_h50_icon(t[i].code, &ev, &side, &ang);
        g_checks++;
        if (ev == t[i].ev && side == t[i].side && ang == t[i].ang) printf("ok   h50 0x%02X -> %u/%u/%d\n", t[i].code & 0xFF, ev, side, ang);
        else { g_fail++; printf("FAIL h50 0x%02X -> %u/%u/%d want %u/%u/%d\n", t[i].code & 0xFF, ev, side, ang, t[i].ev, t[i].side, t[i].ang); }
    }
    // every mapped event is representable in the icon table (index < 20)
    for (int c = 0; c < 256; c++) {
        uint32_t ev, side; int32_t ang;
        vm_map_h50_icon(c, &ev, &side, &ang);
        CHECK(ev < 20 && side >= 1 && side <= 3, "code=%d ev=%u side=%u", c, ev, side);
    }
}

static VmhudNav mkvn(int valid, int icon, uint32_t ndist, const char *turn, const char *street)
{
    VmhudNav v; memset(&v, 0, sizeof v);
    v.valid = valid; v.icon = icon; v.ndist = ndist;
    snprintf(v.turn, sizeof v.turn, "%s", turn);
    snprintf(v.street, sizeof v.street, "%s", street);
    return v;
}

static void t_vm_build()
{
    NaviSnapshot s;
    CHECK(!vm_build_snap(mkvn(1, 0x20, 100, "", ""), nullptr), "null out");
    CHECK(!vm_build_snap(mkvn(0, 0x20, 100, "Turn left", "x"), &s), "invalid");
    CHECK_EQ(s.turn_event, 0);
    CHECK(!vm_build_snap(mkvn(1, 0x20, 0xFFFFFFFFu, "", "street"), &s), "inactive: no dist and no turn");
    CHECK(!vm_build_snap(mkvn(1, 0, 100, "", ""), &s), "H50 none (0x00) = route ended");
    CHECK(vm_build_snap(mkvn(1, 0x20, 300, "", "Nguy\xE1\xBB\x85n Tr\xC3\xA3i"), &s), "H50 turnRight");
    CHECK_EQ(s.turn_event, 4); CHECK_EQ(s.turn_side, 2); CHECK_EQ(s.distance_unit, 1); CHECK_EQ(s.distance_dec, 3000);
    CHECK_STR(s.road_name, "Nguy\xE1\xBB\x85n Tr\xC3\xA3i");
    CHECK(vm_build_snap(mkvn(1, 0x20, 200, "", "Chếch sang bên phải"), &s), "H50 captured turn with slight-right text");
    CHECK_EQ(s.turn_event, 4); CHECK_EQ(s.turn_side, 2); CHECK_EQ(s.distance_dec, 2000);
    CHECK(vm_build_snap(mkvn(1, 0xFE, 300, "", ""), &s), "unknown nonzero H50 -> straight");
    CHECK_EQ(s.turn_event, 14); CHECK_EQ(s.turn_side, 3); CHECK_STR(s.road_name, "");
    CHECK(vm_build_snap(mkvn(1, 0, 300, "Turn left", ""), &s), "text turn; road falls back to turn text");
    CHECK_EQ(s.turn_event, 4); CHECK_EQ(s.turn_side, 1); CHECK_STR(s.road_name, "Turn left");
    CHECK(vm_build_snap(mkvn(1, 0, 300, "Turn left", "Hang Bai"), &s), "street wins over turn text");
    CHECK_STR(s.road_name, "Hang Bai");
    CHECK(vm_build_snap(mkvn(1, 0x31, 300, "Roundabout left", ""), &s), "text wins over H50 icon");
    CHECK_EQ(s.turn_event, 13); CHECK_EQ(s.turn_angle, 270);
    CHECK(vm_build_snap(mkvn(1, 0, 300, "unrecognised words", ""), &s), "unrecognised text -> straight");
    CHECK_EQ(s.turn_event, 14); CHECK_EQ(s.turn_side, 3);
    // distance conversion
    struct { uint32_t nd; int32_t dec; int unit; } d[] = {
        {0, 0, 1}, {1, 10, 1}, {999, 9990, 1}, {1000, 10, 3}, {1049, 10, 3}, {1050, 11, 3},
        {2500, 25, 3}, {65535u * 100u - 50u, 65535, 3}, {0xFFFFFFFEu, 0xFFFF, 3}, {5000000u, 50000, 3}, {7000000u, 0xFFFF, 3},
    };
    for (size_t i = 0; i < sizeof d / sizeof d[0]; i++) {
        CHECK(vm_build_snap(mkvn(1, 0x20, d[i].nd, "", ""), &s), "nd=%u", d[i].nd);
        CHECK_EQ(s.distance_dec, d[i].dec); CHECK_EQ(s.distance_unit, d[i].unit);
    }
    CHECK(vm_build_snap(mkvn(1, 0, 0xFFFFFFFFu, "Turn left", ""), &s), "text turn with no distance");
    CHECK_EQ(s.distance_dec, 0); CHECK_EQ(s.distance_unit, 1); CHECK_EQ(s.turn_event, 4);
    // an H50 code with 0xFFFFFFFF dist and no text is inactive (checked above); with other icon too
    CHECK(!vm_build_snap(mkvn(1, 0x20, 0xFFFFFFFFu, "", ""), &s), "no text and no distance");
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
    t_tolower(); t_vm_turn(); t_vm_h50(); t_vm_build(); t_vm_plan();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
