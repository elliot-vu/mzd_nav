#define _GNU_SOURCE
#include "splim_util.h"
#include <errno.h>
#include <time.h>
#include <unistd.h>
#ifdef SPLIM_SYSCALL_CLOCK
#include <sys/syscall.h>
#endif

long splim_now_ms(void)
{
    struct timespec ts;
#ifdef SPLIM_SYSCALL_CLOCK
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts) != 0) return 0;
#else
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
#endif
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

void splim_sleep_ms(long ms)
{
    struct timespec ts;
    if (ms <= 0) return;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR) {}
}
