// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Speed-limit engine (merged from the former splimd daemon + splimctl listener).
// Runs as 2 detached threads inside jciCARPLAY: engine (LDS GPS -> map-match -> limit)
// and ctl (127.0.0.1:47653 HTTP control). No /data_persist/splim file hand-off.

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

// True if the car (CAN) exceeds the shown limit and the flag is fresh (< 2 s).
bool splim_engine_overspeed(void);

// Lane guide hint published by the engine (node ahead with lane data, matching heading).
// Returns true (and fills *out) only if fresh (<= 3 s), the "lanes" setting is on and the idx loaded.
bool lane_engine_get(LaneHint *out);

// Settings as read from config (atomics): autostreet 0|1|2, lanes 0|1|2.
int splim_engine_autostreet(void);
int splim_engine_lanes_mode(void);

#endif
