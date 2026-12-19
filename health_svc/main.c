/* health_svc - "System Health" backend of the Mazda Applications-menu app.
 *
 * Runs early from sm.conf (marker <!--health_svc-->). Loopback HTTP 127.0.0.1:47670 (CORS *):
 *   GET  /services                 status of every mod service (process facts from /proc + each service's own mode fields)
 *   GET  /logs?svc=<id>&lines=<N>  tail of a whitelisted log (N <= 500)
 *   POST /favorite                 consume a recent physical Favorite short press
 *   POST /restart  svc=<id>        usercfg | navigation_hud_svc | drive_assist_svc | btle_svc only; async (202), one at a time
 * Pure logic lives in health_logic.{c,h} (host-tested). C99/POSIX + pthread, static musl ARMv7 on the car. */
#define _GNU_SOURCE
#include "health_logic.h"
#include "favorite_signal.h"
#include "single_inst.h"
#include "splim_util.h"
#include "log_time.h"
#include "hudlog.h"
#include "usercfg_net.h"
#include "usercfg_logic.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define LOG_MAX (256 * 1024)
#define MAX_BINS 8
#define ALERT_POLL_MS 15000        /* refresh of cached /speedalert (D-Bus read in usercfg worker) */
#define ALERT_RETRY_MS 8000        /* after a failed/409 read, keep last good value and retry later */

static const char *g_logpath = "/data_persist/hudlogs/health_svc.log";
static const char *g_proc = "/proc";
static const char *g_tmp = "/tmp";
static const char *g_logdir = "/data_persist/hudlogs";
static const char *g_persist = "/data_persist";
static int g_port = HL_PORT;
static int g_p_uc = UC_PORT, g_p_nh = 47660, g_p_da = UC_DA_CB_PORT, g_p_bt = UC_BT_CB_PORT, g_p_cp = 47663;
static long g_wait_ms = 5000;
static struct { char name[32]; char path[256]; } g_bins[MAX_BINS];
static int g_nbins;
static volatile sig_atomic_t g_stop = 0;
static long g_start_ms;

static pthread_mutex_t g_logmu = PTHREAD_MUTEX_INITIALIZER;
static HudLog *g_hl;

static void ulog(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    char lts[LOG_TIME_LEN + 1];
    log_time_now(lts);
    int n = snprintf(line, sizeof line, "%s [%ld] ", lts, splim_now_ms() / 1000);
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
    va_end(ap);
    strcat(line, "\n");
    pthread_mutex_lock(&g_logmu);
    if (!g_hl) g_hl = hlg_open_path(g_logpath);
    pthread_mutex_unlock(&g_logmu);
    hlg_write(g_hl, line, strlen(line), 0);
}

static void on_term(int s) { (void)s; g_stop = 1; }

/* ------------------------------------------------------------------ paths */
static void log_path(int idx, int old, char *out, size_t cap)
{
    char latest[320], prev[320];   /* newest day/part file of the prefix in the central log dir; old=1: the one before it */
    hlg_latest_path(g_logdir, HL_SVCS[idx].log, latest, sizeof latest, prev, sizeof prev);
    snprintf(out, cap, "%s", old ? prev : latest);
}

static const char *bin_path(int idx)
{
    int i;
    for (i = 0; i < g_nbins; i++) if (!strcmp(g_bins[i].name, HL_SVCS[idx].name)) return g_bins[i].path;
    return HL_SVCS[idx].bin;
}

/* ------------------------------------------------------------------ collector */
static pthread_mutex_t g_cmu = PTHREAD_MUTEX_INITIALIZER;
static char g_cache[48 * 1024];
static long g_cache_ms;

static HlTrack g_track[HL_NSVC];
static int g_track_init;
static pthread_mutex_t g_tmu = PTHREAD_MUTEX_INITIALIZER;   /* g_track: collector + /ack */
static long g_sys_up_s;
static char g_alert_kv[64];                                  /* cached `alert=N;alertfailed=0|1` of usercfg (collector only) */
static long g_alert_ms;
static int g_alert_ok;

static int probe(int port, const char *path, char *kv, size_t cap)
{
    int code = uc_net_call(port, "GET", path, NULL, kv, cap, 1000);
    if (code == 200) return 1;
    kv[0] = 0;
    return -1;
}

static long g_self_start_s = 0;   /* health_svc own start, s after boot (0 unknown) */

static void collect(void)
{
    static char out[sizeof g_cache];
    HlBuf b;
    long page_kb = sysconf(_SC_PAGESIZE) / 1024, hz = sysconf(_SC_CLK_TCK);
    char upbuf[64], snapshot[HL_KV_MAX], btle_kv[HL_KV_MAX], nh_src[HL_KV_MAX];
    double sysup = 0;
    int i;
    snapshot[0] = 0;
    btle_kv[0] = 0;
    nh_src[0] = 0;
    upbuf[0] = 0;
    {
        char p[320];
        snprintf(p, sizeof p, "%s/uptime", g_proc);
        if (hl_read_file(p, upbuf, sizeof upbuf) > 0) sysup = atof(upbuf);
    }
    pthread_mutex_lock(&g_tmu);
    if (!g_track_init) {
        char sb[512]; long sst = -1;
        for (i = 0; i < HL_NSVC; i++) hl_track_init(&g_track[i]);
        if (hl_read_file("/proc/self/stat", sb, sizeof sb) > 0 && hl_parse_stat(sb, &sst) && sst >= 0)
            g_self_start_s = sst / (hz > 0 ? hz : 100);
        g_track_init = 1;
    }
    g_sys_up_s = (long)sysup;
    pthread_mutex_unlock(&g_tmu);
    hl_buf_init(&b, out, sizeof out);
    hl_buf_raw(&b, "[");
    for (i = 0; i < HL_NSVC; i++) {
        HlFacts f;
        char path[320], last[HL_LOG_LINE_MAX + 2], tail[4096];
        int pid = 0;
        long st = 0;
        memset(&f, 0, sizeof f);
        f.lib_loaded = -1;
        f.crash = -1;
        f.since_restart_s = -1;
        f.sys_up_s = (long)sysup;
        if (i == HL_SELF) {
            char sm[96];
            f.running = 1; f.count = 1; f.pid = (int)getpid();
            f.uptime_s = (splim_now_ms() - g_start_ms) / 1000;
            f.rss_kb = hl_read_file("/proc/self/statm", sm, sizeof sm) > 0 ? hl_parse_statm_rss_kb(sm, page_kb) : -1;
        } else {
            f.count = hl_proc_find(g_proc, HL_SVCS[i].proc, &pid, &st, &f.rss_kb, page_kb);
            f.running = f.count > 0;
            if (f.running) {
                f.pid = pid;
                f.uptime_s = hl_uptime_s(st, hz, sysup);
                if (HL_SVCS[i].lib) {
                    snprintf(path, sizeof path, "%s/%d/maps", g_proc, pid);
                    f.lib_loaded = hl_file_contains(path, HL_SVCS[i].lib);
                }
            }
        }
        if (f.running && HL_SVCS[i].probe != HL_PROBE_NONE) {
            if (HL_SVCS[i].probe == HL_PROBE_SETTINGS) {
                long nowm = splim_now_ms();
                f.probed = probe(g_p_uc, "/settings", f.kv, sizeof f.kv);
                if (f.probed > 0 && (!g_alert_ms || nowm - g_alert_ms > (g_alert_ok ? ALERT_POLL_MS : ALERT_RETRY_MS))) {   /* slow D-Bus read: rarely, cached */
                    char ab[96];
                    g_alert_ms = nowm;
                    g_alert_ok = probe(g_p_uc, "/speedalert", ab, sizeof ab) > 0;   /* 409/fail: keep last good g_alert_kv */
                    if (g_alert_ok) snprintf(g_alert_kv, sizeof g_alert_kv, "%s", ab);
                }
                if (g_alert_kv[0] && strlen(f.kv) + strlen(g_alert_kv) + 2 < sizeof f.kv) { strcat(f.kv, ";"); strcat(f.kv, g_alert_kv); }
            } else if (HL_SVCS[i].probe == HL_PROBE_SNAPSHOT) {
                f.probed = probe(g_p_nh, "/hud/snapshot", f.kv, sizeof f.kv);
                if (f.probed > 0) {
                    snprintf(snapshot, sizeof snapshot, "%s", f.kv);
                    if (probe(g_p_nh, "/hud/sources", nh_src, sizeof nh_src) > 0) {
                        hl_kv_dots_to_us(nh_src);
                        if (strlen(f.kv) + strlen(nh_src) + 24 < sizeof f.kv) { strcat(f.kv, "\nsnapshot_ok=1\n"); strcat(f.kv, nh_src); }
                    } else strcat(f.kv, "\nsnapshot_ok=0");
                }
            } else {
                f.probed = probe(i == HL_DRIVE ? g_p_da : g_p_bt, "/health", f.kv, sizeof f.kv);
                if (i == HL_BTLE && f.probed > 0) snprintf(btle_kv, sizeof btle_kv, "%s", f.kv);
                if (i == HL_DRIVE && f.probed > 0) {
                    char sp[320], as[64];
                    size_t l = strlen(f.kv);
                    snprintf(sp, sizeof sp, "%s/splimd/autostreet.state", g_persist);
                    if (hl_read_file(sp, as, sizeof as) > 0) {
                        char *nl = strchr(as, '\n');
                        if (nl) *nl = 0;
                        for (nl = as; *nl; nl++) if (*nl == ';') *nl = ' ';
                        if (l + strlen(as) + 12 < sizeof f.kv) snprintf(f.kv + l, sizeof f.kv - l, ";as_state=%s", as);
                    }
                }
            }
        }
        if (i == HL_CARPLAY) {
            char own[48];
            hl_kv_strip_prefix(nh_src, "carplay_", f.kv, sizeof f.kv);   /* per-source raw data kept by navigation_hud_svc */
            if (hl_kv_get(snapshot, "nav_owner", own, sizeof own) && strlen(f.kv) + strlen(own) + 16 < sizeof f.kv)
                { size_t l = strlen(f.kv); snprintf(f.kv + l, sizeof f.kv - l, "%snav_owner=%s", l ? ";" : "", own); }
            if (f.running) {   /* the .so's own read-only endpoint (127.0.0.1:47663), keys prefixed so_ */
                char sob[HL_KV_MAX];
                int ok = probe(g_p_cp, "/health", sob, sizeof sob);
                size_t l = strlen(f.kv);
                snprintf(f.kv + l, sizeof f.kv - l, "%sso_up=%d", l ? ";" : "", ok > 0 ? 1 : 0);
                if (ok > 0) hl_kv_append_prefixed(f.kv, sizeof f.kv, sob, "so_", "svc");
            }
        }
        if (i == HL_SHIM) {
            char cb[16], v[64];
            snprintf(path, sizeof path, "%s/btle_shim/btle_off", g_persist);
            f.flag_off = access(path, F_OK) == 0;
            snprintf(path, sizeof path, "%s/btle_shim/btle_crash", g_persist);
            {
                int raw = hl_read_file(path, cb, sizeof cb) > 0 ? hl_parse_counter(cb) : 0, starting = 0;
                f.crash = hl_shim_crashes(raw, f.running, f.lib_loaded, f.uptime_s, &starting);
                snprintf(f.kv, sizeof f.kv, "btle_off=%d;crash=%d;crash_raw=%d;shim_starting=%d", f.flag_off, f.crash, raw, starting);
            }
            if (btle_kv[0]) {     /* BLE link as seen by btle_svc (shim -> UDP -> btle_svc) */
                static const char *keys[] = { "link", "ble_age_s", "vietmap_active", "source" };
                size_t k;
                for (k = 0; k < sizeof keys / sizeof keys[0]; k++)
                    if (hl_kv_get(btle_kv, keys[k], v, sizeof v)) { size_t l = strlen(f.kv); snprintf(f.kv + l, sizeof f.kv - l, ";%s=%s", keys[k], v); }
            }
        }
        if (i != HL_SELF) {
            pthread_mutex_lock(&g_tmu);
            {
                int o_pid = g_track[i].pid;
                int why = hl_track_update(&g_track[i], f.running, f.pid, st, hz, (long)sysup, hl_svc_on_demand(i), g_self_start_s);
                if (why)
                    ulog("restart counted %s: pid %d->%d start=%lds sysup=%lds reason=%s", HL_SVCS[i].name, o_pid, f.pid,
                         hz > 0 ? st / hz : 0, (long)sysup, hl_restart_reason(why));
            }
            f.restarts = g_track[i].restarts;
            f.hold = hl_track_hold(&g_track[i], (long)sysup);
            f.since_restart_s = g_track[i].last_restart_s >= 0 ? (long)sysup - g_track[i].last_restart_s : -1;
            pthread_mutex_unlock(&g_tmu);
        }
        last[0] = 0;
        log_path(i, 0, path, sizeof path);
        if (hl_read_tail(path, tail, sizeof tail) > 0) hl_tail_lines(tail, strlen(tail), 1, last, sizeof last);
        if (i) hl_buf_raw(&b, ",");
        hl_service_json(&b, i, &f, last);
    }
    hl_buf_raw(&b, "]");
    pthread_mutex_lock(&g_cmu);
    if (!b.overflow) { memcpy(g_cache, out, b.len + 1); g_cache_ms = splim_now_ms(); }
    pthread_mutex_unlock(&g_cmu);
    if (b.overflow) ulog("collect: JSON buffer overflow");
}

/* Paced by API activity: 1.5 s while a request came in the last 30 s, else 20 s (idle, saves CPU).
 * pid/start-tick restart tracking lives in collect(), so it keeps working (coarser) when idle. */
static volatile long g_last_req_ms;
static volatile int g_wake;

static void *collector_main(void *a)
{
    long last = splim_now_ms();
    (void)a;
    while (!g_stop) {
        long now = splim_now_ms();
        if (g_wake || now - last >= hl_collect_interval(now, g_last_req_ms)) {
            g_wake = 0;
            collect();
            last = splim_now_ms();
        }
        splim_sleep_ms(100);
    }
    return NULL;
}

/* ------------------------------------------------------------------ restart worker */
static pthread_mutex_t g_rmu = PTHREAD_MUTEX_INITIALIZER;
static struct { int state; int idx; char msg[96]; long t_ms; } g_rs;   /* state 0 idle 1 running 2 ok 3 failed */
static long g_last_restart[HL_NSVC];

static void rs_set(int state, const char *msg)
{
    pthread_mutex_lock(&g_rmu);
    g_rs.state = state;
    g_rs.t_ms = splim_now_ms();
    snprintf(g_rs.msg, sizeof g_rs.msg, "%s", msg);
    pthread_mutex_unlock(&g_rmu);
}

static int spawn_detached(const char *bin)
{
    pid_t p;
    if (access(bin, X_OK) != 0) return -1;
    p = fork();
    if (p < 0) return -1;
    if (p == 0) {
        int fd, k;
        sigset_t none;
        char *argv[2];
        setsid();
        signal(SIGCHLD, SIG_DFL);     /* we ignore SIGCHLD ourselves; do not leak that into the service */
        signal(SIGPIPE, SIG_DFL);
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        for (k = 3; k < 256; k++) close(k);
        fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
        if (chdir("/") != 0) { /* ignore */ }
        argv[0] = (char *)bin;
        argv[1] = NULL;
        execv(bin, argv);
        _exit(127);
    }
    return (int)p;
}

static int wait_running(int idx, int not_pid, long ms)
{
    long t0 = splim_now_ms();
    for (;;) {
        int pid = 0;
        if (hl_proc_find(g_proc, HL_SVCS[idx].proc, &pid, NULL, NULL, 4) > 0 && pid != not_pid) return pid;
        if (splim_now_ms() - t0 >= ms) return 0;
        splim_sleep_ms(200);
    }
}

static void *restart_main(void *arg)
{
    int idx = (int)(long)arg, old = 0, np, n;
    const char *name = HL_SVCS[idx].name, *bin = bin_path(idx);
    char m[96];
    n = hl_proc_find(g_proc, HL_SVCS[idx].proc, &old, NULL, NULL, 4);
    ulog("restart %s: begin (pid %d, instances %d)", name, n ? old : 0, n);
    if (n && kill(old, SIGTERM) != 0) ulog("restart %s: SIGTERM failed (%s)", name, strerror(errno));
    np = n ? wait_running(idx, old, g_wait_ms) : 0;      /* did sm bring it back? */
    if (np) { snprintf(m, sizeof m, "restarted (pid %d)", np); ulog("restart %s: respawned by the system, pid %d", name, np); rs_set(2, m); return NULL; }
    if (n && hl_proc_find(g_proc, HL_SVCS[idx].proc, &np, NULL, NULL, 4) > 0 && np == old) {
        ulog("restart %s: pid %d ignored SIGTERM -> SIGKILL", name, old);
        kill(old, SIGKILL);
        splim_sleep_ms(800);
    }
    if (hl_proc_find(g_proc, HL_SVCS[idx].proc, &np, NULL, NULL, 4) > 0 && np != old) { snprintf(m, sizeof m, "restarted (pid %d)", np); rs_set(2, m); return NULL; }
    if (!bin || spawn_detached(bin) < 0) {
        ulog("restart %s: cannot spawn %s (%s)", name, bin ? bin : "(none)", strerror(errno));
        rs_set(3, "cannot start (binary missing)");
        return NULL;
    }
    np = wait_running(idx, -1, 4000);
    if (np) { snprintf(m, sizeof m, "started (pid %d)", np); ulog("restart %s: spawned, pid %d", name, np); rs_set(2, m); }
    else { ulog("restart %s: spawned but no process appeared", name); rs_set(3, "did not come up"); }
    return NULL;
}

/* ------------------------------------------------------------------ HTTP handlers */
static void send_all(int c, const char *p, size_t n)
{
    while (n) {
        ssize_t w = send(c, p, n, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        p += w; n -= (size_t)w;
    }
}

static void reply(int c, int status, const char *body)
{
    static char out[160 * 1024];
    size_t n = hl_http_reply(out, sizeof out, status, body);
    if (n) send_all(c, out, n);
}

static void h_favorite(int c)
{
    char path[512], claimed[512];
    snprintf(path, sizeof path, "%s/" FAVORITE_SIGNAL_FILE, g_tmp);
    snprintf(claimed, sizeof claimed, "%s/" FAVORITE_SIGNAL_FILE ".claimed", g_tmp);
    int recent = 0;
    if (rename(path, claimed) == 0) {
        int fd = open(claimed, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
        unlink(claimed);
        if (fd >= 0) {
            struct stat st;
            struct timespec now;
            int64_t then;
            if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == sizeof then &&
                read(fd, &then, sizeof then) == sizeof then &&
                clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
                int64_t ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
                recent = then <= ms && then >= ms - FAVORITE_SIGNAL_MAX_AGE_MS;
            }
            close(fd);
        }
    }
    reply(c, 200, recent ? "{\"pressed\":true}" : "{\"pressed\":false}");
}

static void h_services(int c)
{
    static char body[sizeof g_cache + 512];
    char svc[sizeof g_cache], msg[96];
    int st, idx;
    long age, t;
    const char *names[] = { "idle", "running", "ok", "failed" };
    HlBuf b;
    {   /* idle data may be stale: wake the collector and wait (<= 2.5 s) for a fresh snapshot */
        long t0 = splim_now_ms(), seen;
        pthread_mutex_lock(&g_cmu); seen = g_cache_ms; pthread_mutex_unlock(&g_cmu);
        if (seen && t0 - seen > 3000) {
            long cur = seen;
            g_wake = 1;
            while (cur == seen && splim_now_ms() - t0 < 2500) {
                splim_sleep_ms(50);
                pthread_mutex_lock(&g_cmu); cur = g_cache_ms; pthread_mutex_unlock(&g_cmu);
            }
        }
    }
    pthread_mutex_lock(&g_cmu);
    memcpy(svc, g_cache, sizeof svc);
    age = g_cache_ms ? splim_now_ms() - g_cache_ms : -1;
    pthread_mutex_unlock(&g_cmu);
    pthread_mutex_lock(&g_rmu);
    st = g_rs.state; idx = g_rs.idx; t = g_rs.t_ms;
    snprintf(msg, sizeof msg, "%s", g_rs.msg);
    pthread_mutex_unlock(&g_rmu);
    hl_buf_init(&b, body, sizeof body);
    hl_buf_fmt(&b, "{\"age_ms\":%ld,\"restart\":{\"state\":\"%s\",\"svc\":", age, names[st]);
    hl_buf_jstr(&b, st ? HL_SVCS[idx].name : "");
    hl_buf_fmt(&b, ",\"age_s\":%ld,\"msg\":", st ? (splim_now_ms() - t) / 1000 : 0);
    hl_buf_jstr(&b, msg);
    hl_buf_raw(&b, "},\"services\":");
    hl_buf_raw(&b, svc[0] ? svc : "[]");
    hl_buf_raw(&b, "}");
    reply(c, b.overflow ? 500 : 200, b.overflow ? "{\"error\":\"overflow\"}" : body);
}

static void h_logs(int c, const HlReq *rq)
{
    static char body[150 * 1024], b0[48 * 1024], b1[48 * 1024], comb[96 * 1024], lines[40 * 1024];
    char name[40], num[16], path[320];
    int idx, n = 100, cnt, i;
    long l0, l1 = -1;
    size_t cl, a, e;
    HlBuf b;
    if (hl_form_get(rq->query, "svc", name, sizeof name) != 1 || (idx = hl_svc_index(name)) < 0) { reply(c, 400, "{\"error\":\"unknown svc\"}"); return; }
    if (hl_form_get(rq->query, "lines", num, sizeof num) == 1) n = atoi(num);
    if (n < 1) n = 1;
    if (n > HL_LOG_LINES_MAX) n = HL_LOG_LINES_MAX;
    log_path(idx, 0, path, sizeof path);
    l0 = hl_read_tail(path, b0, sizeof b0);
    cl = 0;
    if (l0 < n * 80) {                       /* probably fewer than n lines: prepend the rotated log */
        log_path(idx, 1, path, sizeof path);
        l1 = hl_read_tail(path, b1, sizeof b1);
        if (l1 > 0) { memcpy(comb, b1, (size_t)l1); cl = (size_t)l1; if (comb[cl - 1] != '\n') comb[cl++] = '\n'; }
    }
    if (l0 > 0) { memcpy(comb + cl, b0, (size_t)l0); cl += (size_t)l0; }
    cnt = hl_tail_lines(comb, cl, n, lines, sizeof lines);
    hl_buf_init(&b, body, sizeof body);
    hl_buf_raw(&b, "{\"svc\":");
    hl_buf_jstr(&b, HL_SVCS[idx].name);
    hl_buf_fmt(&b, ",\"exists\":%s,\"lines\":[", (l0 >= 0 || l1 >= 0) ? "true" : "false");
    a = 0;
    for (i = 0; i < cnt; i++) {
        char one[HL_LOG_LINE_MAX + 2];
        e = a;
        while (lines[e] && lines[e] != '\n') e++;
        memcpy(one, lines + a, e - a);
        one[e - a] = 0;
        if (i) hl_buf_raw(&b, ",");
        hl_buf_jstr(&b, one);
        a = lines[e] ? e + 1 : e;
    }
    hl_buf_raw(&b, "]}");
    reply(c, b.overflow ? 500 : 200, b.overflow ? "{\"error\":\"overflow\"}" : body);
}

static void h_restart(int c, const HlReq *rq)
{
    char name[40];
    int idx, gate, r;
    long now = splim_now_ms();
    pthread_t th;
    r = hl_form_get(rq->body, "svc", name, sizeof name);
    if (r == 0) r = hl_form_get(rq->query, "svc", name, sizeof name);
    if (r != 1) { reply(c, 400, "{\"error\":\"svc required\"}"); return; }
    idx = hl_restart_index(name);
    if (idx < 0) { ulog("restart refused: %s not restartable", name); reply(c, 400, "{\"error\":\"not restartable\"}"); return; }
    pthread_mutex_lock(&g_rmu);
    gate = hl_restart_gate(now, g_rs.state == 1, g_last_restart[idx]);
    if (!gate) { g_rs.state = 1; g_rs.idx = idx; g_rs.t_ms = now; snprintf(g_rs.msg, sizeof g_rs.msg, "restarting"); g_last_restart[idx] = now; }
    pthread_mutex_unlock(&g_rmu);
    if (gate) { ulog("restart %s refused (%d)", name, gate); reply(c, gate, gate == 409 ? "{\"error\":\"busy\"}" : "{\"error\":\"too soon\"}"); return; }
    if (pthread_create(&th, NULL, restart_main, (void *)(long)idx) != 0) { rs_set(3, "cannot start worker"); reply(c, 500, "{\"error\":\"thread\"}"); return; }
    pthread_detach(th);
    reply(c, 202, "{\"started\":true}");
}

static void h_ack(int c, const HlReq *rq)
{
    char name[40];
    int idx, r = hl_form_get(rq->body, "svc", name, sizeof name);
    if (r == 0) r = hl_form_get(rq->query, "svc", name, sizeof name);
    if (r != 1 || (idx = hl_svc_index(name)) < 0) { reply(c, 400, "{\"error\":\"unknown svc\"}"); return; }
    pthread_mutex_lock(&g_tmu);
    if (g_track_init) hl_track_ack(&g_track[idx], g_sys_up_s);
    pthread_mutex_unlock(&g_tmu);
    ulog("ack %s", name);
    reply(c, 200, "{\"ok\":true}");
}

static void handle(int c)
{
    static char buf[HL_REQ_MAX + 1];
    static HlReq rq;
    size_t n = 0;
    long deadline = splim_now_ms() + 3000;
    HlHttpState st = HL_HTTP_MORE;
    struct timeval tv;
    tv.tv_sec = 1; tv.tv_usec = 0;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    tv.tv_sec = 3;
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    while (st == HL_HTTP_MORE && n < HL_REQ_MAX && splim_now_ms() < deadline) {
        ssize_t r = recv(c, buf + n, HL_REQ_MAX - n, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        n += (size_t)r;
        st = hl_http_parse(buf, n, &rq);
    }
    if (n == 0) return;
    if (st != HL_HTTP_OK) { reply(c, 400, "{\"error\":\"bad request\"}"); return; }
    if (!strcmp(rq.method, "OPTIONS")) { reply(c, 204, ""); return; }
    if (!strcmp(rq.path, "/favorite")) {
        if (strcmp(rq.method, "POST")) reply(c, 405, "{}");
        else h_favorite(c);
        return;
    }
    if (strcmp(rq.path, "/ack")) g_last_req_ms = splim_now_ms();
    if (!strcmp(rq.path, "/services")) { if (strcmp(rq.method, "GET")) reply(c, 405, "{}"); else h_services(c); }
    else if (!strcmp(rq.path, "/logs")) { if (strcmp(rq.method, "GET")) reply(c, 405, "{}"); else h_logs(c, &rq); }
    else if (!strcmp(rq.path, "/restart")) { if (strcmp(rq.method, "POST")) reply(c, 405, "{}"); else h_restart(c, &rq); }
    else if (!strcmp(rq.path, "/ack")) { if (strcmp(rq.method, "POST")) reply(c, 405, "{}"); else h_ack(c, &rq); }
    else reply(c, 404, "{\"error\":\"not found\"}");
}

int main(int argc, char **argv)
{
    int i, fails = 0;
    pthread_t tc;
    for (i = 1; i + 1 < argc; i += 2) {   /* host tests only */
        if (!strcmp(argv[i], "--port")) g_port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--log")) g_logpath = argv[i + 1];
        else if (!strcmp(argv[i], "--proc")) g_proc = argv[i + 1];
        else if (!strcmp(argv[i], "--tmp")) g_tmp = argv[i + 1];
        else if (!strcmp(argv[i], "--logdir")) g_logdir = argv[i + 1];
        else if (!strcmp(argv[i], "--persist")) g_persist = argv[i + 1];
        else if (!strcmp(argv[i], "--wait-ms")) g_wait_ms = atol(argv[i + 1]);
        else if (!strcmp(argv[i], "--ports") && sscanf(argv[i + 1], "%d,%d,%d,%d,%d", &g_p_uc, &g_p_nh, &g_p_da, &g_p_bt, &g_p_cp) < 4) return 2;
        else if (!strcmp(argv[i], "--bin") && g_nbins < MAX_BINS) {
            const char *eq = strchr(argv[i + 1], '=');
            if (eq && (size_t)(eq - argv[i + 1]) < sizeof g_bins[0].name && strlen(eq + 1) < sizeof g_bins[0].path) {
                memcpy(g_bins[g_nbins].name, argv[i + 1], (size_t)(eq - argv[i + 1]));
                snprintf(g_bins[g_nbins].path, sizeof g_bins[0].path, "%s", eq + 1);
                g_nbins++;
            }
        }
    }
    {
        char lk[640];
        hlg_lock_path(lk, sizeof lk, g_logpath);
        if (!single_inst_acquire(lk)) { fprintf(stderr, "already running\n"); return 0; }
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);             /* detached children never become zombies */
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_term;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
    }
    g_start_ms = splim_now_ms();
    ulog("health_svc start pid=%d port=%d", (int)getpid(), g_port);
    collect();
    if (pthread_create(&tc, NULL, collector_main, NULL) != 0) { ulog("cannot start collector"); return 1; }
    pthread_detach(tc);
    while (!g_stop) {
        int s = socket(AF_INET, SOCK_STREAM, 0), ok = 0, errs = 0;
        if (s >= 0) {
            struct sockaddr_in a;
            int one = 1;
            fcntl(s, F_SETFD, FD_CLOEXEC);
            setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            memset(&a, 0, sizeof a);
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   /* 127.0.0.1 only */
            a.sin_port = htons((unsigned short)g_port);
            ok = bind(s, (struct sockaddr *)&a, sizeof a) == 0 && listen(s, 8) == 0;
            if (!ok) {
                if (fails == 0 || fails % 6 == 0) ulog("bind/listen 127.0.0.1:%d failed (%s) -> retry every 10 s", g_port, strerror(errno));
                fails++;
                close(s);
            }
        }
        if (!ok) { for (i = 0; i < 10 && !g_stop; i++) sleep(1); continue; }
        ulog("listening on 127.0.0.1:%d", g_port);
        fails = 0;
        while (!g_stop) {
            int c = accept(s, NULL, NULL);
            if (c < 0) {
                if (errno == EINTR || errno == ECONNABORTED) continue;
                if (++errs > 20) break;
                usleep(100 * 1000);
                continue;
            }
            errs = 0;
            fcntl(c, F_SETFD, FD_CLOEXEC);
            handle(c);
            close(c);
        }
        close(s);
    }
    ulog("health_svc stop");
    return 0;
}
