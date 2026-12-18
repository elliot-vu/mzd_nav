// SPDX-License-Identifier: AGPL-3.0-or-later
//
// btle_svc pure logic: Vietmap BLE -> nav snapshot (NaviSnapshot of navigation_hud_svc). Unit-tested by
// btle_svc/test/vm_logic_test.cpp.

#include "vm_logic.h"
#include "vmhud_logic.h"

#include <cstdio>
#include <cstring>

namespace hudlogic {

// Maps the H50 CMD 0x06 maneuver code to the HUD event, side and angle.
// Side is 1=left, 2=right, 3=straight. Roundabouts use event 13 and side 2.
// Unknown codes and the route-clear code 0x00 map to event 0.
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
    if (!vn.valid || vn.ndist == VMHUD_NO_DIST || vn.icon == 0)
        return false;
    vm_map_h50_icon(vn.icon, &out->turn_event, &out->turn_side, &out->turn_angle);
    if (out->turn_event == 0) {
        // Unknown nonzero H50 code uses the straight glyph.
        out->turn_event = 14;
        out->turn_side  = 3;
    }
    if (vn.ndist < 1000u) {
        out->distance_unit = 1;
        out->distance_dec  = static_cast<int32_t>(vn.ndist * 10u);
    } else {
        uint64_t km10 = (static_cast<uint64_t>(vn.ndist) + 50u) / 100u;
        if (km10 > 0xFFFFu) km10 = 0xFFFFu;
        out->distance_unit = 3;
        out->distance_dec  = static_cast<int32_t>(km10);
    }
    snprintf(out->road_name, sizeof(out->road_name), "%s", vn.street);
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
