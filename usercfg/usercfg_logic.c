/* usercfg_logic.c — xem usercfg_logic.h. */
#define _GNU_SOURCE
#include "usercfg_logic.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* ------------------------------------------------------------ settings line */
int uc_format(char *out, size_t cap, const UcSettings *s)
{
    int n = snprintf(out, cap, "enabled=%d;source=%s;lanes=%d;autostreet=%d;alertdemo=%d",
                     s->cfg.enabled ? 1 : 0, splim_source_name(s->cfg.source), s->cfg.lanes,
                     s->cfg.autostreet, s->alertdemo ? 1 : 0);
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

static int parse_int(const char *v, int lo, int hi, int *out)
{
    char *e;
    long x;
    if (!*v) return 0;
    x = strtol(v, &e, 10);
    if (*e || x < lo || x > hi) return 0;
    *out = (int)x;
    return 1;
}

int uc_parse(const char *body, UcSettings *out)
{
    UcSettings t;
    int have = 0;   /* bit: enabled, source, lanes, autostreet */
    char buf[256], *save, *tok;
    memset(&t, 0, sizeof t);
    if (!body || strlen(body) >= sizeof buf) return 0;
    strcpy(buf, body);
    for (tok = buf; tok; tok = save) {
        char *eq;
        save = strchr(tok, ';');
        if (save) *save++ = 0;
        eq = strchr(tok, '=');
        if (!eq) { if (*tok) return 0; continue; }
        *eq++ = 0;
        if (!strcmp(tok, "enabled")) { if (!parse_int(eq, 0, 1, &t.cfg.enabled)) return 0; have |= 1; }
        else if (!strcmp(tok, "source")) {
            int i, ok = 0;
            for (i = 0; i < SPLIM_NSOURCES; i++) if (!strcmp(eq, splim_source_name(i))) { t.cfg.source = i; ok = 1; }
            if (!ok) return 0;
            have |= 2;
        }
        else if (!strcmp(tok, "lanes")) { if (!parse_int(eq, 0, 2, &t.cfg.lanes)) return 0; if (t.cfg.lanes == 2) t.cfg.lanes = 1; have |= 4; }
        else if (!strcmp(tok, "autostreet")) { if (!parse_int(eq, 0, 2, &t.cfg.autostreet)) return 0; have |= 8; }
        else if (!strcmp(tok, "alertdemo")) { if (!parse_int(eq, 0, 1, &t.alertdemo)) return 0; }
    }
    if (have != 15) return 0;
    *out = t;
    return 1;
}

int uc_apply_update(const char *form, const UcSettings *cur, UcSettings *out)
{
    char q[UC_BODY_MAX + 2];
    UcSettings n = *cur;
    *out = *cur;
    if (!form || strlen(form) > UC_BODY_MAX) return 0;
    {
        const char *p = form;
        while (p && *p) {
            if (!strncmp(p, "alert", 5)) return -1;   /* alert / alertdemo: không thuộc /settings */
            if (!strncmp(p, "lanes=", 6) && !((p[6] == '0' || p[6] == '1') && (p[7] == 0 || p[7] == '&')))
                return -1;                            /* lanes chỉ 0|1 (demo đã bỏ) */
            p = strchr(p, '&');
            if (p) p++;
        }
    }
    q[0] = '?';
    strcpy(q + 1, form);
    if (!splim_config_apply_query(q, &n.cfg)) return 0;
    if (n.cfg.enabled == cur->cfg.enabled && n.cfg.source == cur->cfg.source &&
        n.cfg.lanes == cur->cfg.lanes && n.cfg.autostreet == cur->cfg.autostreet)
        return 0;
    *out = n;
    return 1;
}

/* ------------------------------------------------------------ form / url */
static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int uc_form_get(const char *form, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key);
    const char *p = form;
    if (!form || cap == 0) return 0;
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        if (seg > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1, *end = p + seg;
            size_t o = 0;
            while (v < end) {
                int c = (unsigned char)*v;
                if (c == '+') { c = ' '; v++; }
                else if (c == '%') {
                    int h, l;
                    if (end - v < 3 || (h = hexv(v[1])) < 0 || (l = hexv(v[2])) < 0) return 0;
                    c = h * 16 + l; v += 3;
                } else v++;
                if (c == 0 || o + 1 >= cap) return 0;
                out[o++] = (char)c;
            }
            out[o] = 0;
            return 1;
        }
        p = amp ? amp + 1 : p + seg;
    }
    return 0;
}

int uc_alert_format(char *out, size_t cap, int mode, int failed)
{
    int n = snprintf(out, cap, "alert=%d;alertfailed=%d", mode, failed ? 1 : 0);
    return (n < 0 || (size_t)n >= cap) ? -1 : n;
}

int uc_form_alert(const char *form, int *alert)
{
    char v[16];
    int x;
    if (!uc_form_get(form, "alert", v, sizeof v)) {
        /* khoá có mặt nhưng quá dài/giải mã lỗi -> sai; vắng hẳn -> 0 */
        const char *p = form;
        while (p && *p) {
            if (!strncmp(p, "alert=", 6)) return -1;
            p = strchr(p, '&');
            if (p) p++;
        }
        return 0;
    }
    if (v[0] < '1' || v[0] > '4' || v[1]) return -1;
    x = v[0] - '0';
    if (alert) *alert = x;
    return 1;
}

int uc_url_parse(const char *url, int *port, char *path, size_t pathcap)
{
    static const char pre[] = "http://127.0.0.1:";
    const char *p;
    long pt = 0;
    size_t i, plen;
    int nd = 0;
    if (!url || strncmp(url, pre, sizeof pre - 1) != 0) return 0;
    p = url + sizeof pre - 1;
    if (*p == '0') return 0;
    while (*p >= '0' && *p <= '9') { pt = pt * 10 + (*p - '0'); p++; if (++nd > 5) return 0; }
    if (nd == 0 || pt < 1 || pt > 65535 || pt == UC_PORT) return 0;
    if (*p != '/') return 0;
    plen = strlen(p);
    if (plen > UC_PATH_MAX || plen >= pathcap) return 0;
    for (i = 0; i < plen; i++) {
        char c = p[i];
        if (!(isalnum((unsigned char)c) || c == '/' || c == '_' || c == '.' || c == '-')) return 0;
    }
    if (strstr(p, "..")) return 0;
    if (port) *port = (int)pt;
    if (path) strcpy(path, p);
    return 1;
}

/* ------------------------------------------------------------ subscribers */
void uc_subs_init(UcSubs *t) { memset(t, 0, sizeof *t); }

static UcSub *find(UcSubs *t, int port, const char *path)
{
    int i;
    for (i = 0; i < UC_MAX_SUBS; i++)
        if (t->s[i].port == port && !strcmp(t->s[i].path, path)) return &t->s[i];
    return NULL;
}

int uc_subs_add(UcSubs *t, int port, const char *path)
{
    int i;
    UcSub *e;
    if (port < 1 || port > 65535 || strlen(path) > UC_PATH_MAX) return -1;
    if ((e = find(t, port, path)) != NULL) { e->fails = 0; return 0; }
    for (i = 0; i < UC_MAX_SUBS; i++)
        if (t->s[i].port == 0) {
            t->s[i].port = port; t->s[i].fails = 0;
            strcpy(t->s[i].path, path);
            return 1;
        }
    return -1;
}

int uc_subs_remove(UcSubs *t, int port, const char *path)
{
    UcSub *e = find(t, port, path);
    if (!e) return 0;
    memset(e, 0, sizeof *e);
    return 1;
}

int uc_subs_result(UcSubs *t, int port, const char *path, int ok)
{
    UcSub *e = find(t, port, path);
    if (!e) return 0;
    if (ok) { e->fails = 0; return 0; }
    if (++e->fails >= UC_SUB_FAIL_MAX) { memset(e, 0, sizeof *e); return 1; }
    return 0;
}

int uc_subs_count(const UcSubs *t)
{
    int i, n = 0;
    for (i = 0; i < UC_MAX_SUBS; i++) if (t->s[i].port) n++;
    return n;
}

/* ------------------------------------------------------------ HTTP */
static int method_ok(const char *m)
{
    return !strcmp(m, "GET") || !strcmp(m, "PUT") || !strcmp(m, "POST") ||
           !strcmp(m, "DELETE") || !strcmp(m, "OPTIONS");
}

/* Content-Length: -1 lỗi, -2 không có, >=0 giá trị. Cũng báo Transfer-Encoding (-1). */
static long header_clen(const char *h, const char *end)
{
    long cl = -2;
    const char *p = h;
    while (p < end) {
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        size_t ll = eol ? (size_t)(eol - p) : (size_t)(end - p);
        if (ll && p[ll - 1] == '\r') ll--;
        if (ll >= 18 && !strncasecmp(p, "transfer-encoding:", 18)) return -1;
        if (ll >= 15 && !strncasecmp(p, "content-length:", 15)) {
            const char *v = p + 15, *e = p + ll;
            long x = 0;
            int nd = 0;
            if (cl != -2) return -1;   /* trùng lặp */
            while (v < e && (*v == ' ' || *v == '\t')) v++;
            while (v < e && *v >= '0' && *v <= '9') { x = x * 10 + (*v - '0'); if (++nd > 6) return -1; v++; }
            while (v < e && (*v == ' ' || *v == '\t')) v++;
            if (nd == 0 || v != e) return -1;
            cl = x;
        }
        p = eol ? eol + 1 : end;
    }
    return cl;
}

UcHttpState uc_http_parse(const char *buf, size_t n, UcHttpReq *r)
{
    const char *he = NULL, *sp1, *sp2, *tgt, *q, *line_end;
    size_t i, hlen, tlen, plen;
    long cl;
    memset(r, 0, sizeof *r);
    for (i = 0; i + 3 < n; i++)
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') { he = buf + i; break; }
    if (!he) return n >= UC_REQ_MAX ? UC_HTTP_BAD : UC_HTTP_MORE;
    hlen = (size_t)(he - buf) + 4;
    if (hlen > UC_REQ_MAX) return UC_HTTP_BAD;
    line_end = memchr(buf, '\r', hlen);
    if (!line_end) return UC_HTTP_BAD;
    sp1 = memchr(buf, ' ', (size_t)(line_end - buf));
    if (!sp1 || sp1 == buf || (size_t)(sp1 - buf) >= sizeof r->method) return UC_HTTP_BAD;
    memcpy(r->method, buf, (size_t)(sp1 - buf));
    if (!method_ok(r->method)) return UC_HTTP_BAD;
    tgt = sp1 + 1;
    sp2 = memchr(tgt, ' ', (size_t)(line_end - tgt));
    if (!sp2 || sp2 == tgt) return UC_HTTP_BAD;
    if ((size_t)(line_end - sp2) < 9 || strncmp(sp2 + 1, "HTTP/1.", 7) != 0) return UC_HTTP_BAD;
    tlen = (size_t)(sp2 - tgt);
    if (*tgt != '/') return UC_HTTP_BAD;
    for (i = 0; i < tlen; i++) if ((unsigned char)tgt[i] <= ' ' || (unsigned char)tgt[i] >= 0x7f) return UC_HTTP_BAD;
    q = memchr(tgt, '?', tlen);
    plen = q ? (size_t)(q - tgt) : tlen;
    if (plen >= sizeof r->path) return UC_HTTP_BAD;
    memcpy(r->path, tgt, plen);
    if (q) {
        size_t ql = tlen - plen - 1;
        if (ql >= sizeof r->query) return UC_HTTP_BAD;
        memcpy(r->query, q + 1, ql);
    }
    cl = header_clen(line_end, he + 2);
    if (cl == -1 || cl > UC_BODY_MAX) return UC_HTTP_BAD;
    if (cl > 0) {
        if (n < hlen + (size_t)cl) return UC_HTTP_MORE;
        memcpy(r->body, buf + hlen, (size_t)cl);
        r->body_len = (size_t)cl;
    }
    return UC_HTTP_OK;
}

int uc_query_has_set(const char *q)
{
    const char *p = q;
    while (p && *p) {
        if (!strncmp(p, "set=1", 5) && (p[5] == 0 || p[5] == '&')) return 1;
        p = strchr(p, '&');
        if (p) p++;
    }
    return 0;
}

void uc_req_form(const UcHttpReq *r, char *out, size_t cap)
{
    const char *p = r->body_len ? r->body : r->query;
    size_t o = 0;
    if (cap == 0) return;
    out[0] = 0;
    if (r->body_len) { snprintf(out, cap, "%s", r->body); return; }
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        int skip = (seg >= 2 && p[0] == 't' && p[1] == '=') || (seg == 5 && !strncmp(p, "set=1", 5));
        if (!skip && seg && o + seg + 2 < cap) {
            if (o) out[o++] = '&';
            memcpy(out + o, p, seg);
            o += seg;
            out[o] = 0;
        }
        p = amp ? amp + 1 : NULL;
    }
}

UcAction uc_route(const UcHttpReq *r)
{
    const char *p = r->path, *m = r->method;
    int is_set = !strcmp(p, "/settings"), is_lis = !strcmp(p, "/settings/listen"), is_al = !strcmp(p, "/speedalert");
    if (!is_set && !is_lis && !is_al) return UC_A_NOTFOUND;
    if (!strcmp(m, "OPTIONS")) return UC_A_PREFLIGHT;
    /* Ghi bang GET ?set=1&k=v (XHR Opera xe khong gui duoc PUT: preflight CORS) hoac POST (alias PUT). */
    if ((is_set || is_al) && !strcmp(m, "GET") && uc_query_has_set(r->query))
        return is_set ? UC_A_SETTINGS_PUT : UC_A_ALERT_PUT;
    if ((is_set || is_al) && !strcmp(m, "POST")) return is_set ? UC_A_SETTINGS_PUT : UC_A_ALERT_PUT;
    if (is_set) {
        if (!strcmp(m, "GET")) return UC_A_SETTINGS_GET;
        if (!strcmp(m, "PUT")) return UC_A_SETTINGS_PUT;
    } else if (is_al) {
        if (!strcmp(m, "GET")) return UC_A_ALERT_READ;
        if (!strcmp(m, "PUT")) return UC_A_ALERT_PUT;
    } else {
        if (!strcmp(m, "POST")) return UC_A_LISTEN;
        if (!strcmp(m, "DELETE")) return UC_A_UNLISTEN;
    }
    return UC_A_BADMETHOD;
}

static const char *reason(int code)
{
    switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 409: return "Conflict";
    case 503: return "Service Unavailable";
    default:  return "Error";
    }
}

size_t uc_http_reply(char *out, size_t cap, int code, const char *body)
{
    int n;
    size_t bl = (body && code != 204) ? strlen(body) : 0;
    n = snprintf(out, cap,
        "HTTP/1.1 %d %s\r\nContent-Length: %lu\r\nContent-Type: text/plain\r\nConnection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, PUT, POST, DELETE, OPTIONS\r\n"
        "Access-Control-Allow-Headers: Content-Type\r\nAccess-Control-Max-Age: 600\r\n\r\n%s",
        code, reason(code), (unsigned long)bl, bl ? body : "");
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

size_t uc_http_request(char *out, size_t cap, const char *method, const char *path, const char *body)
{
    int n;
    size_t bl = body ? strlen(body) : 0;
    if (bl)
        n = snprintf(out, cap, "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/x-www-form-urlencoded\r\n"
                     "Content-Length: %lu\r\nConnection: close\r\n\r\n%s", method, path, (unsigned long)bl, body);
    else
        n = snprintf(out, cap, "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n", method, path);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

int uc_config_migrate(const char *path, const char *legacy)
{
    SplimConfig c;
    if (access(path, F_OK) == 0) return 0;
    if (!legacy || !splim_config_read(legacy, &c)) return 0;
    return splim_config_write(path, &c) == 0 ? 1 : 0;
}
