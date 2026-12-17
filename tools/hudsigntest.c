/* hudsigntest.c — giu bien 10 km/h de thu vong canh bao cua HUD Mazda CMU150.
 *
 * D-Bus service bus (/tmp/dbus_service_socket, $LANETEST_SOCK):
 *   com.jci.vbs.navi.SetHUDDisplayMsgReq (uqyqyy)  bien co dinh, khong co chi duong
 *   com.jci.vbs.navi.tmc.SetHUD_Display_Msg2 (sy)  ten duong rong, cung sync
 *   com.jci.vbs.navi.tmc.NaviSignal (y)            1 luc dau, 0 luc cuoi
 *
 * usercfg 127.0.0.1:47650 (GET/PUT /settings; alertdemo khong lien quan): luc dau luu enabled/lanes goc vao hudtest.restore roi tat het
 * (enabled=0&lanes=0) de .so khong ve de; luc thoat (ke ca SIGTERM/INT/HUP) khoi phuc roi xoa file.
 *
 * Dung: hudsigntest [--dry] [--total S] [--no-ctl]
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "dbus_wire.h"

#define RESEND_MS 500
#define CTL_PORT 47650
#define RESTORE_FILE "/data_persist/splimd/hudtest.restore"
#define MAZDA_RESTORE_FILE "/data_persist/hudtest-mazda.restore"

typedef DbusConn Bus;

/* Match the display encoding used by the working CarPlay HUD sender. */
enum { TEST_LIMIT = 10, TEST_SPEED_UNIT = 1 };
enum { MAZDA_AUDIO_VISUAL = 3, MAZDA_THRESHOLD_ZERO = 1 };
enum { MAZDA_SETTINGS_OK = 100, MAZDA_SETTINGS_SENT_TO_VBS = 236 };

typedef struct {
    const char *name;
    uint32_t action_id;
} MazdaSetting;

static const MazdaSetting mazda_alert = { "SpeedLimitCaution", 0x69 };
static const MazdaSetting mazda_threshold = { "CautionSpeed", 0x6a };
static const char settings_service[] = "com.jci.settings";

static volatile sig_atomic_t g_stop = 0;
static int g_dry = 0;
static Bus g_bus = { -1, 0, { NULL, NULL } };
static int g_errs = 0;
static uint8_t g_sync = 0;

static void on_sig(int s){ (void)s; g_stop = 1; }

static long now_ms(void){
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static void sleep_ms(long ms){
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR && !g_stop) {}
}
static void wr_u32(uint8_t *p, uint32_t v){ memcpy(p, &v, 4); }
static void wr_u16(uint8_t *p, uint16_t v){ memcpy(p, &v, 2); }

static void bus_log(void *ud, const char *lvl, const char *msg){
    (void)ud; (void)lvl; printf("hudsigntest: %s\n", msg);
}

static int do_call(const char *iface, const char *member, const char *sig,
                   const uint8_t *body, uint32_t blen, int verbose){
    if (g_dry){
        if (verbose){
            char h[256]; size_t i;
            for (i = 0; i < blen && i < 80; i++) sprintf(h + i * 3, "%02x ", body[i]);
            h[i ? i * 3 - 1 : 0] = 0;
            printf("  [dry] %s.%s %s : %s\n", iface, member, sig, h);
        }
        return 0;
    }
    if (g_bus.fd < 0) return -1;
    uint8_t rb[64]; uint32_t rl = 0; char err[160];
    int r = dbus_call_sync(&g_bus, "com.jci.vbs.navi", "/com/jci/vbs/navi", iface, member, sig,
                           body, blen, rb, sizeof rb, &rl, err, sizeof err);
    if (r == -2){
        if (verbose || g_errs < 20) printf("  %s: D-Bus error %s\n", member, err);
        g_errs++; return -2;
    }
    if (r < 0){
        printf("  %s: bus connection lost, stopping\n", member);
        g_errs++; dbus_conn_close(&g_bus); g_stop = 1; return -1;
    }
    if (verbose && !strcmp(member, "SetHUDDisplayMsgReq")){
        if (rl == 1) printf("HUD: SetHUDDisplayMsgReq reply status=%u\n", (unsigned)rb[0]);
        else printf("HUD: SetHUDDisplayMsgReq reply length=%u\n", rl);
    }
    return 0;
}

static int send_disp(uint32_t icon, uint16_t dist, uint8_t dunit, uint16_t limit,
                     uint8_t sunit, uint8_t sync, int verbose){
    uint8_t body[12] = {0};   /* (uqyqyy): u32@0 q@4 y@6 q@8 y@10 y@11 */
    wr_u32(body, icon);
    wr_u16(body + 4, dist);
    body[6] = dunit;
    wr_u16(body + 8, limit);
    body[10] = sunit;
    body[11] = sync;
    return do_call("com.jci.vbs.navi", "SetHUDDisplayMsgReq", "(uqyqyy)", body, sizeof body, verbose);
}

static int send_text(const char *txt, uint8_t sync, int verbose){
    uint8_t body[128] = {0};
    uint32_t n = (uint32_t)strlen(txt);
    if (n > 64) n = 64;
    wr_u32(body, n);
    memcpy(body + 4, txt, n);
    body[4 + n] = 0;
    body[5 + n] = sync;
    return do_call("com.jci.vbs.navi.tmc", "SetHUD_Display_Msg2", "(sy)", body, 6 + n, verbose);
}

static void send_navisig(uint8_t v){
    printf("NaviSignal = %u\n", v); fflush(stdout);
    do_call("com.jci.vbs.navi.tmc", "NaviSignal", "y", &v, 1, 1);
}

static void next_sync(void){ g_sync = (uint8_t)((g_sync % 7) + 1); }

/* ---------------- listener Settings ---------------- */
/* Gui 1 request, tra ve 0 va dien reply body vao rep; -1 neu khong noi duoc. */
static int ctl_query(const char *query, char *rep, size_t cap){
    /* query rong -> GET /settings; nguoc lai PUT /settings (body form enabled=..&lanes=..) */
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct timeval tv = { 3, 0 };
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(CTL_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(s, (struct sockaddr *)&a, sizeof a) < 0){ close(s); return -1; }
    char req[256];
    int n;
    if (!strcmp(query, "status=1"))
        n = snprintf(req, sizeof req, "GET /settings HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    else
        n = snprintf(req, sizeof req,
                     "PUT /settings HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n"
                     "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s",
                     (int)strlen(query), query);
    if (send(s, req, (size_t)n, 0) != n){ close(s); return -1; }
    size_t got = 0;
    for (;;){
        ssize_t r = recv(s, rep + got, cap - 1 - got, 0);
        if (r <= 0) break;
        got += (size_t)r;
        if (got >= cap - 1) break;
    }
    close(s);
    rep[got] = 0;
    const char *b = strstr(rep, "\r\n\r\n");
    if (!b || !strstr(b, "enabled=")) return -1;
    memmove(rep, b + 4, strlen(b + 4) + 1);
    return 0;
}
static int field(const char *rep, const char *key){
    const char *p = strstr(rep, key);
    return p ? atoi(p + strlen(key)) : -1;
}

static int g_ctl_on = 0, g_orig_en = 1, g_orig_ln = 1;

static int save_restore(int en, int ln){
    char tmp[] = RESTORE_FILE ".tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    char b[64]; int n = snprintf(b, sizeof b, "enabled=%d lanes=%d\n", en, ln);
    int ok = write(fd, b, (size_t)n) == n && fsync(fd) == 0;
    close(fd);
    if (!ok || rename(tmp, RESTORE_FILE) < 0){ unlink(tmp); return -1; }
    return 0;
}

static void ctl_begin(void){
    char rep[400]; char q[64];
    FILE *f = fopen(RESTORE_FILE, "r");
    if (f){
        char b[64] = {0};
        if (fgets(b, sizeof b, f)){
            const char *e = strstr(b, "enabled="), *l = strstr(b, "lanes=");
            if (e && l){
                g_orig_en = atoi(e + 8) ? 1 : 0; g_orig_ln = atoi(l + 6);
                g_ctl_on = 1;
                printf("ctl: restore file exists (previous run interrupted): orig enabled=%d lanes=%d\n",
                       g_orig_en, g_orig_ln);
            }
        }
        fclose(f);
        if (g_ctl_on && ctl_query("status=1", rep, sizeof rep) < 0){
            printf("ctl: listener unreachable, continuing without it\n"); g_ctl_on = 0; return;
        }
    } else {
        if (ctl_query("status=1", rep, sizeof rep) < 0){
            printf("ctl: listener unreachable, continuing without it\n"); return;
        }
        int en = field(rep, "enabled="), ln = field(rep, "lanes=");
        if (en < 0 || ln < 0){ printf("ctl: bad status reply, continuing without it\n"); return; }
        g_orig_en = en; g_orig_ln = ln;
        if (save_restore(en, ln) < 0)
            printf("ctl: cannot write %s (continuing, no auto-restore file)\n", RESTORE_FILE);
        g_ctl_on = 1;
        printf("ctl: saved orig enabled=%d lanes=%d\n", en, ln);
    }
    if (g_ctl_on){
        snprintf(q, sizeof q, "enabled=0&lanes=0");
        if (ctl_query(q, rep, sizeof rep) == 0) printf("ctl: set -> %s\n", rep);
        else printf("ctl: set enabled=0&lanes=0 FAILED\n");
    }
    fflush(stdout);
}

static void ctl_end(void){
    if (!g_ctl_on) return;
    char rep[400], q[64];
    snprintf(q, sizeof q, "enabled=%d&lanes=%d", g_orig_en, g_orig_ln);
    if (ctl_query(q, rep, sizeof rep) == 0){
        printf("ctl: restored -> %s\n", rep);
        unlink(RESTORE_FILE);
    } else printf("ctl: restore FAILED (restore file kept)\n");
    fflush(stdout);
}

/* Use the same registry path and key_actions as Mazda's ExtSet_S16 wrappers.
 * The Settings service dispatches these keys to the HEC customization API. */
static size_t put_dbus_string(uint8_t *body, size_t off, const char *value){
    size_t n = strlen(value);
    off = (off + 3) & ~(size_t)3;
    wr_u32(body + off, (uint32_t)n);
    memcpy(body + off + 4, value, n + 1);
    return off + 4 + n + 1;
}

static int mazda_setting_call(DbusConn *bus, const MazdaSetting *setting,
                               int write_value, uint16_t *value){
    uint8_t body[128] = {0}, reply[12] = {0};
    size_t off = put_dbus_string(body, 0, "com/jci/blm/settings");
    off = put_dbus_string(body, off, "SpeedLimitInformation");
    off = put_dbus_string(body, off, setting->name);
    if (write_value){
        off = (off + 1) & ~(size_t)1;
        wr_u16(body + off, *value);
        off += 2;
    }
    off = (off + 3) & ~(size_t)3;
    wr_u32(body + off, 0);  /* user_fun, echoed by Settings */
    wr_u32(body + off + 4, (setting->action_id << 16) | 0x204);

    const char *method = write_value ? "Set_Settings_S16" : "Get_Settings_S16";
    char error[160] = {0};
    uint32_t len = 0;
    int rc = dbus_call_sync(bus, settings_service, "/com/jci/settings", settings_service,
                            method, write_value ? "sssnuu" : "sssuu", body,
                            (uint32_t)(off + 8), reply, sizeof reply, &len, error, sizeof error);
    uint32_t status;
    memcpy(&status, reply + 8, sizeof status);
    int accepted = status == MAZDA_SETTINGS_OK ||
                   (write_value && status == MAZDA_SETTINGS_SENT_TO_VBS);
    if (rc != 0 || len != sizeof reply || !accepted){
        printf("Mazda: %s %s failed rc=%d len=%u status=%u %s\n",
               method, setting->name, rc, len, status, error);
        if (rc == -1) dbus_conn_close(bus);
        return -1;
    }
    memcpy(value, reply, sizeof *value);
    printf("Mazda: %s %s=%u status=%u%s\n", method, setting->name,
           (unsigned)*value, status,
           status == MAZDA_SETTINGS_SENT_TO_VBS ? " (sent to VBS, awaiting readback)" : "");
    return 0;
}

static int mazda_read(DbusConn *bus, const MazdaSetting *setting, uint16_t *value){
    return mazda_setting_call(bus, setting, 0, value);
}

static int mazda_apply(DbusConn *bus, const MazdaSetting *setting, uint16_t wanted){
    uint16_t value;
    if (mazda_read(bus, setting, &value) < 0) return -1;
    if (value == wanted) return 0;
    value = wanted;
    if (mazda_setting_call(bus, setting, 1, &value) < 0) return -1;
    for (int attempt = 0; attempt < 10; attempt++){
        if (mazda_read(bus, setting, &value) < 0) return -1;
        if (value == wanted) return 0;
        sleep_ms(300);
    }
    printf("Mazda: %s did not read back as %u\n", setting->name, (unsigned)wanted);
    return -1;
}

static const char *mazda_open(DbusConn *bus, const char *service_socket){
    const char *sockets[] = { service_socket, "/tmp/dbus_hmi_socket" };
    for (size_t i = 0; i < sizeof sockets / sizeof sockets[0]; i++){
        uint16_t value;
        if (dbus_conn_open(bus, sockets[i], 4) == 0 &&
            mazda_read(bus, &mazda_alert, &value) == 0)
            return sockets[i];
        dbus_conn_close(bus);
    }
    return NULL;
}

static int mazda_snapshot(DbusConn *bus, uint16_t *alert, uint16_t *threshold){
    FILE *saved = fopen(MAZDA_RESTORE_FILE, "r");
    if (saved){
        int fields = fscanf(saved, "%hu %hu", alert, threshold);
        fclose(saved);
        if (fields != 2 || *alert < 1 || *alert > 3 || *threshold < 1 || *threshold > 3){
            printf("Mazda: invalid restore file %s\n", MAZDA_RESTORE_FILE);
            return -1;
        }
        printf("Mazda: reusing saved original settings from an interrupted test\n");
        return 0;
    }
    if (errno != ENOENT ||
        mazda_read(bus, &mazda_alert, alert) < 0 ||
        mazda_read(bus, &mazda_threshold, threshold) < 0 ||
        *alert < 1 || *alert > 3 || *threshold < 1 || *threshold > 3)
        return -1;

    char tmp[] = MAZDA_RESTORE_FILE ".XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0) return -1;
    char data[32];
    int n = snprintf(data, sizeof data, "%u %u\n", (unsigned)*alert, (unsigned)*threshold);
    int ok = write(fd, data, (size_t)n) == n && fsync(fd) == 0;
    if (close(fd) != 0) ok = 0;
    if (ok && rename(tmp, MAZDA_RESTORE_FILE) == 0) return 0;
    unlink(tmp);
    return -1;
}

static int mazda_restore(DbusConn *bus, const char *socket, uint16_t alert, uint16_t threshold){
    if (bus->fd < 0 && dbus_conn_open(bus, socket, 4) < 0) return -1;
    int restored_alert = mazda_apply(bus, &mazda_alert, alert);
    if (bus->fd < 0 && dbus_conn_open(bus, socket, 4) < 0) return -1;
    int restored_threshold = mazda_apply(bus, &mazda_threshold, threshold);
    if (restored_alert || restored_threshold || unlink(MAZDA_RESTORE_FILE) != 0)
        return -1;
    printf("Mazda: original alert and threshold restored\n");
    return 0;
}

/* ---------------- main loop ---------------- */
static void send_fixed_limit(long total_seconds){
    const long deadline = now_ms() + total_seconds * 1000L;
    int first = 1;
    next_sync();
    while (!g_stop){
        if (send_disp(0, 0, 0, TEST_LIMIT, TEST_SPEED_UNIT, g_sync, first) == -1)
            break;
        if (send_text("", g_sync, first) == -1)
            break;
        first = 0;
        long left = deadline - now_ms();
        if (left <= 0) break;
        sleep_ms(left < RESEND_MS ? left : RESEND_MS);
        if (now_ms() >= deadline) break;
    }
}

int main(int argc, char **argv){
    setvbuf(stdout, NULL, _IOLBF, 0);
    long total = 360;
    int no_ctl = 0;
    for (int i = 1; i < argc; i++){
        if (!strcmp(argv[i], "--dry")) g_dry = 1;
        else if (!strcmp(argv[i], "--no-ctl")) no_ctl = 1;
        else if (!strcmp(argv[i], "--total") && i + 1 < argc) total = atol(argv[++i]);
        else { fprintf(stderr, "usage: hudsigntest [--dry] [--total S] [--no-ctl]\n"); return 2; }
    }
    if (total < 1) total = 1;

    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    printf("hudsigntest: fixed limit=%d km/h unit=%d total=%lds dry=%d ctl=%d\n",
           TEST_LIMIT, TEST_SPEED_UNIT, total, g_dry, !(no_ctl || g_dry));
    const char *sock = getenv("LANETEST_SOCK");
    if (!sock || !*sock) sock = "/tmp/dbus_service_socket";
    SplimLog lg = { bus_log, NULL };
    DbusConn mazda_bus;
    dbus_conn_init(&mazda_bus, lg);
    const char *settings_socket = NULL;
    uint16_t original_alert = 0, original_threshold = 0;
    if (!g_dry){
        dbus_conn_init(&g_bus, lg);
        if (dbus_conn_open(&g_bus, sock, 2) < 0){
            printf("hudsigntest: ket noi %s that bai\n", sock);
            return 1;
        }
        printf("hudsigntest: connected %s\n", sock);
        settings_socket = mazda_open(&mazda_bus, sock);
    }

    int saved = settings_socket &&
        mazda_snapshot(&mazda_bus, &original_alert, &original_threshold) == 0;
    int configured = g_dry || (saved && !g_stop &&
        mazda_apply(&mazda_bus, &mazda_threshold, MAZDA_THRESHOLD_ZERO) == 0 &&
        !g_stop && mazda_apply(&mazda_bus, &mazda_alert, MAZDA_AUDIO_VISUAL) == 0);
    if (configured){
        printf("Mazda: Audio & Visual, threshold +0%s\n", g_dry ? " (dry run)" : " verified");
    } else {
        printf("Mazda: could not verify Audio & Visual/+0; HUD test can still run\n");
        g_errs++;
        if (saved && mazda_restore(&mazda_bus, settings_socket, original_alert, original_threshold) == 0)
            saved = 0;
    }

    if (!g_stop){
        if (!no_ctl && !g_dry) ctl_begin();
        send_navisig(1);
        sleep_ms(1000);
        send_fixed_limit(total);

        /* Clear the test sign before restoring the driver's alert settings. */
        g_stop = 0;
        next_sync();
        send_disp(0, 0, 0, 0, 0, g_sync, 1);
        send_text("", g_sync, 1);
        printf("cleared HUD\n");
        sleep_ms(300);
        send_navisig(0);
        if (!no_ctl && !g_dry) ctl_end();
    }

    if (saved && mazda_restore(&mazda_bus, settings_socket, original_alert, original_threshold) < 0){
        printf("Mazda: restore failed; original settings kept in %s\n", MAZDA_RESTORE_FILE);
        g_errs++;
    }
    printf("hudsigntest: done, %d errors\n", g_errs);
    dbus_conn_close(&mazda_bus);
    dbus_conn_close(&g_bus);
    return g_errs ? 3 : 0;
}
