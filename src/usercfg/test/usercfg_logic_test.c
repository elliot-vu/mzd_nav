/* Host test cho usercfg/usercfg_logic.c (thuần, không socket). */
#include "usercfg_logic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails, total;
#define CHECK(name, cond) do { total++; if (!(cond)) { fails++; printf("FAIL: %s\n", name); } } while (0)

static UcHttpReq R(const char *m, const char *p) { UcHttpReq r; memset(&r, 0, sizeof r); strcpy(r.method, m); strcpy(r.path, p); return r; }

int main(void)
{
    char buf[256];
    UcSettings s, t, n;
    memset(&s, 0, sizeof s);
    splim_config_read("/nonexistent/x", &s.cfg);
    /* format / parse */
    CHECK("format default", uc_format(buf, sizeof buf, &s) > 0 && !strcmp(buf, "source=hkt;fallback=1;autostreet=0"));
    s.cfg.source = 0; s.cfg.fallback = 0;
    uc_format(buf, sizeof buf, &s);
    CHECK("format waze fallback off", !strcmp(buf, "source=waze;fallback=0;autostreet=0"));
    { char sm[10]; CHECK("format cap small", uc_format(sm, sizeof sm, &s) == -1); }
    CHECK("parse roundtrip", uc_parse(buf, &t) && t.cfg.source == 0 && t.cfg.fallback == 0);
    CHECK("parse ignores unknown/ble/old enabled+lanes", uc_parse("enabled=0;source=waze;fallback=0;lanes=0;autostreet=2;ble=5", &t) && t.cfg.autostreet == 2 && t.cfg.fallback == 0);
    CHECK("parse missing field", !uc_parse("source=waze;fallback=1", &t));
    CHECK("parse missing fallback", !uc_parse("source=waze;autostreet=0", &t));
    CHECK("parse bad fallback", !uc_parse("source=waze;fallback=2;autostreet=0", &t));
    CHECK("parse vietmap source rejected", !uc_parse("source=vietmap;fallback=1;autostreet=0", &t));
    CHECK("parse bad source", !uc_parse("source=x;fallback=1;autostreet=0", &t));
    CHECK("parse bad range", !uc_parse("source=waze;fallback=1;autostreet=3", &t));
    CHECK("parse ignores alertdemo", uc_parse("source=waze;fallback=1;autostreet=0;alertdemo=1", &t) && t.cfg.source == 0 && t.cfg.fallback == 1);
    CHECK("parse ignores bad alertdemo", uc_parse("source=waze;fallback=1;autostreet=0;alertdemo=2", &t));
    CHECK("parse null", !uc_parse(NULL, &t));
    /* update */
    memset(&s, 0, sizeof s); splim_config_read("/nonexistent/x", &s.cfg);
    CHECK("update source", uc_apply_update("source=waze", &s, &n) == 1 && n.cfg.source == 0);
    CHECK("update fallback=0", uc_apply_update("fallback=0", &s, &n) == 1 && n.cfg.fallback == 0 && n.cfg.source == s.cfg.source);
    CHECK("update fallback same -> 0", uc_apply_update("fallback=1", &s, &n) == 0);
    CHECK("update fallback_toggle", uc_apply_update("fallback_toggle=1", &s, &n) == 1 && n.cfg.fallback == 0);
    CHECK("update rejects fallback=2", uc_apply_update("fallback=2", &s, &n) == -1);
    CHECK("update rejects fallback=", uc_apply_update("fallback=", &s, &n) == -1);
    CHECK("update source=vietmap ignored", uc_apply_update("source=vietmap", &s, &n) == 0);
    CHECK("update enabled=0 = unknown key", uc_apply_update("enabled=0", &s, &n) == 0);
    CHECK("update lanes=0 / lanes=2 = unknown key", uc_apply_update("lanes=0", &s, &n) == 0 && uc_apply_update("lanes=2", &s, &n) == 0);
    CHECK("update unknown + real", uc_apply_update("enabled=0&fallback=0", &s, &n) == 1 && n.cfg.fallback == 0);
    CHECK("update rejects alert", uc_apply_update("alert=2", &s, &n) == -1);
    CHECK("update rejects alert mixed", uc_apply_update("fallback=1&alert=2", &s, &n) == -1);
    CHECK("update rejects alertdemo", uc_apply_update("alertdemo=1", &s, &n) == -1);
    CHECK("update empty", uc_apply_update("", &s, &n) == 0);
    /* alert form */
    {
        int a = 0;
        CHECK("alert 1..3", uc_form_alert("alert=1", &a) == 1 && a == 1 && uc_form_alert("alert=3", &a) == 1 && a == 3);
        CHECK("alert 0/4/5/ 2/abc bad", uc_form_alert("alert=0", &a) == -1 && uc_form_alert("alert=4", &a) == -1 && uc_form_alert("alert=5", &a) == -1 &&
              uc_form_alert("alert=%202", &a) == -1 && uc_form_alert("alert=abc", &a) == -1 && uc_form_alert("alert=", &a) == -1);
        CHECK("alert absent", uc_form_alert("x=1", &a) == 0);
        CHECK("alert format", uc_alert_format(buf, sizeof buf, 3, 0) > 0 && !strcmp(buf, "alert=3;alertfailed=0") &&
              uc_alert_format(buf, sizeof buf, 0, 5) > 0 && !strcmp(buf, "alert=0;alertfailed=1"));
    }
    /* form_get */
    CHECK("form_get decode", uc_form_get("a=1&url=http%3A%2F%2Fx+y", "url", buf, sizeof buf) && !strcmp(buf, "http://x y"));
    CHECK("form_get bad %", !uc_form_get("url=%zz", "url", buf, sizeof buf));
    CHECK("form_get missing", !uc_form_get("a=1", "b", buf, sizeof buf));
    /* url */
    {
        int port; char path[UC_PATH_MAX + 1];
        CHECK("url ok", uc_url_parse("http://127.0.0.1:47653/usercfg-cb", &port, path, sizeof path) && port == 47653 && !strcmp(path, "/usercfg-cb"));
        CHECK("url host reject", !uc_url_parse("http://10.0.0.1:80/x", &port, path, sizeof path));
        CHECK("url self port reject", !uc_url_parse("http://127.0.0.1:47650/x", &port, path, sizeof path));
        CHECK("url dotdot reject", !uc_url_parse("http://127.0.0.1:5000/../x", &port, path, sizeof path));
        CHECK("url port 0/70000", !uc_url_parse("http://127.0.0.1:0/x", &port, path, sizeof path) && !uc_url_parse("http://127.0.0.1:70000/x", &port, path, sizeof path));
        CHECK("url bad char", !uc_url_parse("http://127.0.0.1:5000/a b", &port, path, sizeof path));
    }
    /* subscribers */
    {
        UcSubs t2; int i;
        uc_subs_init(&t2);
        CHECK("subs add new", uc_subs_add(&t2, 5000, "/a") == 1 && uc_subs_count(&t2) == 1);
        CHECK("subs dup", uc_subs_add(&t2, 5000, "/a") == 0 && uc_subs_count(&t2) == 1);
        uc_subs_result(&t2, 5000, "/a", 0); uc_subs_result(&t2, 5000, "/a", 0);
        uc_subs_add(&t2, 5000, "/a");   /* duplicate resets fails */
        CHECK("subs dup resets fails", uc_subs_result(&t2, 5000, "/a", 0) == 0 && uc_subs_result(&t2, 5000, "/a", 0) == 0 && uc_subs_result(&t2, 5000, "/a", 0) == 1 && uc_subs_count(&t2) == 0);
        for (i = 0; i < UC_MAX_SUBS; i++) uc_subs_add(&t2, 6000 + i, "/x");
        CHECK("subs full", uc_subs_add(&t2, 7000, "/x") == -1);
        CHECK("subs remove", uc_subs_remove(&t2, 6000, "/x") == 1 && uc_subs_remove(&t2, 6000, "/x") == 0);
        uc_subs_add(&t2, 5001, "/y"); uc_subs_result(&t2, 5001, "/y", 0); uc_subs_result(&t2, 5001, "/y", 1);
        CHECK("subs ok resets", uc_subs_result(&t2, 5001, "/y", 0) == 0);
    }
    /* http parse */
    {
        UcHttpReq q;
        const char *full = "PUT /settings HTTP/1.1\r\nHost: x\r\nContent-Length: 7\r\nContent-Type: application/x-www-form-urlencoded\r\n\r\nlanes=2";
        size_t len = strlen(full);
        CHECK("http full", uc_http_parse(full, len, &q) == UC_HTTP_OK && !strcmp(q.method, "PUT") && !strcmp(q.path, "/settings") && !strcmp(q.body, "lanes=2") && q.body_len == 7);
        CHECK("http split header", uc_http_parse(full, 20, &q) == UC_HTTP_MORE);
        CHECK("http split body", uc_http_parse(full, len - 3, &q) == UC_HTTP_MORE && uc_http_parse(full, len, &q) == UC_HTTP_OK);
        CHECK("http query", uc_http_parse("GET /settings?x=1 HTTP/1.1\r\n\r\n", 30, &q) == UC_HTTP_OK && !strcmp(q.path, "/settings"));
        CHECK("http bad CL", uc_http_parse("PUT /s HTTP/1.1\r\nContent-Length: abc\r\n\r\n", 40, &q) == UC_HTTP_BAD);
        CHECK("http neg CL", uc_http_parse("PUT /s HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 40, &q) == UC_HTTP_BAD);
        CHECK("http big CL", uc_http_parse("PUT /s HTTP/1.1\r\nContent-Length: 513\r\n\r\n", 40, &q) == UC_HTTP_BAD);
        CHECK("http chunked", uc_http_parse("PUT /s HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", 48, &q) == UC_HTTP_BAD);
        CHECK("http garbage", uc_http_parse("\x01\x02\r\n\r\n", 6, &q) == UC_HTTP_BAD);
        CHECK("http no body GET", uc_http_parse("GET /speedalert HTTP/1.1\r\nHost: x\r\n\r\n", 38, &q) == UC_HTTP_OK && q.body_len == 0);
    }
    /* routes */
    {
        UcHttpReq q;
        q = R("GET", "/settings");            CHECK("route get", uc_route(&q) == UC_A_SETTINGS_GET);
        q = R("PUT", "/settings");            CHECK("route put", uc_route(&q) == UC_A_SETTINGS_PUT);
        q = R("POST", "/settings");           CHECK("route post settings = put", uc_route(&q) == UC_A_SETTINGS_PUT);
        q = R("GET", "/settings"); strcpy(q.query, "set=1&fallback=0&t=5");
        CHECK("route get set=1 = put", uc_route(&q) == UC_A_SETTINGS_PUT);
        { char f[64]; uc_req_form(&q, f, sizeof f); CHECK("form from query", !strcmp(f, "fallback=0")); }
        q = R("GET", "/speedalert"); strcpy(q.query, "set=1&alert=2&t=5");
        CHECK("route get speedalert set=1", uc_route(&q) == UC_A_ALERT_PUT);
        q = R("GET", "/settings"); strcpy(q.query, "t=5");
        CHECK("route get t only = get", uc_route(&q) == UC_A_SETTINGS_GET);
        q = R("GET", "/settings/listen");     CHECK("route get listen 405", uc_route(&q) == UC_A_BADMETHOD);
        q = R("POST", "/settings/listen");    CHECK("route listen", uc_route(&q) == UC_A_LISTEN);
        q = R("DELETE", "/settings/listen");  CHECK("route unlisten", uc_route(&q) == UC_A_UNLISTEN);
        q = R("GET", "/speedalert");          CHECK("route alert read", uc_route(&q) == UC_A_ALERT_READ);
        q = R("PUT", "/speedalert");          CHECK("route alert put", uc_route(&q) == UC_A_ALERT_PUT);
        q = R("POST", "/speedalert");         CHECK("route alert post = put", uc_route(&q) == UC_A_ALERT_PUT);
        q = R("OPTIONS", "/speedalert");      CHECK("route preflight", uc_route(&q) == UC_A_PREFLIGHT);
        q = R("GET", "/other");               CHECK("route 404", uc_route(&q) == UC_A_NOTFOUND);
        q = R("OPTIONS", "/other");           CHECK("route preflight unknown 404", uc_route(&q) == UC_A_NOTFOUND);
    }
    /* replies */
    {
        char out[600];
        size_t n = uc_http_reply(out, sizeof out, 200, "hello");
        CHECK("reply 200", n > 0 && strstr(out, "HTTP/1.1 200 OK") == out && strstr(out, "Content-Length: 5") && strstr(out, "Access-Control-Allow-Origin: *") && strstr(out, "\r\n\r\nhello"));
        n = uc_http_reply(out, sizeof out, 204, NULL);
        CHECK("reply 204 cors", n > 0 && strstr(out, "204 No Content") && strstr(out, "Access-Control-Allow-Methods: GET, PUT, POST, DELETE, OPTIONS") && strstr(out, "Content-Length: 0"));
        CHECK("reply 409", uc_http_reply(out, sizeof out, 409, "busy") > 0 && strstr(out, "409 Conflict"));
        CHECK("reply cap small", uc_http_reply(out, 20, 200, "x") == 0);
        CHECK("request fmt", uc_http_request(out, sizeof out, "POST", "/settings/listen", "url=x") > 0 && strstr(out, "POST /settings/listen HTTP/1.1") && strstr(out, "Content-Length: 5"));
    }
    /* migrate */
    {
        char dir[] = "/tmp/uctestXXXXXX", p[128], l[128];
        SplimConfig c;
        if (!mkdtemp(dir)) return 2;
        snprintf(p, sizeof p, "%s/new", dir); snprintf(l, sizeof l, "%s/legacy", dir);
        CHECK("migrate no legacy", uc_config_migrate(p, l) == 0 && access(p, F_OK) != 0);
        { FILE *f = fopen(l, "w"); fputs("enabled=0\nsource=hkt\nlanes=2\nautostreet=1\n", f); fclose(f); }
        CHECK("migrate copies (enabled=0 -> fallback=0)", uc_config_migrate(p, l) == 1 && splim_config_read(p, &c) && c.fallback == 0 && c.source == SPLIM_SRC_HKT && c.autostreet == 1);
        { FILE *f = fopen(l, "w"); fputs("enabled=1\n", f); fclose(f); }
        CHECK("migrate once only", uc_config_migrate(p, l) == 0 && splim_config_read(p, &c) && c.fallback == 0);
        CHECK("legacy untouched", access(l, F_OK) == 0);
        unlink(p); unlink(l); rmdir(dir);
    }
    printf("usercfg_logic_test: %d/%d passed\n", total - fails, total);
    return fails ? 1 : 0;
}
