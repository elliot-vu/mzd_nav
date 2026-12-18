// SPDX-License-Identifier: AGPL-3.0-or-later
//
// btle_svc pure logic: Vietmap BLE -> NaviSnapshot.
#ifndef BTLE_VM_LOGIC_H
#define BTLE_VM_LOGIC_H

#include <stddef.h>
#include <stdint.h>
#include <string>

#include "../navigation_hud_svc/hud_logic.h"   // NaviSnapshot (data contract)
#include "vmhud_rx.h"                          // VmhudNav (plain struct)

namespace hudlogic {

// Vietmap
void utf8_tolower(const char *src, char *dst, size_t dst_sz);
void vm_map_turn(const char *turn, uint32_t *ev, uint32_t *side, int32_t *angle);
void vm_map_h50_icon(int icon, uint32_t *ev, uint32_t *side, int32_t *angle);
bool vm_build_snap(const VmhudNav &vn, NaviSnapshot *out);

// Push plan for source `vietmap`: NAV is independent of the speed source; the LIMIT only when limit_gate
// (enabled && source=vietmap). demo (alertdemo) overrides the BLE limit only when limit_gate.
struct VmPlan {
    bool     want;        // source must be active (nav present, or gated limit != 0)
    bool     send_limit;  // true -> "&limit=N"; false -> "&clear=limit" (never publish an empty limit: it would hide splim)
    unsigned limit;
};
VmPlan vm_plan(bool nav_ok, bool limit_gate, bool demo, int ble_limit);
std::string vm_limit_part(const VmPlan &p);

} // namespace hudlogic

#endif
