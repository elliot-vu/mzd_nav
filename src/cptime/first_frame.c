/* Observe the first decoded CarPlay buffer at the video sink, without changing it. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#ifndef CPTIME_FIRST_FRAME
#define CPTIME_FIRST_FRAME "/tmp/cptime-first-frame"
#endif

typedef struct _GstElement GstElement;
typedef struct _GstPad GstPad;
typedef struct _GstBuffer GstBuffer;
typedef GstElement *(*MakeElement)(const char *, const char *);
typedef GstPad *(*GetPad)(GstElement *, const char *);
typedef unsigned long (*AddProbe)(GstPad *, int (*)(GstPad *, GstBuffer *, void *), void *);
typedef void (*UnrefObject)(void *);

static void *find_gst(const char *name)
{
    void *symbol = dlsym(RTLD_NEXT, name);
    if (symbol)
        return symbol;
    /* A platform library can pull in GStreamer with local loader scope. */
    void *handle = dlopen("libgstreamer-0.10.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (!handle)
        return NULL;
    symbol = dlsym(handle, name);
    dlclose(handle);
    return symbol;
}

static int is_carplay_screen(void *caller)
{
    Dl_info info;
    if (!dladdr(caller, &info) || !info.dli_fname)
        return 0;
    const char *base = strrchr(info.dli_fname, '/');
    return strcmp(base ? base + 1 : info.dli_fname, "libCarPlayPlatformScreen.so") == 0;
}

static int first_frame(GstPad *pad, GstBuffer *buffer, void *data)
{
    (void)pad;
    (void)data;
    static int recorded;
    if (!buffer || __atomic_load_n(&recorded, __ATOMIC_RELAXED) ||
        !__sync_bool_compare_and_swap(&recorded, 0, 1))
        return 1;

    int saved_errno = errno;
    struct timespec clock;
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &clock) == 0) {
        long long ms = (long long)clock.tv_sec * 1000 + clock.tv_nsec / 1000000;
        char line[32];
        int length = snprintf(line, sizeof line, "%lld\n", ms);
        if (length > 0 && (size_t)length < sizeof line) {
            char staged[] = CPTIME_FIRST_FRAME ".XXXXXX";
            int fd = mkstemp(staged);
            if (fd >= 0) {
                ssize_t written = write(fd, line, (size_t)length);
                int closed = close(fd);
                /* Atomically publish the whole line and preserve an earlier boot sample. */
                if (written == length && closed == 0)
                    (void)link(staged, CPTIME_FIRST_FRAME);
                (void)unlink(staged);
            }
        }
    }
    errno = saved_errno;
    return 1;
}

__attribute__((visibility("default")))
GstElement *gst_element_factory_make(const char *factory, const char *name)
{
    int saved_errno = errno;
    MakeElement stock = (MakeElement)find_gst("gst_element_factory_make");
    errno = saved_errno;
    if (!stock)
        return NULL;

    GstElement *element = stock(factory, name);
    saved_errno = errno;
    if (element && factory && strcmp(factory, "mfw_v4lsink") == 0 &&
        is_carplay_screen(__builtin_return_address(0))) {
        GetPad get_pad = (GetPad)find_gst("gst_element_get_static_pad");
        AddProbe add_probe = (AddProbe)find_gst("gst_pad_add_buffer_probe");
        UnrefObject unref = (UnrefObject)find_gst("gst_object_unref");
        if (get_pad && add_probe && unref) {
            GstPad *pad = get_pad(element, "sink");
            if (pad) {
                (void)add_probe(pad, first_frame, NULL);
                unref(pad);
            }
        }
    }
    errno = saved_errno;
    return element;
}
