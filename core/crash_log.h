/* crash_log.h - header-only C99 crash / kill-signal logger (async-signal-safe handler).
 * crash_log_install(paths, npaths, tag): on SIGSEGV/BUS/ILL/FPE/ABRT/SYS write one block
 *   CRASH <tag> pid= tid= sig=N(NAME) code= addr=0x.. up=S.mmm  [+ ARM regs]
 *   then a second line "  stack: ..." (<= 128 B, clamped to the sp page, read via write() into a pipe so a bad sp gives EFAULT, never a fault)
 * to every path (O_APPEND, paths[0..npaths-1]; the LAST path is fsync'ed = the persistent one),
 * then restore SIG_DFL and re-raise (process still dies; sm restarts it).
 * On SIGTERM/SIGINT/SIGHUP/SIGQUIT: "SIGNAL <tag> sig=.. from pid= uid= up=" (who killed us), then default.
 * No printf/malloc in the handler. ARM registers need _GNU_SOURCE (musl hides them otherwise). */
#ifndef SPLIM_CRASH_LOG_H
#define SPLIM_CRASH_LOG_H

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "log_time.h"
#include <unistd.h>
#ifdef __linux__
#include <sys/syscall.h>
#endif
#if defined(__arm__) && defined(__linux__) && defined(_GNU_SOURCE)
#include <ucontext.h>
#define CRASH_LOG_HAVE_REGS 1
#endif

#define CRASH_LOG_MAXP 4
#define CRASH_LOG_BUF 2048
#define CRASH_LOG_CAP (128 * 1024)   /* persistent (last) path: no more writes once it is this big */
#define CRASH_LOG_NTSTACK 8          /* per-thread alt stacks (crash_log_thread_init) */
#define CRASH_LOG_TSTACK_SZ 16384
#define CRASH_LOG_STACK_DUMP 128

static char crash_log_paths_[CRASH_LOG_MAXP][160];
static int crash_log_np_;
static char crash_log_tag_[24];
static char crash_log_stack_[32768] __attribute__((aligned(16)));
static char crash_log_tstacks_[CRASH_LOG_NTSTACK][CRASH_LOG_TSTACK_SZ] __attribute__((aligned(16)));
static volatile int crash_log_tnext_;
static int crash_log_pfd_[2] = { -1, -1 };   /* probe pipe: write(pfd[1], sp, n) fails with EFAULT instead of faulting */

static inline size_t crash_log_str_(char *o, size_t n, size_t cap, const char *s)
{
    while (*s && n + 1 < cap) o[n++] = *s++;
    return n;
}
static inline size_t crash_log_dec_(char *o, size_t n, size_t cap, long long v, int minw)
{
    char t[24]; int k = 0;
    unsigned long long u = v < 0 ? (unsigned long long)(-v) : (unsigned long long)v;
    if (v < 0 && n + 1 < cap) o[n++] = '-';
    do { t[k++] = (char)('0' + u % 10); u /= 10; } while (u && k < 22);
    while (k < minw && k < 22) t[k++] = '0';
    while (k && n + 1 < cap) o[n++] = t[--k];
    return n;
}
static inline size_t crash_log_hex_(char *o, size_t n, size_t cap, unsigned long long v)
{
    char t[20]; int k = 0;
    do { t[k++] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v && k < 18);
    n = crash_log_str_(o, n, cap, "0x");
    while (k && n + 1 < cap) o[n++] = t[--k];
    return n;
}
static inline const char *crash_log_name_(int s)
{
    switch (s) {
    case SIGSEGV: return "SIGSEGV"; case SIGBUS: return "SIGBUS"; case SIGILL: return "SIGILL";
    case SIGFPE: return "SIGFPE"; case SIGABRT: return "SIGABRT"; case SIGTERM: return "SIGTERM";
    case SIGINT: return "SIGINT"; case SIGHUP: return "SIGHUP"; case SIGQUIT: return "SIGQUIT";
#ifdef SIGSYS
    case SIGSYS: return "SIGSYS";
#endif
    default: return "?";
    }
}
static inline size_t crash_log_up_(char *o, size_t n, size_t cap)
{
    struct timespec ts;
    int ok;
#if defined(__GLIBC__) && defined(SYS_clock_gettime)
    ok = syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts) == 0;   /* no -lrt on glibc 2.11 */
#else
    ok = clock_gettime(CLOCK_MONOTONIC, &ts) == 0;
#endif
    if (!ok) { ts.tv_sec = 0; ts.tv_nsec = 0; }
    n = crash_log_dec_(o, n, cap, (long long)ts.tv_sec, 1);
    n = crash_log_str_(o, n, cap, ".");
    return crash_log_dec_(o, n, cap, (long long)(ts.tv_nsec / 1000000), 3);
}
static inline long crash_log_tid_(void)
{
#if defined(__linux__) && defined(SYS_gettid)
    return (long)syscall(SYS_gettid);
#else
    return (long)getpid();
#endif
}
static inline void crash_log_out_(const char *b, size_t n)
{
    int i;
    for (i = 0; i < crash_log_np_; i++) {
        int fd = open(crash_log_paths_[i], O_WRONLY | O_APPEND | O_CREAT, 0644);
        if (fd < 0) continue;
        if (i == crash_log_np_ - 1) {   /* persistent path: bounded size (fstat is async-signal-safe) */
            struct stat st;
            if (fstat(fd, &st) == 0 && st.st_size > CRASH_LOG_CAP) { close(fd); continue; }
        }
        if (write(fd, b, n) < 0) { /* best effort */ }
        if (i == crash_log_np_ - 1) fsync(fd);
        close(fd);
    }
}

static void crash_log_handler_(int sig, siginfo_t *si, void *uc)
{
    char b[CRASH_LOG_BUF];
    size_t n = 0, cap = sizeof b;
    int fatal = sig == SIGSEGV || sig == SIGBUS || sig == SIGILL || sig == SIGFPE || sig == SIGABRT
#ifdef SIGSYS
        || sig == SIGSYS
#endif
        ;
    int saved = errno;
    (void)uc;
    {   /* UTC+7 wall time (log_time.h: own civil conversion, no gmtime_r) */
        char ts[LOG_TIME_LEN + 1];
        log_time_now_nofile(ts);
        n = crash_log_str_(b, n, cap, ts); n = crash_log_str_(b, n, cap, " ");
    }
    n = crash_log_str_(b, n, cap, fatal ? "CRASH " : "SIGNAL ");
    n = crash_log_str_(b, n, cap, crash_log_tag_);
    if (fatal) {
        n = crash_log_str_(b, n, cap, " pid="); n = crash_log_dec_(b, n, cap, (long long)getpid(), 1);
        n = crash_log_str_(b, n, cap, " tid="); n = crash_log_dec_(b, n, cap, crash_log_tid_(), 1);
        n = crash_log_str_(b, n, cap, " sig="); n = crash_log_dec_(b, n, cap, sig, 1);
        n = crash_log_str_(b, n, cap, "("); n = crash_log_str_(b, n, cap, crash_log_name_(sig)); n = crash_log_str_(b, n, cap, ")");
        n = crash_log_str_(b, n, cap, " code="); n = crash_log_dec_(b, n, cap, si ? si->si_code : 0, 1);
        n = crash_log_str_(b, n, cap, " addr="); n = crash_log_hex_(b, n, cap, si ? (unsigned long long)(uintptr_t)si->si_addr : 0);
    } else {
        n = crash_log_str_(b, n, cap, " sig="); n = crash_log_dec_(b, n, cap, sig, 1);
        n = crash_log_str_(b, n, cap, "("); n = crash_log_str_(b, n, cap, crash_log_name_(sig)); n = crash_log_str_(b, n, cap, ")");
        n = crash_log_str_(b, n, cap, " from pid="); n = crash_log_dec_(b, n, cap, si ? (long long)si->si_pid : 0, 1);
        n = crash_log_str_(b, n, cap, " uid="); n = crash_log_dec_(b, n, cap, si ? (long long)si->si_uid : 0, 1);
    }
    n = crash_log_str_(b, n, cap, " up="); n = crash_log_up_(b, n, cap);
#ifdef CRASH_LOG_HAVE_REGS
    if (fatal && uc) {
        const ucontext_t *u = (const ucontext_t *)uc;
        const struct sigcontext *m = &u->uc_mcontext;
        n = crash_log_str_(b, n, cap, " pc="); n = crash_log_hex_(b, n, cap, m->arm_pc);
        n = crash_log_str_(b, n, cap, " lr="); n = crash_log_hex_(b, n, cap, m->arm_lr);
        n = crash_log_str_(b, n, cap, " sp="); n = crash_log_hex_(b, n, cap, m->arm_sp);
        n = crash_log_str_(b, n, cap, " r0="); n = crash_log_hex_(b, n, cap, m->arm_r0);
        n = crash_log_str_(b, n, cap, " r1="); n = crash_log_hex_(b, n, cap, m->arm_r1);
        n = crash_log_str_(b, n, cap, " r2="); n = crash_log_hex_(b, n, cap, m->arm_r2);
        n = crash_log_str_(b, n, cap, " r3="); n = crash_log_hex_(b, n, cap, m->arm_r3);
        n = crash_log_str_(b, n, cap, " fp="); n = crash_log_hex_(b, n, cap, m->arm_fp);
    }
#endif
    if (n + 2 < cap) b[n++] = '\n';
    crash_log_out_(b, n);
#ifdef CRASH_LOG_HAVE_REGS
    if (fatal && uc) {   /* second block: stack words, fault-safe */
        const ucontext_t *u = (const ucontext_t *)uc;
        unsigned long sp = u->uc_mcontext.arm_sp;
        char sb[CRASH_LOG_BUF];
        size_t m = 0, k;
        long got = -1;
        unsigned char raw[CRASH_LOG_STACK_DUMP];
        m = crash_log_str_(sb, m, sizeof sb, "  stack:");
        if (sp && crash_log_pfd_[0] >= 0) {
            size_t len = CRASH_LOG_STACK_DUMP, room = 4096 - (sp & 4095);
            char drain[64];
            if (len > room) len = room;
            while (read(crash_log_pfd_[0], drain, sizeof drain) > 0) { }
            got = (long)write(crash_log_pfd_[1], (const void *)sp, len);   /* EFAULT if unreadable */
            if (got > 0) got = (long)read(crash_log_pfd_[0], raw, (size_t)got);
        }
        if (got <= 0) m = crash_log_str_(sb, m, sizeof sb, " unreadable");
        else for (k = 0; k + 4 <= (size_t)got; k += 4) {
            unsigned long w;
            memcpy(&w, raw + k, 4);
            m = crash_log_str_(sb, m, sizeof sb, " "); m = crash_log_hex_(sb, m, sizeof sb, w);
        }
        if (m + 2 < sizeof sb) sb[m++] = '\n';
        crash_log_out_(sb, m);
    }
#endif
    errno = saved;
    signal(sig, SIG_DFL);
    if (fatal && sig != SIGABRT && si && si->si_code > 0) return;   /* fault re-executes -> default action */
    raise(sig);
    {   /* raise() from inside the handler is blocked until return (sig masked): unblock explicitly */
        sigset_t s; sigemptyset(&s); sigaddset(&s, sig); sigprocmask(SIG_UNBLOCK, &s, NULL);
    }
}

/* Per-thread alt stack (static pool, no malloc). Call at the start of every thread that may fault (stack overflow
 * included). Safe from any thread, idempotent per thread. 1 = installed, 0 = pool exhausted / failed. */
static inline int crash_log_thread_init(void)
{
    static __thread int done;
    stack_t ss;
    int idx;
    if (done) return 1;
    idx = __sync_fetch_and_add(&crash_log_tnext_, 1);
    if (idx < 0 || idx >= CRASH_LOG_NTSTACK) return 0;
    ss.ss_sp = crash_log_tstacks_[idx]; ss.ss_size = CRASH_LOG_TSTACK_SZ; ss.ss_flags = 0;
    if (sigaltstack(&ss, NULL) != 0) return 0;
    done = 1;
    return 1;
}

/* Returns the number of paths accepted (paths longer than the slot, or beyond CRASH_LOG_MAXP, are dropped). */
static inline int crash_log_install(const char *const *paths, int npaths, const char *tag)
{
    static const int sigs[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT,
#ifdef SIGSYS
        SIGSYS,
#endif
        SIGTERM, SIGINT, SIGHUP, SIGQUIT };
    struct sigaction sa;
    stack_t ss;
    size_t i;
    int k;
    { char prime_[LOG_TIME_LEN + 1]; log_time_now(prime_); }   /* cache RTC offset now: the handler never opens files */
    crash_log_np_ = 0;
    for (k = 0; k < npaths && k < CRASH_LOG_MAXP; k++) {
        size_t l = strlen(paths[k]);
        if (l >= sizeof crash_log_paths_[0]) continue;
        memcpy(crash_log_paths_[crash_log_np_], paths[k], l + 1);
        crash_log_np_++;
    }
    if (crash_log_pfd_[0] < 0 && pipe(crash_log_pfd_) == 0) {
        for (k = 0; k < 2; k++) {
            fcntl(crash_log_pfd_[k], F_SETFL, fcntl(crash_log_pfd_[k], F_GETFL) | O_NONBLOCK);
            fcntl(crash_log_pfd_[k], F_SETFD, FD_CLOEXEC);
        }
    } else if (crash_log_pfd_[0] < 0) { crash_log_pfd_[0] = crash_log_pfd_[1] = -1; }
    strncpy(crash_log_tag_, tag ? tag : "?", sizeof crash_log_tag_ - 1);
    crash_log_tag_[sizeof crash_log_tag_ - 1] = 0;
    ss.ss_sp = crash_log_stack_; ss.ss_size = sizeof crash_log_stack_; ss.ss_flags = 0;
    sigaltstack(&ss, NULL);   /* main thread only; other threads fall back to their own stack */
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash_log_handler_;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    for (i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
    return crash_log_np_;
}

/* Startup helper (not for the handler): 1 if the file contains a "CRASH " line within its first/last 128 KB (bounded scan). */
static inline int crash_log_has_crash(const char *path)
{
    char buf[4096];
    size_t keep = 0, r;
    int found = 0;
    long total = 0;
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    while (!found && total < CRASH_LOG_CAP + 4096 && (r = fread(buf + keep, 1, sizeof buf - 1 - keep, f)) > 0) {
        size_t n = keep + r, i;
        total += (long)r;
        buf[n] = 0;
        for (i = 0; i + 6 <= n; i++)
            if ((i == 0 || buf[i - 1] == '\n') && !memcmp(buf + i, "CRASH ", 6)) { found = 1; break; }
        keep = n > 6 ? 6 : n;
        memmove(buf, buf + n - keep, keep);
    }
    fclose(f);
    return found;
}

#endif
