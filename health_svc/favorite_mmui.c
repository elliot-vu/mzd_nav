/* jciMMUI preload for CMU-150 74.00.324A. The mapper copies all five words. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "favorite_signal.h"

typedef int (*KeyCallback)(void *, int, int, int *);
typedef struct {
    unsigned app_id;
    KeyCallback callback;
    uintptr_t other_callbacks[3];
} KeyHandler;
typedef void (*RegisterKeys)(unsigned, const KeyHandler *, const void *, int);

static KeyCallback stock_key;

static void publish_favorite(void)
{
    struct timespec now;
    char stage[] = FAVORITE_SIGNAL_PATH ".XXXXXX";
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return;
    int fd = mkstemp(stage);
    if (fd < 0) return;
    int64_t ms = (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
    ssize_t written = write(fd, &ms, sizeof ms);
    int closed = close(fd);
    if (written == sizeof ms && closed == 0 && rename(stage, FAVORITE_SIGNAL_PATH) == 0) return;
    unlink(stage);
}

static int favorite_key(void *manager, int key, int press, int *event)
{
    int result = stock_key(manager, key, press, event);
    /* 0x74 is the stock short-press result after Activate("favorites"). */
    if (key == 0x14 && press == 0 && result == 0x74 && event) publish_favorite();
    return result;
}

__attribute__((visibility("default")))
void TUIMAPPER_Register2(unsigned app_id, const KeyHandler *handler, const void *keys, int count)
{
    RegisterKeys real = (RegisterKeys)dlsym(RTLD_NEXT, "TUIMAPPER_Register2");
    if (!real) {
        void *manager = dlopen("/jci/lib/libjciuiamgr.so", RTLD_LAZY | RTLD_NOLOAD);
        if (!manager) return;
        real = (RegisterKeys)dlsym(manager, "TUIMAPPER_Register2");
        dlclose(manager);
        if (!real) return;
    }
    Dl_info info;
    if (app_id == 0 && count == 6 && handler && handler->app_id == app_id &&
        dladdr((void *)handler->callback, &info) &&
        (uintptr_t)handler->callback - (uintptr_t)info.dli_fbase == 0x4a18 &&
        strstr(info.dli_fname, "/libjciuiacommon.so")) {
        KeyHandler wrapped = *handler;
        stock_key = wrapped.callback;
        wrapped.callback = favorite_key;
        real(app_id, &wrapped, keys, count);
        return;
    }
    real(app_id, handler, keys, count);
}
