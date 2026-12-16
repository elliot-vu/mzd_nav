// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure (no OEM / D-Bus / thread / global) HUD logic extracted from hud_send.cpp so it can be
// unit-tested on a host (tools/hud_logic_test.cpp). Behaviour is byte-identical to the original.
// Constraints as for the .so: C++11, no std::chrono, old string ABI.

#ifndef CPHUD_HUD_LOGIC_H
#define CPHUD_HUD_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#include "lane_index.h"            // LaneHint, LANE_MAN_*
#include "../splim/vmhud_rx.h"     // VmhudNav (plain struct)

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
uint8_t map_distance_unit(uint32_t android_unit);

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

int      lane_man_from_icon(uint32_t icon);
int      snap_dist_m(const NaviSnapshot &s);
int      lane_dist_m(const NaviSnapshot &s);
uint32_t snap_icon(const NaviSnapshot &cur);
bool     same_maneuver(const NaviSnapshot &a, const NaviSnapshot &b);

// Lane bytes' decision (pure). demo = lanes mode 2 (was splim_engine_lanes_mode()==2).
void lane_desired_calc(bool guid, const NaviSnapshot &m, const LaneHint &lh, bool demo,
                       uint8_t out[8], const char **reason, char *info, size_t infocap);

// Anti-flicker settle state + decision (clock injected as now_ms).
struct SettleState {
    bool         pend;
    NaviSnapshot key;
    long long    ms;
};
bool settle_decide(SettleState &ss, const NaviSnapshot &cur, const NaviSnapshot &prev, long long now_ms);

// Vietmap
void utf8_tolower(const char *src, char *dst, size_t dst_sz);
void vm_map_turn(const char *turn, uint32_t *ev, uint32_t *side, int32_t *angle);
void vm_map_h50_icon(int icon, uint32_t *ev, uint32_t *side, int32_t *angle);
bool vm_build_snap(const VmhudNav &vn, NaviSnapshot *out);

// send_one repaint predicates.
bool lane_diff_pred(bool lane_mode, bool was_lane_mode, const NaviSnapshot &cur, const NaviSnapshot &prev);
bool vm_diff_pred(bool vm_nav_mode, bool was_vm_nav_mode, const NaviSnapshot &cur, const NaviSnapshot &prev);

// Msg1 (SetHUDDisplayMsgReq) field computation of send_one (excluding text_ID3 = sync_bit).
struct Msg1Fields {
    uint32_t icon;               // MazdaIcon (0 = no glyph)
    uint16_t distanceValue;
    uint8_t  distanceUnit;
    uint16_t displaySpeedLimit;  // km/h painted (0 when blinked off)
    uint8_t  displaySpeedUnit;   // 1=km/h, 0=none
};
// overspeed = splim != 0 && engine overspeed; tick_odd = (g_splim_tick & 1).
Msg1Fields build_msg1(const NaviSnapshot &cur, uint16_t splim, bool overspeed, bool tick_odd);

} // namespace hudlogic

#endif
