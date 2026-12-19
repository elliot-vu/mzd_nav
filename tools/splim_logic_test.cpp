// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Host unit test for the pure logic extracted from drive_assist_svc (splim_engine_logic,
// hudnav_logic) + the src/core/autostreet glue contract. No device, no sockets, no threads.
//
// Build + run (from repo root):
//   mkdir -p build/lt && for f in autostreet splim_config; do cc -std=c99 -Wall -Wextra -Isrc/core -c src/core/$f.c -o build/lt/$f.o; done && \
//   c++ -std=c++11 -Wall -Wextra -Isrc/core tools/splim_logic_test.cpp \
//       src/drive_assist_svc/splim_engine_logic.cpp src/drive_assist_svc/hudnav_logic.cpp \
//       build/lt/autostreet.o build/lt/splim_config.o -o build/splim_logic_test && build/splim_logic_test

#include "splim_engine_logic.h"
#include "hudnav_logic.h"
#include "autostreet.h"
#include "splim_types.h"

#include <stdio.h>
#include <string.h>
#include <string>

static int g_checks = 0, g_fail = 0;

#define CHECK(name, cond) do { \
    g_checks++; \
    if (cond) printf("ok   %s\n", name); \
    else { g_fail++; printf("FAIL %s  (%s:%d: %s)\n", name, __FILE__, __LINE__, #cond); } \
} while (0)

static bool ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && strcmp(s + a - b, suf) == 0;
}

// ---------------------------------------------------------------- engine
static void test_engine()
{
    // atomic packing
    CHECK("pack ts+limit", splim_pack_value(50, 12345) == ((123u << 8) | 50u));
    CHECK("pack limit masked 0xFF", splim_pack_value(300, 0) == 44u);
    CHECK("pack ts wraps 24 bit", splim_ts10(static_cast<long>(0x1000000u) * 100) == 0u);

    // display rule / staleness
    const long T = 100000;
    uint32_t v50 = splim_pack_value(50, T);
    CHECK("limit fresh 50", splim_unpack_limit(true, v50, T) == 50);
    CHECK("limit not present -> 0", splim_unpack_limit(false, v50, T) == 0);
    CHECK("limit raw 0 -> 0", splim_unpack_limit(true, 0, T) == 0);
    CHECK("limit age 8.0 s still shown", splim_unpack_limit(true, v50, T + 8000) == 50);
    CHECK("limit age 8.1 s stale", splim_unpack_limit(true, v50, T + 8100) == 0);
    CHECK("limit 4 hidden", splim_unpack_limit(true, splim_pack_value(4, T), T) == 0);
    CHECK("limit 5 shown", splim_unpack_limit(true, splim_pack_value(5, T), T) == 5);
    CHECK("limit 200 shown", splim_unpack_limit(true, splim_pack_value(200, T), T) == 200);
    CHECK("limit 201 hidden", splim_unpack_limit(true, splim_pack_value(201, T), T) == 0);
    CHECK("limit 255 hidden", splim_unpack_limit(true, splim_pack_value(255, T), T) == 0);
    CHECK("limit 0 hidden", splim_unpack_limit(true, splim_pack_value(0, T), T) == 0);
    {
        long near_wrap = static_cast<long>(0xFFFFFFu) * 100;
        uint32_t v = splim_pack_value(60, near_wrap);
        CHECK("limit wrap-safe age", splim_unpack_limit(true, v, near_wrap + 300) == 60);
        CHECK("limit wrap-safe stale", splim_unpack_limit(true, v, near_wrap + 9000) == 0);
    }
    CHECK("limit stamped in future (age wraps huge) hidden", splim_unpack_limit(true, splim_pack_value(60, T + 5000), T) == 0);

    // external publish clamp
    CHECK("ext -1 -> 0", splim_clamp_external(-1) == 0);
    CHECK("ext 0", splim_clamp_external(0) == 0);
    CHECK("ext 100", splim_clamp_external(100) == 100);
    CHECK("ext 255", splim_clamp_external(255) == 255);
    CHECK("ext 256 -> 0", splim_clamp_external(256) == 0);

    // present / disabled
    CHECK("present idx", splim_present(true, false, 0));
    CHECK("present vietmap enabled w/o idx", splim_present(false, true, SPLIM_SRC_VIETMAP));
    CHECK("not present vietmap disabled", !splim_present(false, false, SPLIM_SRC_VIETMAP));
    CHECK("not present waze w/o idx", !splim_present(false, true, 0));
    CHECK("fully disabled", splim_fully_disabled(false, 0));
    CHECK("lanes keep engine alive", !splim_fully_disabled(false, 1));
    CHECK("enabled keeps engine alive", !splim_fully_disabled(true, 0));

    // blink alternation: 5 s on / 1 s off
    CHECK("blink NONE -> 0", splim_blink_out(SPLIM_MODE_NONE, 50, 0) == 0);
    CHECK("steady -> val", splim_blink_out(SPLIM_MODE_STEADY, 50, 5500) == 50);
    CHECK("blink t=0 on", splim_blink_out(SPLIM_MODE_BLINK, 50, 0) == 50);
    CHECK("blink t=4999 on", splim_blink_out(SPLIM_MODE_BLINK, 50, 4999) == 50);
    CHECK("blink t=5000 off", splim_blink_out(SPLIM_MODE_BLINK, 50, 5000) == 0);
    CHECK("blink t=5999 off", splim_blink_out(SPLIM_MODE_BLINK, 50, 5999) == 0);
    CHECK("blink t=6000 on", splim_blink_out(SPLIM_MODE_BLINK, 50, 6000) == 50);
    CHECK("blink t=123456 -> period", splim_blink_out(SPLIM_MODE_BLINK, 50, 123456) == ((123456 % 6000) < 5000 ? 50 : 0));

    // lost fix
    CHECK("fix lost: no fix yet", !splim_fix_lost(false, 99999, 0));
    CHECK("fix 5.000 s ok", !splim_fix_lost(true, 15000, 10000));
    CHECK("fix 5.001 s lost", splim_fix_lost(true, 15001, 10000));

    // source -> idx selection
    CHECK("gate waze", splim_gate_src(0) == 0);
    CHECK("gate hkt", splim_gate_src(SPLIM_SRC_HKT) == SPLIM_SRC_HKT);
    CHECK("gate vietmap -> hkt", splim_gate_src(SPLIM_SRC_VIETMAP) == SPLIM_SRC_HKT);
    CHECK("speed path waze", ends_with(splim_speed_idx_path(0), "/vn_speed_waze.idx"));
    CHECK("speed path hkt", ends_with(splim_speed_idx_path(SPLIM_SRC_HKT), "/vn_speed_hkt.idx"));
    CHECK("speed path vietmap uses hkt", ends_with(splim_speed_idx_path(SPLIM_SRC_VIETMAP), "/vn_speed_hkt.idx"));
    CHECK("lane path waze", ends_with(splim_lane_idx_path(0), "/vn_lanes_waze.idx"));
    CHECK("lane path hkt", ends_with(splim_lane_idx_path(SPLIM_SRC_HKT), "/vn_lanes_hkt.idx"));
    CHECK("lane path vietmap uses hkt", ends_with(splim_lane_idx_path(SPLIM_SRC_VIETMAP), "/vn_lanes_hkt.idx"));
    CHECK("idx paths under /data_persist/splimd", strncmp(splim_speed_idx_path(0), "/data_persist/splimd/", 21) == 0);

    // matcher publish decision
    int pv = -1;
    CHECK("pub waze steady", splim_publish_decision(0, true, true, 40, &pv) == 1 && pv == 40);
    CHECK("pub waze blink-off 0", splim_publish_decision(0, true, true, 0, &pv) == 1 && pv == 0);
    CHECK("pub hkt", splim_publish_decision(SPLIM_SRC_HKT, true, true, 60, &pv) == 1 && pv == 60);
    pv = -1;
    CHECK("pub waze disabled -> 0", splim_publish_decision(0, false, true, 40, &pv) == 1 && pv == 0);
    pv = -1;
    CHECK("pub waze no idx -> none", splim_publish_decision(0, true, false, 40, &pv) == 0 && pv == -1);
    CHECK("pub vietmap enabled never publishes matcher speed", splim_publish_decision(SPLIM_SRC_VIETMAP, true, true, 40, &pv) == 0 && pv == -1);
    CHECK("pub vietmap enabled no idx none", splim_publish_decision(SPLIM_SRC_VIETMAP, true, false, 40, &pv) == 0);
    CHECK("pub vietmap disabled -> 0 (even w/o idx)", splim_publish_decision(SPLIM_SRC_VIETMAP, false, false, 40, &pv) == 1 && pv == 0);

    // lane hint staleness
    const long L = 50000;
    uint32_t ts = splim_ts10(L);
    CHECK("lane hint fresh", splim_lane_hint_fresh(true, ts, L));
    CHECK("lane hint 3.0 s fresh", splim_lane_hint_fresh(true, ts, L + 3000));
    CHECK("lane hint 3.1 s stale", !splim_lane_hint_fresh(true, ts, L + 3100));
    CHECK("lane hint none", !splim_lane_hint_fresh(false, ts, L));
    {
        long nw = static_cast<long>(0xFFFFFFu) * 100;
        CHECK("lane hint wrap-safe", splim_lane_hint_fresh(true, splim_ts10(nw), nw + 300));
        CHECK("lane hint wrap-safe stale", !splim_lane_hint_fresh(true, splim_ts10(nw), nw + 3400));
    }
    CHECK("lane publish ok", splim_lane_publish_ok(true, true, 15000, 10000));
    CHECK("lane publish fix 5.001 s old", !splim_lane_publish_ok(true, true, 15001, 10000));
    CHECK("lane publish lanes off", !splim_lane_publish_ok(false, true, 10000, 10000));
    CHECK("lane publish no fix", !splim_lane_publish_ok(true, false, 10000, 10000));

    // lane hold: slow unlimited, chain 6 s grace
    CHECK("hold slow unlimited", splim_hold_allowed(false, 1000000, 0));
    CHECK("hold chain 6.0 s ok", splim_hold_allowed(true, 16000, 10000));
    CHECK("hold chain 6.001 s dropped", !splim_hold_allowed(true, 16001, 10000));
    CHECK("hold reason chain", strcmp(splim_hold_reason(true), "chain") == 0);
    CHECK("hold reason slow", strcmp(splim_hold_reason(false), "slow") == 0);
}

// ---------------------------------------------------------------- hudnav
static void test_hudnav()
{
    CHECK("getter ok 1..4", hudnav_getter_value_ok(1) && hudnav_getter_value_ok(4));
    CHECK("getter 0/5/-1 rejected", !hudnav_getter_value_ok(0) && !hudnav_getter_value_ok(5) && !hudnav_getter_value_ok(-1));
    CHECK("fresh never read", hudnav_fresh_cur(3, 0, 5000) == 0);
    CHECK("fresh 1.1 s ok", hudnav_fresh_cur(3, 1000, 2100) == 3);
    CHECK("fresh 1.101 s stale", hudnav_fresh_cur(3, 1000, 2101) == 0);
    CHECK("want sanitize", hudnav_sanitize_want(-1) == 0 && hudnav_sanitize_want(0) == 0 && hudnav_sanitize_want(1) == 1 &&
          hudnav_sanitize_want(2) == 2 && hudnav_sanitize_want(3) == 0);
    CHECK("active needs feature", !hudnav_active(0, 1, 2));
    CHECK("active needs lanes", !hudnav_active(2, 0, 2));
    CHECK("active method mismatch (still switched by other method)", !hudnav_active(1, 1, 2));
    CHECK("active match", hudnav_active(1, 1, 1));
    CHECK("dormant uptime < 30 s", hudnav_dormant(29999, 0));
    CHECK("dormant thread age < 5 s", hudnav_dormant(75000, 72000));
    CHECK("settled", !hudnav_dormant(75000, 60000));
    CHECK("settled boundary age 5 s", !hudnav_dormant(80000, 75000));
    CHECK("set cb ok 100", hudnav_set_cb_ok(true, 100, 0));
    CHECK("set cb ok 236 in b", hudnav_set_cb_ok(true, 0, 236));
    CHECK("set cb not done", !hudnav_set_cb_ok(false, 100, 100));
    CHECK("set cb other status", !hudnav_set_cb_ok(true, 1, 2));
    uint8_t b[8];
    CHECK("vbs body lane", hudnav_vbs_body(3, 728602000u, b) && b[0] == 11 && b[1] == 0x22 && b[2] == 0 && b[3] == 0 &&
          (b[4] | (b[5] << 8) | (b[6] << 16) | ((uint32_t)b[7] << 24)) == 728602000u);
    CHECK("vbs body street", hudnav_vbs_body(4, 0x01020304u, b) && b[1] == 0x23 && b[4] == 4 && b[5] == 3 && b[6] == 2 && b[7] == 1);
    CHECK("vbs body layout 1", hudnav_vbs_body(1, 0, b) && b[1] == 0x20);
    CHECK("vbs body invalid layout", !hudnav_vbs_body(0, 0, b) && !hudnav_vbs_body(5, 0, b));
    uint8_t rb[32] = {0, 0, 0, 0, 100};
    CHECK("vbs reply byte", hudnav_vbs_reply_byte(0, 5, rb, sizeof rb) == 100);
    CHECK("vbs reply too short", hudnav_vbs_reply_byte(0, 4, rb, sizeof rb) == -1);
    CHECK("vbs reply exceeds buffer", hudnav_vbs_reply_byte(0, 33, rb, sizeof rb) == -1);
    CHECK("vbs reply rc error", hudnav_vbs_reply_byte(-1, 5, rb, sizeof rb) == -1);
    CHECK("vbs ok", hudnav_vbs_ok(0, 100) && !hudnav_vbs_ok(0, 99) && !hudnav_vbs_ok(-1, 100) && !hudnav_vbs_ok(0, -1));
    char ln[64];
    CHECK("state format", hudnav_state_format(ln, sizeof ln, 1) > 0 && strcmp(ln, "switched base=4 mode=1\n") == 0);
    CHECK("state format overflow", hudnav_state_format(ln, 5, 1) == 0);
    int mode = 0;
    CHECK("state parse mode=1", hudnav_state_parse("switched base=4 mode=1\n", &mode) && mode == 1);
    CHECK("state parse mode=2", hudnav_state_parse("switched base=4 mode=2\n", &mode) && mode == 2);
    CHECK("state parse old file -> mode 2", hudnav_state_parse("switched base=4\n", &mode) && mode == 2);
    CHECK("state parse bad mode -> 2", hudnav_state_parse("switched base=4 mode=7\n", &mode) && mode == 2);
    CHECK("state parse garbage", !hudnav_state_parse("hello\n", &mode) && mode == 2);
    CHECK("state parse empty", !hudnav_state_parse("", &mode));
    CHECK("write why lane", strcmp(hudnav_write_why(AS_LANE, true), "lane hint") == 0);
    CHECK("write why ended", strcmp(hudnav_write_why(AS_STREET, true), "hint ended") == 0);
    CHECK("write why disabled", strcmp(hudnav_write_why(AS_STREET, false), "disabled") == 0);

    // startup wait / failure thresholds / recovery timeout
    CHECK("startup: dormant until uptime 30 s", hudnav_dormant(29999, 0) && !hudnav_dormant(30000, 0));
    CHECK("write fails: 2 keep going", !hudnav_write_fail_disable(2));
    CHECK("write fails: 3 consecutive disable (code kMaxFails=3; CLAUDE.md says 5)", hudnav_write_fail_disable(3));
    CHECK("open attempts: 4 retry", !hudnav_open_giveup(4));
    CHECK("open attempts: 5 give up", hudnav_open_giveup(5));
    CHECK("recover deadline = open + 20 s", hudnav_recover_deadline(100000) == 120000);
    CHECK("recovery: unreadable at exactly 20 s keeps waiting", !hudnav_recovery_timed_out(true, 0, 120000, 120000));
    CHECK("recovery: unreadable after 20 s -> drop state", hudnav_recovery_timed_out(true, 0, 120001, 120000));
    CHECK("recovery: getter readable -> keep", !hudnav_recovery_timed_out(true, 4, 130000, 120000));
    CHECK("recovery: not resumed -> n/a", !hudnav_recovery_timed_out(false, 0, 130000, 120000));
    {   // end-to-end with core: resumed state, getter unreadable -> as_reset clears switched
        AutoStreet st; as_init(&st); as_resume(&st, 2);
        int op = 0;
        as_step(&st, 100000, 0, 0, 0, &op);
        CHECK("recovery: unreadable getter asks for read", st.need_read == 1 && st.switched == 1);
        as_reset(&st);
        CHECK("recovery: reset forgets switched", st.switched == 0 && as_step(&st, 130000, 0, 0, 0, &op) == 0);
    }

    // glue contract with src/core/autostreet: lanes_ready ~1 s after writing 3, immediately if getter already 3
    {
        AutoStreet st; as_init(&st);
        int op = 0;
        long t = 100000;
        int w = as_step(&st, t, 1, 1, hudnav_fresh_cur(4, t - 200, t), &op);
        CHECK("as: hint with fresh getter=4 writes 3", w == AS_LANE && op == 1);
        CHECK("as: lanes not ready right after write", !as_lanes_ready(&st, t, 1));
        CHECK("as: not ready at +999", !as_lanes_ready(&st, t + 999, 1));
        CHECK("as: ready at +1000", as_lanes_ready(&st, t + 1000, 1));
        CHECK("as: inactive -> ready", as_lanes_ready(&st, t, 0));
    }
    {
        AutoStreet st; as_init(&st);
        int op = 0;
        long t = 100000;
        int w = as_step(&st, t, 1, 1, 3, &op);
        CHECK("as: getter already 3 -> skip write", w == 0 && st.ev == AS_EV_SKIP);
        CHECK("as: getter already 3 -> ready immediately", as_lanes_ready(&st, t, 1));
    }
    {
        AutoStreet st; as_init(&st);
        int op = 0;
        long t = 100000;
        int w = as_step(&st, t, 1, 1, hudnav_fresh_cur(4, 1000, t), &op);   // stale getter -> unknown
        CHECK("as: stale getter -> need_read, no write", w == 0 && st.need_read == 1);
        w = as_step(&st, t + 50, 1, 1, 4, &op);
        CHECK("as: after forced read writes 3", w == AS_LANE);
    }
    {
        AutoStreet st; as_init(&st); as_set_mode(&st, AS_MODE_SETTINGS);
        int op = 0;
        long t = 100000;
        as_step(&st, t, 1, 1, 4, &op);   // write 3
        CHECK("as mode1: stale echo inside 3 s settle window ignored", as_step(&st, t + 2999, 1, 1, 4, &op) == 0 && st.ev == AS_EV_NONE);
        CHECK("as mode1: echo flips back after settle -> enforce", as_step(&st, t + 3000, 1, 1, 4, &op) == AS_LANE && st.ev == AS_EV_ENFORCE);
    }
    {
        AutoStreet st; as_init(&st);   // mode 2 (HUD direct): settle 2 s, but writes throttled to 3 s
        int op = 0;
        long t = 100000;
        as_step(&st, t, 1, 1, 4, &op);
        CHECK("as mode2: inside 2 s settle window nothing", as_step(&st, t + 1999, 1, 1, 4, &op) == 0);
        CHECK("as mode2: throttle < 3 s", as_step(&st, t + 2500, 1, 1, 4, &op) == 0);
        CHECK("as mode2: enforce at 3 s", as_step(&st, t + 3000, 1, 1, 4, &op) == AS_LANE);
    }
}

int main()
{
    test_engine();
    test_hudnav();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
