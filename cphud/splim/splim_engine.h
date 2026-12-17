// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Speed-limit engine. Runs as detached threads inside jciCARPLAY: engine (LDS GPS -> map-match -> limit),
// a callback receiver (127.0.0.1:47653, POST /usercfg-cb only) and a registration thread. User settings are owned by
// the separate `usercfg` program (127.0.0.1:47650, see usercfg/): the .so reads them at start, receives changes as
// callbacks, never writes config.

#ifndef CPHUD_SPLIM_ENGINE_H
#define CPHUD_SPLIM_ENGINE_H

#include <stdint.h>
#include "lane_index.h"

// Spawn the engine thread. Never blocks (all I/O happens on the thread). Idempotent.
void splim_engine_start(void);

// True once a valid speed index was opened (engine owns the sign from then on), or when
// enabled && source=vietmap (OCR publishes via splim_engine_publish_external, no idx needed).
// False -> engine idle, no limit shown.
bool splim_engine_present(void);

// Publish a limit from outside the map-match loop (Vietmap OCR). Same atomic/format as the engine's own.
void splim_engine_publish_external(int limit);

// Current limit to paint in km/h: 0 if disabled / no fix / stale (> 8 s) / outside 5..200.
uint16_t splim_engine_limit(void);

// Lane guide hint published by the engine (node ahead with lane data, matching heading).
// Returns true (and fills *out) only if fresh (<= 3 s), the "lanes" setting is on and the idx loaded.
bool lane_engine_get(LaneHint *out);

// Settings as read from config (atomics): autostreet 0|1|2, lanes 0|1|2.
int splim_engine_autostreet(void);
int splim_engine_lanes_mode(void);

#endif
