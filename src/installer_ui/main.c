/* installer_ui - tiny loopback HTTP bridge between the USB installer shell (run.sh) and the
 * full-screen installer page shown by a secondary Opera. Static musl ARMv7 on the car, plain
 * C99/POSIX (no pthread, no Lua).
 *
 *   installer_ui --www DIR --status FILE --req FILE [--log FILE] [--port-file FILE] [--idle SEC] [--port N] [--nograb FILE]
 *
 * Binds 127.0.0.1 only (random port unless --port), random token (from /dev/urandom). Every request
 * needs the token (query `t=` or header `X-Token:`), else 403. Port + token are written to the
 * port-file as "PORT TOKEN\n". Endpoints:
 *   GET  /status        JSON built from the key=value status file written atomically by run.sh
 *   GET  /, /index.html, /ui.css, /ui.js    page files from --www (fixed whitelist; "__TOKEN__" replaced)
 *   GET  /input?since=N[&wait=S]   commander actions newer than seq N: {"seq":M,"ev":["next",...]}. With wait=S (1..10)
 *                       and nothing new, the connection is PARKED (one slot; a newer waiter replaces it and the old
 *                       one gets an empty answer) and answered the moment an action arrives, or empty after S seconds.
 *   POST /action        body "a=install|uninstall|logs|reboot|exit|back|open-<id>|ready" (id = [a-z0-9]{1,12});
 *                       ready touches <req>.ready,
 *                       the others atomically write <req> (409 while a previous one is unconsumed)
 * Exits on a=exit, after --idle seconds without a request (default 900), or when its parent dies.
 *
 *   installer_ui --wait FILE [--ms N]    (used by run.sh instead of a `sleep 0.2` + `date` poll loop) returns 0 as soon as
 *                       FILE exists, after N ms (default 1000, max 10000), or when its parent dies. No sockets. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <stdarg.h>
#include <unistd.h>
#include "evdev.h"

#if defined(__linux__) && !defined(EVIOCGNAME)   /* <linux/input.h> is not in every musl toolchain */
#define EVIOCGNAME(len) _IOC(_IOC_READ, 'E', 0x06, len)
#endif

#if defined(__linux__)   /* ioctl numbers written out: <linux/input.h> is not in every musl toolchain */
#ifndef EVIOCGBIT
#define EVIOCGBIT(ev, len) _IOC(_IOC_READ, 'E', 0x20 + (ev), len)
#endif
#ifndef EVIOCGRAB
#define EVIOCGRAB _IOW('E', 0x90, int)
#endif
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define REQ_MAX 4096
#define BODY_MAX 64
#define FILE_MAX (256 * 1024)
#define STATUS_MAX 32768

static const char *g_www, *g_status, *g_req, *g_log, *g_portfile, *g_nograb;
static const char *g_probe, *g_inputdir = "/dev/input";
static iu_q_t g_q;
static int g_efd[16], g_eid[16], g_nefd, g_nextid;   /* g_eid: stable device id (the fd array is compacted on removal) */
static iu_own_t g_own;
static int g_gst[16], g_held[16];        /* per device: 0 not a grab candidate, 1 candidate (released), 2 grabbed; mapped keys held down */
static int g_ngr_state = -1;             /* last seen nograb state (1 = file present), -1 unknown */
static int g_wfd = -1;                   /* parked long-poll /input connection (one slot) */
static unsigned long g_wsince, g_wuntil; /* its since= and its deadline (monotonic ms) */
static long g_probe_left = 256 * 1024;   /* input-probe.log size cap */
static char g_token[33];
static volatile sig_atomic_t g_stop;

static void on_sig(int s) { (void)s; g_stop = 1; }
static unsigned long now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return (unsigned long)time(NULL) * 1000UL;
    return (unsigned long)ts.tv_sec * 1000UL + (unsigned long)(ts.tv_nsec / 1000000L);
}

/* ---------------------------------------------------------------- input probe log + evdev (key devices grabbed exclusively while the page owns the screen) */
static void probe(const char *fmt, ...)
{
    char b[300];
    va_list ap;
    int n, f;
    if (!g_probe || g_probe_left <= 0) return;
    va_start(ap, fmt);
    n = vsnprintf(b, sizeof b - 1, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n > sizeof b - 2) n = (int)sizeof b - 2;
    b[n++] = '\n';
    if (n > g_probe_left) return;
    f = open(g_probe, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (f < 0) return;
    if (write(f, b, (size_t)n) == n) g_probe_left -= n;
    close(f);
}
static void probe_file(const char *path)
{
    char b[4096];
    int f = open(path, O_RDONLY);
    ssize_t r;
    if (f < 0) { probe("%s: cannot open (%s)", path, strerror(errno)); return; }
    probe("--- %s", path);
    r = read(f, b, sizeof b - 1);
    close(f);
    if (r > 0) {
        b[r] = 0;
        if (g_probe && (long)r < g_probe_left) {
            int o = open(g_probe, O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (o >= 0) { if (write(o, b, (size_t)r) == r) g_probe_left -= r; close(o); }
        }
    }
}
/* Exclusive grab so the native screen underneath does not also get the commander. Fail-soft everywhere: any ioctl
 * error (plain file/FIFO in tests, EBUSY, ...) just means "keep reading without grab". */
static int grab_ioctl(int fd, int on)
{
#ifdef EVIOCGRAB
    return ioctl(fd, EVIOCGRAB, on);
#else
    (void)fd; (void)on; errno = ENOSYS; return -1;
#endif
}
static int nograb_now(void) { return g_nograb && access(g_nograb, F_OK) == 0; }
static void grab_probe(int i)   /* decide + log once per device, then grab unless released by the nograb switch */
{
    unsigned char evb[8], keyb[96];
    const char *why;
    memset(evb, 0, sizeof evb); memset(keyb, 0, sizeof keyb);
#if defined(EVIOCGBIT)
    if (ioctl(g_efd[i], EVIOCGBIT(0, sizeof evb), evb) < 0) { probe("dev=%d grab=skip(evbit:%s)", g_eid[i], strerror(errno)); return; }
    if (ioctl(g_efd[i], EVIOCGBIT(IU_EV_KEY, sizeof keyb), keyb) < 0) memset(keyb, 0, sizeof keyb);
    why = iu_grab_skip(evb, sizeof evb, keyb, sizeof keyb);
#else
    (void)evb; (void)keyb;
    why = "unsupported";
#endif
    if (why) { probe("dev=%d grab=skip(%s)", g_eid[i], why); return; }
    g_gst[i] = 1;
    if (nograb_now()) { probe("dev=%d grab=skip(nograb)", g_eid[i]); return; }
    if (grab_ioctl(g_efd[i], 1) == 0) { g_gst[i] = 2; probe("dev=%d grab=ok", g_eid[i]); }
    else { probe("dev=%d grab=fail(%s)", g_eid[i], strerror(errno)); g_gst[i] = 0; }
}
/* every loop tick: follow the nograb file (guard shows the native fallback popup, which needs the commander) */
static void grab_sync(void)
{
    int k, want = nograb_now();
    if (want == g_ngr_state) return;
    if (g_ngr_state >= 0) {
        for (k = 0; k < g_nefd; k++) {
            if (g_gst[k] == 2 && want) { grab_ioctl(g_efd[k], 0); g_gst[k] = 1; probe("dev=%d grab=released(nograb)", g_eid[k]); }
            else if (g_gst[k] == 1 && !want) {
                if (grab_ioctl(g_efd[k], 1) == 0) { g_gst[k] = 2; probe("dev=%d grab=ok(retaken)", g_eid[k]); }
                else { g_gst[k] = 0; probe("dev=%d grab=fail(%s)", g_eid[k], strerror(errno)); }
            }
        }
    }
    g_ngr_state = want;
}
static void input_open(void)
{
    DIR *d = opendir(g_inputdir);
    struct dirent *de;
    char p[300];
    if (!d) { probe("input dir %s: cannot open (%s)", g_inputdir, strerror(errno)); return; }
    probe("--- ls %s", g_inputdir);
    while ((de = readdir(d)) != NULL) {
        int f;
        if (de->d_name[0] == '.') continue;
        probe("%s", de->d_name);
        if (strncmp(de->d_name, "event", 5) || g_nefd >= 16) continue;
        snprintf(p, sizeof p, "%s/%s", g_inputdir, de->d_name);
        f = open(p, O_RDONLY | O_NONBLOCK);
        if (f < 0) { probe("open %s: %s", p, strerror(errno)); continue; }
        {
            char nm[96];
            nm[0] = 0;
#ifdef EVIOCGNAME
            if (ioctl(f, EVIOCGNAME(sizeof nm - 1), nm) < 0) nm[0] = 0;
            nm[sizeof nm - 1] = 0;
#endif
            probe("dev=%d = %s name=\"%s\"", g_nextid, de->d_name, nm);   /* "ev dev=N" lines below use this id */
        }
        g_eid[g_nefd] = g_nextid++;
        g_gst[g_nefd] = 0; g_held[g_nefd] = 0;
        g_efd[g_nefd++] = f;
        grab_probe(g_nefd - 1);
    }
    closedir(d);
}
/* read all pending events of fd index i; returns 0 normally, -1 when the device vanished */
static int input_read(int i)
{
    iu_ev_t ev;
    char raw[IU_EV_SIZE * 16];
    ssize_t r = read(g_efd[i], raw, sizeof raw);
    int k;
    if (r < 0) return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
    if (r == 0) return -1;
    for (k = 0; k + IU_EV_SIZE <= (int)r; k += IU_EV_SIZE) {
        const char *act[4];
        int n, j;
        memset(&ev, 0, sizeof ev);
        memcpy(&ev.sec, raw + k, sizeof(long));
        memcpy(&ev.usec, raw + k + sizeof(long), sizeof(long));
        memcpy(&ev.type, raw + k + 2 * sizeof(long), 2);
        memcpy(&ev.code, raw + k + 2 * sizeof(long) + 2, 2);
        memcpy(&ev.value, raw + k + 2 * sizeof(long) + 4, 4);
        if (ev.type != 0) probe("ev dev=%d type=%u code=%u value=%d", g_eid[i], ev.type, ev.code, ev.value);
        if (ev.type == IU_EV_KEY && iu_key_mapped(ev.code)) {
            if (ev.value == 1) g_held[i]++;
            else if (ev.value == 0 && g_held[i] > 0) g_held[i]--;
        }
        n = iu_ev_translate(&ev, act);
        if (n > 0 && !iu_own_accept(&g_own, g_eid[i], now_ms())) continue;   /* mirror node of the same event */
        for (j = 0; j < n; j++) iu_q_push(&g_q, act[j]);
    }
    return 0;
}

/* ---------------------------------------------------------------- json out */
typedef struct { char *p; size_t n, cap; } sb_t;
static void sb_c(sb_t *b, char c) { if (b->n + 1 < b->cap) b->p[b->n++] = c; b->p[b->n] = 0; }
static void sb_s(sb_t *b, const char *s) { while (*s) sb_c(b, *s++); }
static void sb_js(sb_t *b, const char *s)
{
    char t[8];
    sb_c(b, '"');
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { sb_c(b, '\\'); sb_c(b, (char)c); }
        else if (c == '\n') sb_s(b, "\\n");
        else if (c == '\t') sb_s(b, "\\t");
        else if (c < 0x20 || c == 0x7f) { snprintf(t, sizeof t, "\\u%04x", c); sb_s(b, t); }
        else sb_c(b, (char)c);
    }
    sb_c(b, '"');
}

static int read_file(const char *path, char *buf, size_t cap, size_t *len)
{
    int fd = open(path, O_RDONLY);
    size_t n = 0;
    ssize_t r;
    if (fd < 0) return -1;
    while (n + 1 < cap && (r = read(fd, buf + n, cap - 1 - n)) > 0) n += (size_t)r;
    close(fd);
    buf[n] = 0;
    if (len) *len = n;
    return 0;
}

/* key=value lines -> copy of the value (never modifies text); returns 0 when the key is absent. */
static int kvget(const char *text, const char *key, char *out, size_t cap)
{
    size_t kl = strlen(key), n;
    const char *p = text, *e;
    while (p && *p) {
        e = strchr(p, '\n');
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            n = e ? (size_t)(e - (p + kl + 1)) : strlen(p + kl + 1);
            if (n >= cap) n = cap - 1;
            memcpy(out, p + kl + 1, n);
            out[n] = 0;
            return 1;
        }
        if (!e) break;
        p = e + 1;
    }
    out[0] = 0;
    return 0;
}

static int is_state(const char *s)
{
    static const char *ok[] = { "loading", "home", "menu", "running", "ask", "done", "error", "rebooting", NULL };
    int i;
    for (i = 0; ok[i]; i++) if (s && !strcmp(s, ok[i])) return 1;
    return 0;
}
static int is_action(const char *s)
{
    static const char *ok[] = { "install", "update", "uninstall", "logs", "reboot", "exit", "yes", "no", "", NULL };
    int i;
    for (i = 0; ok[i]; i++) if (s && !strcmp(s, ok[i])) return 1;
    return 0;
}
static int id_ok(const char *s)
{
    size_t i, n = s ? strlen(s) : 0;
    if (n < 1 || n > 12) return 0;
    for (i = 0; i < n; i++) if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9'))) return 0;
    return 1;
}
/* copy at most max bytes of s, never splitting a UTF-8 sequence */
static void cut_utf8(char *s, size_t max)
{
    size_t n = strlen(s);
    if (n <= max) return;
    n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    s[n] = 0;
}
#define MAX_FEATS 16
/* ["install","logs"] from a space-separated word list (only install|uninstall|logs pass) */
static void words_json(sb_t *o, char *v)
{
    char *q, *save = NULL;
    int first = 1;
    sb_s(o, "[");
    for (q = strtok_r(v, " ", &save); q; q = strtok_r(NULL, " ", &save)) {
        if (strcmp(q, "install") && strcmp(q, "uninstall") && strcmp(q, "logs")) continue;
        if (!first) sb_c(o, ',');
        first = 0;
        sb_js(o, q);
    }
    sb_s(o, "]");
}
/* split v in place at '|' into n fields (missing ones = "") */
static void split_bar(char *v, char **f, int n)
{
    char *p = v, *end = v + strlen(v);
    int k;
    for (k = 0; k < n; k++) f[k] = end;
    f[0] = v;
    for (k = 1; k < n; k++) {
        char *bar = strchr(p, '|');
        if (!bar) break;
        *bar = 0; p = bar + 1; f[k] = p;
    }
}
/* "features":[{id,title,desc,status,on,ok,why,upd,iver, actions,reboot,version,install_desc,uninstall_desc,logs_desc,confirm}]
   from feats=a|b, f_<id>=title|desc|status|on|ok|why[|upd|iver] (upd: ''|current|update|older; the two trailing
   fields are optional, older status files have 6) and (optional) the package's menu data
   m_<id>=actions|reboot|version|install_desc|uninstall_desc|logs_desc|confirm, so the page can draw a package's
   menu the moment it is chosen (empty fields kept; a missing m_ line = empty menu data) */
static void build_features(sb_t *o, const char *raw)
{
    static char mv[1400];
    static const char *mname[4] = { "install_desc", "uninstall_desc", "logs_desc", "confirm" };
    static const size_t mlim[4] = { 80, 80, 80, 200 };
    char *m[7];
    char fl[512], v[512], key[24], *f[8], *q, *save = NULL;
    int n = 0, first = 1, k;
    static const size_t lim[3] = { 40, 120, 80 };
    sb_s(o, "[");
    if (kvget(raw, "feats", fl, sizeof fl)) {
        for (q = strtok_r(fl, "|", &save); q && n < MAX_FEATS; q = strtok_r(NULL, "|", &save)) {
            char *p;
            if (!id_ok(q)) continue;
            snprintf(key, sizeof key, "f_%s", q);
            if (!kvget(raw, key, v, sizeof v)) continue;
            for (k = 0; k < 8; k++) f[k] = v + strlen(v);
            f[0] = v;
            for (k = 1, p = v; k < 8; k++) {
                char *bar = strchr(p, '|');
                if (!bar) break;
                *bar = 0; p = bar + 1; f[k] = p;
            }
            for (k = 0; k < 3; k++) cut_utf8(f[k], lim[k]);
            cut_utf8(f[5], 60);
            cut_utf8(f[7], 40);
            if (strcmp(f[6], "current") && strcmp(f[6], "update") && strcmp(f[6], "older")) f[6] = f[7] + strlen(f[7]);
            if (!first) sb_c(o, ',');
            first = 0; n++;
            sb_s(o, "{\"id\":"); sb_js(o, q);
            sb_s(o, ",\"title\":"); sb_js(o, f[0]);
            sb_s(o, ",\"desc\":"); sb_js(o, f[1]);
            sb_s(o, ",\"status\":"); sb_js(o, f[2]);
            sb_s(o, ",\"on\":"); sb_s(o, f[3][0] == '1' ? "true" : "false");
            sb_s(o, ",\"ok\":"); sb_s(o, f[4][0] == '0' ? "false" : "true");
            sb_s(o, ",\"why\":"); sb_js(o, f[5]);
            sb_s(o, ",\"upd\":"); sb_js(o, f[6]);
            sb_s(o, ",\"iver\":"); sb_js(o, f[7]);
            snprintf(key, sizeof key, "m_%s", q);
            kvget(raw, key, mv, sizeof mv);
            split_bar(mv, m, 7);
            cut_utf8(m[2], 40);
            sb_s(o, ",\"actions\":"); words_json(o, m[0]);
            sb_s(o, ",\"reboot\":"); words_json(o, m[1]);
            sb_s(o, ",\"version\":"); sb_js(o, m[2]);
            for (k = 0; k < 4; k++) {
                cut_utf8(m[3 + k], mlim[k]);
                sb_s(o, ",\""); sb_s(o, mname[k]); sb_s(o, "\":"); sb_js(o, m[3 + k]);
            }
            sb_c(o, '}');
        }
    }
    sb_s(o, "]");
}
/* "pkg":{actions,reboot (arrays of install|uninstall|logs only), install_desc, uninstall_desc, logs_desc, confirm}
   from pk_* lines of the package that is open (empty/absent at home) */
static void build_words(sb_t *o, const char *raw, const char *key)
{
    char v[128];
    kvget(raw, key, v, sizeof v);
    words_json(o, v);
}
static void build_pkg(sb_t *o, const char *raw)
{
    static const char *keys[4] = { "pk_install_desc", "pk_uninstall_desc", "pk_logs_desc", "pk_uninstall_confirm" };
    static const char *names[4] = { "install_desc", "uninstall_desc", "logs_desc", "confirm" };
    static const size_t lim[4] = { 80, 80, 80, 200 };
    char v[512];
    int i;
    sb_s(o, "{\"actions\":"); build_words(o, raw, "pk_actions");
    sb_s(o, ",\"reboot\":"); build_words(o, raw, "pk_reboot");
    for (i = 0; i < 4; i++) {
        v[0] = 0;
        kvget(raw, keys[i], v, sizeof v);
        cut_utf8(v, lim[i]);
        sb_s(o, ",\""); sb_s(o, names[i]); sb_s(o, "\":"); sb_js(o, v);
    }
    sb_c(o, '}');
}
static long num(const char *s, long lo, long hi)
{
    long v = 0;
    int any = 0;
    for (; s && *s >= '0' && *s <= '9'; s++) { v = v * 10 + (*s - '0'); any = 1; if (v > hi) return hi; }
    if (!any || v < lo) return lo;
    return v;
}

static void tail_lines(sb_t *o, int want)
{
    static char buf[8192];
    size_t n = 0;
    char *lines[16];
    int cnt = 0, i;
    char *p;
    sb_s(o, "[");
    if (g_log && read_file(g_log, buf, sizeof buf, &n) == 0) {
        if (n > 4000) { memmove(buf, buf + n - 4000, 4000); buf[4000] = 0; n = 4000; }
        for (p = strtok(buf, "\n"); p; p = strtok(NULL, "\n")) {
            if (!*p) continue;
            if (cnt == 16) { memmove(lines, lines + 1, sizeof(lines[0]) * 15); cnt = 15; }
            lines[cnt++] = p;
        }
        for (i = cnt > want ? cnt - want : 0; i < cnt; i++) {
            if (i > (cnt > want ? cnt - want : 0)) sb_c(o, ',');
            if (strlen(lines[i]) > 160) lines[i][160] = 0;
            sb_js(o, lines[i]);
        }
    }
    sb_s(o, "]");
}

/* Build the /status JSON. Missing/garbled status file -> state "wait". */
static void build_status(sb_t *o)
{
    static char raw[STATUS_MAX];
    char v[512], tmp[16];
    int have = read_file(g_status, raw, sizeof raw, NULL) == 0;
    if (!have) raw[0] = 0;
    sb_s(o, "{\"state\":");
    kvget(raw, "state", v, sizeof v);
    sb_js(o, is_state(v) ? v : "wait");
    sb_s(o, ",\"action\":");
    kvget(raw, "action", v, sizeof v);
    sb_js(o, is_action(v) ? v : "");
    kvget(raw, "pct", v, sizeof v);
    snprintf(tmp, sizeof tmp, "%ld", num(v, 0, 100));
    sb_s(o, ",\"pct\":"); sb_s(o, tmp);
    kvget(raw, "step", v, sizeof v);
    sb_s(o, ",\"step\":"); sb_js(o, v);
    kvget(raw, "msg", v, sizeof v);
    sb_s(o, ",\"msg\":"); sb_js(o, v);
    kvget(raw, "installed", v, sizeof v);
    sb_s(o, ",\"installed\":"); sb_s(o, v[0] == '1' ? "true" : "false");
    kvget(raw, "version", v, sizeof v);
    sb_s(o, ",\"version\":"); sb_js(o, v);
    kvget(raw, "stepi", v, sizeof v);
    snprintf(tmp, sizeof tmp, "%ld", num(v, 0, 99));
    sb_s(o, ",\"stepi\":"); sb_s(o, tmp);
    kvget(raw, "countdown", v, sizeof v);
    snprintf(tmp, sizeof tmp, "%ld", num(v, 0, 999));
    sb_s(o, ",\"countdown\":"); sb_s(o, tmp);
    kvget(raw, "reboot_pending", v, sizeof v);
    sb_s(o, ",\"reboot_pending\":"); sb_s(o, v[0] == '1' ? "1" : "0");
    kvget(raw, "logs_all", v, sizeof v);
    sb_s(o, ",\"logs_all\":"); sb_s(o, v[0] == '1' ? "1" : "0");
    kvget(raw, "ask_h", v, sizeof v);
    sb_s(o, ",\"ask_h\":"); sb_js(o, v);
    kvget(raw, "ask_yes", v, sizeof v);
    sb_s(o, ",\"ask_yes\":"); sb_js(o, v);
    kvget(raw, "ask_no", v, sizeof v);
    sb_s(o, ",\"ask_no\":"); sb_js(o, v);
    kvget(raw, "started", v, sizeof v);
    sb_s(o, ",\"started\":"); sb_js(o, v);
    kvget(raw, "total", v, sizeof v);
    snprintf(tmp, sizeof tmp, "%ld", num(v, 0, 999999));
    sb_s(o, ",\"total\":"); sb_s(o, tmp);
    kvget(raw, "stepup", v, sizeof v);
    snprintf(tmp, sizeof tmp, "%ld", v[0] ? num(v, 0, 999999) : -1L);
    sb_s(o, ",\"stepup\":"); sb_s(o, tmp);
    sb_s(o, ",\"stept\":[");
    if (kvget(raw, "stept", v, sizeof v)) {
        char *q, *save = NULL;
        int first = 1;
        for (q = strtok_r(v, "|", &save); q; q = strtok_r(NULL, "|", &save)) {
            snprintf(tmp, sizeof tmp, "%ld", num(q, 0, 999999));   /* non-numeric -> 0 */
            if (!first) sb_c(o, ',');
            first = 0;
            sb_s(o, tmp);
        }
    }
    sb_s(o, "],\"steps\":[");
    if (kvget(raw, "steps", v, sizeof v)) {
        char *q, *save = NULL;
        int first = 1;
        for (q = strtok_r(v, "|", &save); q; q = strtok_r(NULL, "|", &save)) {
            if (!first) sb_c(o, ',');
            first = 0;
            sb_js(o, q);
        }
    }
    sb_s(o, "],\"feature\":");
    kvget(raw, "feature", v, sizeof v);
    sb_js(o, id_ok(v) ? v : "");
    sb_s(o, ",\"features\":");
    build_features(o, raw);
    sb_s(o, ",\"pkg\":");
    build_pkg(o, raw);
    sb_s(o, ",\"log_tail\":");
    tail_lines(o, 4);
    sb_s(o, "}");
}

/* ---------------------------------------------------------------- http */
static int send_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        p += w; n -= (size_t)w;
    }
    return 0;
}
static void reply(int fd, int code, const char *ctype, const char *body, size_t n)
{
    char h[256];
    const char *t = code == 200 ? "OK" : code == 204 ? "No Content" : code == 400 ? "Bad Request" :
                    code == 403 ? "Forbidden" : code == 404 ? "Not Found" : code == 405 ? "Method Not Allowed" :
                    code == 409 ? "Conflict" : code == 413 ? "Payload Too Large" : "Error";
    int m = snprintf(h, sizeof h, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\n"
                     "Cache-Control: no-store\r\nConnection: close\r\n\r\n", code, t, ctype, (unsigned long)n);
    if (send_all(fd, h, (size_t)m) == 0 && n) send_all(fd, body, n);
}
static void reply_err(int fd, int code) { reply(fd, code, "text/plain", "", 0); }

static int token_ok(const char *query, const char *hdrs)
{
    const char *p;
    if (query) {
        for (p = query; *p; ) {
            if ((p == query || p[-1] == '&') && !strncmp(p, "t=", 2) && !strncmp(p + 2, g_token, 32) &&
                (p[34] == 0 || p[34] == '&')) return 1;
            p = strchr(p, '&');
            if (!p) break;
            p++;
        }
    }
    for (p = hdrs; p && *p; ) {
        if (!strncasecmp(p, "x-token:", 8)) {
            p += 8;
            while (*p == ' ') p++;
            if (!strncmp(p, g_token, 32) && (p[32] == '\r' || p[32] == '\n' || p[32] == 0)) return 1;
        }
        p = strstr(p, "\r\n");
        if (!p) break;
        p += 2;
    }
    return 0;
}

static int write_atomic(const char *path, const char *text)
{
    char tmp[600];
    int fd;
    size_t n = strlen(text);
    snprintf(tmp, sizeof tmp, "%s.tmp%d", path, (int)getpid());
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (write(fd, text, n) != (ssize_t)n) { close(fd); unlink(tmp); return -1; }
    close(fd);
    if (rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

static void serve_static(int fd, const char *name, const char *ctype)
{
    static char buf[FILE_MAX], out[FILE_MAX + 1024];
    char path[1024];
    size_t n, i, o = 0, tl = strlen("__TOKEN__");
    snprintf(path, sizeof path, "%s/%s", g_www, name);
    if (read_file(path, buf, sizeof buf, &n) != 0) { reply_err(fd, 404); return; }
    for (i = 0; i < n && o + 40 < sizeof out; ) {
        if (n - i >= tl && !memcmp(buf + i, "__TOKEN__", tl)) { memcpy(out + o, g_token, 32); o += 32; i += tl; }
        else out[o++] = buf[i++];
    }
    reply(fd, 200, ctype, out, o);
}

/* long-poll /input: answer (and close) the parked connection */
static void wait_flush(void)
{
    char out[512];
    int n;
    if (g_wfd < 0) return;
    n = iu_q_json(&g_q, g_wsince, out, sizeof out);
    reply(g_wfd, 200, "application/json", out, n > 0 ? (size_t)n : 0);
    close(g_wfd);
    g_wfd = -1;
}

/* returns 1 when the helper must exit, 2 when the connection was parked (the caller must NOT close it) */
static int handle(int fd)
{
    char req[REQ_MAX + 1], *hdr_end, *line_end, *query, *sp, *hdrs;
    size_t got = 0, body_len = 0, have_body;
    int is_post;
    char path[256];
    int is_probe = 0;
    long clen = -1;
    const char *p;

    while (got < REQ_MAX) {
        ssize_t r = recv(fd, req + got, REQ_MAX - got, 0);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; break; }
        got += (size_t)r;
        req[got] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[got] = 0;
    hdr_end = strstr(req, "\r\n\r\n");
    if (!hdr_end) { reply_err(fd, got >= REQ_MAX ? 413 : 400); return 0; }
    *hdr_end = 0;
    line_end = strstr(req, "\r\n");
    if (line_end) *line_end = 0;
    hdrs = line_end ? line_end + 2 : (char *)"";
    if (!strncmp(req, "GET ", 4)) is_post = 0;
    else if (!strncmp(req, "POST ", 5)) is_post = 1;
    else { reply_err(fd, 405); return 0; }
    sp = strchr(req, ' ') + 1;
    {
        char *e = strchr(sp, ' ');
        size_t l;
        if (!e || strncmp(e + 1, "HTTP/1.", 7)) { reply_err(fd, 400); return 0; }
        *e = 0;
        l = strlen(sp);
        if (l == 0 || l >= sizeof path || sp[0] != '/') { reply_err(fd, 400); return 0; }
        memcpy(path, sp, l + 1);
    }
    query = strchr(path, '?');
    if (query) *query++ = 0;
    if (!token_ok(query, hdrs)) { reply_err(fd, 403); return 0; }

    if (!is_post) {
        if (!strcmp(path, "/status")) {
            static char out[STATUS_MAX * 2];
            sb_t b = { out, 0, sizeof out };
            build_status(&b);
            reply(fd, 200, "application/json", out, b.n);
        } else if (!strcmp(path, "/input")) {
            char out[512];
            unsigned long since = 0, wait = 0;
            const char *q = query ? strstr(query, "since=") : NULL;
            int n;
            if (q) since = strtoul(q + 6, NULL, 10);
            q = query ? strstr(query, "wait=") : NULL;
            if (q) wait = strtoul(q + 5, NULL, 10);
            if (wait > 10) wait = 10;
            if (wait > 0 && since == g_q.seq) {   /* nothing new: park it (a newer waiter replaces an older one) */
                wait_flush();
                g_wfd = fd; g_wsince = since; g_wuntil = now_ms() + wait * 1000UL;
                return 2;
            }
            n = iu_q_json(&g_q, since, out, sizeof out);
            reply(fd, 200, "application/json", out, n > 0 ? (size_t)n : 0);
        } else if (!strcmp(path, "/") || !strcmp(path, "/index.html")) serve_static(fd, "index.html", "text/html; charset=utf-8");
        else if (!strcmp(path, "/ui.css")) serve_static(fd, "ui.css", "text/css; charset=utf-8");
        else if (!strcmp(path, "/ui.js")) serve_static(fd, "ui.js", "application/javascript; charset=utf-8");
        else reply_err(fd, 404);
        return 0;
    }

    if (strcmp(path, "/action") && strcmp(path, "/probe")) { reply_err(fd, 404); return 0; }
    is_probe = !strcmp(path, "/probe");
    for (p = hdrs; p && *p; ) {
        if (!strncasecmp(p, "content-length:", 15)) {
            char *end;
            clen = strtol(p + 15, &end, 10);
            if (end == p + 15 || clen < 0) clen = -2;
            break;
        }
        p = strstr(p, "\r\n");
        if (!p) break;
        p += 2;
    }
    if (clen < 0) { reply_err(fd, 400); return 0; }
    if (clen > BODY_MAX) { reply_err(fd, 413); return 0; }
    body_len = (size_t)clen;
    have_body = got - (size_t)(hdr_end + 4 - req);
    if (have_body > body_len) { reply_err(fd, 400); return 0; }
    while (have_body < body_len) {
        ssize_t r = recv(fd, hdr_end + 4 + have_body, body_len - have_body, 0);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; reply_err(fd, 400); return 0; }
        have_body += (size_t)r;
    }
    hdr_end[4 + body_len] = 0;
    {
        const char *a = hdr_end + 4;
        char rp[1100];
        if (is_probe) {   /* page-side DOM key diagnostics: "k=<keyCode>" */
            long kc = (!strncmp(a, "k=", 2) && a[2] >= '0' && a[2] <= '9') ? strtol(a + 2, NULL, 10) : -1;
            if (kc < 0 || kc > 999) { reply_err(fd, 400); return 0; }
            probe("dom keydown keyCode=%ld", kc);
            reply(fd, 204, "text/plain", "", 0);
            return 0;
        }
        if (strncmp(a, "a=", 2) != 0) { reply_err(fd, 400); return 0; }
        a += 2;
        snprintf(rp, sizeof rp, "%s.ready", g_req);
        if (!strcmp(a, "ready")) {
            int f = open(rp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (f >= 0) close(f);
            reply(fd, 204, "text/plain", "", 0);
            return 0;
        }
        if (strcmp(a, "install") && strcmp(a, "update") && strcmp(a, "uninstall") && strcmp(a, "logs") &&
            strcmp(a, "logs-all") && strcmp(a, "reboot") && strcmp(a, "later") && strcmp(a, "exit") && strcmp(a, "back") &&
            strcmp(a, "yes") && strcmp(a, "no") &&
            !(!strncmp(a, "open-", 5) && id_ok(a + 5))) { reply_err(fd, 400); return 0; }
        if (access(g_req, F_OK) == 0) { reply_err(fd, 409); return 0; }
        {
            char line[40];
            snprintf(line, sizeof line, "%s\n", a);
            if (write_atomic(g_req, line) != 0) { reply_err(fd, 400); return 0; }
        }
        reply(fd, 204, "text/plain", "", 0);
        return !strcmp(a, "exit");
    }
}

static int gen_token(void)
{
    unsigned char r[16];
    int fd = open("/dev/urandom", O_RDONLY), i;
    ssize_t n = 0;
    if (fd >= 0) { n = read(fd, r, sizeof r); close(fd); }
    if (n != (ssize_t)sizeof r) return -1;
    for (i = 0; i < 16; i++) snprintf(g_token + 2 * i, 3, "%02x", r[i]);
    return 0;
}

int main(int argc, char **argv)
{
    int i, ls, port = 0, idle = 900, one = 1;
    struct sockaddr_in a;
    socklen_t al = sizeof a;
    pid_t parent = getppid();
    time_t last;
    char pf[64];

    const char *waitf = NULL;
    long waitms = 1000;

    for (i = 1; i + 1 < argc; i += 2) {
        if (!strcmp(argv[i], "--www")) g_www = argv[i + 1];
        else if (!strcmp(argv[i], "--wait")) waitf = argv[i + 1];
        else if (!strcmp(argv[i], "--ms")) waitms = atol(argv[i + 1]);
        else if (!strcmp(argv[i], "--status")) g_status = argv[i + 1];
        else if (!strcmp(argv[i], "--req")) g_req = argv[i + 1];
        else if (!strcmp(argv[i], "--log")) g_log = argv[i + 1];
        else if (!strcmp(argv[i], "--port-file")) g_portfile = argv[i + 1];
        else if (!strcmp(argv[i], "--idle")) idle = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--port")) port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--probe")) g_probe = argv[i + 1];
        else if (!strcmp(argv[i], "--nograb")) g_nograb = argv[i + 1];
        else if (!strcmp(argv[i], "--input-dir")) g_inputdir = argv[i + 1];
        else { fprintf(stderr, "bad arg %s\n", argv[i]); return 2; }
    }
    if (waitf) {   /* waiter mode: block until FILE exists / N ms passed / parent died */
        unsigned long end;
        struct timespec nap = { 0, 20 * 1000000L };
        if (waitms < 1) waitms = 1;
        if (waitms > 10000) waitms = 10000;
        end = now_ms() + (unsigned long)waitms;
        while (access(waitf, F_OK) != 0 && now_ms() < end && getppid() == parent) nanosleep(&nap, NULL);
        return 0;
    }
    if (!g_www || !g_status || !g_req || port < 0 || port > 65535 || idle < 1) {
        fprintf(stderr, "usage: installer_ui --www DIR --status FILE --req FILE [--log F] [--port-file F] [--idle S] [--port N]\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    if (gen_token() != 0) { fprintf(stderr, "no entropy\n"); return 1; }
    ls = socket(AF_INET, SOCK_STREAM, 0);
    if (ls < 0) return 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((unsigned short)port);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) != 0 || listen(ls, 8) != 0 ||
        getsockname(ls, (struct sockaddr *)&a, &al) != 0) { perror("bind"); return 1; }
    snprintf(pf, sizeof pf, "%d %s\n", (int)ntohs(a.sin_port), g_token);
    if (g_portfile) { if (write_atomic(g_portfile, pf) != 0) return 1; }
    else fputs(pf, stdout), fflush(stdout);
    if (!g_nograb) {   /* default: "nograb" next to the status file */
        static char ng[300];
        const char *sl = strrchr(g_status, '/');
        if (sl) snprintf(ng, sizeof ng, "%.*s/nograb", (int)(sl - g_status), g_status);
        else snprintf(ng, sizeof ng, "nograb");
        g_nograb = ng;
    }
    if (g_probe) { probe("=== installer_ui input probe (pid %d) ===", (int)getpid()); probe_file("/proc/bus/input/devices"); }
    input_open();
    last = time(NULL);
    while (!g_stop) {
        int mx = ls, k, sr;
        fd_set rf;
        struct timeval tv = { 0, 400000 };   /* also the nograb polling period */
        FD_ZERO(&rf);
        FD_SET(ls, &rf);
        for (k = 0; k < g_nefd; k++) { FD_SET(g_efd[k], &rf); if (g_efd[k] > mx) mx = g_efd[k]; }
        if (g_wfd >= 0) { FD_SET(g_wfd, &rf); if (g_wfd > mx) mx = g_wfd; }
        sr = select(mx + 1, &rf, NULL, NULL, &tv);
        if (sr > 0 && g_wfd >= 0 && FD_ISSET(g_wfd, &rf)) { close(g_wfd); g_wfd = -1; }   /* the page went away (EOF) */
        if (sr > 0) {
            /* highest index first: removal moves the LAST entry (already handled) into the freed slot */
            for (k = g_nefd - 1; k >= 0; k--) {
                if (FD_ISSET(g_efd[k], &rf) && input_read(k) < 0) {
                    probe("dev=%d gone", g_eid[k]);
                    iu_own_gone(&g_own, g_eid[k]);
                    close(g_efd[k]);
                    g_nefd--; g_efd[k] = g_efd[g_nefd]; g_eid[k] = g_eid[g_nefd]; g_gst[k] = g_gst[g_nefd]; g_held[k] = g_held[g_nefd];
                }
            }
        }
        grab_sync();
        if (g_wfd >= 0 && (g_q.seq != g_wsince || now_ms() >= g_wuntil)) wait_flush();
        if (sr > 0 && FD_ISSET(ls, &rf)) {
            int c = accept(ls, NULL, NULL);
            if (c >= 0) {
                struct timeval to = { 3, 0 };
                int quit;
                setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &to, sizeof to);
                setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &to, sizeof to);
                last = time(NULL);
                quit = handle(c);
                if (quit != 2) close(c);
                if (quit == 1) break;
            }
        }
        if (getppid() != parent) break;
        if (time(NULL) - last > idle) break;
    }
    if (g_wfd >= 0) close(g_wfd);
    close(ls);
    /* shutdown: a mapped key still held on a grabbed device -> wait (<= 700 ms) for its release before ungrab, so the
     * system never gets an orphan key-up */
    {
        unsigned long end = now_ms() + 700UL;
        for (;;) {
            int k, held = 0, mx = -1;
            fd_set rf;
            struct timeval tv = { 0, 50000 };
            FD_ZERO(&rf);
            for (k = 0; k < g_nefd; k++)
                if (g_gst[k] == 2 && g_held[k] > 0) { held = 1; FD_SET(g_efd[k], &rf); if (g_efd[k] > mx) mx = g_efd[k]; }
            if (!held || now_ms() >= end) break;
            if (select(mx + 1, &rf, NULL, NULL, &tv) > 0)
                for (k = 0; k < g_nefd; k++) if (FD_ISSET(g_efd[k], &rf)) (void)input_read(k);
        }
        for (i = 0; i < g_nefd; i++) { if (g_gst[i] == 2) grab_ioctl(g_efd[i], 0); close(g_efd[i]); }
    }
    return 0;
}
