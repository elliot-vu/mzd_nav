// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure (no OEM / D-Bus / thread / global) HUD WIRE logic of navigation_hud_svc, unit-tested on a host
// (tools/hud_logic_test.cpp). NaviSnapshot is also the data contract used by the .so (Vietmap -> nav) and
// drive_assist_svc (CarPlay maneuver from GET /hud/snapshot). C++11, no std::chrono, old string ABI.

#ifndef NAVHUD_HUD_LOGIC_H
#define NAVHUD_HUD_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#include "lane_index.h"   // LaneHint, LANE_MAN_*

namespace hudlogic {

// === Mazda HUD turn-icon enum =================================
enum MazdaIcon : uint8_t {
    HUD_STRAIGHT          = 1,
    HUD_LEFT              = 2,
    HUD_RIGHT             = 3,
    HUD_SLIGHT_LEFT       = 4,
    HUD_SLIGHT_RIGHT      = 5,
    HUD_OFF_RAMP_RIGHT    = 7,
    HUD_DESTINATION       = 8,
    HUD_SHARP_RIGHT       = 9,
    HUD_U_TURN_RIGHT      = 10,
    HUD_SHARP_LEFT        = 11,
    HUD_FLAG              = 12,
    HUD_U_TURN_LEFT       = 13,
    HUD_FORK_RIGHT        = 14,
    HUD_FORK_LEFT         = 15,
    HUD_MERGE_LEFT        = 16,
    HUD_MERGE_RIGHT       = 17,
    HUD_OFF_RAMP_LEFT     = 30,
    HUD_DESTINATION_LEFT  = 33,
    HUD_DESTINATION_RIGHT = 34,
    HUD_FLAG_LEFT         = 35,
    HUD_FLAG_RIGHT        = 36,
};

// kTurnIcons[android_turn_event][side_index]; side_index 0=LEFT 1=RIGHT 2=UNSPECIFIED/STRAIGHT.
extern const uint8_t kTurnIcons[20][3];

uint8_t roundabout_icon(int32_t degrees, int32_t side_index_lr);

// === Snapshot =================================================
struct NaviSnapshot {
    // [VN-PATCH] Buffer 256 to fit long Vietnamese street names (each VN
    // char with diacritic = 2-3 bytes in UTF-8).
    char     road_name[256];     // NUL-terminated UTF-8
    uint32_t turn_side;          // proto TURN_SIDE: 1=L, 2=R, 3=U
    uint32_t turn_event;         // proto TURN_EVENT: 0..19 sparse
    int32_t  turn_angle;         // degrees, signed
    int32_t  turn_number;        // maneuver / exit number
    int32_t  distance_dec;       // value * 10 (one decimal place)
    uint8_t  distance_unit;      // ALREADY mapped to Mazda enum
    int32_t  time_until;         // seconds — ETA to next maneuver
};

// UTF-8 -> HUD-renderable UTF-8 (3-byte VN chars -> 2-byte/ASCII, others '?'). Always NUL-terminates.
size_t normalize_vn(const char *src, char *dst, size_t dst_sz);

int      snap_dist_m(const NaviSnapshot &s);
int      lane_dist_m(const NaviSnapshot &s);
uint32_t snap_icon(const NaviSnapshot &cur);
bool     same_maneuver(const NaviSnapshot &a, const NaviSnapshot &b);

// === Lane guide decision (which lanes to mark vs. the guidance arrow) ===
// Maneuver icon (MazdaIcon) -> lane direction class (LANE_MAN_*), -1 = no lane meaning.
int lane_man_from_icon(uint32_t icon);
// Roundabout exit angle (iAP2 degrees: 0 = straight ahead, + = right, any multiple of 360 added) -> LANE_MAN_*:
// under 45 straight, 45..150 to a side = that side, beyond 150 (going back) = left.
int lane_man_from_roundabout(int32_t degrees);

// Guidance = the WINNING nav (carplay / vietmap) shows a maneuver glyph (snap_icon != 0).
struct LaneGuide {
    bool present;
    int  man;       // LANE_MAN_* or -1 (unmapped, e.g. arrival -> straight lanes)
    int  mdist;     // metres to the maneuver, -1 unknown
    uint32_t icon;
    int  tol;       // |mdist - node| tolerance in metres (LANE_MAN_TOL_M / _ROUNDED_M), never 0
};
// rounded = source rounds the distance to 100 m steps when >= 100 m (CarPlay Google Maps).
LaneGuide lane_guide_from_nav(bool has_nav, const NaviSnapshot &nav, bool rounded = false);

// Marks (bit i = lane i from the left) for hint `h` against guidance `g`. Idle (no guidance) = lane_marks_for(guid=0).
// *reason = static string (ok-idle, ok-maneuver-lanes, ok-straight-lanes, ok-maneuver-lanes-nodist,
// ok-straight-unmapped-man, maneuver-before-node, no-matching-lane, no-matching-lane-nodist;
// lane_decide_h50 adds ok-maneuver-lanes-h50).
unsigned lane_decide(const LaneHint &h, const LaneGuide &g, const char **reason);

// Vietmap H50 (CMD 05) lanes: h.distance_m = Vietmap's own maneuver distance, -1 unknown; hint_node = distance of
// the drive_assist lane node with the same lane count, -1 unknown; node_same_dirs = its directions also match lane
// by lane.
// Guidance + known own distance -> lane_decide. Guidance without it: unknown maneuver distance -> 0 marks; otherwise
// maneuver lanes ("ok-maneuver-lanes-h50") when the turn is at this junction (maneuver distance near a hint_node
// with node_same_dirs, or within LANE_H50_NEAR_M and not past hint_node).
// Turn at this junction but no lane serves it -> 0 marks ("no-matching-lane"), never the straight lanes.
// Otherwise idle rule (straight if any straight lane, else common turn). 0 marks = caller shows neutral lanes (22).
// Vietmap was seen to send lanes from ~140 m before the junction.
#define LANE_H50_NEAR_M 150
unsigned lane_decide_h50(const LaneHint &h, const LaneGuide &g, int hint_node, bool node_same_dirs, const char **reason);

// Anti-flicker settle state + decision (clock injected as now_ms).
struct SettleState {
    bool         pend;
    NaviSnapshot key;
    long long    ms;
};
bool settle_decide(SettleState &ss, const NaviSnapshot &cur, const NaviSnapshot &prev, long long now_ms);

// send_one repaint predicates.
bool lane_diff_pred(bool lane_mode, bool was_lane_mode, const NaviSnapshot &cur, const NaviSnapshot &prev);
bool vm_diff_pred(bool vm_nav_mode, bool was_vm_nav_mode, const NaviSnapshot &cur, const NaviSnapshot &prev);

// Msg1 (SetHUDDisplayMsgReq) field computation of send_one (excluding text_ID3 = sync_bit).
struct Msg1Fields {
    uint32_t icon;               // MazdaIcon (0 = no glyph)
    uint16_t distanceValue;
    uint8_t  distanceUnit;
    uint16_t displaySpeedLimit;  // km/h painted (0 hides the sign)
    uint8_t  displaySpeedUnit;   // 1=km/h, 0=none
};
Msg1Fields build_msg1(const NaviSnapshot &cur, uint16_t splim);

} // namespace hudlogic

#endif
