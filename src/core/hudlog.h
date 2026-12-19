/* hudlog.h - shared persistent log writer (C99, C/C++, header = API + pure helpers; code in hudlog.c).
 *
 * Every daemon writes its log to HLG_DIR (/data_persist/hudlogs) as <prefix>_YYYYMMDD.log (UTC+7 day),
 * size parts <prefix>_YYYYMMDD_2.log ..., or <prefix>_nodate[_N].log while the clock is invalid (year < 2024).
 * Lines are buffered in memory and flushed with ONE write() at most every HLG_FLUSH_MS (or when the buffer is
 * half full); no per-line fsync (fsync only for urgent lines or at most every 60 s). A full buffer drops the
 * oldest pending lines (counted, reported) and never blocks. If the open file is deleted/replaced the writer
 * reopens (creates a new one) on the next flush. Caps: HLG_PREFIX_CAP per prefix and HLG_TOTAL_CAP for the whole
 * dir, oldest day/part first; the directory is scanned only at start or when a new part is opened.
 * Logs are deleted only by Save Logs after the user confirms. */
#ifndef HUDLOG_H
#define HUDLOG_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "log_time.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef HLG_DIR
#define HLG_DIR "/data_persist/hudlogs"
#endif
#define HLG_PART_MAX    (1024u * 1024u)         /* continue in the next part at this size */
#define HLG_PREFIX_CAP  (10u * 1024u * 1024u)   /* per prefix */
#define HLG_TOTAL_CAP   (60u * 1024u * 1024u)   /* whole dir */
#define HLG_BUF         32768u
#define HLG_FLUSH_MS    2000
#define HLG_SYNC_MS     60000
#define HLG_NAME_MAX    80
#define HLG_PREFIX_MAX  48
#define HLG_PART_LIMIT  9999u

/* ---- pure helpers (no I/O) ---- */

/* YYYYMMDD of the UTC+7 day for unix_sec, or 0 when the clock is invalid. */
static inline uint32_t hlg_date(int64_t unix_sec) {
  int y, m, d;
  if (!log_time_valid(unix_sec)) return 0;
  log_time_civil((unix_sec + LOG_TIME_TZ_SEC) / 86400, &y, &m, &d);
  return (uint32_t)y * 10000u + (uint32_t)m * 100u + (uint32_t)d;
}

/* <prefix>_YYYYMMDD.log, <prefix>_YYYYMMDD_2.log...; date 0 -> <prefix>_nodate[_N].log. Returns length or -1. */
static inline int hlg_name_for(char *out, size_t cap, const char *prefix, uint32_t date, unsigned part) {
  int n;
  if (part < 1) part = 1;
  if (date == 0) {
    n = part == 1 ? snprintf(out, cap, "%s_nodate.log", prefix) : snprintf(out, cap, "%s_nodate_%u.log", prefix, part);
  } else {
    n = part == 1 ? snprintf(out, cap, "%s_%08u.log", prefix, (unsigned)date)
                  : snprintf(out, cap, "%s_%08u_%u.log", prefix, (unsigned)date, part);
  }
  return (n < 0 || (size_t)n >= cap) ? -1 : n;
}
static inline int hlg_name(char *out, size_t cap, const char *prefix, int64_t unix_sec, unsigned part) {
  return hlg_name_for(out, cap, prefix, hlg_date(unix_sec), part);
}

static inline int hlg_all_digits(const char *s, size_t n) {
  size_t i;
  if (n == 0) return 0;
  for (i = 0; i < n; i++) if (s[i] < '0' || s[i] > '9') return 0;
  return 1;
}

/* Parse any name made by hlg_name_for: sets prefix (may be NULL, cap bytes), date (0 = nodate), part. Returns 1/0. */
static inline int hlg_parse(const char *s, char *prefix, size_t pcap, uint32_t *date, unsigned *part) {
  size_t len = strlen(s), end, us, i;
  uint32_t dt = 0;
  unsigned pt = 1;
  if (len < 6 || strcmp(s + len - 4, ".log") != 0) return 0;
  end = len - 4;
  us = end;
  while (us > 0 && s[us - 1] != '_') us--;          /* start of last token */
  if (us == 0) return 0;
  if (end - us >= 1 && end - us <= 4 && hlg_all_digits(s + us, end - us)) {   /* part number */
    unsigned long v = 0;
    for (i = us; i < end; i++) v = v * 10u + (unsigned long)(s[i] - '0');
    if (v < 2 || v > HLG_PART_LIMIT) return 0;
    pt = (unsigned)v;
    end = us - 1;                                     /* drop "_N" */
    us = end;
    while (us > 0 && s[us - 1] != '_') us--;
    if (us == 0) return 0;
  }
  if (end - us == 6 && !memcmp(s + us, "nodate", 6)) {
    dt = 0;
  } else if (end - us == 8 && hlg_all_digits(s + us, 8)) {
    for (i = us; i < end; i++) dt = dt * 10u + (uint32_t)(s[i] - '0');
    if (dt == 0) return 0;
  } else {
    return 0;
  }
  if (us - 1 == 0 || us - 1 >= HLG_PREFIX_MAX) return 0;   /* prefix length 1..HLG_PREFIX_MAX-1 */
  if (prefix) {
    if (us - 1 + 1 > pcap) return 0;
    memcpy(prefix, s, us - 1);
    prefix[us - 1] = 0;
  }
  *date = dt;
  *part = pt;
  return 1;
}

static inline uint64_t hlg_key(uint32_t date, unsigned part) { return (uint64_t)date * 10000u + part; }

/* Oldest managed file among names[0..n) with alive[i] != 0, skipping `skip` (the current file). prefix != NULL
 * limits the choice to that prefix. "nodate" counts as oldest. Returns index or -1. */
static inline int hlg_pick_oldest(const char (*names)[HLG_NAME_MAX], const unsigned char *alive, size_t n,
                                 const char *skip, const char *prefix) {
  int best = -1;
  uint64_t bk = 0;
  size_t i;
  for (i = 0; i < n; i++) {
    uint32_t dt;
    unsigned pt;
    char pf[HLG_PREFIX_MAX];
    uint64_t k;
    if (!alive[i] || !hlg_parse(names[i], pf, sizeof pf, &dt, &pt)) continue;
    if (skip && !strcmp(names[i], skip)) continue;
    if (prefix && strcmp(pf, prefix) != 0) continue;
    k = hlg_key(dt, pt);
    if (best < 0 || k < bk) { best = (int)i; bk = k; }
  }
  return best;
}

/* single_inst lock path for a log path: never inside the log dir (Save Logs copies/deletes that dir). */
static inline void hlg_lock_path(char *out, size_t cap, const char *logpath) {
  size_t dl = strlen(HLG_DIR);
  const char *sl = strrchr(logpath, '/');
  if (!strncmp(logpath, HLG_DIR "/", dl + 1) && sl) snprintf(out, cap, "/tmp/%s.lock", sl + 1);
  else snprintf(out, cap, "%s.lock", logpath);
}

/* ---- writer (hudlog.c) ---- */

typedef struct HudLog HudLog;

/* Open (or reuse) the writer for dir/prefix. dir NULL -> HLG_DIR. NULL when the registry is full. Never blocks. */
HudLog *hlg_open(const char *dir, const char *prefix);
/* Open from a legacy-style path "<dir>/<prefix>.log" (prefix = file base name without .log). */
HudLog *hlg_open_path(const char *path);
/* Append one line (should end with '\n'). urgent: flush + fsync now. Thread-safe. */
void hlg_write(HudLog *h, const char *line, size_t len, int urgent);
void hlg_flush(HudLog *h, int sync);
void hlg_flush_all(void);          /* also registered with atexit */
void hlg_tick(void);               /* flush logs whose 2 s elapsed (used when the flusher thread is off) */
/* Hooks for processes that interpose open/close (btle_shim in bds): call before the first hlg_open. */
void hlg_set_io(int (*open_fn)(const char *, int, ...), int (*close_fn)(int));
void hlg_set_clock(int64_t (*wall_sec_fn)(void));   /* tests: fake wall clock */
void hlg_set_thread(int on);       /* default on; 0 = caller drives hlg_tick */
/* Delete oldest files so that prefix total + budget <= HLG_PREFIX_CAP and dir total + budget <= HLG_TOTAL_CAP.
 * `skip` = current file name (never deleted). Returns number of files removed. */
int hlg_evict(const char *dir, const char *prefix, const char *skip, size_t budget);
/* Newest file of a prefix in dir (full path into out). 1 if found. prev != NULL: also the one before it. */
int hlg_latest_path(const char *dir, const char *prefix, char *out, size_t cap, char *prev, size_t pcap);
/* Path of the file currently written (may be empty before the first flush). */
void hlg_current_path(HudLog *h, char *out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
