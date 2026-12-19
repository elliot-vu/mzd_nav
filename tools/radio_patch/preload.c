#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define MMUI_SYSTEM "libjciuiasystem.so"
#define VBS_CLIENT "/jci/lib/libjcivbsamclient.so"
#define DIAG(text) ((void)write(STDERR_FILENO, "radio-autoplay: " text "\n", sizeof("radio-autoplay: " text "\n") - 1))

// ABI of the exported VBS client and the LastModeStatus signal subscriber.
typedef void (*last_mode_cb)(void *, uint8_t, const char *, const char *, const char *,
                            const char *, uint8_t, uint8_t, uint8_t, void *);
typedef void (*get_mode_cb)(void *, uint8_t, void *);
typedef int (*enable_fn)(void *, int, last_mode_cb, void *);
typedef int (*get_mode_fn)(void *, get_mode_cb, void *);

enum restore_state { BEFORE_REQUEST, WAITING_STATUS, RESTORE_SEEN };

static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static void *mmui_connection;
static last_mode_cb mmui_callback;
static int mmui_subscribed;
static enum restore_state startup;

static int is_mmui_callback(const void *callback)
{
    Dl_info info;
    if (!callback || !dladdr(callback, &info) || !info.dli_fname)
        return 0;
    const char *basename = strrchr(info.dli_fname, '/');
    return strcmp(basename ? basename + 1 : info.dli_fname, MMUI_SYSTEM) == 0;
}

static void *resolve_vbs(const char *symbol)
{
    // MMUI can load UIAs with RTLD_LOCAL; RTLD_NEXT alone misses those dependencies.
    void *handle = dlopen(VBS_CLIENT, RTLD_LAZY | RTLD_NOLOAD);
    if (handle) {
        void *function = dlsym(handle, symbol);
        dlclose(handle);
        if (function)
            return function;
    }
    return dlsym(RTLD_NEXT, symbol);
}

static int is_radio(const char *source)
{
    // These are VBS source names, prior to translation to MMUI application IDs.
    return strcmp(source, "AM") == 0 || strcmp(source, "FM") == 0 ||
           strcmp(source, "DAB") == 0 || strcmp(source, "XM") == 0;
}

static void last_mode_status(void *connection, uint8_t status, const char *active,
                             const char *previous, const char *broadcast, const char *current,
                             uint8_t first, uint8_t second, uint8_t third, void *user_data)
{
    pthread_mutex_lock(&state_lock);
    last_mode_cb callback = mmui_callback;
    int restore = startup == WAITING_STATUS && connection == mmui_connection &&
                  active && previous && broadcast && current;
    if (restore)
        startup = RESTORE_SEEN;
    pthread_mutex_unlock(&state_lock);

    if (restore && is_radio(active)) {
        active = "NONE";
        DIAG("suppressed radio in startup LastModeStatus");
    }
    callback(connection, status, active, previous, broadcast, current,
             first, second, third, user_data);
}

__attribute__((visibility("default")))
int VBS_AM_LastModeStatus_enable(void *connection, int enable, last_mode_cb callback, void *data)
{
    enable_fn stock_enable = (enable_fn)resolve_vbs("VBS_AM_LastModeStatus_enable");
    if (!stock_enable) {
        DIAG("cannot resolve VBS_AM_LastModeStatus_enable");
        return -1;
    }

    int wrap = 0;
    if (connection && enable == 1 && is_mmui_callback((const void *)callback)) {
        pthread_mutex_lock(&state_lock);
        if (!mmui_callback || (mmui_callback == callback && mmui_connection == connection)) {
            mmui_connection = connection;
            mmui_callback = callback;
            wrap = 1;
        }
        pthread_mutex_unlock(&state_lock);
    }

    int result = stock_enable(connection, enable, wrap ? last_mode_status : callback, data);
    if (result == 0) {
        pthread_mutex_lock(&state_lock);
        if (connection && connection == mmui_connection) {
            mmui_subscribed = wrap;
            if (!wrap && startup == WAITING_STATUS)
                startup = BEFORE_REQUEST;
        }
        pthread_mutex_unlock(&state_lock);
    }
    return result;
}

__attribute__((visibility("default")))
int VBS_AM_GetLastMode(void *connection, get_mode_cb callback, void *data)
{
    get_mode_fn stock_get = (get_mode_fn)resolve_vbs("VBS_AM_GetLastMode");
    if (!stock_get) {
        DIAG("cannot resolve VBS_AM_GetLastMode");
        return -1;
    }

    int arm = 0;
    if (is_mmui_callback((const void *)callback)) {
        pthread_mutex_lock(&state_lock);
        arm = mmui_subscribed && connection == mmui_connection && startup == BEFORE_REQUEST;
        if (arm)
            startup = WAITING_STATUS;
        pthread_mutex_unlock(&state_lock);
    }

    int result = stock_get(connection, callback, data);
    if (arm && result != 0) {
        pthread_mutex_lock(&state_lock);
        if (startup == WAITING_STATUS)
            startup = BEFORE_REQUEST;
        pthread_mutex_unlock(&state_lock);
    }
    return result;
}
