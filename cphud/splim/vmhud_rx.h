// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Vietmap BLE HUD receiver: libbtle_shim.so (inside `bds`) emulates the Vietmap BLE HUD and sends
// one-line UDP datagrams to 127.0.0.1:47654:
//   VMHUD1 link=1 lim=50 cam=100000 spd=0 icon=254 ndist=300 tr=<pct-utf8> st=<street utf8 rest of line>
//   VMHUD1 link=0 lim=0
// Runs ONLY while enabled && source=vietmap.

#ifndef CPHUD_VMHUD_RX_H
#define CPHUD_VMHUD_RX_H

#include <stdint.h>

// Called every engine tick (cheap). active = enabled && source==vietmap. Lazily starts the thread.
void vmhud_rx_tick(bool active);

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

#endif
