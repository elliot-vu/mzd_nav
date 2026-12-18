// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure (no socket/thread/global) logic of the Vietmap BLE UDP receiver. Unit-tested by
// btle_svc/test/vmhud_logic_test.cpp. Datagram format: see vmhud_rx.h.

#ifndef BTLE_VMHUD_LOGIC_H
#define BTLE_VMHUD_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#define VMHUD_MAX_LEN 512      // datagram must be < this
#define VMHUD_NO_DIST 0xFFFFFFFFu

struct VmhudMsg {
    bool link_ok, lim_ok;
    long link, lim, icon;
    uint32_t ndist;            // VMHUD_NO_DIST when absent/invalid
    bool icon_ok, ndist_ok;
    char street[160];
    bool st_ok;
    uint8_t lanes[9];         // optional H50 slots, zero when absent
};

// buf must start with "VMHUD1 " and len is its length (< VMHUD_MAX_LEN); buf need not be NUL-terminated
// beyond len. True iff link in {0,1} and lim in 0..255 were present and valid.
bool vmhud_parse_msg(const char *buf, size_t len, VmhudMsg *m);

// Whole-datagram validation (as done by the receiver loop): len >= 8, len < VMHUD_MAX_LEN, prefix
// "VMHUD1 ", then vmhud_parse_msg.
bool vmhud_parse_datagram(const char *buf, size_t len, VmhudMsg *m);

// Age (whole seconds) of the last link=1 datagram, -1 if none.
int  vmhud_age_s(long last_ble_ms, long now_ms);

// Nav snapshot freshness: valid and 0 <= age <= 5000 ms.
bool vmhud_nav_fresh(int valid, long at_ms, long now_ms);

// Whether the datagram carries nav info (distance or street).
bool vmhud_has_nav(const VmhudMsg *m);

#endif
