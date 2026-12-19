/* health_logic.c - see health_logic.h. C99 + POSIX, no threads, no globals. */
#define _GNU_SOURCE
#include "health_logic.h"
#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const HlSvc HL_SVCS[HL_NSVC] = {
    { "usercfg",            "User settings",      "usercfg",            NULL,                       1, HL_PROBE_SETTINGS, "usercfg",            0, "/data_persist/usercfg/usercfg" },
    { "navigation_hud_svc", "HUD",                "navigation_hud_svc", NULL,                       1, HL_PROBE_SNAPSHOT, "navigation_hud_svc", 0, "/data_persist/navigation_hud_svc/navigation_hud_svc" },
    { "drive_assist_svc",   "S&L",              "drive_assist_svc",   NULL,                       1, HL_PROBE_HEALTH,   "drive_assist_svc",   0, "/data_persist/drive_assist_svc/drive_assist_svc" },
    { "btle_svc",           "Vietmap BLE",        "btle_svc",           NULL,                       1, HL_PROBE_HEALTH,   "btle_svc",           0, "/data_persist/btle_svc/btle_svc" },
    { "carplay",            "CarPlay HUD",        "jciCARPLAY",         "libpatch-blmjcicarplay",   0, HL_PROBE_NONE,     "carplay_bridge",     0, NULL },
    { "btle_shim",          "Bluetooth shim",     "bds",                "libbtle_shim",             0, HL_PROBE_NONE,     "btle_persist",            1, NULL },
    { "health_svc",         "System health",      "health_svc",         NULL,                       0, HL_PROBE_NONE,     "health_svc",         0, NULL },
};

int hl_svc_index(const char *name)
{
    int i;
    if (!name || !*name) return -1;
    for (i = 0; name[i]; i++)
        if (!((name[i] >= 'a' && name[i] <= 'z') || name[i] == '_')) return -1;
    for (i = 0; i < HL_NSVC; i++)
        if (!strcmp(HL_SVCS[i].name, name)) return i;
    return -1;
}

int hl_restart_index(const char *name)
{
    int i = hl_svc_index(name);
    return (i >= 0 && HL_SVCS[i].restartable) ? i : -1;
}

/* ------------------------------------------------------------------ text helpers */
int hl_parse_stat(const char *txt, long *start_ticks)
{
    const char *p;
    int field;
    if (!txt) return 0;
    p = strrchr(txt, ')');            /* comm may contain spaces/parens: skip to the last ')' */
    if (!p || p[1] != ' ') return 0;
    p += 2;                           /* now at field 3 (state) */
    for (field = 3; field < 22; field++) {
        p = strchr(p, ' ');
        if (!p) return 0;
        p++;
    }
    if (*p < '0' || *p > '9') return 0;
    if (start_ticks) *start_ticks = atol(p);
    return 1;
}

long hl_parse_statm_rss_kb(const char *txt, long page_kb)
{
    long a, b;
    if (!txt || sscanf(txt, "%ld %ld", &a, &b) != 2 || b < 0 || page_kb <= 0) return -1;
    return b * page_kb;
}

long hl_uptime_s(long start_ticks, long hz, double sys_uptime_s)
{
    double u;
    if (hz <= 0 || start_ticks < 0) return 0;
    u = sys_uptime_s - (double)start_ticks / (double)hz;
    return u > 0 ? (long)u : 0;
}

int hl_cmdline_is(const char *cmdline, size_t len, const char *name)
{
    size_t n = 0, nl, i;
    const char *base;
    if (!cmdline || !name || !len) return 0;
    while (n < len && cmdline[n]) n++;           /* argv[0] */
    base = cmdline;
    for (i = 0; i < n; i++) if (cmdline[i] == '/') base = cmdline + i + 1;
    nl = strlen(name);
    if ((size_t)(cmdline + n - base) == nl && !memcmp(base, name, nl)) return 1;
    /* sm_svclauncher -l <name> ... : services hosted by the SM launcher (e.g. jciCARPLAY) */
    if ((size_t)(cmdline + n - base) == 14 && !memcmp(base, "sm_svclauncher", 14)) {
        size_t pos = n + 1;
        while (pos < len) {
            size_t e = pos, al;
            while (e < len && cmdline[e]) e++;
            al = e - pos;
            if (al == 2 && cmdline[pos] == '-' && cmdline[pos + 1] == 'l' && e < len) {
                size_t ns = e + 1, ne = ns;
                while (ne < len && cmdline[ne]) ne++;
                if (ne - ns == nl && !memcmp(cmdline + ns, name, nl)) return 1;
            }
            pos = e + 1;
        }
    }
    return 0;
}

int hl_kv_get(const char *kv, const char *key, char *out, size_t cap)
{
    size_t kl;
    const char *p = kv;
    if (!kv || !key || !cap) return 0;
    kl = strlen(key);
    while (*p) {
        const char *e = p;
        while (*e && *e != ';' && *e != '\n') e++;
        if ((size_t)(e - p) > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            size_t vl = (size_t)(e - p) - kl - 1;
            if (vl >= cap) vl = cap - 1;
            memcpy(out, p + kl + 1, vl);
            out[vl] = 0;
            return 1;
        }
        p = *e ? e + 1 : e;
    }
    return 0;
}

int hl_form_get(const char *s, const char *key, char *out, size_t cap)
{
    size_t kl;
    const char *p = s;
    if (!s || !key || !cap) return 0;
    kl = strlen(key);
    while (*p) {
        const char *e = p;
        while (*e && *e != '&') e++;
        if ((size_t)(e - p) > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            size_t vl = (size_t)(e - p) - kl - 1, i;
            const char *v = p + kl + 1;
            if (vl == 0 || vl >= cap) return -1;
            for (i = 0; i < vl; i++)
                if (!isalnum((unsigned char)v[i]) && v[i] != '_' && v[i] != '.' && v[i] != '-') return -1;
            memcpy(out, v, vl);
            out[vl] = 0;
            return 1;
        }
        p = *e ? e + 1 : e;
    }
    return 0;
}

int hl_tail_lines(const char *buf, size_t len, int n, char *out, size_t cap)
{
    size_t end = len, pos, used = 0;
    int cnt = 0, i;
    size_t starts[HL_LOG_LINES_MAX + 1], ends[HL_LOG_LINES_MAX + 1];
    if (!cap) return 0;
    out[0] = 0;
    if (!buf || !len || n <= 0) return 0;
    if (n > HL_LOG_LINES_MAX) n = HL_LOG_LINES_MAX;
    while (end > 0 && (buf[end - 1] == '\n' || buf[end - 1] == '\r')) end--;
    /* walk backwards collecting up to n line boundaries */
    pos = end;
    while (cnt < n && pos > 0) {
        size_t s = pos;
        while (s > 0 && buf[s - 1] != '\n') s--;
        starts[cnt] = s;
        ends[cnt] = pos;
        cnt++;
        pos = s > 0 ? s - 1 : 0;
        while (pos > 0 && buf[pos - 1] == '\r') pos--;
        if (s == 0) break;
    }
    /* drop oldest lines until they fit */
    while (cnt > 0) {
        size_t need = 0;
        for (i = 0; i < cnt; i++) {
            size_t l = ends[i] - starts[i];
            if (l > HL_LOG_LINE_MAX) l = HL_LOG_LINE_MAX;
            need += l + 1;
        }
        if (need <= cap) break;
        cnt--;                       /* arrays are newest-first: the last entry is the oldest */
    }
    for (i = cnt - 1; i >= 0; i--) {
        size_t l = ends[i] - starts[i];
        if (l > HL_LOG_LINE_MAX) l = HL_LOG_LINE_MAX;
        memcpy(out + used, buf + starts[i], l);
        used += l;
        if (i > 0) out[used++] = '\n';
    }
    out[used] = 0;
    return cnt;
}

/* ------------------------------------------------------------------ buffer + JSON */
void hl_buf_init(HlBuf *b, char *mem, size_t cap)
{
    b->p = mem; b->cap = cap; b->len = 0; b->overflow = 0;
    if (cap) mem[0] = 0;
}

void hl_buf_raw(HlBuf *b, const char *s)
{
    size_t l = strlen(s);
    if (b->overflow || b->len + l + 1 > b->cap) { b->overflow = 1; return; }
    memcpy(b->p + b->len, s, l + 1);
    b->len += l;
}

void hl_buf_fmt(HlBuf *b, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (b->overflow || b->len + 1 >= b->cap) { b->overflow = 1; return; }
    va_start(ap, fmt);
    n = vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= b->cap - b->len) { b->overflow = 1; b->p[b->len] = 0; return; }
    b->len += (size_t)n;
}

void hl_buf_jstr(HlBuf *b, const char *s)
{
    hl_buf_raw(b, "\"");
    for (; s && *s; s++) {
        unsigned char c = (unsigned char)*s;
        char t[8];
        if (c == '"' || c == '\\') { t[0] = '\\'; t[1] = (char)c; t[2] = 0; hl_buf_raw(b, t); }
        else if (c == '\n') hl_buf_raw(b, "\\n");
        else if (c == '\r') hl_buf_raw(b, "\\r");
        else if (c == '\t') hl_buf_raw(b, "\\t");
        else if (c < 0x20 || c == 0x7f) { snprintf(t, sizeof t, "\\u%04x", c); hl_buf_raw(b, t); }
        else if (c < 0x80) { t[0] = (char)c; t[1] = 0; hl_buf_raw(b, t); }
        else {                                   /* validate one UTF-8 sequence, else '?' */
            int extra = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1, k, ok = extra > 0;
            for (k = 1; ok && k <= extra; k++) if (((unsigned char)s[k] & 0xC0) != 0x80) ok = 0;
            if (c == 0xC0 || c == 0xC1 || c > 0xF4) ok = 0;
            if (ok) { char u[5]; memcpy(u, s, (size_t)extra + 1); u[extra + 1] = 0; hl_buf_raw(b, u); s += extra; }
            else hl_buf_raw(b, "?");
        }
    }
    hl_buf_raw(b, "\"");
}

static int is_number(const char *v)
{
    size_t i = 0, l = strlen(v);
    if (!l || l > 15) return 0;
    if (v[0] == '-') i++;
    if (i >= l) return 0;
    if (v[i] == '0' && i + 1 < l && v[i + 1] != '.') return 0;   /* leading zero: keep as string */
    for (; i < l; i++) if ((v[i] < '0' || v[i] > '9') && v[i] != '.') return 0;
    return v[l - 1] != '.' && strchr(v, '.') == strrchr(v, '.');
}

static int key_wanted(const char *only, const char *k, size_t kl)
{
    const char *p = only;
    if (!only) return 1;
    while (*p) {
        const char *e = strchr(p, ',');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l == kl && !strncmp(p, k, kl)) return 1;
        if (!e) break;
        p = e + 1;
    }
    return 0;
}

void hl_buf_kv_json(HlBuf *b, const char *kv, const char *only)
{
    const char *p = kv;
    int first = 1;
    hl_buf_raw(b, "{");
    while (p && *p) {
        const char *e = p, *eq;
        while (*e && *e != ';' && *e != '\n') e++;
        eq = memchr(p, '=', (size_t)(e - p));
        if (eq && eq > p && (size_t)(eq - p) < 40) {
            size_t kl = (size_t)(eq - p), vl = (size_t)(e - eq - 1), i;
            int kok = 1;
            char v[200];
            for (i = 0; i < kl; i++) if (!isalnum((unsigned char)p[i]) && p[i] != '_') kok = 0;
            if (kok && key_wanted(only, p, kl)) {
                if (vl >= sizeof v) vl = sizeof v - 1;
                memcpy(v, eq + 1, vl);
                v[vl] = 0;
                if (!first) hl_buf_raw(b, ",");
                first = 0;
                { char k[48]; memcpy(k, p, kl); k[kl] = 0; hl_buf_jstr(b, k); }
                hl_buf_raw(b, ":");
                if (is_number(v)) hl_buf_raw(b, v); else hl_buf_jstr(b, v);
            }
        }
        p = *e ? e + 1 : e;
    }
    hl_buf_raw(b, "}");
}

/* ------------------------------------------------------------------ state */
static long kv_long(const char *kv, const char *key, long dflt)
{
    char v[32];
    if (!hl_kv_get(kv, key, v, sizeof v) || !v[0]) return dflt;
    return atol(v);
}

const char *hl_eval(int idx, const HlFacts *f, char *note, size_t notecap)
{
    const char *st = "ok";
    note[0] = 0;
    if (idx == HL_SELF) return "ok";
    if (!f->running) {
        snprintf(note, notecap, "%s", idx == HL_CARPLAY ? "jciCARPLAY not running" : idx == HL_SHIM ? "bds not running" : "not running");
        return "down";
    }
    /* informational first; the abnormal rules below overwrite it (an actual fault is more useful than "restarted") */
    if (f->hold) { snprintf(note, notecap, "restarted %dx, last %lds ago", f->restarts, f->since_restart_s); st = "warn"; }
    if (f->count > 1) { snprintf(note, notecap, "%d instances", f->count); st = "warn"; }
    if (HL_SVCS[idx].probe != HL_PROBE_NONE && f->probed < 0) { snprintf(note, notecap, "no response"); st = "warn"; }
    if (f->probed > 0) {
        if (idx == HL_USERCFG && kv_long(f->kv, "alertfailed", 0) == 1) { snprintf(note, notecap, "speed alert not readable"); st = "warn"; }
        if (idx == HL_NAVHUD && kv_long(f->kv, "snapshot_ok", 1) == 0) { snprintf(note, notecap, "HUD data unreadable"); st = "warn"; }
        if (idx == HL_DRIVE && kv_long(f->kv, "enabled", 0) == 1) {
            long fa = kv_long(f->kv, "fix_age_s", -1);
            if (kv_long(f->kv, "speed_idx", 1) == 0) { snprintf(note, notecap, "speed index missing"); st = "warn"; }
            else if (fa > HL_FIX_STALE_S) { snprintf(note, notecap, "no GPS fix for %lds", fa); st = "warn"; }
            else if (fa < 0 && f->uptime_s > 120) { snprintf(note, notecap, "no GPS fix yet"); st = "warn"; }
        }
        if (idx == HL_BTLE && kv_long(f->kv, "vietmap_active", 0) == 1 && kv_long(f->kv, "link", 0) == 1 &&
            kv_long(f->kv, "ble_age_s", 0) > HL_BLE_STALE_S) { snprintf(note, notecap, "BLE link silent %lds", kv_long(f->kv, "ble_age_s", 0)); st = "warn"; }
    }
    if (idx == HL_CARPLAY && f->lib_loaded == 0) { snprintf(note, notecap, "mod not loaded"); st = "warn"; }
    if (idx == HL_SHIM) {
        if (f->flag_off) { snprintf(note, notecap, "disabled (btle_off)"); st = "warn"; }
        else if (f->lib_loaded == 0) { snprintf(note, notecap, "shim not loaded"); st = "warn"; }
        else if (f->crash >= 1) { snprintf(note, notecap, "crash counter %d", f->crash); st = "warn"; }
    }
    return st;
}

const char *hl_color(const char *state)
{
    if (!strcmp(state, "down")) return "red";
    if (!strcmp(state, "warn")) return "yellow";
    return "green";
}

void hl_track_init(HlTrack *t)
{
    memset(t, 0, sizeof *t);
    t->last_restart_s = -1;
    t->acked_s = -1;
}

const char *hl_restart_reason(int r)
{
    switch (r) {
    case HL_RS_PID_CHANGE: return "pid-change";
    case HL_RS_WAS_DOWN: return "was-down";
    case HL_RS_FIRST_LATE: return "first-seen-late";
    case HL_RS_DOWN_AT_FIRST: return "down-at-first-sight";
    default: return "none";
    }
}

int hl_svc_on_demand(int idx) { return idx == HL_CARPLAY || idx == HL_SHIM; }

int hl_track_update(HlTrack *t, int running, int pid, long start_ticks, long hz, long sys_up_s, int on_demand, long self_start_s)
{
    int why = HL_RS_NONE;
    if (hz <= 0) hz = 100;
    if (running) {
        long ps = start_ticks / hz;
        if (!t->seen) {
            if (self_start_s > HL_LATE_START_S && ps > HL_LATE_START_S && ps < self_start_s) why = HL_RS_FIRST_LATE;
        } else if (t->up && (t->pid != pid || t->start_ticks != start_ticks)) {
            why = HL_RS_PID_CHANGE;
        } else if (!t->up) {
            if (t->ever_up) why = HL_RS_WAS_DOWN;
            else if (!on_demand && ps > self_start_s + HL_SELF_SLACK_S && ps > HL_BOOT_S && sys_up_s - self_start_s > HL_SELF_MIN_RUN_S)
                why = HL_RS_DOWN_AT_FIRST;
        }
        if (why) { t->restarts++; t->last_restart_s = sys_up_s; }
        t->pid = pid; t->start_ticks = start_ticks; t->ever_up = 1;
    }
    t->seen = 1;
    t->up = running ? 1 : 0;
    return why;
}

int hl_track_hold(const HlTrack *t, long sys_up_s)
{
    if (t->restarts <= 0 || t->last_restart_s < 0) return 0;
    if (t->acked_s >= t->last_restart_s) return 0;
    return sys_up_s - t->last_restart_s < HL_RESTART_HOLD_S;
}

void hl_track_ack(HlTrack *t, long sys_up_s) { t->acked_s = sys_up_s; }

size_t hl_kv_strip_prefix(const char *kv, const char *prefix, char *out, size_t cap)
{
    size_t pl = strlen(prefix), n = 0;
    const char *p = kv;
    if (!cap) return 0;
    out[0] = 0;
    while (p && *p) {
        const char *e = p;
        size_t l;
        while (*e && *e != ';' && *e != '\n') e++;
        l = (size_t)(e - p);
        if (l > pl && !strncmp(p, prefix, pl)) {
            l -= pl;
            if (n + l + 2 > cap) break;
            if (n) out[n++] = ';';
            memcpy(out + n, p + pl, l);
            n += l;
            out[n] = 0;
        }
        p = *e ? e + 1 : e;
    }
    return n;
}

size_t hl_kv_append_prefixed(char *dst, size_t cap, const char *src, const char *prefix, const char *skip)
{
    size_t n = strlen(dst), start = n, pl = strlen(prefix), sl = skip ? strlen(skip) : 0;
    const char *p = src;
    while (p && *p) {
        const char *e = p;
        size_t l;
        while (*e && *e != ';' && *e != '\n') e++;
        l = (size_t)(e - p);
        if (l && !(sl && l > sl && !strncmp(p, skip, sl) && p[sl] == '=')) {
            if (n + (n ? 1 : 0) + pl + l + 1 > cap) break;
            if (n) dst[n++] = ';';
            memcpy(dst + n, prefix, pl); n += pl;
            memcpy(dst + n, p, l); n += l;
            dst[n] = 0;
        }
        p = *e ? e + 1 : e;
    }
    return n - start;
}

void hl_kv_dots_to_us(char *kv)
{
    int key = 1;
    for (; *kv; kv++) {
        if (*kv == ';' || *kv == '\n') key = 1;
        else if (*kv == '=') key = 0;
        else if (key && *kv == '.') *kv = '_';
    }
}

int hl_parse_counter(const char *txt)
{
    long v = 0;
    int digits = 0;
    while (*txt == ' ' || *txt == '\t' || *txt == '\n') txt++;
    while (*txt >= '0' && *txt <= '9' && digits < 6) { v = v * 10 + (*txt - '0'); txt++; digits++; }
    if (!digits) return -1;
    return v > 1000 ? 1000 : (int)v;
}

void hl_service_json(HlBuf *b, int idx, const HlFacts *f, const char *last_log)
{
    char note[96];
    const char *st = hl_eval(idx, f, note, sizeof note);
    hl_buf_raw(b, "{\"name\":");   hl_buf_jstr(b, HL_SVCS[idx].name);
    hl_buf_raw(b, ",\"label\":");  hl_buf_jstr(b, HL_SVCS[idx].label);
    hl_buf_fmt(b, ",\"running\":%s,\"pid\":%d,\"uptime_s\":%ld,\"rss_kb\":%ld,\"instances\":%d",
               f->running ? "true" : "false", f->running ? f->pid : 0, f->uptime_s, f->rss_kb, f->count);
    hl_buf_raw(b, ",\"state\":");  hl_buf_jstr(b, st);
    hl_buf_raw(b, ",\"color\":");  hl_buf_jstr(b, hl_color(st));
    hl_buf_fmt(b, ",\"restarts\":%d,\"since_restart_s\":%ld,\"restart_hold\":%s,\"crash\":%d", f->restarts,
               f->since_restart_s, f->hold ? "true" : "false", f->crash);
    hl_buf_raw(b, ",\"note\":");   hl_buf_jstr(b, note);
    hl_buf_fmt(b, ",\"restartable\":%s,\"probe\":\"%s\",\"lib_loaded\":%d", HL_SVCS[idx].restartable ? "true" : "false",
               f->probed > 0 ? "ok" : f->probed < 0 ? "fail" : "na", f->lib_loaded);
    hl_buf_raw(b, ",\"mode\":");   hl_buf_kv_json(b, f->kv, NULL);
    hl_buf_raw(b, ",\"last\":");   hl_buf_jstr(b, last_log ? last_log : "");
    hl_buf_raw(b, "}");
}

int hl_restart_gate(long now_ms, int busy, long last_ms)
{
    if (busy) return 409;
    if (last_ms > 0 && now_ms - last_ms < HL_RESTART_GAP_MS) return 429;
    return 0;
}

long hl_collect_interval(long now_ms, long last_req_ms)
{
    if (last_req_ms > 0 && now_ms - last_req_ms <= HL_ACTIVE_WINDOW_MS) return HL_ACTIVE_MS;
    return HL_IDLE_MS;
}

/* ------------------------------------------------------------------ HTTP */
HlHttpState hl_http_parse(const char *buf, size_t len, HlReq *r)
{
    size_t hl = 0, i, n = 0, cl = 0;
    const char *p, *le, *q;
    int have_cl = 0;
    if (len > HL_REQ_MAX) return HL_HTTP_BAD;
    for (i = 0; i + 3 < len; i++)
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') { hl = i + 4; break; }
    if (!hl) return len >= HL_REQ_MAX ? HL_HTTP_BAD : HL_HTTP_MORE;
    memset(r, 0, sizeof *r);
    p = buf;
    le = memchr(buf, '\r', hl);
    if (!le) return HL_HTTP_BAD;
    while (p < le && *p != ' ') { if (n >= sizeof r->method - 1) return HL_HTTP_BAD; r->method[n++] = *p++; }
    if (p >= le || !n) return HL_HTTP_BAD;
    p++;
    n = 0;
    while (p < le && *p != ' ' && *p != '?') { if (n >= sizeof r->path - 1) return HL_HTTP_BAD; r->path[n++] = *p++; }
    if (!n || r->path[0] != '/') return HL_HTTP_BAD;
    if (p < le && *p == '?') {
        p++; n = 0;
        while (p < le && *p != ' ') { if (n >= sizeof r->query - 1) return HL_HTTP_BAD; r->query[n++] = *p++; }
    }
    if (p >= le) return HL_HTTP_BAD;
    q = le + 2;
    while (q < buf + hl - 2) {
        const char *e = memchr(q, '\r', (size_t)(buf + hl - q));
        if (!e) return HL_HTTP_BAD;
        if (e - q > 15 && !strncasecmp(q, "Content-Length:", 15)) {
            const char *d = q + 15;
            char t[16];
            size_t k = 0;
            while (d < e && (*d == ' ' || *d == '\t')) d++;
            while (d < e && *d >= '0' && *d <= '9' && k < sizeof t - 1) t[k++] = *d++;
            t[k] = 0;
            if (!k || d != e) return HL_HTTP_BAD;
            cl = (size_t)atol(t);
            have_cl = 1;
        }
        q = e + 2;
    }
    if (!have_cl) cl = 0;
    if (cl > HL_BODY_MAX) return HL_HTTP_BAD;
    if (len < hl + cl) return HL_HTTP_MORE;
    memcpy(r->body, buf + hl, cl);
    r->body[cl] = 0;
    return HL_HTTP_OK;
}

size_t hl_http_reply(char *out, size_t cap, int status, const char *body)
{
    const char *txt = status == 200 ? "OK" : status == 202 ? "Accepted" : status == 204 ? "No Content" :
                      status == 400 ? "Bad Request" : status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed" :
                      status == 409 ? "Conflict" : status == 429 ? "Too Many Requests" : "Error";
    int n;
    if (!body || status == 204) body = "";
    n = snprintf(out, cap,
                 "HTTP/1.1 %d %s\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: %u\r\n"
                 "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                 "Access-Control-Allow-Headers: Content-Type\r\nAccess-Control-Max-Age: 600\r\nCache-Control: no-store\r\n"
                 "Connection: close\r\n\r\n%s",
                 status, txt, (unsigned)strlen(body), body);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

/* ------------------------------------------------------------------ IO */
long hl_read_file(const char *path, char *buf, size_t cap)
{
    FILE *f;
    size_t n;
    if (!cap) return -1;
    f = fopen(path, "r");
    if (!f) { buf[0] = 0; return -1; }
    n = fread(buf, 1, cap - 1, f);
    fclose(f);
    buf[n] = 0;
    return (long)n;
}

long hl_read_tail(const char *path, char *buf, size_t cap)
{
    FILE *f;
    long sz;
    size_t n;
    if (!cap) return -1;
    f = fopen(path, "r");
    if (!f) { buf[0] = 0; return -1; }
    if (fseek(f, 0, SEEK_END) != 0 || (sz = ftell(f)) < 0) { fclose(f); buf[0] = 0; return -1; }
    if ((size_t)sz > cap - 1) sz = (long)(cap - 1); 
    if (fseek(f, -sz, SEEK_END) != 0) { fclose(f); buf[0] = 0; return -1; }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[n] = 0;
    return (long)n;
}

int hl_file_contains(const char *path, const char *needle)
{
    FILE *f = fopen(path, "r");
    char line[512];
    int hit = 0;
    if (!f) return 0;
    while (!hit && fgets(line, sizeof line, f)) hit = strstr(line, needle) != NULL;
    fclose(f);
    return hit;
}

int hl_proc_find(const char *procdir, const char *name, int *pid, long *start_ticks, long *rss_kb, long page_kb)
{
    DIR *d = opendir(procdir ? procdir : "/proc");
    struct dirent *de;
    int count = 0, best = 0;
    long best_start = 0;
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        char path[320], buf[1024];
        long start = 0, n;
        int p = atoi(de->d_name), digits = 1;
        const char *c;
        for (c = de->d_name; *c; c++) if (*c < '0' || *c > '9') digits = 0;
        if (!digits || p <= 0) continue;
        snprintf(path, sizeof path, "%s/%d/cmdline", procdir ? procdir : "/proc", p);
        { FILE *f = fopen(path, "r"); n = 0; if (f) { n = (long)fread(buf, 1, sizeof buf - 1, f); fclose(f); } }
        if (n <= 0 || !hl_cmdline_is(buf, (size_t)n, name)) continue;
        snprintf(path, sizeof path, "%s/%d/stat", procdir ? procdir : "/proc", p);
        if (hl_read_file(path, buf, sizeof buf) <= 0 || !hl_parse_stat(buf, &start)) start = 0;
        count++;
        if (!best || start < best_start) { best = p; best_start = start; }
    }
    closedir(d);
    if (count && pid) {
        char path[320], buf[128];
        *pid = best;
        if (start_ticks) *start_ticks = best_start;
        if (rss_kb) {
            snprintf(path, sizeof path, "%s/%d/statm", procdir ? procdir : "/proc", best);
            *rss_kb = hl_read_file(path, buf, sizeof buf) > 0 ? hl_parse_statm_rss_kb(buf, page_kb) : -1;
        }
    }
    return count;
}

int hl_shim_crashes(int raw, int running, int lib_loaded, long bds_uptime_s, int *starting)
{
    if (starting) *starting = 0;
    if (raw < 0) return raw;
    if (running && lib_loaded == 1 && bds_uptime_s >= 0 && bds_uptime_s < HL_SHIM_HEALTHY_S && raw >= 1) {
        if (starting) *starting = 1;
        return raw - 1;
    }
    return raw;
}
