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
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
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
#define BTLE_LOG_PATH "/tmp/btle_shim.log"
#endif
#ifndef BTLE_COMM
#define BTLE_COMM "bds"
#endif
#ifndef BTLE_UDP_PORT
#define BTLE_UDP_PORT 47654
#endif
#define BTLE_VMCAP_PATH BTLE_DIR "/vmcap.log"
#define BTLE_VMCAP_MAX (2 * 1024 * 1024)
#ifndef BTLE_PLOG_PATH
#define BTLE_PLOG_PATH BTLE_DIR "/persist.log"
#endif
#define BTLE_ADDR_PATH BTLE_DIR "/addr"
#ifndef BTLE_SNOOP_FLAG
#define BTLE_SNOOP_FLAG BTLE_DIR "/btle_snoop"
#endif
#ifndef BTLE_SNOOP_PATH
#define BTLE_SNOOP_PATH "/tmp/btle_snoop.btsnoop"
#endif
#define BTLE_LOG_MAX (256 * 1024)
#define BTLE_PLOG_MAX (64 * 1024)
#define BTLE_SNOOP_MAX (8 * 1024 * 1024)
#define BTLE_HEALTHY_MS 120000u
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
static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_log_fd = -1;
static long g_log_size;
static uint32_t g_t0;

static void log_open(void) {
  struct stat st;
  g_log_fd = real_open(BTLE_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
  g_log_size = (g_log_fd >= 0 && fstat(g_log_fd, &st) == 0) ? (long)st.st_size : 0;
}

static void lg(const char *fmt, ...) {
  char line[400];
  va_list ap;
  int n;
  uint32_t t = mono_ms() - g_t0;
  n = snprintf(line, sizeof line, "[%5u.%03u] ", (unsigned)(t / 1000), (unsigned)(t % 1000));
  if (n < 0) return;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
  va_end(ap);
  n = (int)strlen(line);
  if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
  line[n++] = '\n';
  pthread_mutex_lock(&g_log_mu);
  if (g_log_fd < 0) log_open();
  if (g_log_fd >= 0) {
    if (g_log_size + n > BTLE_LOG_MAX) {
      real_close(g_log_fd);
      rename(BTLE_LOG_PATH, BTLE_LOG_PATH ".1");
      log_open();
    }
    if (g_log_fd >= 0) {
      ssize_t w = write(g_log_fd, line, (size_t)n);
      if (w > 0) g_log_size += w;
    }
  }
  pthread_mutex_unlock(&g_log_mu);
}

/* Persistent milestone log (flash): open O_APPEND per line, rotate at 64 KB, fsync only when crit.
   Fail-silent (the directory may not exist, flash may be full). */
static void lgp(int crit, const char *fmt, ...) {
  char line[400];
  va_list ap;
  int n, fd;
  struct stat st;
  uint32_t t = mono_ms() - g_t0;
  n = snprintf(line, sizeof line, "[%5u.%03u u=%u] ", (unsigned)(t / 1000), (unsigned)(t % 1000), (unsigned)real_unix());
  if (n < 0) return;
  va_start(ap, fmt);
  vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, ap);
  va_end(ap);
  n = (int)strlen(line);
  if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
  line[n++] = '\n';
  line[n] = 0;
  pthread_mutex_lock(&g_log_mu);
  if (g_log_fd < 0) log_open();
  if (g_log_fd >= 0) {
    ssize_t w = write(g_log_fd, line, (size_t)n);
    if (w > 0) g_log_size += w;
  }
  fd = real_open(BTLE_PLOG_PATH, O_WRONLY | O_APPEND, 0644);
  if (fd < 0 && access(BTLE_DIR, F_OK) == 0) fd = real_open(BTLE_PLOG_PATH, O_WRONLY | O_APPEND | O_CREAT, 0644);
  if (fd >= 0) {
    if (fstat(fd, &st) == 0 && st.st_size + n > BTLE_PLOG_MAX) {
      real_close(fd);
      rename(BTLE_PLOG_PATH, BTLE_PLOG_PATH ".1");
      fd = real_open(BTLE_PLOG_PATH, O_WRONLY | O_APPEND | O_CREAT, 0644);
    }
    if (fd >= 0) {
      if (write(fd, line, (size_t)n) > 0 && crit) fsync(fd);
      real_close(fd);
    }
  }
  pthread_mutex_unlock(&g_log_mu);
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
  g_mode = 1;
}

/* ---------------------------------------------------------------- UDP to the jciCARPLAY .so */
static int g_udp = -1;
static vmhud_state g_last_sent;
static int g_last_sent_valid;
static int g_udp_logged;
static uint32_t g_last_send_ms;

static size_t pct_encode(char *dst, size_t cap, const char *src) {
  static const char HEX[] = "0123456789ABCDEF";
  size_t i = 0, k = 0;
  while (src[i]) {
    unsigned char ch = (unsigned char)src[i];
    if (ch <= 0x20 || ch == '%') {
      if (k + 3 >= cap) break;
      dst[k++] = '%';
      dst[k++] = HEX[ch >> 4];
      dst[k++] = HEX[ch & 0x0F];
      i++;
    } else if ((ch & 0x80) == 0) {
      if (k + 1 >= cap) break;
      dst[k++] = (char)ch;
      i++;
    } else {
      size_t seq = 1;
      while (seq < 4 && src[i + seq] && (((unsigned char)src[i + seq] & 0xC0) == 0x80)) seq++;
      if (k + seq >= cap) break;
      memcpy(dst + k, src + i, seq);
      k += seq;
      i += seq;
    }
  }
  dst[k] = 0;
  return k;
}

static void udp_send(const vmhud_state *st, int link) {
  char msg[512], street[100], turn_enc[160];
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
    pct_encode(turn_enc, sizeof turn_enc, st->turn);
    for (i = 0; st->street[i] && k < sizeof street - 1; i++) {
      unsigned char ch = (unsigned char)st->street[i];
      street[k++] = (char)(ch < 0x20 ? ' ' : ch);
    }
    street[k] = 0;
    n = snprintf(msg, sizeof msg,
                 "VMHUD1 link=1 lim=%d cam=%u spd=%d icon=%d ndist=%u tr=%s st=%s",
                 st->limit, st->cam_dist, st->speed, st->icon, st->nav_dist, turn_enc, street);
    if (n >= (int)sizeof msg - 1) {
      size_t over = (size_t)n - (sizeof msg - 2);
      if (over <= k) {
        k -= over;
        while (k > 0 && (((unsigned char)street[k] & 0xC0) == 0x80)) k--;
        street[k] = 0;
        n = snprintf(msg, sizeof msg,
                     "VMHUD1 link=1 lim=%d cam=%u spd=%d icon=%d ndist=%u tr=%s st=%s",
                     st->limit, st->cam_dist, st->speed, st->icon, st->nav_dist, turn_enc, street);
      }
    }
  } else {
    n = snprintf(msg, sizeof msg, "VMHUD1 link=0 lim=0 cam=100000 spd=-1 icon=254 ndist=4294967295 tr= st=");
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
         strcmp(g_last_sent.turn, s->turn) != 0 || strcmp(g_last_sent.street, s->street) != 0;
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
static uint32_t cap_hash(uint8_t cmd, const uint8_t *pl, size_t pn) {
  uint32_t h = 2166136261u; size_t i;
  h ^= cmd; h *= 16777619u;
  for (i = 0; i < pn; i++) {
    uint8_t b = pl[i];
    if (cmd == 0x06 && i >= 1 && i <= 3) b = 0; /* mask nav distance countdown */
    h ^= b; h *= 16777619u;
  }
  return h ? h : 1u;
}
static void cb_cap(void *u, uint8_t cmd, const uint8_t *pl, size_t pn) {
  static int fd = -1;
  static long bytes = 0;
  static uint32_t seen[2048];
  static size_t seen_n = 0;
  static unsigned short per_cmd[256];
  static char line[2 * 4096 + 64];
  uint32_t h; int off, known = 0; size_t j, m, i;
  (void)u;
  switch (cmd) {
    case 0x23: case 0x08: case 0x0D: case 0x0A:
    case 0xA1: case 0x03: case 0x04: case 0x05: known = 1; break;
    default: break;
  }
  if (known) {
    if (per_cmd[cmd]) return;               /* keepalive/config: once per cmd */
  } else {
    if (per_cmd[cmd] >= 64) return;          /* per-cmd flood cap */
    h = cap_hash(cmd, pl, pn);
    for (i = 0; i < seen_n; i++) if (seen[i] == h) return;  /* unique only */
    if (seen_n < sizeof seen / sizeof seen[0]) seen[seen_n++] = h;
  }
  if (fd < 0) {
    struct stat st;
    fd = open(BTLE_VMCAP_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return;
    if (fstat(fd, &st) == 0) bytes = (long)st.st_size;
  }
  if (bytes >= BTLE_VMCAP_MAX) return;
  m = pn < 4096 ? pn : 4096;
  off = snprintf(line, sizeof line, "%u cmd=0x%02X len=%u hex=", (unsigned)real_unix(), cmd, (unsigned)pn);
  for (j = 0; j < m && off < (int)sizeof line - 3; j++)
    off += snprintf(line + off, sizeof line - off, "%02X", pl[j]);
  if (off < (int)sizeof line - 1) line[off++] = '\n';
  if (write(fd, line, (size_t)off) > 0) { bytes += off; per_cmd[cmd]++; }
}
static void cb_vm(void *u, const vmhud_state *st) {
  (void)u;
  if (st->link) {
    if (vm_changed(st) || mono_ms() - g_last_send_ms >= 250) udp_send(st, 1);
  } else {
    udp_send(st, 0);
  }
}
static uint32_t cb_now(void *u) { (void)u; return mono_ms(); }
static uint32_t cb_unix(void *u) { (void)u; return real_unix(); }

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
      if (x->core.gatt.vm.st.link && x->core.le_handle >= 0 && now - g_last_send_ms >= 1000) udp_send(&x->core.gatt.vm.st, 1);
      if (!x->healthy_done && now - x->start_ms >= BTLE_HEALTHY_MS) {
        x->healthy_done = 1;
        if (write_counter(0) == 0) lgp(0, "healthy for %us: crash counter reset", BTLE_HEALTHY_MS / 1000);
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
  io.now_ms = cb_now; io.unix_time = cb_unix;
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
