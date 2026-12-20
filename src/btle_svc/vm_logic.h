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
void vm_map_h50_icon(int icon, uint32_t *ev, uint32_t *side, int32_t *angle);
bool vm_build_snap(const VmhudNav &vn, NaviSnapshot *out);

// Push plan for source `vietmap`: NAV and the LIMIT are independent of the settings (the secondary-source settings only concern splim/lane).
// demo (alertdemo) overrides the BLE limit with 10. A limit of 0 (none/stale) is never published (clear=limit).
struct VmPlan {
    bool     want;        // source must be active (nav present, or limit != 0)
    bool     send_limit;  // true -> "&limit=N" (N > 0); false -> "&clear=limit" (never publish limit=0)
    unsigned limit;
};
VmPlan vm_plan(bool nav_ok, bool demo, int ble_limit);
std::string vm_limit_part(const VmPlan &p);

} // namespace hudlogic

#endif
