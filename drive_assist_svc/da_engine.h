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

// True once a valid speed index was opened (engine owns the sign from then on), or when
// enabled && source=vietmap. False -> engine idle, no limit shown.
bool splim_engine_present(void);

// Current limit to paint in km/h: 0 if disabled / no fix / stale (> 8 s) / outside 5..200.
// alertdemo (usercfg) -> 10 (HUD speed-alert demo).
uint16_t splim_engine_limit(void);

// Lane hint published by the engine (node ahead with lane data, matching heading).
// Returns true (and fills *out) only if fresh (<= 3 s), the "lanes" setting is on and the idx loaded.
bool lane_engine_get(LaneHint *out);

// Settings (atomics): autostreet 0|1|2, lanes 0|1.
int splim_engine_autostreet(void);
int splim_engine_lanes_mode(void);
// Speed source (SPLIM_SRC_*): vietmap = the .so owns the limit, drive_assist must not activate `splim`.
int splim_engine_source(void);
// Settings: enabled flag.
int splim_engine_enabled(void);

// Health text for GET /health (k=v;k=v, NUL-terminated, <= cap-1 bytes).
void splim_engine_health(char *buf, size_t cap);

#endif
