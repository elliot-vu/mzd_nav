/* hudlog.c - see hudlog.h. C99 + pthread; musl static and glibc 2.11 safe (no clock_gettime/-lrt, no new symbols). */
#define _GNU_SOURCE
#include "hudlog.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define HLG_MAX_LOGS 16
#define HLG_MAX_FILES 512
#define HLG_RETRY_MS 5000

struct HudLog {
  char dir[96], prefix[HLG_PREFIX_MAX];
  char cur[HLG_NAME_MAX];
  int fd;
  uint32_t date;
  unsigned part;
  size_t bytes;
  dev_t dev;
  ino_t ino;
  char *buf;
  size_t n;
  unsigned drops;
  int64_t t_flush, t_sync, t_retry;
  int dirty, have_retry;
  pthread_mutex_t mu;
};

static HudLog g_logs[HLG_MAX_LOGS];
static int g_nlogs;
static pthread_mutex_t g_reg = PTHREAD_MUTEX_INITIALIZER;
static int (*g_open)(const char *, int, ...) = open;
static int (*g_close)(int) = close;
static int g_thread_on = 1, g_thread_started, g_atexit;
/* Flush interval; HUDLOG_FLUSH_MS (host tests only) shortens it. */
static int64_t hlg_flush_ms(void) {
  static int64_t v;
  if (!v) { const char *e = getenv("HUDLOG_FLUSH_MS"); long x = e ? atol(e) : 0; v = (x >= 10 && x <= HLG_FLUSH_MS) ? x : HLG_FLUSH_MS; }
  return v;
}

static int64_t hlg_mono_ms(void) {
  struct timespec ts;
#if defined(__GLIBC__) && defined(SYS_clock_gettime)
  if (syscall(SYS_clock_gettime, 1 /* CLOCK_MONOTONIC */, &ts) != 0) return 0;   /* no -lrt on glibc 2.11 */
#else
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
#endif
  return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static int64_t (*g_clock)(void);
void hlg_set_clock(int64_t (*fn)(void)) { g_clock = fn; }
static int64_t hlg_wall_sec(void) {
  if (g_clock) return g_clock();
  return log_time_wall_sec();
}

void hlg_set_io(int (*open_fn)(const char *, int, ...), int (*close_fn)(int)) {
  if (open_fn) g_open = open_fn;
  if (close_fn) g_close = close_fn;
}
void hlg_set_thread(int on) { g_thread_on = on; }

typedef struct { char name[HLG_NAME_MAX]; size_t size; unsigned char alive; } HlFile;

/* Managed files of dir (any prefix). Returns count; caller frees *out. */
static int hlg_scan(const char *dir, HlFile **out) {
  DIR *d = opendir(dir);
  struct dirent *e;
  HlFile *f = (HlFile *)malloc(sizeof(HlFile) * HLG_MAX_FILES);
  int n = 0;
  *out = f;
  if (!f) { if (d) closedir(d); return 0; }
  if (!d) return 0;
  while (n < HLG_MAX_FILES && (e = readdir(d)) != NULL) {
    uint32_t dt;
    unsigned pt;
    struct stat st;
    char p[256];
    if (strlen(e->d_name) >= HLG_NAME_MAX || !hlg_parse(e->d_name, NULL, 0, &dt, &pt)) continue;
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    if (stat(p, &st) != 0 || !S_ISREG(st.st_mode)) continue;
    memcpy(f[n].name, e->d_name, strlen(e->d_name) + 1);
    f[n].size = (size_t)st.st_size;
    f[n].alive = 1;
    n++;
  }
  closedir(d);
  return n;
}

int hlg_evict(const char *dir, const char *prefix, const char *skip, size_t budget) {
  HlFile *f;
  int n = hlg_scan(dir, &f), removed = 0, i, pass;
  char (*names)[HLG_NAME_MAX];
  unsigned char *alive;
  if (n <= 0) { free(f); return 0; }
  names = (char (*)[HLG_NAME_MAX])malloc((size_t)n * HLG_NAME_MAX);
  alive = (unsigned char *)malloc((size_t)n);
  if (!names || !alive) { free(names); free(alive); free(f); return 0; }
  for (i = 0; i < n; i++) { memcpy(names[i], f[i].name, HLG_NAME_MAX); alive[i] = 1; }
  for (pass = 0; pass < 2; pass++) {              /* 0: this prefix cap, 1: whole dir cap */
    for (;;) {
      size_t total = 0;
      int k;
      char pf[HLG_PREFIX_MAX];
      uint32_t dt;
      unsigned pt;
      for (i = 0; i < n; i++) {
        if (!alive[i]) continue;
        if (pass == 0) {
          if (!hlg_parse(f[i].name, pf, sizeof pf, &dt, &pt) || strcmp(pf, prefix) != 0) continue;
        }
        total += f[i].size;
      }
      if (total + budget <= (pass == 0 ? (size_t)HLG_PREFIX_CAP : (size_t)HLG_TOTAL_CAP)) break;
      k = hlg_pick_oldest((const char (*)[HLG_NAME_MAX])names, alive, (size_t)n, skip, pass == 0 ? prefix : NULL);
      if (k < 0) break;
      {
        char p[256];
        snprintf(p, sizeof p, "%s/%s", dir, names[k]);
        unlink(p);
      }
      alive[k] = 0;
      f[k].size = 0;
      removed++;
    }
  }
  free(names); free(alive); free(f);
  return removed;
}

int hlg_latest_path(const char *dir, const char *prefix, char *out, size_t cap, char *prev, size_t pcap) {
  HlFile *f;
  int n = hlg_scan(dir, &f), i, b1 = -1, b2 = -1;
  uint64_t k1 = 0, k2 = 0;
  for (i = 0; i < n; i++) {
    char pf[HLG_PREFIX_MAX];
    uint32_t dt;
    unsigned pt;
    uint64_t k;
    if (!hlg_parse(f[i].name, pf, sizeof pf, &dt, &pt) || strcmp(pf, prefix) != 0) continue;
    k = hlg_key(dt, pt);
    if (b1 < 0 || k > k1) { b2 = b1; k2 = k1; b1 = i; k1 = k; }
    else if (b2 < 0 || k > k2) { b2 = i; k2 = k; }
  }
  if (out && cap) out[0] = 0;
  if (prev && pcap) prev[0] = 0;
  if (b1 >= 0) snprintf(out, cap, "%s/%s", dir, f[b1].name);
  if (b2 >= 0 && prev) snprintf(prev, pcap, "%s/%s", dir, f[b2].name);
  free(f);
  return b1 >= 0;
}

static void hlg_close_fd(HudLog *h) {
  if (h->fd >= 0) { g_close(h->fd); h->fd = -1; }
}

/* open (or continue) the current part for `date`; eviction happens here only */
static void hlg_log_clock(HudLog *h);
static void hlg_open_part(HudLog *h, uint32_t date) {
  HlFile *f;
  int n, i;
  unsigned part = 1;
  size_t psize = 0;
  char p[256], want[HLG_NAME_MAX];
  struct stat st;
  mkdir(h->dir, 0755);
  n = hlg_scan(h->dir, &f);
  for (i = 0; i < n; i++) {
    char pf[HLG_PREFIX_MAX];
    uint32_t dt;
    unsigned pt;
    if (hlg_parse(f[i].name, pf, sizeof pf, &dt, &pt) && dt == date && !strcmp(pf, h->prefix) && pt >= part) {
      part = pt;
      psize = f[i].size;
    }
  }
  free(f);
  if (psize >= HLG_PART_MAX && part < HLG_PART_LIMIT) { part++; psize = 0; }
  if (hlg_name_for(want, sizeof want, h->prefix, date, part) < 0) return;
  hlg_evict(h->dir, h->prefix, want, HLG_PART_MAX - (psize < HLG_PART_MAX ? psize : 0));
  snprintf(p, sizeof p, "%s/%s", h->dir, want);
  h->fd = g_open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
  if (h->fd < 0) return;
  if (fstat(h->fd, &st) == 0) { h->dev = st.st_dev; h->ino = st.st_ino; psize = (size_t)st.st_size; }
  memcpy(h->cur, want, strlen(want) + 1);
  h->date = date; h->part = part; h->bytes = psize;
}

/* once per opened file: which wall-clock source stamps this log (system / rtc(...) / none) */
static void hlg_log_clock(HudLog *h) {
  char m[128], t[LOG_TIME_LEN + 1];
  int64_t off = 0;
  const char *src;
  int k;
  if (g_clock) return;
  log_time_now(t);
  src = log_time_src_name(&off);
  if (off) k = snprintf(m, sizeof m, "%s clock: %s offset=%lld %s\n", t, src, (long long)off, h->prefix);
  else k = snprintf(m, sizeof m, "%s clock: %s %s\n", t, src, h->prefix);
  if (k > 0 && k < (int)sizeof m && h->n + (size_t)k <= HLG_BUF) {
    memmove(h->buf + k, h->buf, h->n);
    memcpy(h->buf, m, (size_t)k);
    h->n += (size_t)k;
  }
}

static void hlg_flush_locked(HudLog *h, int sync) {
  int64_t now = hlg_mono_ms();
  uint32_t date;
  size_t off = 0;
  h->t_flush = now;
  if (h->n == 0 && h->drops == 0 && !(sync && h->dirty)) return;
  if (h->have_retry && now < h->t_retry) return;
  date = hlg_date(hlg_wall_sec());
  if (h->fd >= 0) {                /* file deleted/replaced under us (Save Logs): reopen */
    char p[256];
    struct stat st;
    snprintf(p, sizeof p, "%s/%s", h->dir, h->cur);
    if (stat(p, &st) != 0 || st.st_ino != h->ino || st.st_dev != h->dev) hlg_close_fd(h);
  }
  if (h->fd >= 0 && (date != h->date || h->bytes >= HLG_PART_MAX)) hlg_close_fd(h);
  if (h->fd < 0) { hlg_open_part(h, date); if (h->fd >= 0) hlg_log_clock(h); }
  if (h->fd < 0) { h->have_retry = 1; h->t_retry = now + HLG_RETRY_MS; return; }
  if (h->drops) {
    char m[96], t[LOG_TIME_LEN + 1];
    int k;
    log_time_now(t);
    k = snprintf(m, sizeof m, "%s DROPPED %u lines (log buffer full)\n", t, h->drops);
    if (k > 0 && h->n + (size_t)k <= HLG_BUF) {
      memmove(h->buf + k, h->buf, h->n);
      memcpy(h->buf, m, (size_t)k);
      h->n += (size_t)k;
      h->drops = 0;
    }
  }
  while (off < h->n) {
    ssize_t w = write(h->fd, h->buf + off, h->n - off);
    if (w < 0) { if (errno == EINTR) continue; break; }
    if (w == 0) break;
    off += (size_t)w;
  }
  if (off) {
    h->bytes += off;
    h->dirty = 1;
    if (off < h->n) memmove(h->buf, h->buf + off, h->n - off);
    h->n -= off;
  }
  if (h->n) {                      /* write error: keep data (bounded by buffer), retry later */
    hlg_close_fd(h);
    h->have_retry = 1; h->t_retry = now + HLG_RETRY_MS;
  } else {
    h->have_retry = 0;
    if (h->dirty && (sync || now - h->t_sync >= HLG_SYNC_MS)) { fsync(h->fd); h->t_sync = now; h->dirty = 0; }
  }
}

void hlg_flush(HudLog *h, int sync) {
  if (!h) return;
  pthread_mutex_lock(&h->mu);
  hlg_flush_locked(h, sync);
  pthread_mutex_unlock(&h->mu);
}

void hlg_flush_all(void) {
  int i, n;
  pthread_mutex_lock(&g_reg);
  n = g_nlogs;
  pthread_mutex_unlock(&g_reg);
  for (i = 0; i < n; i++) hlg_flush(&g_logs[i], 0);
}

void hlg_tick(void) {
  int i, n;
  int64_t now = hlg_mono_ms();
  pthread_mutex_lock(&g_reg);
  n = g_nlogs;
  pthread_mutex_unlock(&g_reg);
  for (i = 0; i < n; i++) {
    HudLog *h = &g_logs[i];
    pthread_mutex_lock(&h->mu);
    if ((h->n || h->drops) && now - h->t_flush >= hlg_flush_ms()) hlg_flush_locked(h, 0);
    pthread_mutex_unlock(&h->mu);
  }
}

static void *hlg_thread(void *arg) {
  (void)arg;
  for (;;) {
    usleep((hlg_flush_ms() < 500 ? (useconds_t)hlg_flush_ms() : 500u) * 1000);
    hlg_tick();
  }
  return NULL;
}

HudLog *hlg_open(const char *dir, const char *prefix) {
  HudLog *h = NULL;
  int i;
  if (!dir) dir = HLG_DIR;
  if (!prefix || !*prefix || strlen(prefix) >= HLG_PREFIX_MAX || strlen(dir) >= sizeof(h->dir)) return NULL;
  pthread_mutex_lock(&g_reg);
  for (i = 0; i < g_nlogs; i++)
    if (!strcmp(g_logs[i].dir, dir) && !strcmp(g_logs[i].prefix, prefix)) { h = &g_logs[i]; break; }
  if (!h && g_nlogs < HLG_MAX_LOGS) {
    h = &g_logs[g_nlogs];
    memset(h, 0, sizeof *h);
    h->fd = -1;
    memcpy(h->dir, dir, strlen(dir) + 1);
    memcpy(h->prefix, prefix, strlen(prefix) + 1);
    h->buf = (char *)malloc(HLG_BUF);
    pthread_mutex_init(&h->mu, NULL);
    if (!h->buf) { h = NULL; }
    else {
      g_nlogs++;
      if (!g_atexit) { g_atexit = 1; atexit(hlg_flush_all); }
      if (g_thread_on && !g_thread_started) {
        pthread_t th;
        if (pthread_create(&th, NULL, hlg_thread, NULL) == 0) { pthread_detach(th); g_thread_started = 1; }
      }
    }
  }
  pthread_mutex_unlock(&g_reg);
  return h;
}

HudLog *hlg_open_path(const char *path) {
  char dir[96], pf[HLG_PREFIX_MAX];
  const char *sl, *base;
  size_t bl;
  if (!path) return NULL;
  sl = strrchr(path, '/');
  base = sl ? sl + 1 : path;
  if (sl) {
    size_t dl = (size_t)(sl - path);
    if (dl == 0) dl = 1;
    if (dl >= sizeof dir) return NULL;
    memcpy(dir, path, dl);
    dir[dl] = 0;
  } else {
    memcpy(dir, ".", 2);
  }
  bl = strlen(base);
  if (bl > 4 && !strcmp(base + bl - 4, ".log")) bl -= 4;
  if (bl == 0 || bl >= sizeof pf) return NULL;
  memcpy(pf, base, bl);
  pf[bl] = 0;
  return hlg_open(dir, pf);
}

void hlg_write(HudLog *h, const char *line, size_t len, int urgent) {
  int64_t now;
  if (!h || !line || len == 0) return;
  if (len > HLG_BUF / 2) len = HLG_BUF / 2;
  pthread_mutex_lock(&h->mu);
  while (h->n + len > HLG_BUF) {    /* drop oldest pending lines, never block */
    char *nl = (char *)memchr(h->buf, '\n', h->n);
    size_t cut = nl ? (size_t)(nl - h->buf) + 1 : h->n;
    memmove(h->buf, h->buf + cut, h->n - cut);
    h->n -= cut;
    h->drops++;
  }
  memcpy(h->buf + h->n, line, len);
  h->n += len;
  now = hlg_mono_ms();
  if (urgent || h->n >= HLG_BUF / 2 || now - h->t_flush >= hlg_flush_ms()) hlg_flush_locked(h, urgent);
  pthread_mutex_unlock(&h->mu);
}

void hlg_current_path(HudLog *h, char *out, size_t cap) {
  if (!out || !cap) return;
  out[0] = 0;
  if (!h) return;
  pthread_mutex_lock(&h->mu);
  if (h->cur[0]) snprintf(out, cap, "%s/%s", h->dir, h->cur);
  pthread_mutex_unlock(&h->mu);
}
