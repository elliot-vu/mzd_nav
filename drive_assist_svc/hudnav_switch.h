// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Auto Street/Lane: switches the car setting CHudNavigation between 3 (Lane+TBT) while a lane hint
// is active and 4 (Street+TBT) otherwise. See core/autostreet.h for the state machine.
// API: libjcisettings_client.so (lazy dlopen; soft-fail -> feature disabled for the session).

#ifndef CPHUD_HUDNAV_SWITCH_H
#define CPHUD_HUDNAV_SWITCH_H

// Spawn the worker thread (idempotent, never blocks). Feature is dormant unless autostreet=1|2 (1 Settings/registry, 2 HUD direct).
void hudnav_switch_start(void);

// lane client: true when lane bytes may be sent (feature off / API dead / layout 3 confirmed).
bool hudnav_lanes_ready(void);

// Defined by da_client.cpp: the lane source wanted non-zero lane bytes within the last 1.5 s.
bool hud_lanes_wanted(long now_ms);

#endif
