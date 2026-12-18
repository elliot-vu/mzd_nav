/* crash_log_test: fork children that install crash_log and die in 3 ways; check the log + death signal. */
#define _GNU_SOURCE
#include "crash_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

static int fails;
#define CK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static char *slurp(const char *p)
{
    static char b[8192];
    FILE *f = fopen(p, "r");
    size_t n = 0;
    b[0] = 0;
    if (f) { n = fread(b, 1, sizeof b - 1, f); fclose(f); }
    b[n] = 0;
    return b;
}

static int run(const char *mode, const char *p1, const char *p2, int *sig)
{
    int st = 0;
    pid_t c = fork();
    if (c == 0) {
        const char *paths[2];
        paths[0] = p1; paths[1] = p2;
        crash_log_install(paths, 2, "ttag");
        if (!strcmp(mode, "segv")) { volatile int *p = NULL; *p = 1; }
        else if (!strcmp(mode, "abrt")) raise(SIGABRT);
        else { kill(getpid(), SIGTERM); }
        sleep(5);
        _exit(0);
    }
    waitpid(c, &st, 0);
    *sig = WIFSIGNALED(st) ? WTERMSIG(st) : -1;
    return (int)c;
}

int main(void)
{
    char a[64], b[64];
    int sig, pid;
    snprintf(a, sizeof a, "/tmp/crash_log_test_a.%d", (int)getpid());
    snprintf(b, sizeof b, "/tmp/crash_log_test_b.%d", (int)getpid());
    unlink(a); unlink(b);
    pid = run("segv", a, b, &sig);
    CK(sig == SIGSEGV);
    CK(strstr(slurp(a), "CRASH ttag pid=") && strstr(slurp(a), "sig=11(SIGSEGV)"));
    CK(strstr(slurp(b), "sig=11(SIGSEGV)") && strstr(slurp(b), "up="));
    (void)pid;
    unlink(a); unlink(b);
    run("abrt", a, b, &sig);
    CK(sig == SIGABRT);
    CK(strstr(slurp(a), "sig=6(SIGABRT)") != NULL);
    unlink(a); unlink(b);
    pid = run("term", a, b, &sig);
    CK(sig == SIGTERM);
    {
        char *t = slurp(a);
        char want[48];
        CK(strstr(t, "SIGNAL ttag sig=15(SIGTERM) from pid=") != NULL);
        snprintf(want, sizeof want, "from pid=%d", pid);
        CK(strstr(t, want) != NULL);
    }
    unlink(a); unlink(b);
    printf(fails ? "crash_log_test: %d FAILED\n" : "crash_log_test: all passed\n", fails);
    return fails ? 1 : 0;
}
