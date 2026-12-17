/* single_inst.h - one running instance per service (header-only, C99/C++).
 * Takes an exclusive non-blocking fcntl lock on a pid file. The fd is kept open for the life of the
 * process (kernel drops the lock on exit/crash, so no stale lock). A second copy gets 0 and must exit.
 * Returns 1 = lock held (or lock file unusable -> fail open so a read-only /tmp never prevents boot),
 * 0 = another live instance owns it. */
#ifndef SPLIM_SINGLE_INST_H
#define SPLIM_SINGLE_INST_H

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static inline int single_inst_acquire(const char *path)
{
    struct flock fl;
    char b[24];
    int fd = open(path, O_RDWR | O_CREAT, 0644);
    if (fd < 0) return 1;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    memset(&fl, 0, sizeof fl);
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    if (fcntl(fd, F_SETLK, &fl) != 0) { close(fd); return 0; }
    if (ftruncate(fd, 0) == 0) {
        int n = snprintf(b, sizeof b, "%d\n", (int)getpid());
        if (n > 0 && write(fd, b, (size_t)n) < 0) { /* best effort */ }
    }
    return 1;   /* fd intentionally leaked: lock lives with the process */
}

#endif
