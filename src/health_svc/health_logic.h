/* health_logic.h - pure logic + small POSIX helpers of health_svc (C99).
 * No sockets, no threads, no globals: everything is testable on the host (health_svc/test/health_logic_test.c).
 * Port: 127.0.0.1:47670. */
#ifndef HEALTH_LOGIC_H
#define HEALTH_LOGIC_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HL_PORT        47670
#define HL_REQ_MAX     2048
#define HL_BODY_MAX    256
#define HL_PATH_MAX    64
#define HL_QUERY_MAX   128
#define HL_LOG_LINES_MAX 500
#define HL_LOG_LINE_MAX  300
#define HL_RESTART_GAP_MS 15000   /* min gap between two restarts of the same service */
#define HL_KV_MAX      4096
#define HL_RESTART_HOLD_S 600      /* a card stays yellow this long after a detected restart (or until acknowledged) */
#define HL_LATE_START_S   150      /* first seen already running but started later than this after boot -> counts as a restart */
#define HL_FIX_STALE_S    10       /* drive_assist: running + enabled + no GPS fix for this long -> warn */
#define HL_BLE_STALE_S    5        /* btle_svc: link=1 but no packet for this long -> warn */

/* ---- service table (fixed whitelist) ---- */
enum { HL_USERCFG = 0, HL_NAVHUD, HL_DRIVE, HL_BTLE, HL_CARPLAY, HL_SHIM, HL_SELF, HL_NSVC };
enum { HL_PROBE_NONE = 0, HL_PROBE_SETTINGS, HL_PROBE_SNAPSHOT, HL_PROBE_HEALTH };

typedef struct {
    const char *name;       /* API id */
    const char *label;      /* card title */
    const char *proc;       /* basename of argv[0] in /proc/<pid>/cmdline */
    const char *lib;        /* substring that must be in /proc/<pid>/maps, or NULL */
    int         restartable;
    int         probe;      /* HL_PROBE_* */
    const char *log;        /* file name, resolved against HlPaths */
    int         log_persist;/* 0: under tmp dir, 1: under persist dir */
    const char *bin;        /* restart: absolute path of the executable, or NULL */
} HlSvc;

extern const HlSvc HL_SVCS[HL_NSVC];

/* name -> index, -1 if not in the whitelist. Only [a-z_] accepted. */
int hl_svc_index(const char *name);
/* name -> index iff restartable (usercfg, navigation_hud_svc, drive_assist_svc, btle_svc), else -1. */
int hl_restart_index(const char *name);

/* ---- helpers on text ---- */
/* /proc/<pid>/stat: start time (clock ticks since boot, field 22). 1 ok, 0 bad. */
int  hl_parse_stat(const char *txt, long *start_ticks);
/* /proc/<pid>/statm: resident pages -> kB. -1 bad. */
long hl_parse_statm_rss_kb(const char *txt, long page_kb);
/* uptime of a process in seconds (>= 0). */
long hl_uptime_s(long start_ticks, long hz, double sys_uptime_s);
/* /proc/<pid>/cmdline (NUL separated, len bytes): basename(argv[0]) == name. */
int  hl_cmdline_is(const char *cmdline, size_t len, const char *name);
/* k=v pairs separated by ';' or '\n'. 1 found (copied, truncated to cap-1), 0 not found. */
int  hl_kv_get(const char *kv, const char *key, char *out, size_t cap);
/* form/query value (key=value&key=value), value must be [A-Za-z0-9_.-] (<= cap-1). 1 ok, 0 absent, -1 invalid. */
int  hl_form_get(const char *s, const char *key, char *out, size_t cap);
/* last `n` lines of buf (len bytes) that fit in cap-1 output bytes (oldest dropped). Each line is
 * clipped to HL_LOG_LINE_MAX. Output is the lines joined with '\n' (no trailing). Returns line count. */
int  hl_tail_lines(const char *buf, size_t len, int n, char *out, size_t cap);

/* ---- growing text buffer with JSON helpers ---- */
typedef struct { char *p; size_t cap, len; int overflow; } HlBuf;
void hl_buf_init(HlBuf *b, char *mem, size_t cap);
void hl_buf_raw(HlBuf *b, const char *s);
void hl_buf_fmt(HlBuf *b, const char *fmt, ...);
void hl_buf_jstr(HlBuf *b, const char *s);    /* "escaped", control chars/quotes/backslash, invalid UTF-8 -> '?' */
/* `k=v;k=v` -> {"k":v,...}; numeric values unquoted, others strings. `only` (comma list) restricts keys, NULL = all. */
void hl_buf_kv_json(HlBuf *b, const char *kv, const char *only);

/* ---- state evaluation ---- */
typedef struct {
    int  running;      /* number of matching processes found > 0 */
    int  count;        /* instances found (should be 1) */
    int  pid;
    long uptime_s;
    long rss_kb;
    int  probed;       /* 0 n/a, 1 answered, -1 failed */
    int  lib_loaded;   /* -1 n/a, 0 no, 1 yes */
    int  flag_off;     /* 1: kill switch file present (btle_off) */
    int  restarts;     /* restarts detected since health_svc started watching (see HlTrack) */
    long since_restart_s; /* seconds since the last detected restart, -1 never */
    int  hold;         /* 1: restart seen < HL_RESTART_HOLD_S ago and not acknowledged -> yellow */
    int  crash;        /* btle_shim crash counter (btle_crash file), -1 n/a */
    long sys_up_s;     /* system uptime (seconds) */
    char kv[HL_KV_MAX];/* probe body */
} HlFacts;

/* state "ok"|"warn"|"down" and a short note (<= 80 bytes). warn = abnormal OR restarted recently (hold). */
const char *hl_eval(int idx, const HlFacts *f, char *note, size_t notecap);
/* card colour from the state: "red" (down) | "yellow" (warn) | "green" (ok) */
const char *hl_color(const char *state);

/* ---- restart detection (per service, kept in memory by the collector) ---- */
typedef struct {
    int    seen;           /* observed at least once */
    int    up;             /* running at the last observation */
    int    ever_up;        /* was seen running at least once while we watched */
    int    pid;
    long   start_ticks;
    int    restarts;
    long   last_restart_s; /* system uptime seconds of the last detection, -1 never */
    long   acked_s;        /* system uptime seconds when acknowledged (restarts up to then are forgiven), -1 never */
} HlTrack;
void hl_track_init(HlTrack *t);
#define HL_BOOT_S         120      /* always-on service first seen down: a start within this many s of boot is boot ordering, never a restart */
#define HL_SELF_SLACK_S   3        /* ... or started within this slack after health_svc itself */
#define HL_SELF_MIN_RUN_S 5        /* ... or while health_svc has run less than this */
/* Why a restart was counted (hl_track_update return value; 0 = none). */
enum { HL_RS_NONE = 0, HL_RS_PID_CHANGE, HL_RS_WAS_DOWN, HL_RS_FIRST_LATE, HL_RS_DOWN_AT_FIRST };
const char *hl_restart_reason(int r);
/* 1 for on-demand processes (jciCARPLAY, bds/btle_shim): their first start after we began watching is never a restart. */
int  hl_svc_on_demand(int idx);
/* One observation (self_start_s = health_svc's own start, seconds after boot; 0 = unknown). Counts a restart when:
 *  - pid/start time changed while running; or it came back after being seen up then down;
 *  - first seen running, started before health_svc and later than HL_LATE_START_S after boot (only if health_svc itself started late);
 *  - ALWAYS-ON only: first seen down, later up, with start > self_start+slack, > HL_BOOT_S after boot and health_svc running > HL_SELF_MIN_RUN_S
 *    (on-demand processes never count here).
 * Returns an HL_RS_* reason (nonzero = a restart was counted). */
int  hl_track_update(HlTrack *t, int running, int pid, long start_ticks, long hz, long sys_up_s, int on_demand, long self_start_s);
/* 1 while the last restart is newer than the acknowledgement and younger than HL_RESTART_HOLD_S. */
int  hl_track_hold(const HlTrack *t, long sys_up_s);
void hl_track_ack(HlTrack *t, long sys_up_s);

/* Copies the `prefix`-prefixed keys of kv with the prefix removed ("a_x=1;b_y=2" + "a_" -> "x=1"). Returns bytes. */
size_t hl_kv_strip_prefix(const char *kv, const char *prefix, char *out, size_t cap);
/* Appends every entry of src to dst (';'-joined) with `prefix` before the key; skips keys named `skip` (NULL none).
 * Returns bytes appended (stops cleanly when dst is full). */
size_t hl_kv_append_prefixed(char *dst, size_t cap, const char *src, const char *prefix, const char *skip);
/* Replaces '.' by '_' in KEY positions only (before the first '=' of each entry), in place. */
void hl_kv_dots_to_us(char *kv);
/* Grace after bds start while the shim's btle_crash counter still includes the in-progress start.
 * shim.c increments the counter BEFORE activating and resets it once LE setup is done + ~2 s (early, ~25 s after bds start), or after BTLE_HEALTHY_MS (120 s) as fallback; +10 s margin covers the fallback. */
#define HL_SHIM_HEALTHY_S 130
/* Raw btle_crash value -> real crash count. While bds runs with the shim loaded and is younger than
 * HL_SHIM_HEALTHY_S, raw>=1 includes the current start: real=raw-1, *starting=1. Else real=raw (raw<0 kept). */
int  hl_shim_crashes(int raw, int running, int lib_loaded, long bds_uptime_s, int *starting);
/* btle_crash file text -> counter (0..1000), -1 if not a number. */
int  hl_parse_counter(const char *txt);
/* one element of the "services" array */
void hl_service_json(HlBuf *b, int idx, const HlFacts *f, const char *last_log);

/* ---- restart gate ---- */
/* 0 allowed, 409 another restart running, 429 same service restarted < HL_RESTART_GAP_MS ago (last_ms 0 = never). */
int hl_restart_gate(long now_ms, int busy, long last_ms);

/* ---- collector pacing ---- */
#define HL_ACTIVE_MS 1500        /* collect interval while the GUI is polling */
#define HL_IDLE_MS 20000         /* collect interval when no request for HL_ACTIVE_WINDOW_MS */
#define HL_ACTIVE_WINDOW_MS 30000
/* last_req_ms 0 = never. */
long hl_collect_interval(long now_ms, long last_req_ms);

/* ---- HTTP (loopback, tiny) ---- */
typedef struct {
    char method[8];
    char path[HL_PATH_MAX];
    char query[HL_QUERY_MAX];
    char body[HL_BODY_MAX + 1];
} HlReq;
typedef enum { HL_HTTP_MORE = 0, HL_HTTP_OK = 1, HL_HTTP_BAD = -1 } HlHttpState;
HlHttpState hl_http_parse(const char *buf, size_t len, HlReq *r);
/* full response, JSON body, CORS *. Returns bytes, 0 if cap too small. */
size_t hl_http_reply(char *out, size_t cap, int status, const char *body);

/* ---- POSIX IO helpers ---- */
/* Reads up to cap-1 bytes of a file into buf (NUL terminated); returns bytes or -1. */
long hl_read_file(const char *path, char *buf, size_t cap);
/* Reads the last (up to) cap-1 bytes of a file; returns bytes or -1. */
long hl_read_tail(const char *path, char *buf, size_t cap);
/* 1 if any line of the file contains needle. */
int  hl_file_contains(const char *path, const char *needle);
/* Find processes named `name` under procdir (default "/proc"): count of matches, the oldest (smallest start) is reported. */
int  hl_proc_find(const char *procdir, const char *name, int *pid, long *start_ticks, long *rss_kb, long page_kb);

#ifdef __cplusplus
}
#endif
#endif
