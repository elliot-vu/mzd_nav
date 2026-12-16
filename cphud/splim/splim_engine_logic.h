// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure decisions of the speed-limit engine / ctl listener (no threads, sockets, globals, clock reads:
// time and values are parameters). Unit-tested by tools/splim_logic_test.cpp.

#ifndef CPHUD_SPLIM_ENGINE_LOGIC_H
#define CPHUD_SPLIM_ENGINE_LOGIC_H

#include <stddef.h>
#include <stdint.h>
#include "splim_config.h"

#define SPLIM_STALE_TENTHS      80      // reader: published value older than this (100 ms units) = stale
#define SPLIM_LANE_STALE_TENTHS 30      // reader: lane hint older than this = none
#define SPLIM_FIX_TIMEOUT_MS    5000    // fix lost this long -> hide the sign
#define SPLIM_BLINK_ON_MS       5000
#define SPLIM_BLINK_OFF_MS      1000
#define SPLIM_CHAIN_GRACE_MS    3000    // chain-miss grace of a lane hold (slow/stopped hold: no limit)
#define SPLIM_OVER_FRESH_TENTHS 20      // overspeed flag fresh < 2 s

// 100 ms time stamp (24 bits, wraps ~19 d).
uint32_t splim_ts10(long now_ms);
// Atomic value: bits 8..31 time, bits 0..7 limit (limit & 0xFF).
uint32_t splim_pack_value(int limit, long now_ms);
uint32_t splim_pack_over(bool over, long now_ms);
// Reader rule: 0 if not present / v==0 / older than 8 s (wrap-safe) / outside 5..200.
unsigned splim_unpack_limit(bool present, uint32_t v, long now_ms);
// Overspeed flag set and < 2 s old.
bool splim_over_fresh(uint32_t v, long now_ms);
// External (BLE) publish clamp: outside 0..255 -> 0.
int  splim_clamp_external(int limit);
// splim_engine_present(): idx opened, or enabled && source==vietmap.
bool splim_present(bool idx_opened, bool enabled, int source);
// Engine fully disabled (sign + lanes both off).
bool splim_fully_disabled(bool enabled, int lanes);

// Matcher result -> shown value: NONE -> 0, STEADY -> val, BLINK -> val for 5 s then 0 for 1 s.
int  splim_blink_out(int mode, int val, long now_ms);
// Last fix older than 5 s (strictly greater).
bool splim_fix_lost(bool have_fix, long now_ms, long last_fix_ms);

// Source -> idx selection. vietmap matches on the HKT pair for lane gating only.
int         splim_gate_src(int src);
const char *splim_speed_idx_path(int src);   // after gate: hkt -> hkt idx, anything else -> waze idx
const char *splim_lane_idx_path(int src);    // hkt/vietmap -> lanes_hkt, else lanes_waze
// Does the matcher's speed get published? waze/hkt: yes when idx present (value = enabled ? out : 0).
// vietmap: matcher never publishes; only a 0 when disabled. Returns 1 if publish *val.
int  splim_publish_decision(int source, bool enabled, bool have_ix, int out, int *val);

// Lane hint reader freshness (<= 3 s, wrap-safe) and publish condition.
bool splim_lane_hint_fresh(bool have, uint32_t ts10, long now_ms);
bool splim_lane_publish_ok(bool lanes_on, bool have_fix, long now_ms, long last_fix_ms);

// Lane hold: may a held node still be served? trusted heading -> only within 3 s of the last good
// chain lookup; no trusted heading (slow/stopped) -> unlimited.
bool        splim_hold_allowed(bool trust, long now_ms, long hold_ok_ms);
const char *splim_hold_reason(bool trust);   // "chain" | "slow"

// Overspeed: enabled, shown limit in 5..200, CAN speed > 0 and > shown.
bool splim_overspeed_decision(bool enabled, int shown, int can_kmh);

// ctl listener. Keeps only the first line of the request (cut at CR/LF), in place.
void   splim_ctl_first_line(char *buf);
// Applies the query to cur. Returns true iff the result differs from cur (caller stores + writes config);
// *out = result (== cur when nothing changed).
bool   splim_ctl_apply(const char *reqline, const SplimConfig *cur, SplimConfig *out);
// HTTP/1.1 200 reply with body "enabled=..;source=..;lanes=..;autostreet=..;ble=<age>". 0 if cap too small.
size_t splim_ctl_reply(char *out, size_t cap, const SplimConfig *c, int ble_age_s);

#endif
