/* log_time.h - wall-clock timestamp in UTC+7 for every log writer (header-only, C99, C/C++).
 *
 * Format: "YYYY-MM-DD HH:MM:SS.mmm+07"; invalid clock (year < 2024): "\?\?\?\?-\?\?-\?\? \?\?:\?\?:\?\?.\?\?\?+07".
 * UTC+7 is computed by adding 25200 s and converting with our own civil-from-days (no gmtime_r,
 * no TZ, async-signal-safe apart from gettimeofday which is a plain syscall/vDSO).
 * Only gettimeofday (GLIBC_2.0): no -lrt, no new symbol versions; works for musl and glibc 2.11. */
#ifndef SPLIM_LOG_TIME_H
#define SPLIM_LOG_TIME_H

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>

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

/* Current wall time. Returns LOG_TIME_LEN. buf >= LOG_TIME_LEN+1. */
static inline int log_time_now(char *buf)
{
    struct timeval tv;
    if (gettimeofday(&tv, NULL) != 0) { tv.tv_sec = 0; tv.tv_usec = 0; }
    return log_time_fmt_at(buf, (int64_t)tv.tv_sec, (int)(tv.tv_usec / 1000));
}

#ifdef __cplusplus
}
#endif
#endif
