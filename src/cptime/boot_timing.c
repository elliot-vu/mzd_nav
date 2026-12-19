#define _POSIX_C_SOURCE 200809L

#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

#ifndef TIMING_LOG
#define TIMING_LOG "/data_persist/cptime/boot-timing.log"
#endif
#ifndef PREVIOUS_LOG
#define PREVIOUS_LOG "/data_persist/cptime/boot-timing-previous.log"
#endif
#ifndef USB_READY
#define USB_READY "/var/run/usb_driver_ready"
#endif
#ifndef CPUSB_STATE
#define CPUSB_STATE "/data_persist/cpusb/installed"
#endif
#ifndef FRAME_MARKER
#define FRAME_MARKER "/tmp/cptime-first-frame"
#endif
#ifndef WINDOW_SEC
#define WINDOW_SEC 180
#endif

static long long uptime_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return -1;
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void record(FILE *log, const char *event, const char *source, long long time)
{
    fprintf(log, "uptime_ms=%lld event=%s source=%s\n", time, event, source);
    fflush(log);
}

static long long frame_time(void)
{
    FILE *marker = fopen(FRAME_MARKER, "r");
    if (!marker)
        return -1;
    long long time;
    char trailing;
    if (fscanf(marker, "%lld%c", &time, &trailing) != 2 || trailing != '\n' ||
        time < 0 || time > uptime_ms())
        time = -1;
    fclose(marker);
    return time;
}

int main(void)
{
    long long start = uptime_ms();
    if (start < 0)
        return 1;
    // Start once per boot. Retain the current and preceding observation.
    if (rename(TIMING_LOG, PREVIOUS_LOG) != 0 && access(TIMING_LOG, F_OK) == 0)
        return 1;
    FILE *log = fopen(TIMING_LOG, "w");
    if (!log)
        return 1;
    record(log, "observer_start", access(CPUSB_STATE, F_OK) == 0 ? "cpusb_installed" : "baseline", start);
    bool usb = false, frame = false;
    unsigned iteration = 0;
    long long now = start;
    do {
        ++iteration;
        if (!usb && access(USB_READY, F_OK) == 0) {
            record(log, "usb_driver_ready", iteration == 1 ? "already_present" : "ready_flag", uptime_ms());
            usb = true;
        }
        if (!frame) {
            long long time = frame_time();
            if (time >= 0) {
                record(log, "first_frame_at_sink", "video_sink", time);
                frame = true;
            }
        }
        if (usb && frame)
            break;
        const struct timespec interval = { .tv_nsec = 100000000 };
        nanosleep(&interval, NULL);
        now = uptime_ms();
    } while (now >= 0 && now - start < WINDOW_SEC * 1000LL);
    if (!usb)
        record(log, "usb_driver_ready_missing", "observer_timeout", now);
    if (!frame)
        record(log, "first_frame_at_sink_missing", "observer_timeout", now);
    return fclose(log) != 0;
}
