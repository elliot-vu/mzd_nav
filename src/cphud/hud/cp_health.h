// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Recorder + read-only listener behind GET /health (127.0.0.1:47663) inside jciCARPLAY.
// Note functions are called from OEM threads: each only stores a few scalars under a short mutex / atomics,
// never blocks, never throws. The listener is ONE dedicated thread; any failure there stays silent.
#ifndef CPHUD_CP_HEALTH_H
#define CPHUD_CP_HEALTH_H

#include <stdint.h>

void cp_health_start(void);                       // once, from the library constructor (bind failure -> log once, give up)
void cp_health_note_armed(void);
void cp_health_note_tbt(int entity);              // TurnByTurnEntitySignal
void cp_health_note_session_end(void);
void cp_health_note_msg(uint32_t type);           // 0x8058 guidance / 0x8059 maneuver received
void cp_health_note_next_turn(const char *road, uint32_t side, uint32_t event, int32_t angle, int32_t number);
void cp_health_note_distance(int32_t dist_m, int32_t time_until, int32_t disp, uint32_t unit);
void cp_health_note_flags(int guid, int have_nav);
void cp_health_note_source(int active, long long put_ms);   // client thread, after each sync

#endif
