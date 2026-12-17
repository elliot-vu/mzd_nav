// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Client of navigation_hud_svc (127.0.0.1:47660) for drive_assist_svc: sources `splim` (speed limit
// of the engine) and `lane` (idle-frame nav fields + lane bytes). The CarPlay arrow/distance used to
// combine lanes with guidance comes from GET /hud/snapshot (no in-process state).
#ifndef DRIVE_ASSIST_DA_CLIENT_H
#define DRIVE_ASSIST_DA_CLIENT_H

// Spawn the client thread (250 ms tick). Idempotent, never blocks.
void da_client_start(void);
#endif
