// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Speed-limit + lane engine of drive_assist_svc: engine thread (LDS GPS -> gps_filter -> map-match -> limit,
// lane lookup/hold/loss logs), usercfg client (GET /settings at start, callbacks on 127.0.0.1:47661).
// User settings are owned by the separate `usercfg` program (127.0.0.1:47650); this process never writes config.

#ifndef DRIVE_ASSIST_DA_ENGINE_H
#define DRIVE_ASSIST_DA_ENGINE_H

#include <stdint.h>
#include <stddef.h>
#include "lane_index.h"

// Spawn the engine thread. Never blocks (all I/O happens on the thread). Idempotent.
void splim_engine_start(void);

// True once a valid speed index was opened. False -> engine idle, no splim limit.
bool splim_engine_present(void);

// Current limit to paint in km/h: 0 if disabled / no fix / stale (> 8 s) / outside 5..200.
// alertdemo (usercfg) -> 10 (HUD speed-alert demo).
uint16_t splim_engine_limit(void);

// Lane hint published by the engine (node ahead with lane data, matching heading).
// Returns true (and fills *out) only if fresh (<= 3 s), and the lane idx loaded (the fallback gate is in da_client).
bool lane_engine_get(LaneHint *out);

// Settings (atomics): autostreet 0|1|2.
int splim_engine_autostreet(void);
// Settings: speed fallback (1 = splim limit shown when Vietmap has none) and the Demo 10 km/h flag.
int splim_engine_fallback(void);
bool splim_engine_alertdemo(void);

// Health text for GET /health (k=v;k=v, NUL-terminated, <= cap-1 bytes).
void splim_engine_health(char *buf, size_t cap);

#endif
