// SPDX-License-Identifier: AGPL-3.0-or-later
// Chime OEM khi vượt tốc: com.jci.audiosettings::BLM_BeepPlay(2) qua HMI bus (fire-and-forget).
#ifndef CPHUD_SPLIM_BEEP_H
#define CPHUD_SPLIM_BEEP_H
#include "splim_types.h"
void splim_beep_overspeed(SplimLog log);
#endif
