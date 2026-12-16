// Host unit test for cphud/hud/hud_logic.{h,cpp} (pure HUD logic extracted from hud_send.cpp).
// Build + run (from repo root):
//   mkdir -p build && for f in core/lane_index.c core/splim_util.c; do cc -std=gnu99 -O1 -Wall -Wextra -Icore -c $f -o build/$(basename $f .c).o; done && \
//   c++ -std=c++11 -O1 -Wall -Wextra -Icore -Icphud tools/hud_logic_test.cpp cphud/hud/hud_logic.cpp build/lane_index.o build/splim_util.o -lm -o build/hud_logic_test && build/hud_logic_test
#include "hud/hud_logic.h"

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

static void t_unit()
{
    struct { uint32_t in, out; } t[] = {{1, 1}, {2, 3}, {3, 3}, {4, 2}, {5, 2}, {6, 5}, {0, 0}, {7, 0}, {0xFFFFFFFFu, 0}};
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) CHECK_EQ(map_distance_unit(t[i].in), t[i].out);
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
        {0x17, 13, 2, 270}, {0x18, 13, 2, 90}, {0x19, 13, 2, 225}, {0x1A, 13, 2, 135},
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
    f = build_msg1(mk(0, 0, 0, 0, 0), 0, false, false);
    CHECK_EQ(f.icon, 0); CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 0);
    CHECK_EQ(f.displaySpeedLimit, 0); CHECK_EQ(f.displaySpeedUnit, 0);
    // blank frame hides the arrow even with a stale distance/unit
    f = build_msg1(mk(0, 0, 0, 1500, 3), 0, false, false);
    CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 0);
    // live maneuver, unknown unit -> unit 1, value kept
    f = build_msg1(mk(4, 2, 0, 0, 0), 0, false, false);
    CHECK_EQ(f.icon, 3); CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 1);
    f = build_msg1(mk(4, 1, 0, 1500, 0), 0, false, false);
    CHECK_EQ(f.icon, 2); CHECK_EQ(f.distanceValue, 1500); CHECK_EQ(f.distanceUnit, 1);
    f = build_msg1(mk(14, 3, 0, 25, 3), 0, false, false);
    CHECK_EQ(f.icon, 1); CHECK_EQ(f.distanceValue, 25); CHECK_EQ(f.distanceUnit, 3);
    f = build_msg1(mk(19, 1, 0, 7, 5), 0, false, false);
    CHECK_EQ(f.icon, 33); CHECK_EQ(f.distanceUnit, 5);
    // clamp
    f = build_msg1(mk(4, 1, 0, 70000, 1), 0, false, false);
    CHECK_EQ(f.distanceValue, 0xFFFF);
    f = build_msg1(mk(4, 1, 0, 0xFFFF, 1), 0, false, false);
    CHECK_EQ(f.distanceValue, 0xFFFF);
    f = build_msg1(mk(4, 1, 0, 0x10000, 1), 0, false, false);
    CHECK_EQ(f.distanceValue, 0xFFFF);
    f = build_msg1(mk(4, 1, 0, -300, 1), 0, false, false);
    CHECK_EQ(f.distanceValue, 0); CHECK_EQ(f.distanceUnit, 1);
    // event with no glyph but live (>= 20): still unit 1, icon 0
    f = build_msg1(mk(25, 1, 0, 10, 0), 0, false, false);
    CHECK_EQ(f.icon, 0); CHECK_EQ(f.distanceUnit, 1); CHECK_EQ(f.distanceValue, 10);
    // roundabout icon
    f = build_msg1(mk(13, 2, 90, 100, 1), 0, false, false);
    CHECK_EQ(f.icon, 40);
    // speed limit
    f = build_msg1(mk(0, 0, 0, 0, 0), 50, false, false);
    CHECK_EQ(f.displaySpeedLimit, 50); CHECK_EQ(f.displaySpeedUnit, 1);
    f = build_msg1(mk(0, 0, 0, 0, 0), 50, false, true);
    CHECK_EQ(f.displaySpeedLimit, 50); CHECK_EQ(f.displaySpeedUnit, 1);     // odd tick but not overspeed
    f = build_msg1(mk(0, 0, 0, 0, 0), 50, true, false);
    CHECK_EQ(f.displaySpeedLimit, 50);                                       // overspeed, even tick: shown
    f = build_msg1(mk(0, 0, 0, 0, 0), 50, true, true);
    CHECK_EQ(f.displaySpeedLimit, 0); CHECK_EQ(f.displaySpeedUnit, 0);       // overspeed, odd tick: blink off
    f = build_msg1(mk(0, 0, 0, 0, 0), 0, true, true);
    CHECK_EQ(f.displaySpeedLimit, 0); CHECK_EQ(f.displaySpeedUnit, 0);
    f = build_msg1(mk(4, 1, 0, 100, 1), 120, false, false);
    CHECK_EQ(f.displaySpeedLimit, 120); CHECK_EQ(f.icon, 2);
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

    lane_desired_calc(false, none, h, false, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-idle"); CHECK(nz(out), "idle lanes painted");
    CHECK(strstr(info, "guid=0") != nullptr, "info=%s", info);

    lane_desired_calc(true, none, h, false, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-straight-noman"); CHECK(nz(out), "straight lanes");

    // maneuver at the node (md=100 == node) -> lane for the turn
    NaviSnapshot left = mk(4, 1, 0, 1000, 1);
    lane_desired_calc(true, left, h, false, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-maneuver-lanes");
    CHECK(strstr(info, "guid=1 icon=2 man=1 mdist=100 node=100 lanes=3") != nullptr, "info=%s", info);
    CHECK_EQ(out[0], 1);   // leftmost lane marked (non-marked lanes = 22)
    CHECK(out[1] != 1, "second lane not marked");

    // maneuver far beyond the node -> keep straight lanes
    lane_desired_calc(true, mk(4, 1, 0, 3000, 1), h, false, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-straight-lanes"); CHECK(nz(out), "lanes");

    // turn happens before the node -> nothing
    lane_desired_calc(true, mk(4, 1, 0, 200, 1), h, false, out, &why, info, sizeof info);
    CHECK_STR(why, "maneuver-before-node"); CHECK(!nz(out), "all zero");

    // distance unknown (0 value) with a lane for the turn -> shown, reason nodist
    lane_desired_calc(true, mk(4, 1, 0, 0, 1), h, false, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-maneuver-lanes-nodist"); CHECK(nz(out), "lanes");

    // distance unknown but no lane serves the turn -> no lanes
    LaneHint hs = mkhint(3, 100, dstr);
    lane_desired_calc(true, mk(4, 1, 0, 0, 1), hs, false, out, &why, info, sizeof info);
    CHECK_STR(why, "no-matching-lane-nodist"); CHECK(!nz(out), "all zero");

    // unmappable maneuver (roundabout icon) -> straight lanes, not hidden
    lane_desired_calc(true, mk(13, 2, 90, 1000, 1), h, false, out, &why, info, sizeof info);
    CHECK_STR(why, "ok-straight-unmapped-man"); CHECK(nz(out), "lanes");
    CHECK(strstr(info, "icon=40 man=-1") != nullptr, "info=%s", info);

    // at the node but no lane serves the turn
    lane_desired_calc(true, mk(4, 1, 0, 1000, 1), hs, false, out, &why, info, sizeof info);
    CHECK(!nz(out) ? strcmp(why, "no-matching-lane") == 0 : 1, "why=%s", why);

    // < 2 lanes -> no bytes
    LaneHint h1 = mkhint(1, 100, dstr);
    lane_desired_calc(false, none, h1, false, out, &why, info, sizeof info);
    CHECK(!nz(out), "single lane");
    CHECK_STR(why, "no-matching-lane");

    // demo: guidance never yields zero lanes
    lane_desired_calc(true, mk(4, 1, 0, 200, 1), h, true, out, &why, info, sizeof info);
    CHECK(nz(out), "demo shows lanes even when maneuver is before node");
    CHECK(strstr(info, "demo=1") != nullptr, "info=%s", info);

    // info buffer truncation is safe
    char tiny[8];
    lane_desired_calc(true, left, h, false, out, &why, tiny, sizeof tiny);
    CHECK_EQ(strlen(tiny), 7);
}

int main()
{
    t_roundabout(); t_unit(); t_icons(); t_lane_man(); t_dist(); t_same(); t_vn(); t_tolower();
    t_vm_turn(); t_vm_h50(); t_vm_build(); t_settle(); t_diff(); t_msg1(); t_lane_desired();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
