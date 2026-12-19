/* libno_radio_autoplay.so - LD_PRELOAD for jciMMUI (Mazda Connect CMU150, firmware 74.00.324A).
 *
 * Goal: the radio (AM/FM/DAB/XM) must never start on its own; a manual selection still plays.
 *
 * Two layers, both fail-soft (nothing here may crash or block jciMMUI):
 *  1. Symbol hook: every VBS LastModeStatus delivered to libjciuiasystem.so has a radio "last active
 *     source" replaced by "NONE" (MMUI only consumes it while restoring the audio stack at startup).
 *  2. In-memory patch of libjciuiasystem.so (regions in patch_data.h, generated from radio.s): the
 *     fallbacks that would activate the last broadcast source (reconnect timer, disconnect, first
 *     available source, last-broadcast event) skip radio sources. Applied only when every region still
 *     holds the stock bytes; any mismatch leaves the library untouched (layer 1 keeps working).
 *     Trigger: the VBS_AM_LastModeStatus_enable wrapper; a short-lived watcher thread applies it if the
 *     library is loaded but the wrapper was never reached.
 *
 * 3.2 adds two layers for the VIP, which keeps/starts FM by itself (MMUI never tells it to leave):
 *  3. VBS_AM_SetLastMode wrapper: a radio "active" is stored as "NONE" (prev/broadcast untouched).
 *  4. Boot radio stop: after GetLastMode, the first LastModeStatus whose active or current source is
 *     radio makes the hook call VBS_AM_SourceSelect(on=CMUMEDIA, off=<radio>) once (async, no-op cb).
 *
 * Diagnostics: /data_persist/hudlogs/radio_YYYYMMDD.log (a few lines per boot, size capped).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "../../src/core/log_time.h"

struct patch_region {
    unsigned int offset;
    size_t length;
    const char *stock;
    const char *replacement;
};
#include "patch_data.h"

#define RADIO_VERSION "3.2"
#define REGION_COUNT (sizeof(patch_regions) / sizeof(patch_regions[0]))
#define MMUI_SYSTEM "libjciuiasystem.so"
#define VBS_CLIENT "/jci/lib/libjcivbsamclient.so"
#ifndef RADIO_LOG_DIR
#define RADIO_LOG_DIR "/data_persist/hudlogs"
#endif
#define LOG_FILE_CAP (256 * 1024)   /* bytes per daily file */
#define LOG_STATUS_CAP 40           /* LastModeStatus lines per process */
#define LOG_SET_CAP 20              /* SetLastMode rewrite lines per process */
#define WATCH_STEP_MS 100
#define WATCH_TOTAL_MS 120000
#define WATCH_GRACE_MS 2000         /* library loaded, wrapper still not reached */

/* ABI of the exported VBS client and the LastModeStatus signal subscriber. */
typedef void (*last_mode_cb)(void *, uint8_t, const char *, const char *, const char *,
                            const char *, uint8_t, uint8_t, uint8_t, void *);
typedef void (*get_mode_cb)(void *, uint8_t, void *);
typedef int (*enable_fn)(void *, int, last_mode_cb, void *);
typedef int (*get_mode_fn)(void *, get_mode_cb, void *);
typedef int (*set_mode_fn)(void *, const char *, const char *, const char *, void *, void *);
typedef int (*source_select_fn)(void *, const char *, const char *, const char *, const char *,
                                const char *, const char *, void *, void *);

/* Strings radio.s addresses inside the stock library; checked before patching. */
static const struct { unsigned int offset; const char *text; } stock_strings[] = {
    {0x61aec, "amradio"}, {0x61af4, "fmradio"}, {0x61afc, "dab"},
    {0x61b00, "satradio"}, {0x61b0c, "xmaudio"}, {0x68618, "NONE"},
};
#define STRING_END 0x68620u

static pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t patch_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;
static void *mmui_connection;
static last_mode_cb mmui_callback;
static volatile int wrapper_reached;
static int patch_done;      /* under patch_lock: a verdict was reached and logged */
static int status_lines;    /* under log_lock */
static int set_lines;       /* under log_lock */
static void *volatile restore_conn;     /* connection of the last MMUI GetLastMode */
static volatile int restore_pending;    /* set by GetLastMode, consumed by one LastModeStatus */

/* ---- diagnostics ------------------------------------------------------------------------- */

static void radio_log(const char *format, ...)
{
    char line[512], path[96], stamp[LOG_TIME_LEN + 1];
    int64_t wall, up;
    int ms, n, used, y, mo, d, fd;
    struct stat st;
    va_list args;

    log_time_now(stamp);
    log_time_mono_(&up, &ms);
    used = snprintf(line, sizeof(line), "%s up=%ld.%03d ", stamp, (long)up, ms);
    va_start(args, format);
    n = vsnprintf(line + used, sizeof(line) - (size_t)used - 1, format, args);
    va_end(args);
    if (n < 0)
        return;
    used += n < (int)sizeof(line) - used - 1 ? n : (int)sizeof(line) - used - 2;
    line[used++] = '\n';

    wall = log_time_wall_sec();
    if (wall > 0) {
        log_time_civil((wall + LOG_TIME_TZ_SEC) / 86400, &y, &mo, &d);
        snprintf(path, sizeof(path), RADIO_LOG_DIR "/radio_%04d%02d%02d.log", y, mo, d);
    } else {
        snprintf(path, sizeof(path), RADIO_LOG_DIR "/radio_nodate.log");
    }
    pthread_mutex_lock(&log_lock);
    fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_NOCTTY | O_NONBLOCK, 0644);
    if (fd < 0 && errno == ENOENT) {
        mkdir(RADIO_LOG_DIR, 0755);
        fd = open(path, O_WRONLY | O_APPEND | O_CREAT | O_NOCTTY | O_NONBLOCK, 0644);
    }
    if (fd >= 0) {
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < LOG_FILE_CAP) {
            ssize_t ignored = write(fd, line, (size_t)used);
            (void)ignored;
        }
        close(fd);
    }
    pthread_mutex_unlock(&log_lock);
}

static const char *text_or_null(const char *text)
{
    return text ? text : "(null)";
}

/* ---- in-memory patch --------------------------------------------------------------------- */

struct module {
    const unsigned char *base;
    char name[160];
    int found;
    int code_ok;   /* one read-only executable segment spans every region and string */
};

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static int find_module(struct dl_phdr_info *info, size_t size, void *data)
{
    struct module *module = data;
    unsigned int first = patch_regions[0].offset;
    int i;
    (void)size;
    if (!info->dlpi_name || strcmp(base_name(info->dlpi_name), MMUI_SYSTEM) != 0)
        return 0;
    module->found = 1;
    module->base = (const unsigned char *)info->dlpi_addr;
    snprintf(module->name, sizeof(module->name), "%s", info->dlpi_name);
    for (i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *header = &info->dlpi_phdr[i];
        if (header->p_type == PT_LOAD && (header->p_flags & (PF_R | PF_W | PF_X)) == (PF_R | PF_X) &&
            header->p_vaddr <= first && header->p_vaddr + header->p_filesz >= STRING_END &&
            header->p_offset == header->p_vaddr)
            module->code_ok = 1;
    }
    return 1;
}

/* Returns 1 when the stock library is now patched (or already was). Never fails hard. */
static int apply_patch(const char *trigger)
{
    struct module module;
    size_t i, stock = 0, patched = 0;
    long page = sysconf(_SC_PAGESIZE);
    int result = 0;

    pthread_mutex_lock(&patch_lock);
    if (patch_done) {
        pthread_mutex_unlock(&patch_lock);
        return 0;
    }
    memset(&module, 0, sizeof(module));
    dl_iterate_phdr(find_module, &module);
    if (!module.found) {
        pthread_mutex_unlock(&patch_lock);
        return 0;   /* not loaded yet: no verdict */
    }
    patch_done = 1;
    if (!module.code_ok || page <= 0) {
        radio_log("patch=skipped reason=layout trigger=%s lib=%s", trigger, module.name);
        goto out;
    }
    for (i = 0; i < sizeof(stock_strings) / sizeof(stock_strings[0]); ++i) {
        const char *text = stock_strings[i].text;
        if (memcmp(module.base + stock_strings[i].offset, text, strlen(text) + 1) != 0) {
            radio_log("patch=skipped reason=string offset=0x%x trigger=%s lib=%s",
                      stock_strings[i].offset, trigger, module.name);
            goto out;
        }
    }
    for (i = 0; i < REGION_COUNT; ++i) {
        const struct patch_region *region = &patch_regions[i];
        const unsigned char *code = module.base + region->offset;
        if (memcmp(code, region->stock, region->length) == 0)
            ++stock;
        else if (memcmp(code, region->replacement, region->length) == 0)
            ++patched;
        else {
            radio_log("patch=skipped reason=mismatch offset=0x%x trigger=%s lib=%s",
                      region->offset, trigger, module.name);
            goto out;
        }
    }
    if (patched == REGION_COUNT) {
        radio_log("patch=already trigger=%s", trigger);
        result = 1;
        goto out;
    }
    if (stock != REGION_COUNT) {
        radio_log("patch=skipped reason=partial stock=%u patched=%u trigger=%s",
                  (unsigned)stock, (unsigned)patched, trigger);
        goto out;
    }
    {
        const struct patch_region *last = &patch_regions[REGION_COUNT - 1];
        uintptr_t mask = ~((uintptr_t)page - 1);
        uintptr_t start = ((uintptr_t)module.base + patch_regions[0].offset) & mask;
        uintptr_t end = ((uintptr_t)module.base + last->offset + last->length + (uintptr_t)page - 1) & mask;
        if (mprotect((void *)start, end - start, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
            radio_log("patch=skipped reason=mprotect errno=%d trigger=%s", errno, trigger);
            goto out;
        }
        /* Helper bodies first, then the one-instruction call sites that reach them. */
        for (i = 0; i < REGION_COUNT; ++i)
            if (patch_regions[i].length > 4)
                memcpy((void *)(module.base + patch_regions[i].offset),
                       patch_regions[i].replacement, patch_regions[i].length);
        __builtin___clear_cache((char *)start, (char *)end);
        for (i = 0; i < REGION_COUNT; ++i)
            if (patch_regions[i].length == 4) {
                uint32_t word;
                memcpy(&word, patch_regions[i].replacement, 4);
                *(volatile uint32_t *)(module.base + patch_regions[i].offset) = word;
            }
        __builtin___clear_cache((char *)start, (char *)end);
        if (mprotect((void *)start, end - start, PROT_READ | PROT_EXEC) != 0)
            radio_log("patch=warning reason=reprotect errno=%d", errno);
        radio_log("patch=ok regions=%u trigger=%s base=%p lib=%s",
                  (unsigned)REGION_COUNT, trigger, (void *)module.base, module.name);
        result = 1;
    }
out:
    pthread_mutex_unlock(&patch_lock);
    return result;
}

static int mmui_loaded(void)
{
    struct module module;
    memset(&module, 0, sizeof(module));
    dl_iterate_phdr(find_module, &module);
    return module.found;
}

static void *watcher(void *unused)
{
    struct timespec step = {0, WATCH_STEP_MS * 1000000L};
    int elapsed, seen = -1;
    (void)unused;
    for (elapsed = 0; elapsed < WATCH_TOTAL_MS; elapsed += WATCH_STEP_MS) {
        nanosleep(&step, NULL);
        if (wrapper_reached)
            return NULL;
        if (seen < 0 && mmui_loaded())
            seen = elapsed;
        if (seen >= 0 && elapsed - seen >= WATCH_GRACE_MS) {
            radio_log("watcher: " MMUI_SYSTEM " loaded, LastModeStatus_enable not wrapped");
            apply_patch("watcher");
            return NULL;
        }
    }
    radio_log("watcher: " MMUI_SYSTEM " not loaded within %d s", WATCH_TOTAL_MS / 1000);
    return NULL;
}

__attribute__((constructor))
static void radio_init(void)
{
    char name[64] = "?";
    int fd = open("/proc/self/comm", O_RDONLY);
    pthread_t thread;
    pthread_attr_t attributes;
    if (fd >= 0) {
        ssize_t n = read(fd, name, sizeof(name) - 1);
        close(fd);
        if (n > 0) {
            name[n] = 0;
            name[strcspn(name, "\n")] = 0;
        }
    }
    radio_log("hook " RADIO_VERSION " loaded pid=%d comm=%s", (int)getpid(), name);
    if (pthread_attr_init(&attributes) != 0)
        return;
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attributes, 128 * 1024);
    if (pthread_create(&thread, &attributes, watcher, NULL) != 0)
        radio_log("watcher: cannot start");
    pthread_attr_destroy(&attributes);
}

/* ---- VBS symbol hook --------------------------------------------------------------------- */

static int is_mmui_callback(const void *callback)
{
    Dl_info info;
    if (!callback || !dladdr(callback, &info) || !info.dli_fname)
        return 0;
    return strcmp(base_name(info.dli_fname), MMUI_SYSTEM) == 0;
}

static void *resolve_vbs(const char *symbol)
{
    /* MMUI can load UIAs with RTLD_LOCAL; RTLD_NEXT alone misses those dependencies. */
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
    /* These are VBS source names, prior to translation to MMUI application IDs. */
    return strcmp(source, "AM") == 0 || strcmp(source, "FM") == 0 ||
           strcmp(source, "DAB") == 0 || strcmp(source, "XM") == 0;
}

static void noop_cb(void *a, void *b, void *c, void *d)
{
    (void)a; (void)b; (void)c; (void)d;
}

/* The VIP may already be playing FM (its own saved last mode); tell it to hand over to CMU media. */
static void boot_radio_stop(const char *active, const char *current)
{
    source_select_fn select;
    char off[16];
    const char *radio = NULL;
    void *conn;
    int rc;

    if (current && is_radio(current))
        radio = current;
    else if (active && is_radio(active))
        radio = active;
    if (!radio)
        return;
    snprintf(off, sizeof(off), "%s", radio);
    __sync_synchronize();
    conn = restore_conn;
    select = (source_select_fn)resolve_vbs("VBS_AM_SourceSelect");
    if (!select || !conn) {
        radio_log("boot radio stop: skipped(%s) off=%s", !select ? "no symbol" : "no connection", off);
        return;
    }
    rc = select(conn, "CMUMEDIA", "NONE", "NONE", off, "NONE", "NONE", (void *)noop_cb, NULL);
    radio_log("boot radio stop: SourceSelect on=CMUMEDIA off=%s rc=%d", off, rc);
}

static void last_mode_status(void *connection, uint8_t status, const char *active,
                             const char *previous, const char *broadcast, const char *current,
                             uint8_t first, uint8_t second, uint8_t third, void *user_data)
{
    const char *forwarded = active;
    last_mode_cb callback;
    int line;

    pthread_mutex_lock(&state_lock);
    callback = mmui_callback;
    pthread_mutex_unlock(&state_lock);
    if (!callback)
        return;
    if (active && is_radio(active))
        forwarded = "NONE";

    pthread_mutex_lock(&log_lock);
    line = status_lines < LOG_STATUS_CAP ? ++status_lines : 0;
    pthread_mutex_unlock(&log_lock);
    if (line)
        radio_log("LastModeStatus #%d status=%u active=%s prev=%s broadcast=%s current=%s -> active=%s%s",
                  line, (unsigned)status, text_or_null(active), text_or_null(previous),
                  text_or_null(broadcast), text_or_null(current), text_or_null(forwarded),
                  line == LOG_STATUS_CAP ? " (further signals not logged)" : "");

    callback(connection, status, forwarded, previous, broadcast, current,
             first, second, third, user_data);

    /* The flag is consumed by exactly one signal, whether or not a stop is needed. */
    if (__sync_lock_test_and_set(&restore_pending, 0))
        boot_radio_stop(active, current);
}

__attribute__((visibility("default")))
int VBS_AM_LastModeStatus_enable(void *connection, int enable, last_mode_cb callback, void *data)
{
    enable_fn stock_enable = (enable_fn)resolve_vbs("VBS_AM_LastModeStatus_enable");
    int wrap = 0, mmui = 0, result;

    if (!stock_enable) {
        radio_log("enable: cannot resolve VBS_AM_LastModeStatus_enable");
        return -1;
    }
    if (enable == 1 && is_mmui_callback((const void *)callback)) {
        mmui = 1;
        wrapper_reached = 1;
        apply_patch("enable");
        pthread_mutex_lock(&state_lock);
        if (connection &&
            (!mmui_callback || (mmui_callback == callback && mmui_connection == connection))) {
            mmui_connection = connection;
            mmui_callback = callback;
            wrap = 1;
        }
        pthread_mutex_unlock(&state_lock);
    }
    result = stock_enable(connection, enable, wrap ? last_mode_status : callback, data);
    if (mmui)
        radio_log("enable: LastModeStatus subscriber %s result=%d", wrap ? "wrapped" : "not wrapped", result);
    return result;
}

__attribute__((visibility("default")))
int VBS_AM_GetLastMode(void *connection, get_mode_cb callback, void *data)
{
    get_mode_fn stock_get = (get_mode_fn)resolve_vbs("VBS_AM_GetLastMode");
    int result, mmui;

    if (!stock_get) {
        radio_log("GetLastMode: cannot resolve VBS_AM_GetLastMode");
        return -1;
    }
    mmui = is_mmui_callback((const void *)callback);
    if (mmui) {
        restore_conn = connection;
        __sync_synchronize();
        restore_pending = 1;
    }
    result = stock_get(connection, callback, data);
    if (mmui) {
        if (result != 0)
            restore_pending = 0;
        radio_log("GetLastMode requested result=%d", result);
    }
    return result;
}

__attribute__((visibility("default")))
int VBS_AM_SetLastMode(void *connection, const char *active, const char *previous,
                       const char *broadcast, void *callback, void *data)
{
    set_mode_fn stock_set = (set_mode_fn)resolve_vbs("VBS_AM_SetLastMode");
    const char *forwarded = active;
    int line = 0;

    if (!stock_set) {
        radio_log("SetLastMode: cannot resolve VBS_AM_SetLastMode");
        return -1;
    }
    if (active && is_radio(active)) {
        forwarded = "NONE";
        pthread_mutex_lock(&log_lock);
        line = set_lines < LOG_SET_CAP ? ++set_lines : 0;
        pthread_mutex_unlock(&log_lock);
        if (line)
            radio_log("SetLastMode #%d active=%s prev=%s broadcast=%s -> active=NONE%s",
                      line, active, text_or_null(previous), text_or_null(broadcast),
                      line == LOG_SET_CAP ? " (further rewrites not logged)" : "");
    }
    return stock_set(connection, forwarded, previous, broadcast, callback, data);
}
