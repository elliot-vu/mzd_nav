/* Probe for libno_radio_autoplay.so, run inside the firmware rootfs (see verify_hook.sh).
 * -DPROVIDER: stand-in for libjcivbsamclient.so.  -DUIA: stand-in for libjciuiasystem.so.
 * default:    the executable ("hook" = symbol hook cases, "patch" = in-memory patch of a real UIA). */
#define _GNU_SOURCE
#include <assert.h>
#include <dlfcn.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef void (*last_mode_cb)(void *, uint8_t, const char *, const char *, const char *,
                            const char *, uint8_t, uint8_t, uint8_t, void *);
typedef void (*get_mode_cb)(void *, uint8_t, void *);
typedef int (*enable_fn)(void *, int, last_mode_cb, void *);

int VBS_AM_LastModeStatus_enable(void *, int, last_mode_cb, void *);
int VBS_AM_GetLastMode(void *, get_mode_cb, void *);
void emit_status(const char *, int);
void emit_status2(const char *, const char *);
void fail_request(void);
int VBS_AM_SetLastMode(void *, const char *, const char *, const char *, void *, void *);
int rec_set_calls(void);
const char *rec_set(int);
int rec_ss_calls(void);
const char *rec_ss(int);
void *rec_ss_conn(void);

#if defined(PROVIDER)
static void *subscription;
static void *user_data;
static last_mode_cb subscriber;
static int should_fail;
static int set_calls, ss_calls;
static char set_args[3][16], ss_args[6][16];
static void *ss_conn;

void fail_request(void)
{
    should_fail = 1;
}

int VBS_AM_LastModeStatus_enable(void *connection, int enable, last_mode_cb callback, void *data)
{
    assert(connection && data && (enable == 0 || enable == 1));
    subscription = connection;
    subscriber = enable ? callback : NULL;
    user_data = data;
    return 0;
}

int VBS_AM_SetLastMode(void *connection, const char *active, const char *previous,
                       const char *broadcast, void *callback, void *data)
{
    assert(connection && callback && data);
    ++set_calls;
    snprintf(set_args[0], sizeof(set_args[0]), "%s", active);
    snprintf(set_args[1], sizeof(set_args[1]), "%s", previous);
    snprintf(set_args[2], sizeof(set_args[2]), "%s", broadcast);
    return 0;
}

int VBS_AM_SourceSelect(void *connection, const char *a, const char *b, const char *c,
                        const char *d, const char *e, const char *f, void *callback, void *data)
{
    const char *args[6] = {a, b, c, d, e, f};
    int i;
    assert(callback != NULL && data == NULL);
    ++ss_calls;
    ss_conn = connection;
    for (i = 0; i < 6; ++i)
        snprintf(ss_args[i], sizeof(ss_args[i]), "%s", args[i]);
    return 42;
}

int rec_set_calls(void) { return set_calls; }
const char *rec_set(int i) { return set_args[i]; }
int rec_ss_calls(void) { return ss_calls; }
const char *rec_ss(int i) { return ss_args[i]; }
void *rec_ss_conn(void) { return ss_conn; }

void emit_status2(const char *active, const char *current)
{
    if (subscriber)
        subscriber(subscription, 3, active, "USB", "FM", current, 7, 8, 9, user_data);
}

int VBS_AM_GetLastMode(void *connection, get_mode_cb callback, void *data)
{
    assert(connection == subscription && callback && data == user_data);
    if (should_fail) {
        should_fail = 0;
        return -7;
    }
    callback(connection, 19, data);
    return 0;
}

void emit_status(const char *active, int valid)
{
    if (subscriber)
        subscriber(subscription, 3, active, "USB", "FM", valid ? "FM" : NULL, 7, 8, 9, user_data);
}

#elif defined(UIA)
static int connection, token, reports, replies;
static const char *expected;
static int expected_valid;

static void last_mode(void *conn, uint8_t state, const char *active, const char *previous,
                      const char *broadcast, const char *current, uint8_t x, uint8_t y,
                      uint8_t z, void *data)
{
    assert(conn == &connection && data == &token && state == 3);
    assert(strcmp(active, expected) == 0);
    assert(strcmp(previous, "USB") == 0 && strcmp(broadcast, "FM") == 0);
    assert(expected_valid ? current && strcmp(current, "FM") == 0 : !current);
    assert(x == 7 && y == 8 && z == 9);
    ++reports;
}

static void get_mode(void *conn, uint8_t status, void *data)
{
    assert(conn == &connection && status == 19 && data == &token);
    ++replies;
}

static void expect_status(const char *input, const char *output, int valid)
{
    int calls = reports;
    expected = output;
    expected_valid = valid;
    emit_status(input, valid);
    assert(reports == calls + 1);
}

/* Every signal is filtered, whatever its position relative to GetLastMode. */
void probe(const char *source, const char *after)
{
    int calls, round;
    assert(VBS_AM_LastModeStatus_enable(&connection, 1, last_mode, &token) == 0);
    expect_status(source, after, 1);
    fail_request();
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == -7 && replies == 0);
    expect_status(source, after, 1);
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0 && replies == 1);
    expect_status(source, after, 0);
    for (round = 0; round < 3; ++round) {
        expect_status(source, after, 1);
        expect_status("USB", "USB", 1);
    }
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0 && replies == 2);
    expect_status(source, after, 1);
    assert(VBS_AM_LastModeStatus_enable(&connection, 0, last_mode, &token) == 0);
    calls = reports;
    emit_status(source, 1);
    assert(reports == calls);
    assert(VBS_AM_LastModeStatus_enable(&connection, 1, last_mode, &token) == 0);
    expect_status(source, after, 1);
}

/* 3.2: SetLastMode rewrite and the one-shot boot radio stop (run only with the hook preloaded). */
static void any_cb(void *conn, uint8_t state, const char *active, const char *previous,
                   const char *broadcast, const char *current, uint8_t x, uint8_t y,
                   uint8_t z, void *data)
{
    (void)conn; (void)state; (void)previous; (void)broadcast; (void)current;
    (void)x; (void)y; (void)z; (void)data;
    expected = active;
    ++reports;
}

static void expect_stop(int calls, const char *off)
{
    assert(rec_ss_calls() == calls);
    assert(rec_ss_conn() == &connection);
    assert(strcmp(rec_ss(0), "CMUMEDIA") == 0 && strcmp(rec_ss(1), "NONE") == 0);
    assert(strcmp(rec_ss(2), "NONE") == 0 && strcmp(rec_ss(3), off) == 0);
    assert(strcmp(rec_ss(4), "NONE") == 0 && strcmp(rec_ss(5), "NONE") == 0);
}

static void set_case(const char *in, const char *out)
{
    int calls = rec_set_calls();
    assert(VBS_AM_SetLastMode(&connection, in, "USB", "FM", (void *)any_cb, &token) == 0);
    assert(rec_set_calls() == calls + 1);
    assert(strcmp(rec_set(0), out) == 0 && strcmp(rec_set(1), "USB") == 0 && strcmp(rec_set(2), "FM") == 0);
}

void boot_probe(void)
{
    int fired = 0, seen;
    assert(VBS_AM_LastModeStatus_enable(&connection, 1, any_cb, &token) == 0);

    /* no GetLastMode yet: never fires */
    emit_status2("FM", "FM");
    assert(rec_ss_calls() == 0);

    /* non-radio: flag is consumed, a later radio signal does not fire */
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0);
    emit_status2("USB", NULL);
    emit_status2("FM", "FM");
    assert(rec_ss_calls() == 0);
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0);
    emit_status2("NONE", "USB");
    emit_status2("FM", "FM");
    assert(rec_ss_calls() == 0);

    /* active radio + current radio: exactly once, forwarded active still NONE */
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0);
    seen = reports;
    emit_status2("FM", "FM");
    assert(reports == seen + 1 && strcmp(expected, "NONE") == 0);
    expect_stop(++fired, "FM");
    emit_status2("FM", "FM");
    emit_status2("AM", "AM");
    assert(rec_ss_calls() == fired);

    /* current radio only: off = current; forwarded active unchanged */
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0);
    emit_status2("USB", "DAB");
    assert(strcmp(expected, "USB") == 0);
    expect_stop(++fired, "DAB");

    /* active radio only: off = active */
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0);
    emit_status2("XM", NULL);
    expect_stop(++fired, "XM");

    /* failed GetLastMode leaves nothing pending */
    fail_request();
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == -7);
    emit_status2("FM", "FM");
    assert(rec_ss_calls() == fired);

    /* SetLastMode */
    assert(rec_set_calls() == 0);
    set_case("AM", "NONE");
    set_case("FM", "NONE");
    set_case("DAB", "NONE");
    set_case("XM", "NONE");
    set_case("USB", "USB");
    set_case("NONE", "NONE");
    set_case("BTMUSIC", "BTMUSIC");
    assert(VBS_AM_LastModeStatus_enable(&connection, 0, any_cb, &token) == 0);
}

#else
struct patch_region {
    unsigned int offset;
    size_t length;
    const char *stock;
    const char *replacement;
};
#include "patch_data.h"
#define REGION_COUNT (sizeof(patch_regions) / sizeof(patch_regions[0]))

static void check(int condition, const char *description)
{
    if (!condition) {
        fprintf(stderr, "probe: %s\n", description);
        exit(1);
    }
}

/* expect: "stock" | "applied" | "mismatch" (fixture: first byte of the last region flipped). */
static void check_regions(const unsigned char *base, const char *expect)
{
    size_t i;
    for (i = 0; i < REGION_COUNT; ++i) {
        const struct patch_region *region = &patch_regions[i];
        const char *bytes = strcmp(expect, "applied") == 0 ? region->replacement : region->stock;
        if (strcmp(expect, "mismatch") == 0 && i == REGION_COUNT - 1) {
            check(base[region->offset] == ((unsigned char)bytes[0] ^ 1), "missing mismatch fixture");
            check(memcmp(base + region->offset + 1, bytes + 1, region->length - 1) == 0,
                  "mismatch region unexpectedly modified");
        } else {
            check(memcmp(base + region->offset, bytes, region->length) == 0,
                  "unexpected UIA instruction bytes");
        }
    }
}

static void check_protection(const unsigned char *base)
{
    FILE *maps = fopen("/proc/self/maps", "r");
    char line[512];
    if (!maps) {
        fprintf(stderr, "probe: no /proc/self/maps, mapping permissions not checked\n");
        return;
    }
    while (fgets(line, sizeof(line), maps)) {
        unsigned long start, end;
        char permissions[5];
        if (sscanf(line, "%lx-%lx %4s", &start, &end, permissions) != 3)
            continue;
        if (strstr(line, "libjciuiasystem.so") &&
            start <= (unsigned long)(base + patch_regions[0].offset) &&
            end > (unsigned long)(base + patch_regions[0].offset)) {
            check(strcmp(permissions, "r-xp") == 0, "UIA code mapping left writable");
            fclose(maps);
            printf("mapping permissions r-xp verified\n");
            return;
        }
    }
    fclose(maps);
    /* QEMU user mode may expose host mappings under a guest chroot. */
    fprintf(stderr, "probe: guest UIA mapping not listed, permissions not checked\n");
}

static int boot_probe_main(char **argv)
{
    void *handle = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    void (*boot)(void);
    if (!handle) {
        fprintf(stderr, "probe: %s\n", dlerror());
        return 1;
    }
    boot = (void (*)(void))dlsym(handle, "boot_probe");
    assert(boot);
    boot();
    printf("Radio VBS boot-stop/SetLastMode probe passed\n");
    return 0;
}

static int hook_probe(char **argv)
{
    void *handle = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    void (*probe)(const char *, const char *);
    if (!handle) {
        const char *error = dlerror();
        fprintf(stderr, "probe: %s\n", error ? error : "dlopen failed");
        return 1;
    }
    /* A local dependency is not part of the executable's default lookup scope. */
    assert(!dlsym(RTLD_DEFAULT, "emit_status"));
    probe = (void (*)(const char *, const char *))dlsym(handle, "probe");
    assert(probe);
    probe(argv[3], argv[4]);
    assert(dlclose(handle) == 0);
    printf("Radio VBS hook probe passed (%s -> %s)\n", argv[3], argv[4]);
    return 0;
}

/* patch <uia> <before> <trigger: none|enable|watcher> <after> */
static int patch_probe(char **argv)
{
    static int connection, token;
    struct link_map *map = NULL;
    const unsigned char *base;
    void *handle = dlopen(argv[2], RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        const char *error = dlerror();
        fprintf(stderr, "probe: UIA load failed: %s\n", error ? error : "(no loader error)");
        return 1;
    }
    check(dlinfo(handle, RTLD_DI_LINKMAP, &map) == 0 && map, "cannot locate UIA base");
    base = (const unsigned char *)map->l_addr;
    check_regions(base, argv[3]);
    if (strcmp(argv[4], "enable") == 0) {
        void *provider = dlopen("/jci/lib/libjcivbsamclient.so", RTLD_NOW | RTLD_GLOBAL);
        enable_fn enable = (enable_fn)dlsym(RTLD_DEFAULT, "VBS_AM_LastModeStatus_enable");
        /* Any address inside the UIA identifies it as the subscriber; it is never called here. */
        last_mode_cb inside = (last_mode_cb)(base + patch_regions[0].offset);
        check(provider != NULL, "VBS provider fixture not loadable");
        check(enable != NULL, "VBS_AM_LastModeStatus_enable not resolvable");
        check(enable(&connection, 1, inside, &token) == 0, "enable failed");
        check_regions(base, argv[5]);
        check(enable(&connection, 1, inside, &token) == 0, "repeated enable failed");
        check(enable(&connection, 0, inside, &token) == 0, "disable failed");
    } else if (strcmp(argv[4], "watcher") == 0) {
        sleep(4);
    } else {
        sleep(1);
    }
    check_regions(base, argv[5]);
    check_protection(base);
    printf("Radio UIA patch probe passed (%s: %s -> %s)\n", argv[4], argv[3], argv[5]);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "boot") == 0)
        return boot_probe_main(argv);
    if (argc == 5 && strcmp(argv[1], "hook") == 0)
        return hook_probe(argv);
    if (argc == 6 && strcmp(argv[1], "patch") == 0)
        return patch_probe(argv);
    fprintf(stderr, "usage: probe boot <uia> | probe hook <uia> <source> <after> | patch <uia> <before> <trigger> <after>\n");
    return 2;
}
#endif
