// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Host unit test for the pure logic extracted from cphud/splim (vmhud_logic, splim_engine_logic,
// hudnav_logic) + the core/autostreet glue contract. No device, no sockets, no threads.
//
// Build + run (from repo root):
//   mkdir -p build/lt && for f in autostreet splim_config; do cc -std=c99 -Wall -Wextra -Icore -c core/$f.c -o build/lt/$f.o; done && \
//   c++ -std=c++11 -Wall -Wextra -Icore -Icphud -Icphud/splim tools/splim_logic_test.cpp \
//       cphud/splim/vmhud_logic.cpp cphud/splim/splim_engine_logic.cpp cphud/splim/hudnav_logic.cpp \
//       build/lt/autostreet.o build/lt/splim_config.o -o build/splim_logic_test && build/splim_logic_test

#include "vmhud_logic.h"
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

static bool parse(const std::string &s, VmhudMsg *m) { return vmhud_parse_datagram(s.data(), s.size(), m); }
static bool ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && strcmp(s + a - b, suf) == 0;
}

// ---------------------------------------------------------------- vmhud
static void test_vmhud()
{
    VmhudMsg m;
    CHECK("vm full line", parse("VMHUD1 link=1 lim=50 cam=100000 spd=0 icon=254 ndist=300 st=Nguyen Trai", &m) &&
          m.link == 1 && m.lim == 50 && m.icon_ok && m.icon == 254 && m.ndist_ok && m.ndist == 300 &&
          strcmp(m.street, "Nguyen Trai") == 0 && m.st_ok && m.turn[0] == 0);
    CHECK("vm link=0 lim=0", parse("VMHUD1 link=0 lim=0", &m) && m.link == 0 && m.lim == 0 && m.ndist == VMHUD_NO_DIST);
    CHECK("vm trailing newline", parse("VMHUD1 link=1 lim=60\n", &m) && m.lim == 60);
    CHECK("vm any field order", parse("VMHUD1 lim=70 ndist=12 link=1", &m) && m.lim == 70 && m.ndist == 12);
    CHECK("vm multiple spaces", parse("VMHUD1   link=1   lim=40", &m) && m.lim == 40);
    CHECK("vm unknown key + bare token ignored", parse("VMHUD1 foo=9 bar link=1 lim=40 zzz=", &m) && m.lim == 40);
    CHECK("vm missing lim rejected", !parse("VMHUD1 link=1", &m));
    CHECK("vm missing link rejected", !parse("VMHUD1 lim=50", &m));
    CHECK("vm link=2 rejected", !parse("VMHUD1 link=2 lim=50", &m));
    CHECK("vm link=-1 rejected", !parse("VMHUD1 link=-1 lim=50", &m));
    CHECK("vm lim=255 ok", parse("VMHUD1 link=1 lim=255", &m) && m.lim == 255);
    CHECK("vm lim=256 rejected", !parse("VMHUD1 link=1 lim=256", &m));
    CHECK("vm lim=-1 rejected", !parse("VMHUD1 link=1 lim=-1", &m));
    CHECK("vm lim=abc rejected", !parse("VMHUD1 link=1 lim=abc", &m));
    CHECK("vm lim=5x rejected", !parse("VMHUD1 link=1 lim=5x", &m));
    CHECK("vm lim empty rejected", !parse("VMHUD1 link=1 lim= icon=1", &m));
    CHECK("vm lim 10 digits rejected", !parse("VMHUD1 link=1 lim=1234567890", &m));
    CHECK("vm lim 000050 ok (<=9 digits)", parse("VMHUD1 link=1 lim=000050", &m) && m.lim == 50);
    CHECK("vm bad icon ignored, still valid", parse("VMHUD1 link=1 lim=50 icon=x", &m) && !m.icon_ok);
    CHECK("vm negative icon", parse("VMHUD1 link=1 lim=50 icon=-3", &m) && m.icon_ok && m.icon == -3);
    CHECK("vm ndist u32 max", parse("VMHUD1 link=1 lim=50 ndist=4294967295", &m) && m.ndist_ok && m.ndist == 0xFFFFFFFFu);
    CHECK("vm ndist overflow ignored", parse("VMHUD1 link=1 lim=50 ndist=4294967296", &m) && !m.ndist_ok && m.ndist == VMHUD_NO_DIST);
    CHECK("vm ndist negative ignored", parse("VMHUD1 link=1 lim=50 ndist=-5", &m) && !m.ndist_ok);

    // datagram-level validation
    CHECK("vm wrong prefix", !parse("VMHUD2 link=1 lim=50", &m));
    CHECK("vm prefix needs space", !parse("VMHUD1link=1 lim=50", &m));
    CHECK("vm too short (7)", !parse("VMHUD1 ", &m));
    CHECK("vm min len 8", !parse("VMHUD1 x", &m));   // length ok but no valid fields
    std::string pad = "VMHUD1 link=1 lim=50 st=";
    std::string l511 = pad + std::string(511 - pad.size(), 'a');
    std::string l512 = pad + std::string(512 - pad.size(), 'a');
    CHECK("vm len 511 accepted", l511.size() == 511 && parse(l511, &m) && strlen(m.street) == 159);
    CHECK("vm len 512 rejected", l512.size() == 512 && !parse(l512, &m));

    // street: rest of line, CR/LF stripped, control chars -> space, UTF-8 safe truncation
    CHECK("vm st rest of line incl. spaces/equals", parse("VMHUD1 link=1 lim=50 st=A B=C lim=99", &m) &&
          strcmp(m.street, "A B=C lim=99") == 0 && m.lim == 50);
    CHECK("vm st trailing CRLF stripped", parse("VMHUD1 link=1 lim=50 st=Le Loi\r\n", &m) && strcmp(m.street, "Le Loi") == 0);
    CHECK("vm st control char -> space", parse("VMHUD1 link=1 lim=50 st=a\tb", &m) && strcmp(m.street, "a b") == 0);
    CHECK("vm st empty", parse("VMHUD1 link=1 lim=50 st=", &m) && m.st_ok && m.street[0] == 0);
    CHECK("vm st utf8 kept", parse("VMHUD1 link=1 lim=50 st=\xC4\x90\xC6\xB0\xE1\xBB\x9Dng", &m) && strcmp(m.street, "\xC4\x90\xC6\xB0\xE1\xBB\x9Dng") == 0);
    {
        std::string s = "VMHUD1 link=1 lim=50 st=" + std::string(158, 'a') + "\xC3\xA9";   // 160 bytes of street
        CHECK("vm st utf8 not split at cap", parse(s, &m) && strlen(m.street) == 158 &&
              (static_cast<unsigned char>(m.street[157])) == 'a');
        std::string s2 = "VMHUD1 link=1 lim=50 st=" + std::string(300, 'b');
        CHECK("vm st ascii cap 159", parse(s2, &m) && strlen(m.street) == 159);
    }

    // turn: percent-decoded utf8
    CHECK("vm tr pct decode", parse("VMHUD1 link=1 lim=50 tr=Re%20phai", &m) && m.tr_ok && strcmp(m.turn, "Re phai") == 0);
    CHECK("vm tr pct utf8", parse("VMHUD1 link=1 lim=50 tr=%C3%A9", &m) && strcmp(m.turn, "\xC3\xA9") == 0);
    CHECK("vm tr bad hex literal", parse("VMHUD1 link=1 lim=50 tr=a%zzb", &m) && strcmp(m.turn, "a%zzb") == 0);
    CHECK("vm tr control stripped", parse("VMHUD1 link=1 lim=50 tr=a%0Ab%00c", &m) && strcmp(m.turn, "abc") == 0);
    CHECK("vm tr pct at very end", parse("VMHUD1 link=1 lim=50 tr=%41", &m) && strcmp(m.turn, "A") == 0);
    CHECK("vm tr cap 63", parse(("VMHUD1 link=1 lim=50 tr=" + std::string(100, 'c')), &m) && strlen(m.turn) == 63);
    {
        std::string s = "VMHUD1 link=1 lim=50 tr=" + std::string(62, 'a') + "%C3%A9";   // 62 + 2-byte char
        CHECK("vm tr utf8 not split at cap", parse(s, &m) && strlen(m.turn) == 62);
    }
    CHECK("vm tr then st", parse("VMHUD1 link=1 lim=50 tr=Left st=Main St", &m) && strcmp(m.turn, "Left") == 0 && strcmp(m.street, "Main St") == 0);

    // helpers
    CHECK("vm has_nav none", parse("VMHUD1 link=1 lim=50", &m) && !vmhud_has_nav(&m));
    CHECK("vm has_nav dist", parse("VMHUD1 link=1 lim=50 ndist=0", &m) && vmhud_has_nav(&m));
    CHECK("vm has_nav turn", parse("VMHUD1 link=1 lim=50 tr=x", &m) && vmhud_has_nav(&m));
    CHECK("vm has_nav street", parse("VMHUD1 link=1 lim=50 st=x", &m) && vmhud_has_nav(&m));
    CHECK("vm age none", vmhud_age_s(0, 99999) == -1);
    CHECK("vm age 0", vmhud_age_s(1000, 1999) == 0);
    CHECK("vm age 3", vmhud_age_s(1000, 4500) == 3);
    CHECK("vm age clock backwards", vmhud_age_s(5000, 4000) == 0);
    CHECK("vm nav fresh 5000", vmhud_nav_fresh(1, 1000, 6000));
    CHECK("vm nav stale 5001", !vmhud_nav_fresh(1, 1000, 6001));
    CHECK("vm nav invalid", !vmhud_nav_fresh(0, 1000, 1001));
    CHECK("vm nav future stamp", !vmhud_nav_fresh(1, 2000, 1000));
}

// ---------------------------------------------------------------- engine
static void test_engine()
{
    // atomic packing
    CHECK("pack ts+limit", splim_pack_value(50, 12345) == ((123u << 8) | 50u));
    CHECK("pack limit masked 0xFF", splim_pack_value(300, 0) == 44u);
    CHECK("pack ts wraps 24 bit", splim_ts10(static_cast<long>(0x1000000u) * 100) == 0u);
    CHECK("pack over true", splim_pack_over(true, 1000) == ((10u << 8) | 1u));
    CHECK("pack over false", splim_pack_over(false, 1000) == (10u << 8));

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

    // overspeed flag
    uint32_t ov = splim_pack_over(true, T);
    CHECK("over fresh", splim_over_fresh(ov, T));
    CHECK("over 1.9 s fresh", splim_over_fresh(ov, T + 1900));
    CHECK("over 2.0 s stale", !splim_over_fresh(ov, T + 2000));
    CHECK("over flag clear", !splim_over_fresh(splim_pack_over(false, T), T));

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
    CHECK("demo keeps engine alive", !splim_fully_disabled(false, 2));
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

    // lane hold: slow unlimited, chain 3 s grace
    CHECK("hold slow unlimited", splim_hold_allowed(false, 1000000, 0));
    CHECK("hold chain 3.0 s ok", splim_hold_allowed(true, 13000, 10000));
    CHECK("hold chain 3.001 s dropped", !splim_hold_allowed(true, 13001, 10000));
    CHECK("hold reason chain", strcmp(splim_hold_reason(true), "chain") == 0);
    CHECK("hold reason slow", strcmp(splim_hold_reason(false), "slow") == 0);

    // overspeed decision
    CHECK("overspeed yes", splim_overspeed_decision(true, 50, 51));
    CHECK("overspeed equal no", !splim_overspeed_decision(true, 50, 50));
    CHECK("overspeed below no", !splim_overspeed_decision(true, 50, 40));
    CHECK("overspeed no CAN (-1)", !splim_overspeed_decision(true, 50, -1));
    CHECK("overspeed CAN 0", !splim_overspeed_decision(true, 50, 0));
    CHECK("overspeed shown 0 (hidden sign)", !splim_overspeed_decision(true, 0, 80));
    CHECK("overspeed shown 4", !splim_overspeed_decision(true, 4, 80));
    CHECK("overspeed shown 5", splim_overspeed_decision(true, 5, 6));
    CHECK("overspeed shown 200", splim_overspeed_decision(true, 200, 201));
    CHECK("overspeed shown 201", !splim_overspeed_decision(true, 201, 250));
    CHECK("overspeed disabled", !splim_overspeed_decision(false, 50, 90));

    // ctl listener
    {
        char b1[] = "GET /splimd?enabled=0 HTTP/1.1\r\nHost: x\r\n";
        splim_ctl_first_line(b1);
        CHECK("ctl first line cut at CRLF", strcmp(b1, "GET /splimd?enabled=0 HTTP/1.1") == 0);
        char b2[] = "no newline";
        splim_ctl_first_line(b2);
        CHECK("ctl first line untouched", strcmp(b2, "no newline") == 0);
    }
    struct Q { const char *name, *req; SplimConfig cur; bool changed; SplimConfig want; };
    const SplimConfig D = {1, 0, 1, 0};
    const Q qs[] = {
        {"enabled=0",            "GET /splimd?enabled=0 HTTP/1.1", D, true,  {0, 0, 1, 0}},
        {"enabled=1 no-op",      "GET /splimd?enabled=1 HTTP/1.1", D, false, {1, 0, 1, 0}},
        {"enabled=7 -> 1",       "GET /splimd?enabled=7 HTTP/1.1", {0, 0, 1, 0}, true, {1, 0, 1, 0}},
        {"toggle",               "GET /splimd?toggle=1 HTTP/1.1", D, true,  {0, 0, 1, 0}},
        {"toggle twice via 2 params", "GET /splimd?enabled=1&toggle=1 HTTP/1.1", D, true, {0, 0, 1, 0}},
        {"source=hkt",           "GET /splimd?source=hkt HTTP/1.1", D, true, {1, SPLIM_SRC_HKT, 1, 0}},
        {"source=vietmap",       "GET /splimd?source=vietmap HTTP/1.1", D, true, {1, SPLIM_SRC_VIETMAP, 1, 0}},
        {"source=waze no-op",    "GET /splimd?source=waze HTTP/1.1", D, false, {1, 0, 1, 0}},
        {"source=bogus ignored", "GET /splimd?source=bogus HTTP/1.1", D, false, {1, 0, 1, 0}},
        {"source=cycle 0->1",    "GET /splimd?source=cycle HTTP/1.1", D, true, {1, 1, 1, 0}},
        {"source=cycle 2->0",    "GET /splimd?source=cycle HTTP/1.1", {1, 2, 1, 0}, true, {1, 0, 1, 0}},
        {"lanes=0",              "GET /splimd?lanes=0 HTTP/1.1", D, true, {1, 0, 0, 0}},
        {"lanes=2",              "GET /splimd?lanes=2 HTTP/1.1", D, true, {1, 0, 2, 0}},
        {"lanes=9 -> 1",         "GET /splimd?lanes=9 HTTP/1.1", {1, 0, 2, 0}, true, {1, 0, 1, 0}},
        {"lanes_toggle 1->2",    "GET /splimd?lanes_toggle=1 HTTP/1.1", D, true, {1, 0, 2, 0}},
        {"lanes_toggle 2->0",    "GET /splimd?lanes_toggle=1 HTTP/1.1", {1, 0, 2, 0}, true, {1, 0, 0, 0}},
        {"lanes_toggle 0->1",    "GET /splimd?lanes_toggle=1 HTTP/1.1", {1, 0, 0, 0}, true, {1, 0, 1, 0}},
        {"autostreet=2",         "GET /splimd?autostreet=2 HTTP/1.1", D, true, {1, 0, 1, 2}},
        {"autostreet=-5 -> 0",   "GET /splimd?autostreet=-5 HTTP/1.1", {1, 0, 1, 2}, true, {1, 0, 1, 0}},
        {"autostreet=9 -> 1",    "GET /splimd?autostreet=9 HTTP/1.1", D, true, {1, 0, 1, 1}},
        {"autostreet_toggle 2->0", "GET /splimd?autostreet_toggle=1 HTTP/1.1", {1, 0, 1, 2}, true, {1, 0, 1, 0}},
        {"autostreet_toggle 0->1", "GET /splimd?autostreet_toggle=1 HTTP/1.1", D, true, {1, 0, 1, 1}},
        {"multi params",         "GET /splimd?enabled=0&source=hkt&lanes=0&autostreet=1 HTTP/1.1", D, true, {0, SPLIM_SRC_HKT, 0, 1}},
        {"status query no-op",   "GET /splimd?status=1 HTTP/1.1", D, false, {1, 0, 1, 0}},
        {"no query string",      "GET /splimd HTTP/1.1", D, false, {1, 0, 1, 0}},
        {"empty request",        "", D, false, {1, 0, 1, 0}},
        {"lanes_toggle is not lanes=", "GET /splimd?lanes_toggle=1&enabled=1 HTTP/1.1", {1, 0, 0, 0}, true, {1, 0, 1, 0}},
    };
    for (size_t i = 0; i < sizeof qs / sizeof qs[0]; i++) {
        SplimConfig out = {-1, -1, -1, -1};
        bool ch = splim_ctl_apply(qs[i].req, &qs[i].cur, &out);
        std::string nm = std::string("ctl ") + qs[i].name;
        CHECK(nm.c_str(), ch == qs[i].changed && out.enabled == qs[i].want.enabled && out.source == qs[i].want.source &&
              out.lanes == qs[i].want.lanes && out.autostreet == qs[i].want.autostreet);
    }
    {
        char rep[320];
        size_t n = splim_ctl_reply(rep, sizeof rep, &D, -1);
        const char *body = "enabled=1;source=waze;lanes=1;autostreet=0;ble=-1";
        char want[320];
        snprintf(want, sizeof want, "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nContent-Type: text/plain\r\n"
                 "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n%s", (int)strlen(body), body);
        CHECK("ctl reply exact format", n == strlen(want) && strcmp(rep, want) == 0);
        SplimConfig c2 = {0, SPLIM_SRC_VIETMAP, 2, 2};
        n = splim_ctl_reply(rep, sizeof rep, &c2, 5);
        CHECK("ctl reply vietmap + ble age", n > 0 && strstr(rep, "\r\n\r\nenabled=0;source=vietmap;lanes=2;autostreet=2;ble=5") != nullptr);
        SplimConfig c3 = {1, SPLIM_SRC_HKT, 0, 1};
        n = splim_ctl_reply(rep, sizeof rep, &c3, 0);
        CHECK("ctl reply hkt", n > 0 && strstr(rep, "source=hkt;lanes=0;autostreet=1;ble=0") != nullptr);
        CHECK("ctl reply content-length matches body", [&] {
            const char *cl = strstr(rep, "Content-Length: "); const char *b = strstr(rep, "\r\n\r\n");
            return cl && b && atoi(cl + 16) == (int)strlen(b + 4);
        }());
        CHECK("ctl reply cap too small -> 0", splim_ctl_reply(rep, 40, &D, -1) == 0);
    }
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
    CHECK("active demo lanes ok", hudnav_active(2, 2, 2));
    CHECK("active method mismatch (still switched by other method)", !hudnav_active(1, 1, 2));
    CHECK("active match", hudnav_active(1, 1, 1));
    CHECK("dormant uptime < 75 s", hudnav_dormant(74999, 0));
    CHECK("dormant thread age < 20 s", hudnav_dormant(75000, 60000));
    CHECK("settled", !hudnav_dormant(75000, 55000));
    CHECK("settled boundary age 20 s", !hudnav_dormant(80000, 60000));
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
    CHECK("startup: dormant until uptime 75 s", hudnav_dormant(74999, 0) && !hudnav_dormant(75000, 0));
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

    // glue contract with core/autostreet: lanes_ready ~1 s after writing 3, immediately if getter already 3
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
    test_vmhud();
    test_engine();
    test_hudnav();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
