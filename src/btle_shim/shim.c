/*
 * libbtle_shim.so - LD_PRELOAD into the `bds` Bluetooth daemon (Mazda CMU150, glibc 2.11).
 *
 * open("/dev/ttymxc3") is intercepted: the real UART is opened by the shim and bds gets one end
 * of a socketpair. A proxy thread shuttles bytes between the UART and the socket through
 * btle_core (H4 parser + injected BLE peripheral for the Vietmap HUD emulation). Everything is
 * fail-safe: kill switch file, crash counter, and any error -> raw pass-through.
 *
 * select()/poll() are NOT hooked on purpose: a socketpair end is natively pollable, so bds's
 * select() on it works unchanged. read()/write() are not hooked either (socket semantics are
 * the same as a raw non-blocking tty for bds's usage). Only the termios/ioctl/close calls that
 * must reach the real UART are forwarded.
 *
 * C99/gnu99, pthread only, no -lrt (clock via syscall), symbols <= GLIBC_2.4. No exit/abort.
 */
#define _GNU_SOURCE
#include "btle_core.h"
#include "blelog.h"
#include "hudlog.h"
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef BTLE_UART_PATH
#define BTLE_UART_PATH "/dev/ttymxc3"
#endif
#ifndef BTLE_DIR
#define BTLE_DIR "/data_persist/btle_shim"
#endif
#ifndef BTLE_LOG_PATH
#define BTLE_LOG_PATH HLG_DIR "/btle_shim.log"
#endif
#ifndef BTLE_COMM
#define BTLE_COMM "bds"
#endif
#ifndef BTLE_UDP_PORT
#define BTLE_UDP_PORT 47654
#endif
#ifndef BTLE_CAPLOG_PATH
#define BTLE_CAPLOG_PATH HLG_DIR "/vmcap.log"
#endif
#ifndef BTLE_PLOG_PATH
#define BTLE_PLOG_PATH HLG_DIR "/btle_persist.log"
#endif
#define BTLE_ADDR_PATH BTLE_DIR "/addr"
#ifndef BTLE_SNOOP_FLAG
#define BTLE_SNOOP_FLAG BTLE_DIR "/btle_snoop"
#endif
#ifndef BTLE_SNOOP_PATH
#define BTLE_SNOOP_PATH "/tmp/btle_snoop.btsnoop"
#endif
#define BTLE_SNOOP_MAX (8 * 1024 * 1024)
#define BTLE_CRASH_MAX 3
#define OUT_CAP (64 * 1024)
#define OUT_HIGH (16 * 1024)

#define EXPORT __attribute__((visibility("default")))

/* ---------------------------------------------------------------- real libc functions */
static int (*r_open)(const char *, int, ...);
static int (*r_open64)(const char *, int, ...);
static int (*r_close)(int);
static int (*r_tcgetattr)(int, struct termios *);
static int (*r_tcsetattr)(int, int, const struct termios *);
static int (*r_tcflush)(int, int);
static int (*r_tcdrain)(int);
static int (*r_ioctl)(int, unsigned long, ...);
static volatile int g_resolved;

static void resolve(void) {
  if (g_resolved) return;
  r_open = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open");
  r_open64 = (int (*)(const char *, int, ...))dlsym(RTLD_NEXT, "open64");
  r_close = (int (*)(int))dlsym(RTLD_NEXT, "close");
  r_tcgetattr = (int (*)(int, struct termios *))dlsym(RTLD_NEXT, "tcgetattr");
  r_tcsetattr = (int (*)(int, int, const struct termios *))dlsym(RTLD_NEXT, "tcsetattr");
  r_tcflush = (int (*)(int, int))dlsym(RTLD_NEXT, "tcflush");
  r_tcdrain = (int (*)(int))dlsym(RTLD_NEXT, "tcdrain");
  r_ioctl = (int (*)(int, unsigned long, ...))dlsym(RTLD_NEXT, "ioctl");
  __sync_synchronize();
  g_resolved = 1;
}

static int real_open(const char *p, int fl, mode_t m) {
  resolve();
  if (r_open) return r_open(p, fl, m);
  return (int)syscall(SYS_open, p, fl, m);
}
static int real_close(int fd) {
  resolve();
  if (r_close) return r_close(fd);
  return (int)syscall(SYS_close, fd);
}

/* ---------------------------------------------------------------- time */
static uint32_t mono_ms(void) {
  struct timespec ts;
  if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts) != 0) return 0;
  return (uint32_t)((uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000));
}
static uint32_t real_unix(void) {
  struct timespec ts;
  if (syscall(SYS_clock_gettime, CLOCK_REALTIME, &ts) != 0) return 0;
  return (uint32_t)ts.tv_sec;
}

/* ---------------------------------------------------------------- log */
/* All shim logs go through core/hudlog (central /data_persist/hudlogs, <prefix>_YYYYMMDD.log, buffered,
   one write per ~2 s, reopen if deleted, size caps). No flusher thread here: hlg_tick() is driven by the
   proxy tick and by lg() itself; urgent lines (crit) are flushed + fsynced at once. open/close go through
   the real (non-interposed) libc symbols. */
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static HudLog *g_hl_log, *g_hl_plog, *g_hl_cap;
static int g_hl_ready;
static uint32_t g_t0;

static int hl_open_hook(const char *p, int fl, ...) {
  mode_t m = 0;
  if (fl & O_CREAT) { va_list ap; va_start(ap, fl); m = (mode_t)va_arg(ap, int); va_end(ap); }
  return real_open(p, fl, m);
}
static int hl_close_hook(int fd) { return real_close(fd); }

static void hl_init(void) {   /* caller holds g_log_mu */
  if (g_hl_ready) return;
  g_hl_ready = 1;
  hlg_set_io(hl_open_hook, hl_close_hook);
  hlg_set_thread(0);
  g_hl_log = hlg_open_path(BTLE_LOG_PATH);
  g_hl_plog = hlg_open_path(BTLE_PLOG_PATH);
  g_hl_cap = hlg_open_path(BTLE_CAPLOG_PATH);
}

static void lg(const char *fmt, ...) {
  char line[400];
  va_list ap;
  int n;
  uint32_t t = mono_ms() - g_t0;
  char ts[LOG_TIME_LEN + 1];
  log_time_now(ts);
  n = snprintf(line, sizeof line, "%s [%5u.%03u] ", ts, (unsigned)(t / 1000), (unsigned)(t % 1000));
  if (n < 0) return;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
  va_end(ap);
  n = (int)strlen(line);
  if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
  line[n++] = '\n';
  pthread_mutex_lock(&g_log_mu);
  hl_init();
  pthread_mutex_unlock(&g_log_mu);
  hlg_write(g_hl_log, line, (size_t)n, 0);
  hlg_tick();
}

/* Persistent milestone log (btle_persist_*.log): urgent (flush + fsync) only when crit. */
static void lgp(int crit, const char *fmt, ...) {
  char line[400];
  va_list ap;
  int n;
  uint32_t t = mono_ms() - g_t0;
  char ts[LOG_TIME_LEN + 1];
  log_time_now(ts);
  n = snprintf(line, sizeof line, "%s [%5u.%03u u=%u] ", ts, (unsigned)(t / 1000), (unsigned)(t % 1000), (unsigned)real_unix());
  if (n < 0) return;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
  va_end(ap);
  n = (int)strlen(line);
  if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
  line[n++] = '\n';
  pthread_mutex_lock(&g_log_mu);
  hl_init();
  pthread_mutex_unlock(&g_log_mu);
  hlg_write(g_hl_log, line, (size_t)n, 0);
  hlg_write(g_hl_plog, line, (size_t)n, crit);
  hlg_tick();
}

/* ---------------------------------------------------------------- is this bds? */
static int parse_mac(const char *s, uint8_t a[6]) {
  unsigned v[6];
  int i;
  if (sscanf(s, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return 0;
  for (i = 0; i < 6; i++) { if (v[i] > 0xFF) return 0; a[5 - i] = (uint8_t)v[i]; }
  if ((a[5] & 0xC0) != 0xC0) return 0; /* must be LE static-random */
  return 1;
}

static int read_addr_cfg(uint8_t a[6]) {
  char buf[40];
  int fd, n;
  fd = real_open(BTLE_ADDR_PATH, O_RDONLY, 0);
  if (fd < 0) return 0;
  n = (int)read(fd, buf, sizeof buf - 1);
  real_close(fd);
  if (n <= 0) return 0;
  buf[n] = 0;
  while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ' || buf[n - 1] == '\t')) buf[--n] = 0;
  return parse_mac(buf, a);
}

static volatile int g_is_bds = -1;
static int is_bds(void) {
  if (g_is_bds < 0) {
    char buf[64];
    int fd, v = 0;
    ssize_t n;
    fd = real_open("/proc/self/comm", O_RDONLY, 0);
    if (fd >= 0) {
      n = read(fd, buf, sizeof buf - 1);
      if (n > 0) {
        buf[n] = 0;
        while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' ')) buf[--n] = 0;
        v = !strcmp(buf, BTLE_COMM);
      }
      real_close(fd);
    }
    g_is_bds = v;
    if (v) g_t0 = mono_ms();
  }
  return g_is_bds;
}

/* ---------------------------------------------------------------- crash counter / kill switch */
#define CRASH_FILE BTLE_DIR "/btle_crash"
#define OFF_FILE BTLE_DIR "/btle_off"

static int read_counter(void) {
  char b[16];
  ssize_t n;
  int fd = real_open(CRASH_FILE, O_RDONLY, 0), v = 0;
  if (fd < 0) return 0;
  n = read(fd, b, sizeof b - 1);
  real_close(fd);
  if (n > 0) { b[n] = 0; v = atoi(b); if (v < 0) v = 0; if (v > 1000) v = 1000; }
  return v;
}
/* tmp + fsync + rename; returns 0 on success */
static int write_counter(int v) {
  char b[16];
  int fd, n;
  n = snprintf(b, sizeof b, "%d\n", v);
  fd = real_open(CRASH_FILE ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return -1;
  if (write(fd, b, (size_t)n) != n || fsync(fd) != 0) { real_close(fd); return -1; }
  if (real_close(fd) != 0) return -1;
  return rename(CRASH_FILE ".tmp", CRASH_FILE);
}

/* ---- fatal-signal strike: after the early reset a real crash must still count ----
 * Armed by decide_mode (strike = n+1 written for this run). The handler only uses raw syscalls. */
static volatile sig_atomic_t g_reset_done;   /* counter already reset this run */
static volatile sig_atomic_t g_in_fatal;
static char g_strike_buf[16];
static int g_strike_len;
static struct sigaction g_old_sa[5];
static const int g_fatal_sigs[5] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};

static void fatal_handler(int sig, siginfo_t *info, void *ctx) {
  int i, idx = -1, fd, saved = errno;
  struct sigaction old;
  if (g_in_fatal) { signal(sig, SIG_DFL); errno = saved; return; }
  g_in_fatal = 1;
  if (g_reset_done && g_strike_len > 0) {
    fd = (int)syscall(SYS_open, CRASH_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
      if (syscall(SYS_write, fd, g_strike_buf, g_strike_len) < 0) { /* best effort */ }
      syscall(SYS_fsync, fd);
      syscall(SYS_close, fd);
    }
  }
  for (i = 0; i < 5; i++) if (g_fatal_sigs[i] == sig) idx = i;
  if (idx < 0) { signal(sig, SIG_DFL); errno = saved; return; }
  old = g_old_sa[idx];
  sigaction(sig, &old, NULL);               /* restore the previous disposition */
  if ((old.sa_flags & SA_SIGINFO) && old.sa_sigaction) {
    g_in_fatal = 0;
    old.sa_sigaction(sig, info, ctx);
  } else if (!(old.sa_flags & SA_SIGINFO) && old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN) {
    g_in_fatal = 0;
    old.sa_handler(sig);
  } else if (old.sa_handler == SIG_DFL && info && info->si_code <= 0) {
    raise(sig);                             /* sent by kill/abort: re-raise under the default action */
  }
  /* SIG_DFL on a hardware fault: return, the faulting instruction re-executes and dies */
  errno = saved;
}

static void install_fatal_handlers(int strike) {
  struct sigaction sa;
  int i;
  g_strike_len = snprintf(g_strike_buf, sizeof g_strike_buf, "%d\n", strike);
  if (g_strike_len < 0 || g_strike_len >= (int)sizeof g_strike_buf) g_strike_len = 0;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = fatal_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_SIGINFO;
  for (i = 0; i < 5; i++) sigaction(g_fatal_sigs[i], &sa, &g_old_sa[i]);
}

static volatile int g_mode; /* 0 undecided, 1 proxy allowed, 2 pure pass-through */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;

/* called with g_mu held at the first UART open */
static void decide_mode(void) {
  int n;
  if (g_mode) return;
  if (access(OFF_FILE, F_OK) == 0) { lgp(1, "mode: btle_off present: pure pass-through"); g_mode = 2; return; }
  n = read_counter();
  if (n >= BTLE_CRASH_MAX) { lgp(1, "mode: crash counter %d >= %d: PASSTHROUGH (delete %s to retry)", n, BTLE_CRASH_MAX, CRASH_FILE); g_mode = 2; return; }
  if (write_counter(n + 1) != 0) { lgp(1, "mode: cannot persist crash counter (errno %d): PASSTHROUGH", errno); g_mode = 2; return; }
  lgp(1, "mode: activating shim (crash counter now %d)", n + 1);
  install_fatal_handlers(n + 1);
  g_mode = 1;
}

/* ---------------------------------------------------------------- UDP to the jciCARPLAY .so */
static int g_udp = -1;
static vmhud_state g_last_sent;
static int g_last_sent_valid;
static int g_udp_logged;
static uint32_t g_last_send_ms;

static void udp_send(const vmhud_state *st, int link) {
  char msg[512], street[100];
  struct sockaddr_in a;
  size_t i, k = 0;
  int n;
  if (g_udp < 0) {
    g_udp = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_udp < 0) return;
    fcntl(g_udp, F_SETFD, FD_CLOEXEC);
    fcntl(g_udp, F_SETFL, O_NONBLOCK);
  }
  if (link) {
    char lanes[2 * sizeof st->lanes + 1];
    for (i = 0; i < sizeof st->lanes; i++) snprintf(lanes + 2 * i, 3, "%02x", (unsigned)st->lanes[i]);
    for (i = 0; st->street[i] && k < sizeof street - 1; i++) {
      unsigned char ch = (unsigned char)st->street[i];
      street[k++] = (char)(ch < 0x20 ? ' ' : ch);
    }
    street[k] = 0;
    n = snprintf(msg, sizeof msg,
                 "VMHUD1 link=1 lim=%d cam=%u spd=%d icon=%d ndist=%u lanes=%s st=%s",
                 st->limit, st->cam_dist, st->speed, st->icon, st->nav_dist, lanes, street);
  } else {
    n = snprintf(msg, sizeof msg, "VMHUD1 link=0 lim=0 cam=100000 spd=-1 icon=254 ndist=4294967295 st=");
  }
  if (n <= 0 || n >= (int)sizeof msg) return;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = htons(BTLE_UDP_PORT);
  sendto(g_udp, msg, (size_t)n, MSG_NOSIGNAL, (struct sockaddr *)&a, sizeof a);
  if (!g_udp_logged || g_last_sent.link != link || (link && g_last_sent.limit != st->limit)) {
    g_udp_logged = 1;
    lg("udp: sent link=%d lim=%d", link, link ? st->limit : 0);
  }
  g_last_send_ms = mono_ms();
  g_last_sent = *st;
  g_last_sent.link = link;
  g_last_sent_valid = 1;
}

static int vm_changed(const vmhud_state *s) {
  return !g_last_sent_valid || !g_last_sent.link || g_last_sent.limit != s->limit || g_last_sent.cam_dist != s->cam_dist ||
         g_last_sent.speed != s->speed || g_last_sent.icon != s->icon || g_last_sent.nav_dist != s->nav_dist ||
         memcmp(g_last_sent.lanes, s->lanes, sizeof s->lanes) != 0 || strcmp(g_last_sent.street, s->street) != 0;
}

/* ---------------------------------------------------------------- proxy state */
typedef struct {
  int bds_fd, sp_fd, real_fd;
  pthread_t th;
  int th_ok;
  volatile int stop;
  volatile int busy, pending;
  volatile int flush_req;            /* bit0 = drop input (ctrl->host), bit1 = drop output (host->ctrl) */
  uint8_t oc[OUT_CAP], oh[OUT_CAP];  /* to UART, to bds */
  size_t oc_n, oh_n;
  int overflow, sp_eof;
  uint32_t start_ms, last_tick;
  int healthy_done;
  uint32_t ready_since;              /* ms when LE setup became ready (0 = not ready) */
  btle_core core;
} proxy_t;

static proxy_t g_px;               /* static: keeps the ~30 KB core off thread stacks */
static volatile int g_px_active;   /* bds_fd valid */

static void cb_to_ctrl(void *u, const uint8_t *p, size_t n) {
  proxy_t *x = (proxy_t *)u;
  if (x->oc_n + n > OUT_CAP) { x->overflow = 1; return; }
  memcpy(x->oc + x->oc_n, p, n); x->oc_n += n;
}
static void cb_to_host(void *u, const uint8_t *p, size_t n) {
  proxy_t *x = (proxy_t *)u;
  if (x->oh_n + n > OUT_CAP) { x->overflow = 1; return; }
  memcpy(x->oh + x->oh_n, p, n); x->oh_n += n;
}
/* which core/gatt lines are also kept in the persistent milestone log */
static int g_c01_seen;
static uint32_t g_c01_last_ms;
static void cb_log(void *u, const char *l) {
  static const char *const MS[] = {"LE probe", "LE setup", "init detected", "LE connected", "LE disconnected",
                                   "bds HCI_Reset", "bds Read_Buffer_Size", "retrying LE", "gatt: MTU", NULL};
  int i, crit = 0, keep = 0;
  (void)u;
  lg("%s", l);
  if (strstr(l, "PASSTHROUGH") || strstr(l, "FAILED")) crit = keep = 1;
  for (i = 0; !keep && MS[i]; i++) if (strstr(l, MS[i])) keep = 1;
  if (!keep && !strncmp(l, "vmhud: CMD01", 12)) {
    uint32_t now = mono_ms();
    if (!g_c01_seen || (uint32_t)(now - g_c01_last_ms) >= 30000) { g_c01_seen = 1; g_c01_last_ms = now; keep = 1; }
  }
  if (keep) lgp(crit, "%s", l);
}

/* ---- optional raw HCI capture (btsnoop v1, datalink 1002 H4) of the exact UART traffic */
static int g_snoop_fd = -1, g_snoop_dead;
static uint8_t g_snoop_buf[32 * 1024];
static size_t g_snoop_n, g_snoop_total;
static uint32_t g_snoop_flush_ms;
static void snoop_flush(void) {
  size_t off = 0;
  while (g_snoop_fd >= 0 && off < g_snoop_n) {
    ssize_t w = write(g_snoop_fd, g_snoop_buf + off, g_snoop_n - off);
    if (w > 0) off += (size_t)w;
    else if (w < 0 && errno == EINTR) continue;
    else { g_snoop_dead = 1; break; }
  }
  g_snoop_n = 0;
}
static void sput32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void snoop_open(void) {
  static const uint8_t hdr[16] = {'b', 't', 's', 'n', 'o', 'o', 'p', 0, 0, 0, 0, 1, 0, 0, 0x03, 0xEA};
  if (g_snoop_fd >= 0 || g_snoop_dead) return;
  if (access(BTLE_SNOOP_FLAG, F_OK) != 0) return;
  g_snoop_fd = real_open(BTLE_SNOOP_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (g_snoop_fd < 0) { g_snoop_dead = 1; lgp(0, "snoop: cannot open %s errno=%d", BTLE_SNOOP_PATH, errno); return; }
  fcntl(g_snoop_fd, F_SETFD, FD_CLOEXEC);
  memcpy(g_snoop_buf, hdr, sizeof hdr);
  g_snoop_n = sizeof hdr; g_snoop_total = sizeof hdr;
  lgp(0, "snoop: enabled -> %s (cap %d bytes)", BTLE_SNOOP_PATH, BTLE_SNOOP_MAX);
}
static void cb_pkt(void *u, int dir, const uint8_t *p, size_t n) {
  struct timespec ts;
  uint64_t us;
  uint8_t *r;
  (void)u;
  if (g_snoop_fd < 0 || g_snoop_dead || n == 0) return;
  if (g_snoop_total + 24 + n > BTLE_SNOOP_MAX) {
    snoop_flush();
    g_snoop_dead = 1;
    lgp(0, "snoop: cap reached, stopped");
    return;
  }
  if (g_snoop_n + 24 + n > sizeof g_snoop_buf) {
    snoop_flush();
    if (g_snoop_dead) return;
    if (24 + n > sizeof g_snoop_buf) return;
  }
  if (syscall(SYS_clock_gettime, CLOCK_REALTIME, &ts) != 0) { ts.tv_sec = 0; ts.tv_nsec = 0; }
  us = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)(ts.tv_nsec / 1000) + 0x00dcddb30f2f8000ULL;
  r = g_snoop_buf + g_snoop_n;
  sput32(r, (uint32_t)n); sput32(r + 4, (uint32_t)n);
  sput32(r + 8, (uint32_t)((dir ? 1 : 0) | ((p[0] == 1 || p[0] == 4) ? 2 : 0)));
  sput32(r + 12, 0);
  sput32(r + 16, (uint32_t)(us >> 32)); sput32(r + 20, (uint32_t)us);
  memcpy(r + 24, p, n);
  g_snoop_n += 24 + n; g_snoop_total += 24 + n;
}
static void snoop_tick(uint32_t now) {
  if (g_snoop_n && (uint32_t)(now - g_snoop_flush_ms) >= 1000) { snoop_flush(); g_snoop_flush_ms = now; }
}
/* ---- full BLE message log: prefix "vmcap" (core/hudlog). Used from the proxy thread (cb_cap, cb_vm,
   blelog_tick) and from close() after that thread was joined. Pings (cmd 0x23) are only counted and
   summarised as "ping x N" at most once per 60 s and on link down. */
#define BL_PING_MS 60000u
static uint32_t g_bl_ping_ms;
static unsigned g_bl_pings;
static int g_bl_link = -1;

static void bl_stamp(char *ts, uint32_t *up_ds) {
  struct timespec m;
  log_time_now(ts);
  if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &m) != 0) { m.tv_sec = 0; m.tv_nsec = 0; }
  *up_ds = (uint32_t)((uint64_t)m.tv_sec * 10u + (uint64_t)(m.tv_nsec / 100000000));
}

static void bl_put(const char *line, size_t len, int urgent) {
  pthread_mutex_lock(&g_log_mu);
  hl_init();
  pthread_mutex_unlock(&g_log_mu);
  hlg_write(g_hl_cap, line, len, urgent);
}

static void bl_text(const char *text, int urgent) {
  char ts[LOG_TIME_LEN + 1], line[160];
  uint32_t up;
  int n;
  bl_stamp(ts, &up);
  n = snprintf(line, sizeof line, "%s up=%u.%u %s\n", ts, (unsigned)(up / 10), (unsigned)(up % 10), text);
  if (n > 0 && (size_t)n < sizeof line) bl_put(line, (size_t)n, urgent);
}

static void bl_ping_summary(uint32_t now) {
  if (g_bl_pings) {
    char t[48];
    snprintf(t, sizeof t, "ping x %u", g_bl_pings);
    bl_text(t, 0);
    g_bl_pings = 0;
  }
  g_bl_ping_ms = now;
}

static void blelog_link(int up) {
  if (g_bl_link == up) return;
  g_bl_link = up;
  if (!up) bl_ping_summary(mono_ms());
  bl_text(up ? "LINK up" : "LINK down", !up);
}

static void blelog_tick(uint32_t now) {
  if (g_bl_pings && (uint32_t)(now - g_bl_ping_ms) >= BL_PING_MS) bl_ping_summary(now);
  hlg_tick();
}

static void blelog_close(void) {
  bl_ping_summary(mono_ms());
  hlg_flush_all();
}

static void cb_cap(void *u, uint8_t cmd, const uint8_t *pl, size_t pn) {
  static const char hex[] = "0123456789ABCDEF";
  char line[2 * LE_GATT_RX + 96];
  char ts[LOG_TIME_LEN + 1];
  uint32_t up;
  size_t i, len;
  int prefix;
  (void)u;
  if (blelog_is_ping(cmd, pn)) {
    if (!g_bl_pings) g_bl_ping_ms = mono_ms();
    g_bl_pings++;
    return;
  }
  if (pn > LE_GATT_RX) return;
  bl_stamp(ts, &up);
  prefix = snprintf(line, sizeof line, "%s up=%u.%u cmd=0x%02X len=%u hex=", ts, (unsigned)(up / 10),
                    (unsigned)(up % 10), cmd, (unsigned)pn);
  if (prefix < 0 || (size_t)prefix + pn * 2 + 1 >= sizeof line) return;
  len = (size_t)prefix;
  for (i = 0; i < pn; i++) { line[len++] = hex[pl[i] >> 4]; line[len++] = hex[pl[i] & 15]; }
  line[len++] = '\n';
  bl_put(line, len, 0);
}
static void cb_vm(void *u, const vmhud_state *st) {
  if (st->link) {
    blelog_link(1);
    if (vm_changed(st) || mono_ms() - g_last_send_ms >= 250) udp_send(st, 1);
  } else {
    (void)u;
    blelog_link(0);
    udp_send(st, 0);
  }
}
static uint32_t cb_now(void *u) { (void)u; return mono_ms(); }

static void drain_out(proxy_t *x) {
  while (x->oc_n) {
    ssize_t w = write(x->real_fd, x->oc, x->oc_n);
    if (w > 0) { memmove(x->oc, x->oc + w, x->oc_n - (size_t)w); x->oc_n -= (size_t)w; }
    else { if (w < 0 && errno == EINTR) continue; break; }
  }
  while (x->oh_n) {
    ssize_t w = send(x->sp_fd, x->oh, x->oh_n, MSG_NOSIGNAL);
    if (w > 0) { memmove(x->oh, x->oh + w, x->oh_n - (size_t)w); x->oh_n -= (size_t)w; }
    else { if (w < 0 && errno == EINTR) continue; break; }
  }
}

static void *proxy_main(void *arg) {
  proxy_t *x = (proxy_t *)arg;
  uint8_t buf[4096];
  int uart_dead = 0;
  lg("proxy thread started");
  while (!x->stop) {
    struct pollfd pf[2];
    int np = 0, rc, ri = -1, si = -1;
    uint32_t now;
    ssize_t n;

    if (x->flush_req) {
      int fr = x->flush_req;
      if (fr & 2) {
        int q = 0;
        x->oc_n = 0;
        if (r_ioctl && r_ioctl(x->sp_fd, FIONREAD, &q) == 0)
          while (q > 0) { n = recv(x->sp_fd, buf, q > (int)sizeof buf ? sizeof buf : (size_t)q, MSG_DONTWAIT); if (n <= 0) break; q -= (int)n; }
      }
      if (fr & 1) x->oh_n = 0;
      btle_core_reset_parsers(&x->core);
      x->flush_req = 0;
    }
    if (!uart_dead) { pf[np].fd = x->real_fd; pf[np].events = (x->oh_n < OUT_HIGH ? POLLIN : 0) | (x->oc_n ? POLLOUT : 0); pf[np].revents = 0; ri = np++; }
    if (!x->sp_eof) {
      pf[np].fd = x->sp_fd;
      pf[np].events = (x->oc_n < OUT_HIGH ? POLLIN : 0) | (x->oh_n ? POLLOUT : 0);
      pf[np].revents = 0; si = np++;
    }
    if (!np) { poll(NULL, 0, 50); }
    else {
      rc = poll(pf, (nfds_t)np, 50);
      if (rc < 0 && errno != EINTR) { poll(NULL, 0, 20); }
    }
    if (ri >= 0 && (pf[ri].revents & POLLIN)) {
      n = read(x->real_fd, buf, sizeof buf);
      if (n > 0) btle_core_from_ctrl(&x->core, buf, (size_t)n);
      else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        lgp(1, "UART read error errno=%d: proxy degraded", errno);
        uart_dead = 1;
        btle_core_set_passthrough(&x->core, "UART read error");
      }
    } else if (ri >= 0 && (pf[ri].revents & (POLLERR | POLLHUP | POLLNVAL)) && !(pf[ri].revents & POLLIN)) {
      lgp(1, "UART poll error revents=0x%x: proxy degraded", pf[ri].revents);
      uart_dead = 1;
      btle_core_set_passthrough(&x->core, "UART poll error");
    }
    if (si >= 0 && (pf[si].revents & POLLIN)) {
      x->busy = 1;
      __sync_synchronize();
      n = recv(x->sp_fd, buf, sizeof buf, MSG_DONTWAIT);
      if (n > 0) btle_core_from_host(&x->core, buf, (size_t)n);
      else if (n == 0) { x->sp_eof = 1; lg("bds end closed (EOF)"); }
    } else if (si >= 0 && (pf[si].revents & (POLLERR | POLLHUP | POLLNVAL))) {
      x->sp_eof = 1;
    }
    now = mono_ms();
    if ((int32_t)(now - x->last_tick) >= 50) {
      x->last_tick = now;
      btle_core_tick(&x->core);
      snoop_tick(now);
      blelog_tick(now);
      if (x->core.gatt.vm.link && x->core.le_handle >= 0 && now - g_last_send_ms >= 1000) udp_send(&x->core.gatt.vm, 1);
      if (!x->healthy_done) {
        int le = btle_core_le_ready(&x->core), rule;
        if (!le) x->ready_since = 0;
        else if (!x->ready_since) x->ready_since = now ? now : 1;
        rule = btle_healthy_rule(le, le ? now - x->ready_since : 0, now - x->start_ms);
        if (rule) {
          x->healthy_done = 1;
          if (write_counter(0) == 0) {
            g_reset_done = 1;
            if (rule == 1) lgp(0, "healthy: LE setup done + %ums grace: crash counter reset (early rule)", BTLE_READY_GRACE_MS);
            else lgp(0, "healthy for %us: crash counter reset (fallback rule)", BTLE_HEALTHY_MS / 1000);
          } else lgp(1, "healthy but crash counter reset FAILED errno=%d (rule %d)", errno, rule);
        }
      }
    }
    if (x->overflow) {
      x->overflow = 0;
      lg("output buffer overflow (data lost)");
      btle_core_set_passthrough(&x->core, "output buffer overflow");
    }
    drain_out(x);
    x->pending = (int)(btle_core_host_tx_pending(&x->core) + x->oc_n);
    __sync_synchronize();
    x->busy = 0;
  }
  lg("proxy thread exit");
  return NULL;
}

static void set_fl(int fd, int fl, int on) {
  int v = fcntl(fd, F_GETFL);
  if (v < 0) return;
  fcntl(fd, F_SETFL, on ? (v | fl) : (v & ~fl));
}

static int start_thread(proxy_t *x) {
  pthread_attr_t at;
  struct sched_param sp;
  int rc = -1, lo;
  if (pthread_attr_init(&at) != 0) return -1;
  pthread_attr_setstacksize(&at, 128 * 1024);
  lo = sched_get_priority_min(SCHED_RR);
  if (lo >= 0) {
    int hi = sched_get_priority_max(SCHED_RR), p = lo + 10;
    if (hi > 0 && p > hi) p = hi;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = p;
    if (pthread_attr_setinheritsched(&at, PTHREAD_EXPLICIT_SCHED) == 0 && pthread_attr_setschedpolicy(&at, SCHED_RR) == 0 &&
        pthread_attr_setschedparam(&at, &sp) == 0)
      rc = pthread_create(&x->th, &at, proxy_main, x);
    if (rc == 0) lg("proxy thread SCHED_RR prio %d", p);
  }
  if (rc != 0) {
    pthread_attr_setinheritsched(&at, PTHREAD_INHERIT_SCHED);
    rc = pthread_create(&x->th, &at, proxy_main, x);
  }
  pthread_attr_destroy(&at);
  return rc;
}

static int uart_open_hook(const char *path, int flags, mode_t mode, int use64) {
  int real, sv[2];
  btle_io io;
  pthread_mutex_lock(&g_mu);
  decide_mode();
  if (g_mode != 1 || g_px_active) goto plain;
  resolve();
  real = (use64 && r_open64) ? r_open64(path, flags, mode) : real_open(path, flags, mode);
  if (real < 0) { pthread_mutex_unlock(&g_mu); return -1; } /* errno from the real open */
  if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0) {
    lg("socketpair failed errno=%d: returning real fd", errno);
    pthread_mutex_unlock(&g_mu);
    return real;
  }
  {
    int buf = 128 * 1024;
    setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &buf, sizeof buf);
    setsockopt(sv[0], SOL_SOCKET, SO_RCVBUF, &buf, sizeof buf);
    setsockopt(sv[1], SOL_SOCKET, SO_SNDBUF, &buf, sizeof buf);
    setsockopt(sv[1], SOL_SOCKET, SO_RCVBUF, &buf, sizeof buf);
  }
  set_fl(sv[0], O_NONBLOCK, (flags & O_NONBLOCK) != 0);
  fcntl(sv[0], F_SETFD, (flags & O_CLOEXEC) ? FD_CLOEXEC : 0);
  set_fl(sv[1], O_NONBLOCK, 1);
  fcntl(sv[1], F_SETFD, FD_CLOEXEC);
  set_fl(real, O_NONBLOCK, 1);   /* the proxy owns the real fd and always polls it */
  fcntl(real, F_SETFD, FD_CLOEXEC);

  memset(&g_px, 0, sizeof g_px);
  g_px.bds_fd = sv[0]; g_px.sp_fd = sv[1]; g_px.real_fd = real;
  g_px.start_ms = g_px.last_tick = mono_ms();
  memset(&io, 0, sizeof io);
  io.to_ctrl = cb_to_ctrl; io.to_host = cb_to_host; io.log = cb_log; io.on_vmhud = cb_vm; io.on_cap = cb_cap;
  io.now_ms = cb_now;
  snoop_open();
  if (g_snoop_fd >= 0 && !g_snoop_dead) io.on_pkt = cb_pkt;
  btle_core_init(&g_px.core, &io, &g_px);
  {
    uint8_t _a[6];
    if (read_addr_cfg(_a)) {
      btle_core_set_addr(&g_px.core, _a);
      lgp(1, "BLE addr override from config: %02X:%02X:%02X:%02X:%02X:%02X", _a[5], _a[4], _a[3], _a[2], _a[1], _a[0]);
    }
  }
  g_last_sent_valid = 0;
  if (start_thread(&g_px) != 0) {
    lg("pthread_create failed errno=%d: returning real fd", errno);
    real_close(sv[0]); real_close(sv[1]);
    pthread_mutex_unlock(&g_mu);
    return real;
  }
  g_px.th_ok = 1;
  g_px_active = 1;
  lgp(1, "proxy active: %s real_fd=%d bds_fd=%d flags=0x%x", path, real, sv[0], (unsigned)flags);
  pthread_mutex_unlock(&g_mu);
  return sv[0];
plain:
  pthread_mutex_unlock(&g_mu);
  return use64 && r_open64 ? r_open64(path, flags, mode) : real_open(path, flags, mode);
}

static int is_px(int fd) { return g_px_active && fd == g_px.bds_fd; }

/* Wait (<= ms) until every byte bds wrote has reached the UART queue (socket empty, core and
   out buffer empty). Used before termios changes (baud switches must not catch queued data). */
static void wait_tx_flushed(int ms) {
  int i;
  for (i = 0; i < ms / 2; i++) {
    int q = 0;
    if (r_ioctl && r_ioctl(g_px.sp_fd, FIONREAD, &q) == 0 && q == 0) {
      __sync_synchronize();
      if (!g_px.busy && !g_px.pending) return;
    }
    poll(NULL, 0, 2);
  }
  lg("wait_tx_flushed timeout");
}

static int px_flush(int q) { /* q: TCIFLUSH/TCOFLUSH/TCIOFLUSH */
  int bits = q == TCIFLUSH ? 1 : q == TCOFLUSH ? 2 : 3, i;
  g_px.flush_req = g_px.flush_req | bits;
  for (i = 0; i < 50 && g_px.flush_req; i++) poll(NULL, 0, 2);
  return r_tcflush ? r_tcflush(g_px.real_fd, q) : 0;
}

/* ---------------------------------------------------------------- hooks */
EXPORT int open(const char *path, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap); }
  resolve();
  if (path && is_bds() && !strcmp(path, BTLE_UART_PATH)) return uart_open_hook(path, flags, mode, 0);
  return real_open(path, flags, mode);
}

#if defined(__GLIBC__)
EXPORT int open64(const char *path, int flags, ...) {
  mode_t mode = 0;
  if (flags & O_CREAT) { va_list ap; va_start(ap, flags); mode = (mode_t)va_arg(ap, int); va_end(ap); }
  resolve();
  if (path && is_bds() && !strcmp(path, BTLE_UART_PATH)) return uart_open_hook(path, flags, mode, 1);
  if (r_open64) return r_open64(path, flags, mode);
  return real_open(path, flags, mode);
}
#endif

EXPORT int close(int fd) {
  resolve();
  if (is_px(fd)) {
    pthread_mutex_lock(&g_mu);
    if (is_px(fd)) {
      g_px_active = 0;
      g_px.stop = 1;
      if (g_px.th_ok) pthread_join(g_px.th, NULL);
      g_px.th_ok = 0;
      snoop_flush();
      blelog_close();
      lgp(0, "bds closed UART: proxy stopped");
      real_close(g_px.sp_fd);
      real_close(g_px.real_fd);
      g_px.bds_fd = g_px.sp_fd = g_px.real_fd = -1;
    }
    pthread_mutex_unlock(&g_mu);
  }
  return real_close(fd);
}

EXPORT int tcgetattr(int fd, struct termios *t) {
  resolve();
  if (is_px(fd) && r_tcgetattr) return r_tcgetattr(g_px.real_fd, t);
  return r_tcgetattr ? r_tcgetattr(fd, t) : (errno = ENOSYS, -1);
}

EXPORT int tcsetattr(int fd, int act, const struct termios *t) {
  resolve();
  if (is_px(fd) && r_tcsetattr) {
    wait_tx_flushed(500);
    if (r_tcdrain) r_tcdrain(g_px.real_fd);
    return r_tcsetattr(g_px.real_fd, act, t);
  }
  return r_tcsetattr ? r_tcsetattr(fd, act, t) : (errno = ENOSYS, -1);
}

EXPORT int tcflush(int fd, int q) {
  resolve();
  if (is_px(fd)) return px_flush(q);
  return r_tcflush ? r_tcflush(fd, q) : (errno = ENOSYS, -1);
}

EXPORT int tcdrain(int fd) {
  resolve();
  if (is_px(fd)) {
    wait_tx_flushed(500);
    return r_tcdrain ? r_tcdrain(g_px.real_fd) : 0;
  }
  return r_tcdrain ? r_tcdrain(fd) : (errno = ENOSYS, -1);
}

EXPORT int ioctl(int fd, unsigned long req, ...) {
  va_list ap;
  void *arg;
  va_start(ap, req);
  arg = va_arg(ap, void *);
  va_end(ap);
  resolve();
  if (!r_ioctl) { errno = ENOSYS; return -1; }
  if (is_px(fd)) {
    switch (req) {
    case TCSETS: case TCSETSW: case TCSETSF:
      wait_tx_flushed(500);
      return r_ioctl(g_px.real_fd, req, arg);
    case TCFLSH:
      return px_flush((int)(long)arg);
    case TCGETS: case TCSBRK: case TIOCMGET: case TIOCMSET: case TIOCMBIS: case TIOCMBIC:
    case TIOCGSERIAL: case TIOCSSERIAL:
      return r_ioctl(g_px.real_fd, req, arg);
    default:
      break; /* FIONREAD, FIONBIO, ... act on the socket end */
    }
  }
  return r_ioctl(fd, req, arg);
}
