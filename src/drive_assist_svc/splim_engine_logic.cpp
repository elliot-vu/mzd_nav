// SPDX-License-Identifier: AGPL-3.0-or-later
// Pure engine decisions. See splim_engine_logic.h.

#include "splim_engine_logic.h"
#include "splim_types.h"

#include <stdio.h>
#include <string.h>

#ifndef SPLIM_DIR
#define SPLIM_DIR "/data_persist/splimd"
#endif

namespace {
const char kIdxWaze[]      = SPLIM_DIR "/vn_speed_waze.idx";
const char kIdxHkt[]       = SPLIM_DIR "/vn_speed_hkt.idx";
const char kIdxLanesHkt[]  = SPLIM_DIR "/vn_lanes_hkt.idx";
const char kIdxLanesWaze[] = SPLIM_DIR "/vn_lanes_waze.idx";
}

bool splim_activate_splim(int limit, bool fallback, bool alertdemo)
{
    return limit != 0 && (fallback || alertdemo);
}

int splim_blink_out(int mode, int val, long now_ms)
{
    if (mode == SPLIM_MODE_NONE) return 0;
    if (mode == SPLIM_MODE_STEADY) return val;
    return ((now_ms % (SPLIM_BLINK_ON_MS + SPLIM_BLINK_OFF_MS)) < SPLIM_BLINK_ON_MS) ? val : 0;
}

bool splim_fix_lost(bool have_fix, long now_ms, long last_fix_ms)
{
    return have_fix && (now_ms - last_fix_ms) > static_cast<long>(SPLIM_FIX_TIMEOUT_MS);
}

const char *splim_speed_idx_path(int src)
{
    return src == SPLIM_SRC_HKT ? kIdxHkt : kIdxWaze;
}

const char *splim_lane_idx_path(int src)
{
    return src == SPLIM_SRC_HKT ? kIdxLanesHkt : kIdxLanesWaze;
}

int splim_publish_decision(bool have_ix, int out, int *val)
{
    if (have_ix) { *val = out; return 1; }
    return 0;
}

bool splim_lane_hint_fresh(bool have, uint32_t ts10, long now_ms)
{
    return have && ((splim_ts10(now_ms) - ts10) & 0xFFFFFFu) <= static_cast<uint32_t>(SPLIM_LANE_STALE_TENTHS);
}

bool splim_lane_publish_ok(bool lanes_on, bool have_fix, long now_ms, long last_fix_ms)
{
    return lanes_on && have_fix && (now_ms - last_fix_ms) <= static_cast<long>(SPLIM_FIX_TIMEOUT_MS);
}

bool splim_hold_allowed(bool trust, long now_ms, long hold_ok_ms)
{
    return !trust || now_ms - hold_ok_ms <= static_cast<long>(SPLIM_CHAIN_GRACE_MS);
}

const char *splim_hold_reason(bool trust) { return trust ? "chain" : "slow"; }
