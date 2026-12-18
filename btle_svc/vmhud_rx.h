// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Vietmap BLE HUD receiver: libbtle_shim.so (inside `bds`) emulates the Vietmap BLE HUD and sends
// one-line UDP datagrams to 127.0.0.1:47654:
//   VMHUD1 link=1 lim=50 cam=100000 spd=0 icon=254 ndist=300 tr=<pct-utf8> st=<street utf8 rest of line>
//   VMHUD1 link=0 lim=0
// btle_svc always binds the port (link state for /health); only publishes to the HUD while enabled && source=vietmap.

#ifndef BTLE_VMHUD_RX_H
#define BTLE_VMHUD_RX_H

#include <stdint.h>
#include <stddef.h>

// Called every ~250 ms by the btle_svc client loop (cheap). active = receive (bt_client passes true). Lazily starts the thread.
void vmhud_rx_tick(bool active);

// Current Vietmap limit in km/h (0 = none / stale > 8 s / outside 5..200). Fed to navigation_hud_svc as source `vietmap`.
int vmhud_rx_limit(void);

// Age in whole seconds of the last valid link=1 datagram, or -1 if none yet / BLE not active.
int vmhud_rx_age_s(void);

struct VmhudNav {
    int      valid;        // 1 once a link=1 datagram was seen and link is still up
    int      icon;
    uint32_t ndist;        // meters (0xFFFFFFFFu = no distance / inactive)
    char     turn[64];     // utf8, NUL-terminated
    char     street[160];  // utf8, NUL-terminated
    long     at_ms;        // splim_now_ms() of last update
};
// Copies the latest nav fields (mutex protected). Returns true iff valid != 0 and age <= 5000 ms.
bool vmhud_rx_get_nav(VmhudNav *out);

// Appends `;link=..;nav_valid=..;icon=..;ndist=..;turn=..;street=..;nav_age_s=..;turn_event=..;turn_side=..;turn_angle=..` (mapped like the HUD) to a health text (no ';'/newline inside values).
void vmhud_rx_health(char *buf, size_t cap);

#endif
