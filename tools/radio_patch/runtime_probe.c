#define _GNU_SOURCE
#include <assert.h>
#include <dlfcn.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

typedef void (*last_mode_cb)(void *, uint8_t, const char *, const char *, const char *,
                            const char *, uint8_t, uint8_t, uint8_t, void *);
typedef void (*get_mode_cb)(void *, uint8_t, void *);

int VBS_AM_LastModeStatus_enable(void *, int, last_mode_cb, void *);
int VBS_AM_GetLastMode(void *, get_mode_cb, void *);
void emit_status(const char *, int);
void fail_request(void);

#if defined(PROVIDER)
static void *subscription;
static void *user_data;
static last_mode_cb subscriber;
static int should_fail;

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

void probe(const char *source, const char *after)
{
    assert(VBS_AM_LastModeStatus_enable(&connection, 1, last_mode, &token) == 0);
    expect_status("FM", "FM", 1);
    fail_request();
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == -7 && replies == 0);
    expect_status("FM", "FM", 1);
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0 && replies == 1);
    expect_status("FM", "FM", 0);
    expect_status(source, after, 1);
    expect_status("FM", "FM", 1);
    assert(VBS_AM_LastModeStatus_enable(&connection, 0, last_mode, &token) == 0);
    int calls = reports;
    emit_status("FM", 1);
    assert(reports == calls);
    assert(VBS_AM_LastModeStatus_enable(&connection, 1, last_mode, &token) == 0);
    assert(VBS_AM_GetLastMode(&connection, get_mode, &token) == 0 && replies == 2);
    expect_status("FM", "FM", 1);
}

#else
int main(int argc, char **argv)
{
    assert(argc == 4);
    void *handle = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        const char *error = dlerror();
        if (error)
            write(STDERR_FILENO, error, strlen(error));
        return 1;
    }
    // A local dependency is not part of the executable's default lookup scope.
    assert(!dlsym(RTLD_DEFAULT, "emit_status"));
    void (*probe)(const char *, const char *) = dlsym(handle, "probe");
    assert(probe);
    probe(argv[2], argv[3]);
    assert(dlclose(handle) == 0);
    static const char passed[] = "Radio VBS hook probe passed\n";
    write(STDOUT_FILENO, passed, sizeof(passed) - 1);
    return 0;
}
#endif
