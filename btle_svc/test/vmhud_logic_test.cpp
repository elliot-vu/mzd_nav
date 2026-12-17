// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Host unit test for btle_svc/vmhud_logic (VMHUD1 datagram parser). Run: make vmhud_logic_test
#include "vmhud_logic.h"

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

int main()
{
    test_vmhud();
    printf("\n%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
