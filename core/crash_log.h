/* crash_log.h - header-only C99 crash / kill-signal logger (async-signal-safe handler).
 * crash_log_install(paths, npaths, tag): on SIGSEGV/BUS/ILL/FPE/ABRT/SYS write one block
 *   CRASH <tag> pid= tid= sig=N(NAME) code= addr=0x.. up=S.mmm  [+ ARM regs + 32 stack words]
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
#include <string.h>
#include <time.h>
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

static char crash_log_paths_[CRASH_LOG_MAXP][160];
static int crash_log_np_;
static char crash_log_tag_[24];
static char crash_log_stack_[32768] __attribute__((aligned(16)));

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
        if (m->arm_sp) {
            const unsigned long *sp = (const unsigned long *)m->arm_sp;
            int i;
            n = crash_log_str_(b, n, cap, "\n  stack:");
            for (i = 0; i < 32; i++) { n = crash_log_str_(b, n, cap, " "); n = crash_log_hex_(b, n, cap, sp[i]); }
        }
    }
#endif
    if (n + 2 < cap) b[n++] = '\n';
    crash_log_out_(b, n);
    errno = saved;
    signal(sig, SIG_DFL);
    if (fatal && sig != SIGABRT && si && si->si_code > 0) return;   /* fault re-executes -> default action */
    raise(sig);
    {   /* raise() from inside the handler is blocked until return (sig masked): unblock explicitly */
        sigset_t s; sigemptyset(&s); sigaddset(&s, sig); sigprocmask(SIG_UNBLOCK, &s, NULL);
    }
}

static inline void crash_log_install(const char *const *paths, int npaths, const char *tag)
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
    crash_log_np_ = 0;
    for (k = 0; k < npaths && k < CRASH_LOG_MAXP; k++) {
        size_t l = strlen(paths[k]);
        if (l >= sizeof crash_log_paths_[0]) continue;
        memcpy(crash_log_paths_[crash_log_np_], paths[k], l + 1);
        crash_log_np_++;
    }
    strncpy(crash_log_tag_, tag ? tag : "?", sizeof crash_log_tag_ - 1);
    crash_log_tag_[sizeof crash_log_tag_ - 1] = 0;
    ss.ss_sp = crash_log_stack_; ss.ss_size = sizeof crash_log_stack_; ss.ss_flags = 0;
    sigaltstack(&ss, NULL);   /* main thread only; other threads fall back to their own stack */
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = crash_log_handler_;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    for (i = 0; i < sizeof sigs / sizeof sigs[0]; i++) sigaction(sigs[i], &sa, NULL);
}

#endif
