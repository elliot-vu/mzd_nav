/* Unit test of health_logic (host). */
#include "health_logic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails, checks;
#define CK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
#define CKS(a, b) do { checks++; if (strcmp((a), (b))) { fails++; printf("FAIL line %d: '%s' != '%s'\n", __LINE__, (a), (b)); } } while (0)

int main(void)
{
    char o[512], big[4096];
    long t;
    HlBuf b;
    HlReq rq;
    HlFacts f;
    char note[96];

    /* whitelist */
    CK(hl_svc_index("usercfg") == HL_USERCFG);
    CK(hl_svc_index("carplay") == HL_CARPLAY);
    CK(hl_svc_index("../etc/passwd") == -1 && hl_svc_index("") == -1 && hl_svc_index(NULL) == -1 && hl_svc_index("Usercfg") == -1);
    CK(hl_restart_index("usercfg") == HL_USERCFG && hl_restart_index("btle_svc") == HL_BTLE);
    CK(hl_restart_index("navigation_hud_svc") == HL_NAVHUD && hl_restart_index("drive_assist_svc") == HL_DRIVE);
    CK(hl_restart_index("carplay") == -1 && hl_restart_index("btle_shim") == -1 && hl_restart_index("health_svc") == -1);

    /* /proc parsing */
    CK(hl_parse_stat("123 (usercfg) S 1 123 123 0 -1 4194560 100 0 0 0 5 6 0 0 20 0 3 0 4567 1000 200 18446744073709551615", &t) && t == 4567);
    CK(hl_parse_stat("9 (we ird) (x)) S 1 9 9 0 -1 0 0 0 0 0 1 1 0 0 20 0 1 0 777 1 1 1", &t) && t == 777);
    CK(!hl_parse_stat("garbage", &t) && !hl_parse_stat("1 (a) S 1 2", &t));
    CK(hl_parse_statm_rss_kb("1000 250 10 5 0 100 0", 4) == 1000 && hl_parse_statm_rss_kb("x", 4) == -1);
    CK(hl_uptime_s(500, 100, 20.0) == 15 && hl_uptime_s(5000, 100, 20.0) == 0 && hl_uptime_s(1, 0, 20) == 0);
    CK(hl_cmdline_is("/data_persist/usercfg/usercfg\0", 30, "usercfg"));
    CK(hl_cmdline_is("usercfg\0-x\0", 11, "usercfg"));
    CK(!hl_cmdline_is("/bin/usercfg2\0", 14, "usercfg") && !hl_cmdline_is("/bin/xusercfg\0", 14, "usercfg") && !hl_cmdline_is("", 0, "usercfg"));
    CK(hl_cmdline_is("jciCARPLAY\0", 11, "jciCARPLAY"));
    {
        static const char L[] = "/jci/sm/sm_svclauncher\0-l\0jciCARPLAY\0/jci/carplay/blmjcicarplay.so\0" "0\0-a\0wcp";
        static const char X[] = "/jci/sm/sm_svclauncher\0-l\0jciCARPLAYX\0-a\0wcp";
        static const char E[] = "/jci/sm/sm_svclauncher\0-a\0wcp\0-l";
        static const char O[] = "/jci/sm/sm_svclauncher\0-l\0jciOTHER\0x";
        static const char N[] = "/bin/other\0-l\0jciCARPLAY\0";
        CK(hl_cmdline_is(L, sizeof L - 1, "jciCARPLAY"));
        CK(hl_cmdline_is("/jci/sm/sm_svclauncher\0-l\0jciCARPLAY", 36, "jciCARPLAY"));   /* no trailing NUL */
        CK(!hl_cmdline_is(X, sizeof X - 1, "jciCARPLAY"));
        CK(!hl_cmdline_is(E, sizeof E - 1, "jciCARPLAY"));
        CK(!hl_cmdline_is(O, sizeof O - 1, "jciCARPLAY"));
        CK(!hl_cmdline_is(N, sizeof N - 1, "jciCARPLAY"));
        CK(!hl_cmdline_is("/jci/sm/sm_svclauncher\0-l\0jciCARP", 33, "jciCARPLAY"));      /* truncated */
        CK(!hl_cmdline_is("/jci/sm/sm_svclauncher\0-l", 25, "jciCARPLAY"));
        CK(hl_cmdline_is("/jci/bds/bds\0-interface\0dbus\0-wcp\0", 33, "bds"));
    }

    /* kv + form */
    CK(hl_kv_get("a=1;b=two;c=3", "b", o, sizeof o) && !strcmp(o, "two"));
    CK(hl_kv_get("a=1\nb=2\n", "b", o, sizeof o) && !strcmp(o, "2"));
    CK(!hl_kv_get("ab=1", "a", o, sizeof o) && !hl_kv_get("", "a", o, sizeof o));
    CK(hl_form_get("svc=usercfg&lines=20", "lines", o, sizeof o) == 1 && !strcmp(o, "20"));
    CK(hl_form_get("svc=a/b", "svc", o, sizeof o) == -1 && hl_form_get("svc=", "svc", o, sizeof o) == -1);
    CK(hl_form_get("x=1", "svc", o, sizeof o) == 0 && hl_form_get("svc=toolongvalue", "svc", o, 5) == -1);

    /* tail */
    {
        const char *log = "l1\nl2\nl3\nl4\n";
        CK(hl_tail_lines(log, strlen(log), 2, o, sizeof o) == 2 && !strcmp(o, "l3\nl4"));
        CK(hl_tail_lines(log, strlen(log), 10, o, sizeof o) == 4 && !strcmp(o, "l1\nl2\nl3\nl4"));
        CK(hl_tail_lines("no newline", 10, 3, o, sizeof o) == 1 && !strcmp(o, "no newline"));
        CK(hl_tail_lines(log, strlen(log), 4, o, 7) == 2 && !strcmp(o, "l3\nl4"));      /* drops the oldest that do not fit */
        CK(hl_tail_lines("", 0, 3, o, sizeof o) == 0 && o[0] == 0);
        CK(hl_tail_lines("a\r\nb\r\n", 6, 2, o, sizeof o) == 2 && !strcmp(o, "a\nb"));
        CK(hl_tail_lines("a\n\nb\n", 5, 3, o, sizeof o) == 3 && !strcmp(o, "a\n\nb"));
        memset(big, 'x', 1000); big[1000] = '\n'; big[1001] = 0;
        CK(hl_tail_lines(big, 1001, 1, o, sizeof o) == 1 && strlen(o) == HL_LOG_LINE_MAX);
    }

    /* json */
    hl_buf_init(&b, big, sizeof big);
    hl_buf_jstr(&b, "a\"b\\c\n\x01\xc3\xa9\xff");
    CKS(big, "\"a\\\"b\\\\c\\n\\u0001\xc3\xa9?\"");
    hl_buf_init(&b, big, sizeof big);
    hl_buf_kv_json(&b, "source=hkt;fallback=1;lanes=0116160000000000;x=-2.5;bad key=1;n=007;e=", NULL);
    CKS(big, "{\"source\":\"hkt\",\"fallback\":1,\"lanes\":\"0116160000000000\",\"x\":-2.5,\"n\":\"007\",\"e\":\"\"}");
    hl_buf_init(&b, big, sizeof big);
    hl_buf_kv_json(&b, "a=1\nb=2\nc=3\n", "a,c");
    CKS(big, "{\"a\":1,\"c\":3}");
    hl_buf_init(&b, o, 8);
    hl_buf_raw(&b, "0123456789");
    CK(b.overflow);

    /* state evaluation */
    memset(&f, 0, sizeof f); f.lib_loaded = -1;
    CKS(hl_eval(HL_USERCFG, &f, note, sizeof note), "down");
    f.running = f.count = 1; f.pid = 5; f.probed = 1;
    CKS(hl_eval(HL_USERCFG, &f, note, sizeof note), "ok");
    f.probed = -1;
    CKS(hl_eval(HL_USERCFG, &f, note, sizeof note), "warn"); CKS(note, "no response");
    f.probed = 1; f.count = 2;
    CKS(hl_eval(HL_USERCFG, &f, note, sizeof note), "warn");
    f.count = 1;
    snprintf(f.kv, sizeof f.kv, "source=hkt;speed_idx=0;lane_idx=0");
    CKS(hl_eval(HL_DRIVE, &f, note, sizeof note), "warn"); CKS(note, "speed index missing");
    f.probed = 0; f.lib_loaded = 0;
    CKS(hl_eval(HL_CARPLAY, &f, note, sizeof note), "warn"); CKS(note, "mod not loaded");
    f.lib_loaded = 1;
    CKS(hl_eval(HL_CARPLAY, &f, note, sizeof note), "ok");
    f.flag_off = 1;
    CKS(hl_eval(HL_SHIM, &f, note, sizeof note), "warn");
    f.flag_off = 0; f.lib_loaded = 0;
    CKS(hl_eval(HL_SHIM, &f, note, sizeof note), "warn");
    f.running = 0;
    CKS(hl_eval(HL_SHIM, &f, note, sizeof note), "down");
    CKS(hl_eval(HL_SELF, &f, note, sizeof note), "ok");
    {
        static char js[4096];
        memset(&f, 0, sizeof f); f.running = f.count = 1; f.pid = 42; f.uptime_s = 90; f.rss_kb = 1500; f.probed = 1; f.lib_loaded = -1;
        snprintf(f.kv, sizeof f.kv, "nav_owner=lane;limit_owner=splim;limit=50;secret=x");
        hl_buf_init(&b, js, sizeof js);
        hl_service_json(&b, HL_NAVHUD, &f, "last \"line\"");
        CK(!b.overflow && strstr(js, "\"state\":\"ok\"") && strstr(js, "\"nav_owner\":\"lane\"") && strstr(js, "\"color\":\"green\""));
        CK(strstr(js, "\"restartable\":true") && strstr(js, "\"pid\":42") && strstr(js, "last \\\"line\\\""));
    }

    /* colour, restart tracking, helpers */
    CKS(hl_color("ok"), "green"); CKS(hl_color("warn"), "yellow"); CKS(hl_color("down"), "red");
    {
        HlTrack t; char o[128], note[96]; HlFacts g;
        hl_track_init(&t);
        CK(!hl_track_update(&t, 1, 10, 500, 100, 20, 0, 0));           /* first seen, started 5 s after boot */
        CK(!hl_track_update(&t, 1, 10, 500, 100, 30, 0, 0) && t.restarts == 0 && !hl_track_hold(&t, 30));
        CK(hl_track_update(&t, 1, 11, 4000, 100, 60, 0, 0) && t.restarts == 1 && t.last_restart_s == 60);   /* new pid */
        CK(hl_track_hold(&t, 100) && !hl_track_hold(&t, 60 + HL_RESTART_HOLD_S));
        hl_track_ack(&t, 120);
        CK(!hl_track_hold(&t, 130));
        CK(!hl_track_update(&t, 0, 0, 0, 100, 140, 0, 0));              /* down: not a restart */
        CK(hl_track_update(&t, 1, 12, 14000, 100, 150, 0, 0) && t.restarts == 2 && hl_track_hold(&t, 160));
        hl_track_init(&t);
        CK(!hl_track_update(&t, 1, 5, 100 * (HL_LATE_START_S + 5), 100, 400, 0, 0) && t.restarts == 0);  /* health_svc started at boot: late first start is NOT a restart */
        hl_track_init(&t);
        CK(hl_track_update(&t, 1, 5, 100 * (HL_LATE_START_S + 5), 100, 400, 0, 300) == HL_RS_FIRST_LATE && t.restarts == 1);   /* health restarted at 300; started before us, late */
        hl_track_init(&t);
        CK(!hl_track_update(&t, 1, 5, 100 * 350, 100, 400, 0, 300) && t.restarts == 0);            /* started after us: normal first start */
        hl_track_init(&t);                                         /* on-demand (bds): absent, then appears late -> not counted */
        CK(!hl_track_update(&t, 0, 0, 0, 100, 10, 1, 8) && !hl_track_update(&t, 1, 9, 100 * 200, 100, 210, 1, 8) && t.restarts == 0);
        CK(!hl_track_update(&t, 1, 9, 100 * 200, 100, 220, 1, 8) && hl_track_update(&t, 1, 10, 100 * 300, 100, 310, 1, 8) && t.restarts == 1);  /* real pid change */
        /* boot race: health (8 s) samples at 8.5 s before usercfg (start 8.6 s) exists -> no restart */
        hl_track_init(&t);
        CK(!hl_track_update(&t, 0, 0, 0, 100, 8, 0, 8) && !hl_track_update(&t, 1, 20, 861, 100, 10, 0, 8) && t.restarts == 0);
        /* slow always-on boot start (btle_svc at 30 s) still boot ordering */
        hl_track_init(&t);
        CK(!hl_track_update(&t, 0, 0, 0, 100, 9, 0, 8) && !hl_track_update(&t, 1, 21, 100 * 30, 100, 32, 0, 8) && t.restarts == 0);
        /* real always-on crash while health watching -> counted */
        hl_track_init(&t);
        CK(!hl_track_update(&t, 1, 20, 100 * 9, 100, 20, 0, 8) && !hl_track_update(&t, 0, 0, 0, 100, 300, 0, 8) && hl_track_update(&t, 1, 22, 100 * 305, 100, 310, 0, 8) == HL_RS_WAS_DOWN && t.restarts == 1);
        /* always-on down at first sight (late), restarted later -> counted */
        hl_track_init(&t);
        CK(!hl_track_update(&t, 0, 0, 0, 100, 400, 0, 8) && hl_track_update(&t, 1, 23, 100 * 410, 100, 412, 0, 8) == HL_RS_DOWN_AT_FIRST && t.restarts == 1);
        CK(hl_svc_on_demand(HL_SHIM) && hl_svc_on_demand(HL_CARPLAY) && !hl_svc_on_demand(HL_USERCFG));
        memset(&g, 0, sizeof g); g.running = g.count = 1; g.hold = 1; g.restarts = 2; g.since_restart_s = 30; g.probed = 1;
        CKS(hl_eval(HL_USERCFG, &g, note, sizeof note), "warn"); CK(strstr(note, "restarted 2x"));
        g.hold = 0; snprintf(g.kv, sizeof g.kv, "alertfailed=1");
        CKS(hl_eval(HL_USERCFG, &g, note, sizeof note), "warn");
        g.kv[0] = 0; CKS(hl_eval(HL_USERCFG, &g, note, sizeof note), "ok");
        { char av[16]; snprintf(g.kv, sizeof g.kv, "source=hkt;fallback=1;alertdemo=0;alert=3;alertfailed=0");
          CK(hl_kv_get(g.kv, "alert", av, sizeof av) && !strcmp(av, "3"));   /* alert key not shadowed by alertdemo/alertfailed */
          CKS(hl_eval(HL_USERCFG, &g, note, sizeof note), "ok"); }
        snprintf(g.kv, sizeof g.kv, "snapshot_ok=0");
        CKS(hl_eval(HL_NAVHUD, &g, note, sizeof note), "warn");
        snprintf(g.kv, sizeof g.kv, "source=hkt;speed_idx=1;fix_age_s=30");
        CKS(hl_eval(HL_DRIVE, &g, note, sizeof note), "warn"); CK(strstr(note, "no GPS fix"));
        snprintf(g.kv, sizeof g.kv, "vietmap_active=1;link=1;ble_age_s=9");
        CKS(hl_eval(HL_BTLE, &g, note, sizeof note), "warn");
        snprintf(g.kv, sizeof g.kv, "vietmap_active=0;link=1;ble_age_s=9");   /* warning does not depend on vietmap_active */
        CKS(hl_eval(HL_BTLE, &g, note, sizeof note), "warn");
        snprintf(g.kv, sizeof g.kv, "fallback=0;speed_idx=0");   /* fallback=0 still detects: index warning applies */
        CKS(hl_eval(HL_DRIVE, &g, note, sizeof note), "warn");
        snprintf(g.kv, sizeof g.kv, "vietmap_active=1;link=1;ble_age_s=1");
        CKS(hl_eval(HL_BTLE, &g, note, sizeof note), "ok");
        g.lib_loaded = 1; g.crash = 3; g.kv[0] = 0;
        CKS(hl_eval(HL_SHIM, &g, note, sizeof note), "warn");
        CK(hl_kv_strip_prefix("carplay_a=1;vietmap_b=2;carplay_c=x", "carplay_", o, sizeof o) == 7 && !strcmp(o, "a=1;c=x"));
        snprintf(o, sizeof o, "carplay.a=x.y;b.c=1"); hl_kv_dots_to_us(o); CKS(o, "carplay_a=x.y;b_c=1");
        { char d[64] = "a=1"; CK(hl_kv_append_prefixed(d, sizeof d, "svc=x;b=2;c=3", "so_", "svc") == 14 && !strcmp(d, "a=1;so_b=2;so_c=3"));
          CK(hl_kv_append_prefixed(d, 22, "dd=4;ee=5", "so_", NULL) == 0 || strlen(d) < 22); }
        CK(hl_parse_counter("3\n") == 3 && hl_parse_counter("x") == -1 && hl_parse_counter("99999") == 1000);
    }

    { int st = -1;
      CK(hl_shim_crashes(1, 1, 1, 30, &st) == 0 && st == 1);
      CK(hl_shim_crashes(2, 1, 1, 30, &st) == 1 && st == 1);
      CK(hl_shim_crashes(1, 1, 1, 200, &st) == 1 && st == 0);
      CK(hl_shim_crashes(0, 1, 1, 30, &st) == 0 && st == 0);
      CK(hl_shim_crashes(1, 0, 1, 30, &st) == 1 && st == 0);
      CK(hl_shim_crashes(-1, 1, 1, 30, &st) == -1 && st == 0); }

    /* restart gate */
    CK(hl_restart_gate(1000, 0, 0) == 0);
    CK(hl_restart_gate(1000, 1, 0) == 409);
    CK(hl_restart_gate(5000, 0, 1000) == 429);
    CK(hl_restart_gate(1000 + HL_RESTART_GAP_MS, 0, 1000) == 0);

    /* collector pacing */
    CK(hl_collect_interval(100000, 0) == HL_IDLE_MS);
    CK(hl_collect_interval(100000, 90000) == HL_ACTIVE_MS);
    CK(hl_collect_interval(100000, 100000 - HL_ACTIVE_WINDOW_MS) == HL_ACTIVE_MS);
    CK(hl_collect_interval(100000, 100000 - HL_ACTIVE_WINDOW_MS - 1) == HL_IDLE_MS);

    /* HTTP */
    {
        const char *g = "GET /logs?svc=usercfg&lines=5 HTTP/1.1\r\nHost: x\r\n\r\n";
        const char *p = "POST /restart HTTP/1.1\r\nContent-Length: 12\r\n\r\nsvc=usercfg";
        const char *p2 = "POST /restart HTTP/1.1\r\nContent-Length: 11\r\n\r\nsvc=usercfg";
        CK(hl_http_parse(g, strlen(g), &rq) == HL_HTTP_OK && !strcmp(rq.method, "GET") && !strcmp(rq.path, "/logs") && !strcmp(rq.query, "svc=usercfg&lines=5"));
        CK(hl_http_parse(p, strlen(p), &rq) == HL_HTTP_MORE);
        CK(hl_http_parse(p2, strlen(p2), &rq) == HL_HTTP_OK && !strcmp(rq.body, "svc=usercfg"));
        CK(hl_http_parse("GET /a HTTP/1.1\r\n", 17, &rq) == HL_HTTP_MORE);
        CK(hl_http_parse("GARBAGE\r\n\r\n", 11, &rq) == HL_HTTP_BAD);
        CK(hl_http_parse("POST /r HTTP/1.1\r\nContent-Length: 9999\r\n\r\n", 42, &rq) == HL_HTTP_BAD);
        CK(hl_http_parse("GET x HTTP/1.1\r\n\r\n", 18, &rq) == HL_HTTP_BAD);
        {
            char lp[260];
            memset(lp, 'a', 200); lp[0] = 'G'; lp[1] = 'E'; lp[2] = 'T'; lp[3] = ' '; lp[4] = '/';
            memcpy(lp + 190, " HTTP/1.1\r\n\r\n", 14);
            CK(hl_http_parse(lp, 204, &rq) == HL_HTTP_BAD);
        }
        CK(hl_http_reply(big, sizeof big, 200, "{}") > 0 && strstr(big, "Access-Control-Allow-Origin: *") && strstr(big, "Content-Length: 2"));
        CK(hl_http_reply(big, 20, 200, "{}") == 0);
    }

    /* IO + proc scan on a fake /proc */
    {
        char d[] = "/tmp/hl_test_XXXXXX", pth[300], cmd[1400];
        int pid = 0, n;
        long st = 0, rss = 0;
        CK(mkdtemp(d) != NULL);
        snprintf(cmd, sizeof cmd, "mkdir -p %s/101 %s/202 %s/303 && printf '/x/usercfg\\0' > %s/101/cmdline && printf '/y/usercfg\\0' > %s/202/cmdline && "
                 "printf 'sh\\0' > %s/303/cmdline && echo '101 (usercfg) S 1 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 900 1 1 1' > %s/101/stat && "
                 "echo '202 (usercfg) S 1 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 400 1 1 1' > %s/202/stat && echo '10 25 1 1 0 1 0' > %s/202/statm && "
                 "printf 'aaa libbtle_shim.so\\nbbb\\n' > %s/202/maps", d, d, d, d, d, d, d, d, d, d);
        CK(system(cmd) == 0);
        n = hl_proc_find(d, "usercfg", &pid, &st, &rss, 4);
        CK(n == 2 && pid == 202 && st == 400 && rss == 100);            /* oldest wins */
        CK(hl_proc_find(d, "nothere", &pid, &st, &rss, 4) == 0);
        snprintf(pth, sizeof pth, "%s/202/maps", d);
        CK(hl_file_contains(pth, "libbtle_shim") && !hl_file_contains(pth, "other") && !hl_file_contains("/nonexistent", "x"));
        {
            char tb[16];
            FILE *f2;
            snprintf(pth, sizeof pth, "%s/tail.txt", d);
            f2 = fopen(pth, "w"); fputs("0123456789ABCDEFGHIJ", f2); fclose(f2);
            CK(hl_read_tail(pth, tb, sizeof tb) == 15 && !strcmp(tb, "56789ABCDEFGHIJ"));
            CK(hl_read_file(pth, tb, sizeof tb) == 15 && !strncmp(tb, "0123456789ABCDE", 15));
            CK(hl_read_tail("/nonexistent", tb, sizeof tb) == -1);
        }
        snprintf(cmd, sizeof cmd, "rm -rf %s", d);
        if (system(cmd) != 0) printf("cleanup failed\n");
    }

    printf("health_logic_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
