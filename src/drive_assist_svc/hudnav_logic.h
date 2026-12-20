// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Pure glue decisions of the Auto Street/Lane worker (the state machine itself is core/autostreet).
// No dlopen/thread/clock reads. Unit-tested by tools/splim_logic_test.cpp.

#ifndef CPHUD_HUDNAV_LOGIC_H
#define CPHUD_HUDNAV_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#define HUDNAV_READ_FRESH_MS 1100   // a getter value older than this counts as unknown
#define HUDNAV_UPTIME_MIN_MS 30000  // dormant until system uptime >= 30 s (early connect; failures before SETTLED are soft) ...
#define HUDNAV_SETTLED_MS    75000  // before this uptime open/write failures do not count toward giving up
#define HUDNAV_AGE_MIN_MS    5000   // ... and thread age >= 5 s

// Getter value (1..4) is acceptable; others are ignored.
bool hudnav_getter_value_ok(int value);
// Fresh getter value: stored value if stamped (<> 0) and now - stamp <= 1100 ms, else 0 (unknown).
int  hudnav_fresh_cur(int cur, long cur_ms, long now_ms);
// Config value clamp (autostreet 0..2, anything else -> 0).
int  hudnav_sanitize_want(int want);
// Worker is active: feature on, lane hints really pushed (fallback=1), and the method in use (st_mode) matches the wanted one.
bool hudnav_active(int want, int lanes_pushed, int st_mode);
// Dormant while the system has not settled.
bool hudnav_dormant(long now_ms, long thread_start_ms);
// Method 1 ExtSet callback status: ok iff done and either arg is 100 or 236.
bool hudnav_set_cb_ok(bool done, int a, int b);
// Layout v (1..4) in the HUD VBS write.
bool hudnav_layout_valid(int v);
// VBS SetHECCustomizeRequest1 body (yyu): {11, 0x20+(v-1), 0, 0, cookie LE}. false if v invalid.
bool hudnav_vbs_body(int v, uint32_t cookie, uint8_t out[8]);
// VBS reply byte: rc==0 and 5 <= rl <= cap -> rb[4], else -1. ok iff == 100.
int  hudnav_vbs_reply_byte(int rc, uint32_t rl, const uint8_t *rb, size_t cap);
bool hudnav_vbs_ok(int rc, int reply_byte);
// State file "switched base=4 mode=N" (N in 1|2). Format returns chars written (0 on overflow).
size_t hudnav_state_format(char *out, size_t cap, int mode);
// Parse a state line: true iff it starts with "switched base="; *mode = 1|2 from " mode=N", default 2.
bool hudnav_state_parse(const char *line, int *mode);
// Reason text for a write.
const char *hudnav_write_why(int w, bool active);

// Consecutive write failures -> feature disabled for the session (HUDNAV_MAX_FAILS).
#define HUDNAV_MAX_FAILS 3
bool hudnav_write_fail_disable(int consecutive_fails);
// Settings client open attempts (HUDNAV_OPEN_ATTEMPTS failures -> disabled; retry every 30 s before).
#define HUDNAV_OPEN_ATTEMPTS 5
bool hudnav_open_giveup(int attempts);
// Crash-recovery window: after the client opened, the getter must be readable within 20 s.
#define HUDNAV_RECOVER_MS 20000
long hudnav_recover_deadline(long open_ms);
// Resumed from autostreet.state but getter still unreadable (cur==0) strictly after the deadline -> drop state.
bool hudnav_recovery_timed_out(bool resumed, int cur, long now_ms, long deadline_ms);

#endif
