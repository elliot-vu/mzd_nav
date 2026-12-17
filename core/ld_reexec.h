/* ld_reexec.h - make sure a service started by sm.conf sees the OEM libs (/jci/lib:/usr/lib).
 * jciCARPLAY has LD_LIBRARY_PATH set in sm.conf, our own service entries do not, so dlopen("libjci*.so")
 * by bare name fails. If LD_LIBRARY_PATH lacks /jci/lib: set it and re-exec self once (guarded by env
 * SPLIM_LDRE so it can never loop). On any failure just return and continue. Header-only, C99. */
#ifndef SPLIM_LD_REEXEC_H
#define SPLIM_LD_REEXEC_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static inline void ld_reexec_oem(char **argv)
{
    const char *cur = getenv("LD_LIBRARY_PATH");
    char buf[1024];
    if (getenv("SPLIM_LDRE")) return;
    if (cur && strstr(cur, "/jci/lib")) return;
    setenv("SPLIM_LDRE", "1", 1);
    if (cur && *cur) snprintf(buf, sizeof buf, "/jci/lib:/usr/lib:%s", cur);
    else snprintf(buf, sizeof buf, "/jci/lib:/usr/lib");
    setenv("LD_LIBRARY_PATH", buf, 1);
    execv("/proc/self/exe", argv);   /* returns only on failure -> continue with the env already set */
}

#endif
