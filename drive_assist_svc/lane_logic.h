// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Lane-vs-arrow logic of drive_assist_svc (pure, host-tested in tools/hud_logic_test.cpp).
#ifndef DA_LANE_LOGIC_H
#define DA_LANE_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#include "lane_index.h"                           // LaneHint, LANE_MAN_*
#include "../navigation_hud_svc/hud_logic.h"      // NaviSnapshot, snap_icon, lane_dist_m

namespace hudlogic {

// Maneuver icon (MazdaIcon) -> lane direction class, -1 = no lane meaning.
int lane_man_from_icon(uint32_t icon);

// Lane bytes' decision (pure).
void lane_desired_calc(bool guid, const NaviSnapshot &m, const LaneHint &lh,
                       uint8_t out[8], const char **reason, char *info, size_t infocap);


} // namespace hudlogic

#endif
