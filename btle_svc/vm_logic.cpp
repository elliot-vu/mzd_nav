// SPDX-License-Identifier: AGPL-3.0-or-later
//
// btle_svc pure logic: Vietmap BLE -> nav snapshot (NaviSnapshot of navigation_hud_svc). Unit-tested by
// btle_svc/test/vm_logic_test.cpp.

#include "vm_logic.h"

#include <cstdio>
#include <cstring>

namespace hudlogic {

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
        // 0x17/0x18: car log 2026-12-18 showed Vietmap sends 0x18 ("Right", dist 500, text
        // "Tai vong xuyen, di the..." cut at 28 B so the exit number is lost) for a roundabout
        // whose real exit is LEFT -> plain Left/Right is the entry/circulation tag, NOT the exit
        // direction. Exit unknown -> neutral straight-through glyph instead of a wrong side.
        case 0x17: e = 13; s = 2; a = 0;   break;      // roundaboutLeft (exit unknown)
        case 0x18: e = 13; s = 2; a = 0;   break;      // roundaboutRight (exit unknown)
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


VmPlan vm_plan(bool nav_ok, bool limit_gate, bool demo, int ble_limit)
{
    VmPlan p;
    p.send_limit = limit_gate;
    p.limit = limit_gate ? (demo ? 10u : (ble_limit > 0 ? (unsigned)ble_limit : 0u)) : 0u;
    p.want = nav_ok || (limit_gate && p.limit != 0);
    return p;
}

std::string vm_limit_part(const VmPlan &p)
{
    if (!p.send_limit) return "&clear=limit";
    char lb[24];
    snprintf(lb, sizeof lb, "&limit=%u", p.limit);
    return lb;
}

} // namespace hudlogic
