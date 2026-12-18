/* log_time.h - wall-clock timestamp in UTC+7 for every log writer (header-only, C99, C/C++).
 *
 * Format: "YYYY-MM-DD HH:MM:SS.mmm+07"; invalid clock (year < 2024): "\?\?\?\?-\?\?-\?\? \?\?:\?\?:\?\?.\?\?\?+07".
 * UTC+7 is computed by adding 25200 s and converting with our own civil-from-days (no gmtime_r,
 * no TZ, async-signal-safe apart from gettimeofday which is a plain syscall/vDSO).
 * Only gettimeofday (GLIBC_2.0): no -lrt, no new symbol versions; works for musl and glibc 2.11.
 *
 * RTC fallback: on the CMU the firmware never loads the RTC into the system clock (stays 1970), so when
 * gettimeofday is < 2024 we read the RTC once (retry <= every 30 s while unavailable) from
 *   /sys/class/rtc/rtc0/since_epoch, /proc/driver/rtc, /dev/rtc0 (RTC_RD_TIME) - open/read/close/ioctl only -
 * and keep offset = rtc_utc_sec - monotonic_sec (32-bit aligned, benign races). wall = monotonic + offset.
 * The system clock wins as soon as it is valid. log_time_now_nofile() NEVER touches files (signal handlers). */
#ifndef SPLIM_LOG_TIME_H
#define SPLIM_LOG_TIME_H

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#ifdef LOG_TIME_HOST_TEST
#include <stdio.h>
#include <stdlib.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define LOG_TIME_LEN 26            /* strlen of the formatted timestamp */
#define LOG_TIME_TZ_SEC 25200LL    /* +07:00 */
#define LOG_TIME_MIN_EPOCH 1704067200LL /* 2024-01-01T00:00:00Z: earlier = clock not set */

/* days since 1970-01-01 -> y/m/d (Howard Hinnant's civil_from_days) */
static inline void log_time_civil(int64_t z, int *y, int *m, int *d)
{
    int64_t era, doe, yoe, doy, mp, yy;
    z += 719468;
    era = (z >= 0 ? z : z - 146096) / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    yy = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yy + (*m <= 2));
}

static inline int log_time_valid(int64_t unix_sec) { return unix_sec >= LOG_TIME_MIN_EPOCH; }

static inline void log_time_put(char *p, int v, int digits)
{
    while (digits-- > 0) { p[digits] = (char)('0' + v % 10); v /= 10; }
}

/* Write the timestamp (LOG_TIME_LEN chars + NUL) for unix seconds + ms. buf >= LOG_TIME_LEN+1.
 * Returns LOG_TIME_LEN. */
static inline int log_time_fmt_at(char *buf, int64_t unix_sec, int ms)
{
    int y, mo, d, hh, mi, ss;
    int64_t t, days, rem;
    if (!log_time_valid(unix_sec)) {
        const char *s = "\?\?\?\?-\?\?-\?\? \?\?:\?\?:\?\?.\?\?\?+07";
        int i;
        for (i = 0; i <= LOG_TIME_LEN; i++) buf[i] = s[i];
        return LOG_TIME_LEN;
    }
    t = unix_sec + LOG_TIME_TZ_SEC;
    days = t / 86400;
    rem = t % 86400;
    log_time_civil(days, &y, &mo, &d);
    hh = (int)(rem / 3600); mi = (int)(rem % 3600 / 60); ss = (int)(rem % 60);
    if (ms < 0) ms = 0;
    if (ms > 999) ms = 999;
    log_time_put(buf, y, 4);      buf[4] = '-';
    log_time_put(buf + 5, mo, 2); buf[7] = '-';
    log_time_put(buf + 8, d, 2);  buf[10] = ' ';
    log_time_put(buf + 11, hh, 2); buf[13] = ':';
    log_time_put(buf + 14, mi, 2); buf[16] = ':';
    log_time_put(buf + 17, ss, 2); buf[19] = '.';
    log_time_put(buf + 20, ms, 3);
    buf[23] = '+'; buf[24] = '0'; buf[25] = '7'; buf[26] = 0;
    return LOG_TIME_LEN;
}

/* ---- RTC fallback ---- */
#define LOG_TIME_SRC_NONE 0
#define LOG_TIME_SRC_SYSTEM 1
#define LOG_TIME_SRC_SYSFS 2
#define LOG_TIME_SRC_PROC 3
#define LOG_TIME_SRC_IOCTL 4
#define LOG_TIME_RETRY_S 30
#define LOG_TIME_RTC_RD_TIME 0x80247009UL   /* _IOR('p', 0x09, struct rtc_time[9 ints]) */

static volatile uint32_t log_time_off_ = 0;       /* rtc_utc_sec - mono_sec, 0 = none */
static volatile uint32_t log_time_src_ = 0;
static volatile int32_t log_time_next_s_ = 0;     /* mono sec of next RTC attempt (0 = now) */

static inline void log_time_mono_(int64_t *sec, int *ms)
{
    struct timespec ts;
    int ok;
#if defined(__GLIBC__) && defined(SYS_clock_gettime)
    ok = syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, &ts) == 0;   /* no -lrt on glibc 2.11 */
#else
    ok = clock_gettime(CLOCK_MONOTONIC, &ts) == 0;
#endif
    if (!ok) { ts.tv_sec = 0; ts.tv_nsec = 0; }
    *sec = (int64_t)ts.tv_sec;
    *ms = (int)(ts.tv_nsec / 1000000);
}

static inline int64_t log_time_days_from_civil_(int y, int m, int d)
{
    int64_t yy = y - (m <= 2), era = (yy >= 0 ? yy : yy - 399) / 400;
    int64_t yoe = yy - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static inline int64_t log_time_rtc_utc_(int y, int mo, int d, int hh, int mi, int ss)
{
    if (mo < 1 || mo > 12 || d < 1 || d > 31 || hh < 0 || hh > 23 || mi < 0 || mi > 59 || ss < 0 || ss > 60) return 0;
    return log_time_days_from_civil_(y, mo, d) * 86400 + hh * 3600 + mi * 60 + ss;
}

static inline int log_time_rtc_ok_(int64_t t) { return t >= LOG_TIME_MIN_EPOCH && t < 4102444800LL; /* < 2100 */ }

static inline int log_time_read_(const char *path, char *b, int cap)
{
    int fd = open(path, O_RDONLY), n = 0, k;
    if (fd < 0) return -1;
    while (n < cap - 1 && (k = (int)read(fd, b + n, (size_t)(cap - 1 - n))) > 0) n += k;
    close(fd);
    b[n] = 0;
    return n;
}

static inline const char *log_time_path_(char *o, size_t cap, const char *p)
{
#ifdef LOG_TIME_HOST_TEST
    const char *r = getenv("LOG_TIME_RTC_ROOT");
    if (r) { snprintf(o, cap, "%s%s", r, p); return o; }
#endif
    (void)o; (void)cap;
    return p;
}

static inline int log_time_num_(const char *s, int n, int *v)   /* n digits */
{
    int i, r = 0;
    for (i = 0; i < n; i++) { if (s[i] < '0' || s[i] > '9') return 0; r = r * 10 + (s[i] - '0'); }
    *v = r;
    return 1;
}

/* value after "key" ... ':' in /proc/driver/rtc */
static inline const char *log_time_after_(const char *b, const char *key)
{
    const char *p = b;
    size_t kl = 0;
    while (key[kl]) kl++;
    for (; *p; p++) {
        size_t i = 0;
        if ((p == b || p[-1] == '\n') && p[0] == key[0]) {
            while (i < kl && p[i] == key[i]) i++;
            if (i == kl) {
                p += kl;
                while (*p && *p != ':' && *p != '\n') p++;
                if (*p != ':') return NULL;
                p++;
                while (*p == ' ' || *p == '\t') p++;
                return p;
            }
        }
    }
    return NULL;
}

/* Parse /proc/driver/rtc text -> unix utc (0 = fail). Exposed for tests. */
static inline int64_t log_time_parse_proc_(const char *b)
{
    int y, mo, d, hh, mi, ss;
    const char *t = log_time_after_(b, "rtc_time"), *dt = log_time_after_(b, "rtc_date");
    if (!t || !dt) return 0;
    if (!log_time_num_(t, 2, &hh) || t[2] != ':' || !log_time_num_(t + 3, 2, &mi) || t[5] != ':' || !log_time_num_(t + 6, 2, &ss)) return 0;
    if (!log_time_num_(dt, 4, &y) || dt[4] != '-' || !log_time_num_(dt + 5, 2, &mo) || dt[7] != '-' || !log_time_num_(dt + 8, 2, &d)) return 0;
    return log_time_rtc_utc_(y, mo, d, hh, mi, ss);
}

/* Try the RTC sources in order; returns unix utc sec or 0, sets *src. */
static inline int64_t log_time_rtc_read_(uint32_t *src)
{
    char b[512], pb[160];
    int64_t t = 0;
    int n, i;
    n = log_time_read_(log_time_path_(pb, sizeof pb, "/sys/class/rtc/rtc0/since_epoch"), b, 40);
    if (n > 0) {
        for (i = 0; i < n && b[i] >= '0' && b[i] <= '9'; i++) t = t * 10 + (b[i] - '0');
        if (i > 0 && log_time_rtc_ok_(t)) { *src = LOG_TIME_SRC_SYSFS; return t; }
    }
    n = log_time_read_(log_time_path_(pb, sizeof pb, "/proc/driver/rtc"), b, (int)sizeof b);
    if (n > 0) {
        t = log_time_parse_proc_(b);
        if (log_time_rtc_ok_(t)) { *src = LOG_TIME_SRC_PROC; return t; }
    }
#ifdef LOG_TIME_HOST_TEST
    if (getenv("LOG_TIME_RTC_ROOT")) return 0;   /* no real /dev/rtc0 in host tests */
#endif
    {
        int fd = open("/dev/rtc0", O_RDONLY);
        if (fd >= 0) {
            int tm[9] = {0};
            int r = ioctl(fd, (int)LOG_TIME_RTC_RD_TIME, tm);
            close(fd);
            if (r == 0) {   /* sec min hour mday mon(0-11) year(-1900) */
                t = log_time_rtc_utc_(tm[5] + 1900, tm[4] + 1, tm[3], tm[2], tm[1], tm[0]);
                if (log_time_rtc_ok_(t)) { *src = LOG_TIME_SRC_IOCTL; return t; }
            }
        }
    }
    return 0;
}

#ifdef LOG_TIME_HOST_TEST
static inline void log_time_reset_(void) { log_time_off_ = 0; log_time_src_ = 0; log_time_next_s_ = 0; }
#endif

/* Wall time as unix sec + ms; *sec = 0 if unknown. allow_io=0: cached RTC offset only (signal-safe). */
static inline void log_time_wall_(int64_t *sec, int *ms, int allow_io)
{
    struct timeval tv;
    int64_t ms_, ts_;
    int mm;
    if (gettimeofday(&tv, NULL) != 0) { tv.tv_sec = 0; tv.tv_usec = 0; }
#ifdef LOG_TIME_HOST_TEST
    { const char *e = getenv("LOG_TIME_SYS_SEC"); if (e) { tv.tv_sec = (time_t)atoll(e); tv.tv_usec = 0; } }
#endif
    if (log_time_valid((int64_t)tv.tv_sec)) {
        log_time_src_ = LOG_TIME_SRC_SYSTEM;
        *sec = (int64_t)tv.tv_sec; *ms = (int)(tv.tv_usec / 1000);
        return;
    }
    log_time_mono_(&ts_, &mm);
    ms_ = mm;
    if (log_time_src_ == LOG_TIME_SRC_SYSTEM) { log_time_src_ = 0; log_time_off_ = 0; }   /* (clock went invalid again) */
    if (log_time_off_ == 0 && allow_io && (int32_t)ts_ >= log_time_next_s_) {
        uint32_t src = 0;
        int64_t r = log_time_rtc_read_(&src);
        log_time_next_s_ = (int32_t)(ts_ + LOG_TIME_RETRY_S);
        if (r > 0) { log_time_off_ = (uint32_t)(r - ts_); log_time_src_ = src; }
    }
    if (log_time_off_ != 0) { *sec = ts_ + (int64_t)log_time_off_; *ms = (int)ms_; return; }
    *sec = 0; *ms = 0;
}

static inline int64_t log_time_wall_sec(void) { int64_t s; int ms; log_time_wall_(&s, &ms, 1); return s; }

/* "system" | "rtc(sysfs)" | "rtc(proc)" | "rtc(ioctl)" | "none"; offset (rtc - monotonic) via *off. */
static inline const char *log_time_src_name(int64_t *off)
{
    if (off) *off = (int64_t)log_time_off_;
    switch (log_time_src_) {
    case LOG_TIME_SRC_SYSTEM: return "system";
    case LOG_TIME_SRC_SYSFS: return "rtc(sysfs)";
    case LOG_TIME_SRC_PROC: return "rtc(proc)";
    case LOG_TIME_SRC_IOCTL: return "rtc(ioctl)";
    default: return "none";
    }
}

/* Current wall time. Returns LOG_TIME_LEN. buf >= LOG_TIME_LEN+1. */
static inline int log_time_now(char *buf)
{
    int64_t s; int ms;
    log_time_wall_(&s, &ms, 1);
    return log_time_fmt_at(buf, s, ms);
}

/* Same, but never opens files (async-signal-safe; uses the cached RTC offset only). */
static inline int log_time_now_nofile(char *buf)
{
    int64_t s; int ms;
    log_time_wall_(&s, &ms, 0);
    return log_time_fmt_at(buf, s, ms);
}

#ifdef __cplusplus
}
#endif
#endif
