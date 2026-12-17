// SPDX-License-Identifier: AGPL-3.0-or-later
//
// btle_svc pure logic: Vietmap BLE -> NaviSnapshot.
#ifndef BTLE_VM_LOGIC_H
#define BTLE_VM_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#include "../navigation_hud_svc/hud_logic.h"   // NaviSnapshot (data contract)
#include "vmhud_rx.h"                          // VmhudNav (plain struct)

namespace hudlogic {

// Vietmap
void utf8_tolower(const char *src, char *dst, size_t dst_sz);
void vm_map_turn(const char *turn, uint32_t *ev, uint32_t *side, int32_t *angle);
void vm_map_h50_icon(int icon, uint32_t *ev, uint32_t *side, int32_t *angle);
bool vm_build_snap(const VmhudNav &vn, NaviSnapshot *out);

} // namespace hudlogic

#endif
