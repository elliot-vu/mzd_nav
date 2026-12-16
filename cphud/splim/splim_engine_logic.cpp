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

uint32_t splim_ts10(long now_ms) { return static_cast<uint32_t>(now_ms / 100) & 0xFFFFFFu; }

uint32_t splim_pack_value(int limit, long now_ms)
{
    return (splim_ts10(now_ms) << 8) | static_cast<uint32_t>(limit & 0xFF);
}

uint32_t splim_pack_over(bool over, long now_ms)
{
    return (splim_ts10(now_ms) << 8) | (over ? 1u : 0u);
}

unsigned splim_unpack_limit(bool present, uint32_t v, long now_ms)
{
    if (!present) return 0;
    if (v == 0) return 0;
    uint32_t age = (splim_ts10(now_ms) - (v >> 8)) & 0xFFFFFFu;   // wrap-safe
    if (age > static_cast<uint32_t>(SPLIM_STALE_TENTHS)) return 0;
    unsigned limit = v & 0xFFu;
    if (limit < 5 || limit > 200) return 0;
    return limit;
}

bool splim_over_fresh(uint32_t v, long now_ms)
{
    if (!(v & 1u)) return false;
    return ((splim_ts10(now_ms) - (v >> 8)) & 0xFFFFFFu) < static_cast<uint32_t>(SPLIM_OVER_FRESH_TENTHS);
}

int splim_clamp_external(int limit) { return (limit < 0 || limit > 255) ? 0 : limit; }

bool splim_present(bool idx_opened, bool enabled, int source)
{
    return idx_opened || (enabled && source == SPLIM_SRC_VIETMAP);
}

bool splim_fully_disabled(bool enabled, int lanes) { return !enabled && !lanes; }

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

int splim_gate_src(int src) { return src == SPLIM_SRC_VIETMAP ? SPLIM_SRC_HKT : src; }

const char *splim_speed_idx_path(int src)
{
    return splim_gate_src(src) == SPLIM_SRC_HKT ? kIdxHkt : kIdxWaze;
}

const char *splim_lane_idx_path(int src)
{
    return (src == SPLIM_SRC_HKT || src == SPLIM_SRC_VIETMAP) ? kIdxLanesHkt : kIdxLanesWaze;
}

int splim_publish_decision(int source, bool enabled, bool have_ix, int out, int *val)
{
    if (source == SPLIM_SRC_VIETMAP) {
        if (!enabled) { *val = 0; return 1; }   // BLE (vmhud_rx) owns the value while enabled
        return 0;
    }
    if (have_ix) { *val = enabled ? out : 0; return 1; }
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

bool splim_overspeed_decision(bool enabled, int shown, int can_kmh)
{
    return enabled && shown >= 5 && shown <= 200 && can_kmh > 0 && can_kmh > shown;
}

void splim_ctl_first_line(char *buf)
{
    char *nl = strpbrk(buf, "\r\n");
    if (nl) *nl = 0;
}

bool splim_ctl_apply(const char *reqline, const SplimConfig *cur, SplimConfig *out)
{
    SplimConfig cfg = *cur;
    *out = *cur;
    if (!splim_config_apply_query(reqline, &cfg)) return false;
    if (cfg.enabled == cur->enabled && cfg.source == cur->source && cfg.lanes == cur->lanes &&
        cfg.autostreet == cur->autostreet)
        return false;
    *out = cfg;
    return true;
}

size_t splim_ctl_reply(char *out, size_t cap, const SplimConfig *c, int ble_age_s)
{
    char body[160];
    int bl = snprintf(body, sizeof body, "enabled=%d;source=%s;lanes=%d;autostreet=%d;ble=%d",
                      c->enabled, splim_source_name(c->source), c->lanes, c->autostreet, ble_age_s);
    if (bl < 0 || bl >= static_cast<int>(sizeof body)) bl = 0, body[0] = 0;
    int n = snprintf(out, cap,
        "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nContent-Type: text/plain\r\n"
        "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n%s", bl, body);
    return (n > 0 && static_cast<size_t>(n) < cap) ? static_cast<size_t>(n) : 0;
}
