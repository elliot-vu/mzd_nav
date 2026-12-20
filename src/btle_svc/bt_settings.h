// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Settings client of btle_svc: GET /settings from `usercfg` at start + callbacks on 127.0.0.1:47662
// (registered with POST /settings/listen). Exposes only what btle_svc needs: the Vietmap BLE source
// switch and the HUD speed-alert demo flag.

#ifndef BTLE_BT_SETTINGS_H
#define BTLE_BT_SETTINGS_H

// Idempotent, never blocks (spawns threads).
void settings_client_start(void);

// Vietmap really is the active HUD source right now (nav or limit or lanes being pushed); shown as /health vietmap_active.
void settings_set_vm_active(bool on);
// usercfg `alertdemo` (HUD speed-alert demo: 10 km/h)
bool settings_alertdemo(void);

#endif
