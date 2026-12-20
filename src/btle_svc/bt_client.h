// SPDX-License-Identifier: AGPL-3.0-or-later
//
// btle_svc client of navigation_hud_svc (127.0.0.1:47660): the `vietmap` source (limit + nav).
// NAV always; the LIMIT only while enabled (usercfg settings; Vietmap always has top priority, source/fallback only concern splim); HUD speed-alert demo overrides the limit with 10.
// ONE thread, 250 ms tick. Service down -> silent; once it answers again the source is re-activated and
// re-sent (any failed / 409 request clears `sent_active`). Heartbeat every 2 s keeps the 10 s service lease.

#ifndef BTLE_SVC_BT_CLIENT_H
#define BTLE_SVC_BT_CLIENT_H

// Idempotent; spawns the client thread.
void bt_client_start(void);
// SIGTERM path: stop the thread (deactivates the source so the HUD limit is blanked).
void bt_client_stop(void);

#endif
