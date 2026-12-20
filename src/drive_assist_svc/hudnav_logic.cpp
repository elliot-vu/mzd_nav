// SPDX-License-Identifier: AGPL-3.0-or-later
// Pure Auto Street/Lane glue decisions. See hudnav_logic.h.

#include "hudnav_logic.h"
#include "autostreet.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool hudnav_getter_value_ok(int value) { return value >= 1 && value <= 4; }

int hudnav_fresh_cur(int cur, long cur_ms, long now_ms)
{
    return (cur_ms != 0 && now_ms - cur_ms <= HUDNAV_READ_FRESH_MS) ? cur : 0;
}

int hudnav_sanitize_want(int want) { return (want < 0 || want > 2) ? 0 : want; }

bool hudnav_active(int want, int lanes_pushed, int st_mode)
{
    return want != 0 && lanes_pushed != 0 && st_mode == want;
}

bool hudnav_dormant(long now_ms, long thread_start_ms)
{
    return now_ms < HUDNAV_UPTIME_MIN_MS || now_ms - thread_start_ms < HUDNAV_AGE_MIN_MS;
}

bool hudnav_set_cb_ok(bool done, int a, int b)
{
    return done && (a == 100 || a == 236 || b == 100 || b == 236);
}

bool hudnav_layout_valid(int v) { return v >= 1 && v <= 4; }

bool hudnav_vbs_body(int v, uint32_t ck, uint8_t out[8])
{
    if (!hudnav_layout_valid(v)) return false;
    out[0] = 11; out[1] = static_cast<uint8_t>(0x20 + (v - 1)); out[2] = 0; out[3] = 0;
    out[4] = static_cast<uint8_t>(ck); out[5] = static_cast<uint8_t>(ck >> 8);
    out[6] = static_cast<uint8_t>(ck >> 16); out[7] = static_cast<uint8_t>(ck >> 24);
    return true;
}

int hudnav_vbs_reply_byte(int rc, uint32_t rl, const uint8_t *rb, size_t cap)
{
    return (rc == 0 && rl >= 5 && rl <= cap) ? rb[4] : -1;
}

bool hudnav_vbs_ok(int rc, int reply_byte) { return rc == 0 && reply_byte == 100; }

size_t hudnav_state_format(char *out, size_t cap, int mode)
{
    int n = snprintf(out, cap, "switched base=4 mode=%d\n", mode);
    return (n > 0 && static_cast<size_t>(n) < cap) ? static_cast<size_t>(n) : 0;
}

bool hudnav_state_parse(const char *line, int *mode)
{
    *mode = 2;
    if (strncmp(line, "switched base=", 14) != 0) return false;
    const char *m = strstr(line, " mode=");
    if (m) { int mv = atoi(m + 6); if (mv == 1 || mv == 2) *mode = mv; }
    return true;
}

const char *hudnav_write_why(int w, bool active)
{
    return w == AS_LANE ? "lane hint" : (active ? "hint ended" : "disabled");
}

bool hudnav_write_fail_disable(int fails) { return fails >= HUDNAV_MAX_FAILS; }

bool hudnav_open_giveup(int attempts) { return attempts >= HUDNAV_OPEN_ATTEMPTS; }

long hudnav_recover_deadline(long open_ms) { return open_ms + HUDNAV_RECOVER_MS; }

bool hudnav_recovery_timed_out(bool resumed, int cur, long now_ms, long deadline_ms)
{
    return resumed && cur == 0 && now_ms > deadline_ms;
}
