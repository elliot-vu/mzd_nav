// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Lane-vs-arrow logic of drive_assist_svc (pure). Code moved verbatim from the former cphud/hud/hud_logic.cpp.

#include "lane_logic.h"

#include <cstdio>
#include <cstring>

namespace hudlogic {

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
// Bytes to show for hint `lh`. guid = CarPlay route active, m = the maneuver currently painted.
// *reason (static string) tells why/what was chosen; info gets a one-line description for the log.
void lane_desired_calc(bool guid, const NaviSnapshot &m, const LaneHint &lh, uint8_t out[8],
                       const char **reason, char *info, size_t infocap)
{
    int md = -1, man = -1;
    bool has_man = false;
    uint32_t icon = 0;
    if (guid) {
        icon = snap_icon(m);
        if (icon != 0) { has_man = true; md = lane_dist_m(m); man = lane_man_from_icon(icon); }
    }
    unsigned marks = lane_marks_for(&lh, guid ? 1 : 0, has_man ? 1 : 0, man, md);
    lane_hud_bytes(lh.lane_count, marks, out);   // marks==0 -> all zero (no wrong info)
    const char *r;
    if (marks != 0) r = !guid ? "ok-idle" : !has_man ? "ok-straight-noman"
                       : (man < 0) ? "ok-straight-unmapped-man"
                       : (md < 0) ? "ok-maneuver-lanes-nodist"
                       : (md >= lh.distance_m - 40 && md <= lh.distance_m + 40 && man >= 0 &&
                          marks != lane_select(lh.dirs, lh.lane_count, LANE_MAN_STRAIGHT))
                         ? "ok-maneuver-lanes" : "ok-straight-lanes";
    else if (guid && has_man && md < 0) r = "no-matching-lane-nodist";
    else if (guid && has_man && md < lh.distance_m - 40) r = "maneuver-before-node";
    else if (guid && has_man) r = "no-matching-lane";
    else r = "no-matching-lane";
    *reason = r;
    snprintf(info, infocap, "guid=%d icon=%u man=%d mdist=%d node=%d lanes=%d marks=0x%x "
             "ev=%u side=%u dd=%d du=%u",
             guid ? 1 : 0, (unsigned)icon, man, md, lh.distance_m, lh.lane_count, marks,
             (unsigned)m.turn_event, (unsigned)m.turn_side, (int)m.distance_dec, (unsigned)m.distance_unit);
}


} // namespace hudlogic
