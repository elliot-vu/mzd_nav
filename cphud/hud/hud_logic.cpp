// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure HUD logic extracted from hud_send.cpp (see hud_logic.h). Code moved verbatim.

#include "hud_logic.h"

#include <cstdio>
#include <cstring>

#include "lane_index.h"

namespace hudlogic {

const uint8_t kTurnIcons[20][3] = {
    /*  0 TURN_UNKNOWN                  */ {0, 0, 0},
    /*  1 TURN_DEPART                   */ {HUD_FLAG_LEFT, HUD_FLAG_RIGHT, HUD_FLAG},
    /*  2 TURN_NAME_CHANGE              */ {HUD_STRAIGHT, HUD_STRAIGHT, HUD_STRAIGHT},
    /*  3 TURN_SLIGHT_TURN              */ {HUD_SLIGHT_LEFT, HUD_SLIGHT_RIGHT, HUD_STRAIGHT},
    /*  4 TURN_TURN                     */ {HUD_LEFT, HUD_RIGHT, HUD_STRAIGHT},
    /*  5 TURN_SHARP_TURN               */ {HUD_SHARP_LEFT, HUD_SHARP_RIGHT, HUD_STRAIGHT},
    /*  6 TURN_U_TURN                   */ {HUD_U_TURN_LEFT, HUD_U_TURN_RIGHT, HUD_STRAIGHT},
    /*  7 TURN_ON_RAMP                  */ {HUD_LEFT, HUD_RIGHT, HUD_STRAIGHT},
    /*  8 TURN_OFF_RAMP                 */ {HUD_OFF_RAMP_LEFT, HUD_OFF_RAMP_RIGHT, HUD_STRAIGHT},
    /*  9 TURN_FORK                     */ {HUD_FORK_LEFT, HUD_FORK_RIGHT, HUD_STRAIGHT},
    /* 10 TURN_MERGE                    */ {HUD_MERGE_LEFT, HUD_MERGE_RIGHT, HUD_STRAIGHT},
    /* 11 TURN_ROUNDABOUT_ENTER         */ {0, 0, 0},
    /* 12 TURN_ROUNDABOUT_EXIT          */ {0, 0, 0},
    /* 13 TURN_ROUNDABOUT_ENTER_AND_EXIT*/ {0, 0, 0},  // handled by roundabout_icon()
    /* 14 TURN_STRAIGHT                 */ {HUD_STRAIGHT, HUD_STRAIGHT, HUD_STRAIGHT},
    /* 15 unassigned in proto           */ {0, 0, 0},
    /* 16 TURN_FERRY_BOAT               */ {0, 0, 0},
    /* 17 TURN_FERRY_TRAIN              */ {0, 0, 0},
    /* 18 unassigned in proto           */ {0, 0, 0},
    /* 19 TURN_DESTINATION              */ {HUD_DESTINATION_LEFT, HUD_DESTINATION_RIGHT, HUD_DESTINATION},
};

// Map a 3-byte Vietnamese codepoint (U+1E00..U+1EFF) to its best 2-byte
// or 1-byte equivalent. Returns the replacement codepoint:
//   - cp >= 0x80   : write as 2-byte UTF-8 (composed Latin char)
//   - cp <  0x80   : write as 1-byte ASCII
//   - cp == 0      : no mapping (not a Vietnamese 3-byte char)
static uint32_t vn_normalize_3byte_cp(uint32_t cp)
{
    switch (cp) {
    // ===== Uppercase ===========================================================
    case 0x1EA0: case 0x1EA2:                                       return 'A';        // Ạ Ả
    case 0x1EA4: case 0x1EA6: case 0x1EA8: case 0x1EAA: case 0x1EAC: return 0x00C2;     // Ấ Ầ Ẩ Ẫ Ậ -> Â
    case 0x1EAE: case 0x1EB0: case 0x1EB2: case 0x1EB4: case 0x1EB6: return 0x0102;     // Ắ Ằ Ẳ Ẵ Ặ -> Ă
    case 0x1EB8: case 0x1EBA: case 0x1EBC:                           return 'E';        // Ẹ Ẻ Ẽ
    case 0x1EBE: case 0x1EC0: case 0x1EC2: case 0x1EC4: case 0x1EC6: return 0x00CA;     // Ế Ề Ể Ễ Ệ -> Ê
    case 0x1EC8: case 0x1ECA:                                       return 'I';        // Ỉ Ị
    case 0x1ECC: case 0x1ECE:                                       return 'O';        // Ọ Ỏ
    case 0x1ED0: case 0x1ED2: case 0x1ED4: case 0x1ED6: case 0x1ED8: return 0x00D4;     // Ố Ồ Ổ Ỗ Ộ -> Ô
    case 0x1EDA: case 0x1EDC: case 0x1EDE: case 0x1EE0: case 0x1EE2: return 0x01A0;     // Ớ Ờ Ở Ỡ Ợ -> Ơ
    case 0x1EE4: case 0x1EE6:                                       return 'U';        // Ụ Ủ
    case 0x1EE8: case 0x1EEA: case 0x1EEC: case 0x1EEE: case 0x1EF0: return 0x01AF;     // Ứ Ừ Ử Ữ Ự -> Ư
    case 0x1EF2: case 0x1EF4: case 0x1EF6: case 0x1EF8:              return 'Y';        // Ỳ Ỵ Ỷ Ỹ
    // ===== Lowercase ===========================================================
    case 0x1EA1: case 0x1EA3:                                       return 'a';        // ạ ả
    case 0x1EA5: case 0x1EA7: case 0x1EA9: case 0x1EAB: case 0x1EAD: return 0x00E2;     // ấ ầ ẩ ẫ ậ -> â
    case 0x1EAF: case 0x1EB1: case 0x1EB3: case 0x1EB5: case 0x1EB7: return 0x0103;     // ắ ằ ẳ ẵ ặ -> ă
    case 0x1EB9: case 0x1EBB: case 0x1EBD:                           return 'e';        // ẹ ẻ ẽ
    case 0x1EBF: case 0x1EC1: case 0x1EC3: case 0x1EC5: case 0x1EC7: return 0x00EA;     // ế ề ể ễ ệ -> ê
    case 0x1EC9: case 0x1ECB:                                       return 'i';        // ỉ ị
    case 0x1ECD: case 0x1ECF:                                       return 'o';        // ọ ỏ
    case 0x1ED1: case 0x1ED3: case 0x1ED5: case 0x1ED7: case 0x1ED9: return 0x00F4;     // ố ồ ổ ỗ ộ -> ô
    case 0x1EDB: case 0x1EDD: case 0x1EDF: case 0x1EE1: case 0x1EE3: return 0x01A1;     // ớ ờ ở ỡ ợ -> ơ
    case 0x1EE5: case 0x1EE7:                                       return 'u';        // ụ ủ
    case 0x1EE9: case 0x1EEB: case 0x1EED: case 0x1EEF: case 0x1EF1: return 0x01B0;     // ứ ừ ử ữ ự -> ư
    case 0x1EF3: case 0x1EF5: case 0x1EF7: case 0x1EF9:              return 'y';        // ỳ ỵ ỷ ỹ
    default:                                                         return 0;          // unhandled — caller drops/skips
    }
}

// Normalize UTF-8 src -> dst. 1-byte and 2-byte chars pass through unchanged.
// 3-byte Vietnamese chars are normalized to their renderable 2-byte/1-byte
// equivalent (see vn_normalize_3byte_cp). Other 3-byte and 4-byte chars are
// replaced with '?' so the slot stays visible. Always NUL-terminates dst.
// Returns bytes written (excluding NUL).
size_t normalize_vn(const char *src, char *dst, size_t dst_sz)
{
    if (!dst || dst_sz == 0) return 0;
    if (!src) { dst[0] = '\0'; return 0; }

    size_t di = 0;
    const size_t max = dst_sz - 1;  // reserve room for NUL
    const unsigned char *s = reinterpret_cast<const unsigned char *>(src);

    while (*s && di < max) {
        unsigned char c = *s;
        uint32_t cp = 0;
        size_t nb = 1;

        if ((c & 0x80) == 0) {
            // 1-byte ASCII — pass through
            dst[di++] = static_cast<char>(c);
            s++;
            continue;
        } else if ((c & 0xE0) == 0xC0 && s[1]) {
            // 2-byte UTF-8 — pass through (HUD renders these)
            if (di + 2 > max) break;
            dst[di++] = static_cast<char>(c);
            dst[di++] = static_cast<char>(s[1]);
            s += 2;
            continue;
        } else if ((c & 0xF0) == 0xE0 && s[1] && s[2]) {
            cp = ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
            nb = 3;
        } else if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
            cp = ((c & 0x07) << 18) | ((s[1] & 0x3F) << 12) |
                 ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
            nb = 4;
        } else {
            // Invalid UTF-8 start byte — skip
            s++;
            continue;
        }

        // 3-byte or 4-byte — try Vietnamese normalization
        uint32_t mapped = (nb == 3) ? vn_normalize_3byte_cp(cp) : 0;
        if (mapped < 0x80 && mapped != 0) {
            // ASCII fallback
            dst[di++] = static_cast<char>(mapped);
        } else if (mapped >= 0x80 && mapped < 0x800) {
            // 2-byte UTF-8 composed
            if (di + 2 > max) break;
            dst[di++] = static_cast<char>(0xC0 | (mapped >> 6));
            dst[di++] = static_cast<char>(0x80 | (mapped & 0x3F));
        } else {
            // No Vietnamese mapping (non-VN 3-byte or any 4-byte) — show '?'
            // so the slot stays visible (HUD would drop the original anyway).
            dst[di++] = '?';
        }
        s += nb;
    }

    dst[di] = '\0';
    return di;
}
// Roundabout exit icon — 12 directional roundabout glyphs per
// side, indexed by exit angle (rounded to nearest 30°). Offsets
// 37 (right-hand traffic) and 49 (left-hand traffic) come from
// the reference implementation; the HUD ECU has roundabout
// glyphs at IDs 37..48 and 49..60.
uint8_t roundabout_icon(int32_t degrees, int32_t side_index_lr)
{
    // [BUILD-20] Reflect + 180° offset BEFORE bucketing into 12 × 30° sectors.
    // The Mazda HUD roundabout bank's sector 0 (icon 37/49) points DOWN (6 o'clock =
    // the entry leg) and its sector index runs COUNTER-clockwise, whereas iAP2
    // junctionElementExitAngle is 0=straight-ahead, +=right/CW. So feed d = 180 - bearing.
    // Verified LIVE on the HUD via /tmp/hudtest (RHT bank 37..48): straight(0)->icon43=UP,
    // right(+90)->icon40=RIGHT, left(270)->icon46=LEFT, behind(180)->icon37=DOWN.
    // (d+15)/30 rounds to nearest 30°; %12 wraps [345,360) back to sector 0.
    int32_t d = (180 - degrees) % 360;
    if (d < 0) d += 360;
    uint8_t nearest = static_cast<uint8_t>(((d + 15) / 30) % 12);
    uint8_t offset  = (side_index_lr == 0) ? 49 : 37;
    return static_cast<uint8_t>(nearest + offset);
}

// === Distance-unit enum translation ===========================
//
// hu.proto DISPLAY_DISTANCE_UNIT:
//   1=METERS, 2=KILOMETERS10, 3=KILOMETERS, 4=MILES10,
//   5=MILES,  6=FEET
//
// Mazda HUD (HudDistanceUnit in reference hud.h):
//   1=METERS, 2=MILES, 3=KILOMETERS, 4=YARDS, 5=FEET
uint8_t map_distance_unit(uint32_t android_unit)
{
    switch (android_unit) {
    case 1: return 1;  // METERS       -> METERS
    case 2: return 3;  // KILOMETERS10 -> KILOMETERS
    case 3: return 3;  // KILOMETERS   -> KILOMETERS
    case 4: return 2;  // MILES10      -> MILES
    case 5: return 2;  // MILES        -> MILES
    case 6: return 5;  // FEET         -> FEET
    default: return 0; // Unknown — HUD will render nothing.
    }
}
// Maneuver icon (MazdaIcon) -> lane direction class, -1 = no lane meaning.
int lane_man_from_icon(uint32_t icon)
{
    switch (icon) {
    case 1:  return LANE_MAN_STRAIGHT;
    case 2: case 11: return LANE_MAN_LEFT;
    case 3: case 9:  return LANE_MAN_RIGHT;
    case 4: case 15: case 16: case 30: return LANE_MAN_SLIGHT_LEFT;
    case 5: case 14: case 17: case 7:  return LANE_MAN_SLIGHT_RIGHT;
    case 10: case 13: return LANE_MAN_UTURN;
    default: return -1;
    }
}

// Distance to the CarPlay maneuver in metres from the snapshot (value*10 + Mazda unit), -1 unknown.
int snap_dist_m(const NaviSnapshot &s)
{
    long d = s.distance_dec;
    if (d < 0) d = 0;
    switch (s.distance_unit) {
    case 1: return static_cast<int>(d / 10);                 // metres
    case 3: return static_cast<int>(d * 100);                // km (value = km*10)
    case 2: return static_cast<int>(d * 161);                // miles (value = mi*10)
    case 4: return static_cast<int>(d * 9 / 100);            // yards (value*10) -> ~m
    case 5: return static_cast<int>(d * 3 / 100);            // feet (value*10) -> ~m
    default: return -1;
    }
}

// Distance for LANE logic: unknown unit OR a 0 value (Google Maps sends the maneuver without a real
// distance, send_one paints it as "0 m") both mean "unknown" -> -1 (lane_marks_for/mandemo handle it).
int lane_dist_m(const NaviSnapshot &s)
{
    if (s.distance_dec <= 0) return -1;
    return snap_dist_m(s);
}

// Same maneuver->icon mapping as send_one (0 = no glyph).
uint32_t snap_icon(const NaviSnapshot &cur)
{
    uint32_t icon = 0;
    if (cur.turn_event == 13) {
        icon = roundabout_icon(cur.turn_angle, (cur.turn_side == 1) ? 0 : 1);
    } else if (cur.turn_event < 20) {
        int32_t side_idx = static_cast<int32_t>(cur.turn_side) - 1;
        if (side_idx < 0 || side_idx > 2) side_idx = 2;
        icon = kTurnIcons[cur.turn_event][side_idx];
    }
    return icon;
}
bool same_maneuver(const NaviSnapshot &a, const NaviSnapshot &b)
{
    return a.turn_event == b.turn_event && a.turn_side == b.turn_side &&
           a.turn_number == b.turn_number &&
           std::strncmp(a.road_name, b.road_name, sizeof(a.road_name)) == 0;
}

// UTF-8 + ASCII lowercase for Vietnamese/English turn-instruction matching.
void utf8_tolower(const char *src, char *dst, size_t dst_sz)
{
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t di = 0;
    const size_t max = dst_sz - 1;
    const unsigned char *s = reinterpret_cast<const unsigned char *>(src);
    while (*s && di < max) {
        unsigned char c = *s;
        if ((c & 0x80) == 0) {
            if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c + ('a' - 'A'));
            dst[di++] = static_cast<char>(c);
            s++;
        } else if ((c & 0xE0) == 0xC0 && s[1]) {
            if (di + 2 > max) break;
            uint32_t cp = ((c & 0x1Fu) << 6) | (s[1] & 0x3Fu);
            if (cp >= 0x00C0u && cp <= 0x00DEu && cp != 0x00D7u) cp += 0x20u;
            else if (cp == 0x0102u || cp == 0x0110u || cp == 0x0128u ||
                     cp == 0x0168u || cp == 0x01A0u || cp == 0x01AFu) cp += 1u;
            dst[di++] = static_cast<char>(0xC0u | (cp >> 6));
            dst[di++] = static_cast<char>(0x80u | (cp & 0x3Fu));
            s += 2;
        } else if ((c & 0xF0) == 0xE0 && s[1] && s[2]) {
            if (di + 3 > max) break;
            uint32_t cp = ((c & 0x0Fu) << 12) | ((s[1] & 0x3Fu) << 6) | (s[2] & 0x3Fu);
            if (cp >= 0x1EA0u && cp <= 0x1EF8u && (cp & 1u) == 0u) cp += 1u;
            dst[di++] = static_cast<char>(0xE0u | (cp >> 12));
            dst[di++] = static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu));
            dst[di++] = static_cast<char>(0x80u | (cp & 0x3Fu));
            s += 3;
        } else if ((c & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
            if (di + 4 > max) break;
            dst[di++] = static_cast<char>(s[0]);
            dst[di++] = static_cast<char>(s[1]);
            dst[di++] = static_cast<char>(s[2]);
            dst[di++] = static_cast<char>(s[3]);
            s += 4;
        } else {
            dst[di++] = static_cast<char>(c);
            s++;
        }
    }
    dst[di] = '\0';
}

static bool has_any(const char *s, const char *a, const char *b = nullptr,
                    const char *c = nullptr, const char *d = nullptr,
                    const char *e = nullptr)
{
    return (a && std::strstr(s, a)) || (b && std::strstr(s, b)) ||
           (c && std::strstr(s, c)) || (d && std::strstr(s, d)) ||
           (e && std::strstr(s, e));
}

static uint32_t vm_lr_side(const char *s)
{
    if (has_any(s, "trái", "left"))  return 1;
    if (has_any(s, "phải", "right")) return 2;
    return 3;
}

// Pure helper: maps Vietmap BLE UTF-8 turn instruction to hu.proto turn_event/side/angle.
void vm_map_turn(const char *turn, uint32_t *ev, uint32_t *side, int32_t *angle)
{
    uint32_t out_ev = 0;
    uint32_t out_side = 3;
    int32_t  out_angle = 0;
    if (turn && turn[0] != '\0') {
        char lo[128];
        utf8_tolower(turn, lo, sizeof(lo));
        if (has_any(lo, "quay đầu", "u-turn", "vòng ngược")) {
            out_ev = 6;
            out_side = has_any(lo, "phải", "right") ? 2 : 1;
        } else if (has_any(lo, "vòng xuyến", "vòng xoay", "bùng binh", "roundabout")) {
            out_ev = 13;
            out_side = 2;
            out_angle = has_any(lo, "trái", "left") ? 270
                      : has_any(lo, "phải", "right") ? 90
                      : has_any(lo, "quay", "u-turn") ? 180 : 0;
        } else if (has_any(lo, "gắt trái", "sharp left")) {
            out_ev = 5; out_side = 1;
        } else if (has_any(lo, "gắt phải", "sharp right")) {
            out_ev = 5; out_side = 2;
        } else if (has_any(lo, "chếch trái", "slight left", "keep left")) {
            out_ev = 3; out_side = 1;
        } else if (has_any(lo, "chếch phải", "slight right", "keep right")) {
            out_ev = 3; out_side = 2;
        } else if (has_any(lo, "lối ra", "ra khỏi", "exit")) {
            out_ev = 8; out_side = vm_lr_side(lo);
        } else if (has_any(lo, "nhập làn", "merge")) {
            out_ev = 10; out_side = vm_lr_side(lo);
        } else if (has_any(lo, "đích", "đến nơi", "điểm đến", "destination", "arrive")) {
            out_ev = 19; out_side = vm_lr_side(lo);
        } else if (has_any(lo, "trái", "left")) {
            out_ev = 4; out_side = 1;
        } else if (has_any(lo, "phải", "right")) {
            out_ev = 4; out_side = 2;
        } else if (has_any(lo, "thẳng", "tiếp tục", "straight", "continue")) {
            out_ev = 14; out_side = 3;
        } else {
            out_ev = 14; out_side = 3;
        }
    }
    if (ev)    *ev = out_ev;
    if (side)  *side = out_side;
    if (angle) *angle = out_angle;
}

// Maps a Vietmap H50 CMD 0x06 direction code (H50ManeuverType enum, payload[0],
// delivered as VmhudNav.icon) to hu.proto turn_event/side/angle. Same side/event
// convention as vm_map_turn (1=L,2=R,3=straight; roundabout=13 side=2 + angle deg).
// Unknown / 0x00(none) leave *ev=0 so the caller's straight-fallback applies.
void vm_map_h50_icon(int icon, uint32_t *ev, uint32_t *side, int32_t *angle)
{
    uint32_t e = 0, s = 3; int32_t a = 0;
    switch (icon) {
        case 0x01: e = 19; s = 3; break;               // arrive        -> DESTINATION
        case 0x02: e = 1;  s = 1; break;               // departLeft
        case 0x03: e = 1;  s = 2; break;               // departRight
        case 0x04: e = 1;  s = 3; break;               // departStraight
        case 0x05: e = 4;  s = 1; break;               // endOfRoadLeft  -> TURN L
        case 0x06: e = 4;  s = 2; break;               // endOfRoadRight -> TURN R
        case 0x08: e = 9;  s = 1; break;               // forkLeft
        case 0x09: e = 9;  s = 2; break;               // forkRight
        case 0x0A: e = 9;  s = 1; break;               // forkSlightLeft
        case 0x0B: e = 9;  s = 2; break;               // forkSlightRight
        case 0x0C: e = 14; s = 3; break;               // forkStraight
        case 0x0D: e = 10; s = 1; break;               // mergeLeft
        case 0x0E: e = 10; s = 2; break;               // mergeRight
        case 0x0F: e = 10; s = 1; break;               // mergeSlightLeft
        case 0x10: e = 10; s = 2; break;               // mergeSlightRight
        case 0x11: e = 14; s = 3; break;               // mergeStraight
        case 0x17: e = 13; s = 2; a = 270; break;      // roundaboutLeft
        case 0x18: e = 13; s = 2; a = 90;  break;      // roundaboutRight
        case 0x19: e = 13; s = 2; a = 225; break;      // roundaboutSharpLeft
        case 0x1A: e = 13; s = 2; a = 135; break;      // roundaboutSharpRight
        case 0x1B: e = 13; s = 2; a = 315; break;      // roundaboutSlightLeft
        case 0x1C: e = 13; s = 2; a = 45;  break;      // roundaboutSlightRight
        case 0x1D: e = 13; s = 2; a = 0;   break;      // roundaboutStraight
        case 0x1E: e = 13; s = 2; a = 180; break;      // roundaboutUturn
        case 0x1F: e = 4;  s = 1; break;               // turnLeft
        case 0x20: e = 4;  s = 2; break;               // turnRight
        case 0x21: e = 5;  s = 1; break;               // turnSharpLeft
        case 0x22: e = 5;  s = 2; break;               // turnSharpRight
        case 0x23: e = 3;  s = 1; break;               // turnSlightLeft
        case 0x24: e = 3;  s = 2; break;               // turnSlightRight
        case 0x25: e = 14; s = 3; break;               // turnStraight
        case 0x27: e = 6;  s = 1; break;               // uturn -> U_TURN (left, RHT)
        case 0x28: e = 4;  s = 1; break;               // roadIconLeft
        case 0x29: e = 4;  s = 2; break;               // roadIconRight
        default: break;                                // 0x00 none / unknown -> ev 0
    }
    *ev = e; *side = s; *angle = a;
}

// Builds a NaviSnapshot from active Vietmap BLE nav state; returns false when inactive.
bool vm_build_snap(const VmhudNav &vn, NaviSnapshot *out)
{
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));
    if (!vn.valid || (vn.ndist == 0xFFFFFFFFu && vn.turn[0] == '\0'))
        return false;
    if (vn.turn[0]) {
        vm_map_turn(vn.turn, &out->turn_event, &out->turn_side, &out->turn_angle);
    } else {
        // H50 CMD 0x06 direction code 0x00 ("none") = Vietmap ended/cancelled the route
        // (sent with dist 0 + empty road while the BLE link is still up). It is NOT a
        // maneuver: report nav-inactive so the sender blanks the HUD, instead of falling
        // through to the straight-fallback below and painting a bogus "straight / 0 m".
        if (vn.icon == 0)
            return false;
        vm_map_h50_icon(vn.icon, &out->turn_event, &out->turn_side, &out->turn_angle);
    }
    if (out->turn_event == 0) {
        // Unknown NON-ZERO H50 code (or unrecognised CarPlay turn text) -> default straight.
        out->turn_event = 14;
        out->turn_side  = 3;
    }
    if (vn.ndist == 0xFFFFFFFFu) {
        out->distance_dec  = 0;
        out->distance_unit = 1;
    } else if (vn.ndist < 1000u) {
        out->distance_unit = 1;
        out->distance_dec  = static_cast<int32_t>(vn.ndist * 10u);
    } else {
        uint64_t km10 = (static_cast<uint64_t>(vn.ndist) + 50u) / 100u;
        if (km10 > 0xFFFFu) km10 = 0xFFFFu;
        out->distance_unit = 3;
        out->distance_dec  = static_cast<int32_t>(km10);
    }
    const char *road = vn.street[0] ? vn.street : (vn.turn[0] ? vn.turn : "");
    snprintf(out->road_name, sizeof(out->road_name), "%s", road);
    return true;
}

// Bytes to show for hint `lh`. guid = CarPlay route active, m = the maneuver currently painted.
// *reason (static string) tells why/what was chosen; info gets a one-line description for the log.
void lane_desired_calc(bool guid, const NaviSnapshot &m, const LaneHint &lh, bool demo, uint8_t out[8],
                       const char **reason, char *info, size_t infocap)
{
    int md = -1, man = -1;
    bool has_man = false;
    uint32_t icon = 0;
    if (guid) {
        icon = snap_icon(m);
        if (icon != 0) { has_man = true; md = lane_dist_m(m); man = lane_man_from_icon(icon); }
    }
    unsigned marks = lane_marks_for(&lh, guid ? 1 : 0, has_man ? 1 : 0, man, md, demo ? 1 : 0);
    lane_hud_bytes(lh.lane_count, marks, out);   // marks==0 -> all zero (no wrong info)
    const char *r;
    if (marks != 0) r = !guid ? "ok-idle" : !has_man ? "ok-straight-noman"
                       : (man < 0 && !demo) ? "ok-straight-unmapped-man"
                       : (md < 0 && !demo) ? "ok-maneuver-lanes-nodist"
                       : (md >= lh.distance_m - 40 && md <= lh.distance_m + 40 && man >= 0 &&
                          marks != lane_select(lh.dirs, lh.lane_count, LANE_MAN_STRAIGHT))
                         ? "ok-maneuver-lanes" : "ok-straight-lanes";
    else if (guid && has_man && md < 0) r = "no-matching-lane-nodist";
    else if (guid && has_man && md < lh.distance_m - 40) r = "maneuver-before-node";
    else if (guid && has_man) r = "no-matching-lane";
    else r = "no-matching-lane";
    *reason = r;
    snprintf(info, infocap, "guid=%d icon=%u man=%d mdist=%d node=%d lanes=%d marks=0x%x demo=%d "
             "ev=%u side=%u dd=%d du=%u",
             guid ? 1 : 0, (unsigned)icon, man, md, lh.distance_m, lh.lane_count, marks, demo ? 1 : 0,
             (unsigned)m.turn_event, (unsigned)m.turn_side, (int)m.distance_dec, (unsigned)m.distance_unit);
}

// [ANTI-FLICKER SETTLE] Hold a NEW maneuver until it is stable for kSettleMs (iOS sometimes
// flips e.g. Turn right -> Turn left within 40ms = two re-pages = visible flicker) and, if it
// arrived with distance 0, until its distance shows up (seen ~1.8s later; max kDistWaitMs).
// While holding we keep re-asserting the previous frame, so the HUD never goes blank.
bool settle_decide(SettleState &ss, const NaviSnapshot &cur, const NaviSnapshot &prev, long long now_ms)
{
    static const long long kSettleMs = 350, kDistWaitMs = 2500;
    bool hold = false;
    if (cur.turn_event != 0 && prev.turn_event != 0 && !same_maneuver(cur, prev)) {
        if (!ss.pend || !same_maneuver(cur, ss.key) || now_ms < ss.ms) {
            ss.pend = true; ss.key = cur; ss.ms = now_ms;
        }
        long long age = now_ms - ss.ms;
        hold = age < kSettleMs || (cur.distance_dec == 0 && age < kDistWaitMs);
    } else {
        ss.pend = false;
    }
    return hold;
}

bool lane_diff_pred(bool lane_mode, bool was_lane_mode, const NaviSnapshot &cur, const NaviSnapshot &prev)
{
    return (lane_mode || was_lane_mode) &&
        (cur.turn_event != prev.turn_event || cur.distance_dec != prev.distance_dec ||
         cur.turn_side != prev.turn_side || cur.distance_unit != prev.distance_unit);
}

bool vm_diff_pred(bool vm_nav_mode, bool was_vm_nav_mode, const NaviSnapshot &cur, const NaviSnapshot &prev)
{
    return (vm_nav_mode || was_vm_nav_mode) &&
        (cur.turn_event != prev.turn_event ||
         cur.turn_side != prev.turn_side ||
         cur.turn_angle != prev.turn_angle ||
         cur.distance_dec != prev.distance_dec ||
         cur.distance_unit != prev.distance_unit ||
         std::strncmp(cur.road_name, prev.road_name, sizeof(cur.road_name)) != 0);
}

Msg1Fields build_msg1(const NaviSnapshot &cur, uint16_t splim, bool overspeed, bool tick_odd)
{
    Msg1Fields f = {};
    f.icon = snap_icon(cur);   // same mapping as the original inline code in send_one

    // [4.3] never emit unit=0 with a live maneuver. [4.5] clamp distance to
    // uint16 so a far maneuver (>65535) can't wrap to a tiny value.
    int32_t draw = cur.distance_dec;
    if (draw < 0)      draw = 0;
    if (draw > 0xFFFF) draw = 0xFFFF;
    // [NAV-OFF] A frame with no maneuver (turn_event 0 -> icon 0: idle/blank snapshot, or a
    // Vietmap/CarPlay route just switched off) MUST go out as distance unit 0 + value 0 so the
    // cluster HIDES the arrow (forcing unit 1 made it fall back to its default straight glyph).
    if (cur.turn_event == 0) {
        f.distanceValue = 0;
        f.distanceUnit  = 0;
    } else {
        // Live maneuver: unit 1..5 required to draw the arrow; an unknown distance stays
        // unit 1 / value 0 ("0 m") rather than hiding the arrow (on-car verified).
        f.distanceValue = static_cast<uint16_t>(draw);
        f.distanceUnit  = cur.distance_unit ? cur.distance_unit : static_cast<uint8_t>(1);
    }
    // Overspeed blink: khi vượt giới hạn, nháy biển ~1Hz bằng cách paint 0 ở tick lẻ.
    uint16_t painted = splim;
    if (splim && overspeed && tick_odd) painted = 0;
    f.displaySpeedLimit = painted;                                // [VN-PATCH] km/h
    f.displaySpeedUnit  = static_cast<uint8_t>(painted ? 1 : 0);  // [VN-PATCH] 1=km/h, 0=none
    return f;
}

} // namespace hudlogic
