// SPDX-License-Identifier: AGPL-3.0-or-later
//
// .so (CarPlay) pure logic: CarPlay distance-unit -> HUD distance-unit mapping.
#ifndef CPHUD_CP_LOGIC_H
#define CPHUD_CP_LOGIC_H

#include <stdint.h>

namespace hudlogic {

uint8_t map_distance_unit(uint32_t android_unit);

} // namespace hudlogic

#endif
