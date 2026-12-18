// navigation_hud_svc - chuong trinh rieng giu DUY NHAT duong gui HUD (Msg1/Msg2/lanes) cua mod.
// Khoi dong som boi sm.conf (xem installer/run.sh). Nguon (carplay/vietmap/lane/splim) day du lieu qua
// HTTP loopback 127.0.0.1:47660 (nh_merge.h); service hop nhat theo uu tien va ve HUD (nh_sender.h).
// Ban glibc 2.11 (m3 toolchain): KHONG std::chrono / condition_variable::wait_for; chi pthread.
// Build host (-DNH_HOST_STUB): D-Bus gia, ghi dong "STUB ..." vao log de smoke test.
#include "single_inst.h"
#include "ld_reexec.h"
#include "nh_http.h"
#include "nh_merge.h"
#include "nh_sender.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef NH_HOST_STUB
#include "../jcidbus/libjcidbus.h"
#include "jci_vbs_navi_client.h"
extern "C" {
#include "dbus_wire.h"
}
#endif
extern "C" {
#include "splim_util.h"
#include "log_time.h"
#include "hudlog.h"
}

#define LOG_MAX 262144

static const char *g_logpath = "/data_persist/hudlogs/navigation_hud_svc.log";
static int g_port = NH_PORT;
static long long g_lease_ms = NH_LEASE_MS;
static long long g_keepalive_ms = NH_KEEPALIVE_MS;

// ---------------------------------------------------------------- log (xoay .1)
static pthread_mutex_t g_logmu = PTHREAD_MUTEX_INITIALIZER;
static HudLog *g_hl;

extern "C" void nh_logf(const char *fmt, ...)
{
    char line[600];
    va_list ap;
    char lts[LOG_TIME_LEN + 1];
    log_time_now(lts);
    int n = snprintf(line, sizeof line, "%s [%ld] ", lts, splim_now_ms() / 1000);
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
    va_end(ap);
    strcat(line, "\n");
    pthread_mutex_lock(&g_logmu);
    if (!g_hl) g_hl = hlg_open_path(g_logpath);
    pthread_mutex_unlock(&g_logmu);
    hlg_write(g_hl, line, strlen(line), 0);
}

// ---------------------------------------------------------------- trang thai chung
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv = PTHREAD_COND_INITIALIZER;
static nh::State       g_state;
static uint32_t        g_seq = 1;      // tang khi frame giai quyet doi / (de)kich hoat (g_mu)
static uint32_t        g_tick = 0;     // ticker keepalive (g_mu)
static volatile sig_atomic_t g_stop = 0;

static void on_term(int) { g_stop = 1; }

static void wake_all()
{
    pthread_mutex_lock(&g_mu);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

// ---------------------------------------------------------------- dich HUD
#ifndef NH_HOST_STUB
// OEM libjcidbus + libjcivbsnaviclient: self-resolving thunks (jcidbus/, navigation_hud_svc/jci_vbs_navi_client.*),
// dlopen khi goi lan dau (process doc lap, khong nam trong jciCARPLAY).
static void *g_conn = NULL;
static volatile int g_hud_state = NH_HUD_UNKNOWN;   // NhHudState; ghi tu callback, doc tu sender
static long long uptime_s()
{
    FILE *f = fopen("/proc/uptime", "r");
    double u = 0;
    if (f) { if (fscanf(f, "%lf", &u) != 1) u = 0; fclose(f); }
    return (long long)u;
}
static DbusConn g_lane_bus = { -1, 0, { NULL, NULL } };
static long long g_lane_bus_retry = 0;

extern "C" void nh_dbus_error_cb(void *, void *) { nh_logf("jci: service-bus connection error (non-fatal)"); }
extern "C" void nh_status_cb(void *, unsigned char status, void *)
{
    int old = g_hud_state;
    long long up = uptime_s();
    int now = (int)nh_hud_status_update((NhHudState)old, (int)status, up);
    g_hud_state = now;
    if (now != old || old == NH_HUD_UNKNOWN)
        nh_logf("GetHUDStatus reply = %u uptime=%llds -> %s", (unsigned)status, up,
                now == NH_HUD_PRESENT ? "HUD present" : now == NH_HUD_ABSENT ? "no HUD" : "unknown (too early, still sending)");
}

static bool jci_setup()
{
    // libjcidbus doc bus tu env; process do sm chay co the thieu -> mac dinh theo sm.conf.
    setenv("JCI_SERVICE_BUS", "unix:path=/tmp/dbus_service_socket", 0);
    setenv("JCI_HMI_BUS", "unix:path=/tmp/dbus_hmi_socket", 0);
    g_conn = JCIDBUS_conn_create((void *)&nh_dbus_error_cb, 0);
    if (!g_conn) { nh_logf("jci: JCIDBUS_conn_create failed"); return false; }
    if (JCIDBUS_conn_connect(g_conn, "com.jci.navhud.svc", 0, NULL) == 0) {
        nh_logf("jci: JCIDBUS_conn_connect failed");
        JCIDBUS_conn_free(g_conn); g_conn = NULL;
        return false;
    }
    JCIDBUS_worker_start(g_conn);
    VBS_NAVI_GetHUDStatus(g_conn, (void *)&nh_status_cb, NULL);
    nh_logf("jci: service bus connected, worker started");
    return true;
}

static void jci_teardown()
{
    if (!g_conn) return;
    usleep(50 * 1000);
    JCIDBUS_worker_stop(g_conn);
    JCIDBUS_conn_disconnect(g_conn);
    JCIDBUS_conn_free(g_conn);
    g_conn = NULL;
}

static void lane_bus_log(void *, const char *lvl, const char *msg) { nh_logf("lanes %c: %s", lvl[0], msg); }

static bool lane_bus_up()
{
    if (g_lane_bus.fd >= 0) return true;
    long long now = splim_now_ms();
    if (now < g_lane_bus_retry) return false;
    g_lane_bus_retry = now + 10000;
    SplimLog lg; lg.fn = lane_bus_log; lg.ud = NULL;
    dbus_conn_init(&g_lane_bus, lg);
    if (dbus_conn_open(&g_lane_bus, "/tmp/dbus_service_socket", 1) < 0) { dbus_conn_close(&g_lane_bus); return false; }
    nh_logf("lanes: service bus connected");
    return true;
}

static int lane_bus_call(const char *iface, const char *member, const char *sig, const uint8_t *body, uint32_t blen)
{
    if (!lane_bus_up()) return -1;
    uint8_t rb[64]; uint32_t rl = 0; char err[96];
    int r = dbus_call_sync(&g_lane_bus, "com.jci.vbs.navi", "/com/jci/vbs/navi", iface, member, sig, body, blen,
                           rb, sizeof rb, &rl, err, sizeof err);
    if (r == -1) { dbus_conn_close(&g_lane_bus); return -1; }
    if (r == -2) { nh_logf("lanes: %s D-Bus error %s", member, err); return -1; }
    return 0;
}

static int sink_msg1(void *, const NhMsg1 *m)
{
    if (!g_conn) return -1;
    VbsNaviHudDisplay d = {};
    d.nextManeuverInfo = m->icon; d.distanceValue = m->dist; d.distanceUnit = m->unit;
    d.displaySpeedLimit = m->limit; d.displaySpeedUnit = m->limit_unit; d.text_ID3 = m->sync;
    return VBS_NAVI_SetHUDDisplayMsgReq(g_conn, &d, NULL, NULL, NULL);
}
static int sink_msg2(void *, const NhMsg2 *m)
{
    if (!g_conn) return -1;
    VbsNaviHudMsg2 d = {};
    d.guidancePointName = m->name; d.syncBit = m->sync;
    return VBS_NAVI_TMC_SetHUD_Display_Msg2(g_conn, &d, NULL, NULL, NULL);
}
static int sink_lanes(void *, const uint8_t b[8])
{
    uint8_t body[12] = {8, 0, 0, 0};
    memcpy(body + 4, b, 8);
    return lane_bus_call("com.jci.vbs.navi", "SetRecommLaneReq", "(ay)", body, sizeof body);
}
static int sink_navisig(void *, uint8_t v)
{
    return lane_bus_call("com.jci.vbs.navi.tmc", "NaviSignal", "y", &v, 1);
}
static bool sink_absent(void *) { return g_hud_state == NH_HUD_ABSENT; }
static bool sink_present(void *) { return g_hud_state == NH_HUD_PRESENT; }
static void hud_status_poll(long long *last)
{
    long long now = splim_now_ms();
    if (!g_conn || !nh_hud_should_poll((NhHudState)g_hud_state, now, *last, 5000)) return;
    *last = now;
    VBS_NAVI_GetHUDStatus(g_conn, (void *)&nh_status_cb, NULL);
}

static void dest_close()
{
    dbus_conn_close(&g_lane_bus);
    jci_teardown();
}
#else   // ---- host stub: ghi dong STUB ... vao log
static bool jci_setup() { nh_logf("STUB jci up"); return true; }
static void dest_close() {}
static int sink_msg1(void *, const NhMsg1 *m)
{
    nh_logf("STUB msg1 icon=%u dist=%u unit=%u limit=%u lu=%u sync=%u", (unsigned)m->icon, (unsigned)m->dist,
            (unsigned)m->unit, (unsigned)m->limit, (unsigned)m->limit_unit, (unsigned)m->sync);
    return 0;
}
static int sink_msg2(void *, const NhMsg2 *m) { nh_logf("STUB msg2 name=\"%s\" sync=%u", m->name, (unsigned)m->sync); return 0; }
static int sink_lanes(void *, const uint8_t b[8])
{
    nh_logf("STUB lanes %02x%02x%02x%02x%02x%02x%02x%02x", b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
    return 0;
}
static int sink_navisig(void *, uint8_t v) { nh_logf("STUB navisig %u", (unsigned)v); return 0; }
static bool sink_absent(void *) { return false; }
static bool sink_present(void *) { return true; }
static void hud_status_poll(long long *) {}
#endif

// NNG (navi nguyen ban, chi chay khi co the SD ban do): quet /proc, cache 3 s.
static bool sink_nng(void *)
{
    static long long last_ms = -100000;
    static bool cached = false;
    long long now = splim_now_ms();
    if (now - last_ms < 3000 && now >= last_ms) return cached;
    last_ms = now;
    bool found = false;
#ifndef NH_HOST_STUB
    DIR *d = opendir("/proc");
    if (d) {
        struct dirent *e;
        while (!found && (e = readdir(d)) != NULL) {
            char *end = NULL;
            long pid = strtol(e->d_name, &end, 10);
            if (pid <= 0 || *end != '\0') continue;
            char path[64], buf[256];
            snprintf(path, sizeof path, "/proc/%ld/cmdline", pid);
            int fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            ssize_t n = read(fd, buf, sizeof buf - 1);
            close(fd);
            if (n <= 0) continue;
            buf[n] = '\0';
            if (strstr(buf, "jci-linux_imx6_volans-release")) found = true;
        }
        closedir(d);
    }
#else
    found = access("/tmp/nh_stub_nng", F_OK) == 0;   // smoke test dieu khien
#endif
    if (found != cached) nh_logf("native nav (NNG) %s", found ? "running" : "not running");
    cached = found;
    return found;
}
static long long sink_now(void *) { return splim_now_ms(); }

// ---------------------------------------------------------------- luong ticker + sender
static void *ticker_main(void *)
{
    while (!g_stop) {
        usleep((useconds_t)(g_keepalive_ms * 1000));
        pthread_mutex_lock(&g_mu);
        g_tick++;
        pthread_cond_broadcast(&g_cv);
        pthread_mutex_unlock(&g_mu);
    }
    return NULL;
}

static void *sender_main(void *)
{
    for (int attempt = 1; !jci_setup(); ++attempt) {
        if (g_stop) return NULL;
        if (attempt == 1 || attempt % 20 == 0) nh_logf("jci setup failed (attempt %d) -> retry in 3s", attempt);
        for (int i = 0; i < 30 && !g_stop; i++) usleep(100 * 1000);
        if (g_stop) return NULL;
    }
    NhSink sk = { NULL, sink_msg1, sink_msg2, sink_lanes, sink_navisig, sink_absent, sink_nng, sink_now, sink_present };
    NhPainter *p = new NhPainter;
    nh_painter_init(p, sk);
    bool armed;
    pthread_mutex_lock(&g_mu);
    armed = g_state.carplay_armed;
    pthread_mutex_unlock(&g_mu);
    nh_painter_startup_clear(p, armed);
    uint32_t seen_seq = 0, seen_tick = 0;
    char lane_logkey[64] = "none/";
    long long hud_poll_ms = splim_now_ms();   // jci_setup() vua hoi 1 lan
    while (!g_stop) {
        nh::Frame f;
        uint32_t seq;
        pthread_mutex_lock(&g_mu);
        while (!g_stop && g_seq == seen_seq && g_tick == seen_tick) pthread_cond_wait(&g_cv, &g_mu);
        seen_seq = g_seq; seen_tick = g_tick;
        if (nh::expire(&g_state, splim_now_ms())) { g_seq++; seen_seq = g_seq; }
        nh::resolve(g_state, &f);
        seq = g_seq;
        armed = g_state.carplay_armed;
        pthread_mutex_unlock(&g_mu);
        if (g_stop) break;
        hud_status_poll(&hud_poll_ms);
        // Lane decision log: only when the reason / owner changes (frames repeat every tick).
        {
            char key[64];
            snprintf(key, sizeof key, "%s/%s", nh::src_name(f.lanes_owner), f.lane_reason);
            if (strcmp(key, lane_logkey) != 0) {
                snprintf(lane_logkey, sizeof lane_logkey, "%s", key);
                if (f.lane_reason[0])
                    nh_logf("lanes: owner=%s %s guid=%d man=%d mdist=%d node=%d lanes=%d marks=0x%x",
                            nh::src_name(f.lanes_owner), f.lane_reason, f.lane_guid, f.lane_man, f.lane_mdist,
                            f.lane_node, f.lane_count, f.lane_marks);
                else nh_logf("lanes: none (no lane input)");
            }
        }
        nh_painter_step(p, f, seq, armed);
    }
    nh_painter_shutdown(p);
    dest_close();
    delete p;
    return NULL;
}

// ---------------------------------------------------------------- HTTP server
static void reply(int c, int status, const char *body)
{
    char out[2800];
    size_t n = nh_http_reply(out, sizeof out, status, body);
    size_t off = 0;
    while (n && off < n) {
        ssize_t w = send(c, out + off, n - off, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) break;
        off += (size_t)w;
    }
}

static void serve_one(int c)
{
    char *buf = (char *)malloc(NH_REQ_MAX + 1);
    NhHttpReq *rq = (NhHttpReq *)malloc(sizeof *rq);
    size_t n = 0;
    NhHttpState st = NH_HTTP_MORE;
    long deadline = splim_now_ms() + 3000;
    struct timeval tv;
    if (!buf || !rq) { free(buf); free(rq); return; }
    tv.tv_sec = 1; tv.tv_usec = 0;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    tv.tv_sec = 3;
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    { int one = 1; setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif
    while (st == NH_HTTP_MORE && n < NH_REQ_MAX && splim_now_ms() < deadline) {
        ssize_t r = recv(c, buf + n, NH_REQ_MAX - n, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        n += (size_t)r;
        st = nh_http_parse(buf, n, rq);
    }
    if (st == NH_HTTP_OK) {
        char out[2500];
        bool changed = false;
        int code;
        pthread_mutex_lock(&g_mu);
        code = nh::handle(&g_state, rq->method, rq->path, rq->body, splim_now_ms(), out, sizeof out, &changed);
        if (code == 200 && strcmp(rq->method, "GET") != 0) {
            g_seq++;   // (de)kich hoat/du lieu: sender tinh lai (frame_eq quyet dinh ve that su doi)
            (void)changed;
            pthread_cond_broadcast(&g_cv);
        }
        pthread_mutex_unlock(&g_mu);
        reply(c, code, out);
    } else if (n > 0) {
        reply(c, 400, "bad request");
    }
    free(buf); free(rq);
}

static int listen_loopback()
{
    struct sockaddr_in a;
    int one = 1, s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    fcntl(s, F_SETFD, FD_CLOEXEC);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // CHI 127.0.0.1
    a.sin_port = htons((unsigned short)g_port);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 16) != 0) { close(s); return -1; }
    return s;
}

int main(int argc, char **argv)
{
#if !defined(DA_HOST_STUB) && !defined(NH_HOST_STUB) && !defined(BT_HOST_STUB)
    ld_reexec_oem(argv);   // truoc khoa single_inst: can LD_LIBRARY_PATH=/jci/lib cho dlopen OEM
#endif
    pthread_t tt, ts;
    int fails = 0;
    for (int i = 1; i + 1 < argc; i += 2) {   // chi de test host
        if (!strcmp(argv[i], "--port")) g_port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--log")) g_logpath = argv[i + 1];
        else if (!strcmp(argv[i], "--lease")) g_lease_ms = atol(argv[i + 1]);
        else if (!strcmp(argv[i], "--keepalive")) g_keepalive_ms = atol(argv[i + 1]);
    }
    {   /* one instance only: a second copy (restart race, manual start) exits quietly */
        char lk[640];
        hlg_lock_path(lk, sizeof lk, g_logpath);
        if (!single_inst_acquire(lk)) { fprintf(stderr, "already running\n"); return 0; }
    }
    signal(SIGPIPE, SIG_IGN);
    {   // khong SA_RESTART: accept() tra EINTR de vong chinh thay g_stop
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_term;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
    }
    nh::init(&g_state, g_lease_ms);
    nh_logf("navigation_hud_svc start: port=%d lease=%lldms keepalive=%lldms", g_port, g_lease_ms, g_keepalive_ms);
    if (pthread_create(&tt, NULL, ticker_main, NULL) != 0 || pthread_create(&ts, NULL, sender_main, NULL) != 0) {
        nh_logf("cannot start threads");
        return 1;
    }
    while (!g_stop) {
        int s = listen_loopback(), errs = 0;
        if (s < 0) {
            if (fails == 0 || fails % 6 == 0) nh_logf("bind/listen 127.0.0.1:%d failed (%s) -> retry every 10s", g_port, strerror(errno));
            fails++;
            for (int i = 0; i < 100 && !g_stop; i++) usleep(100 * 1000);
            continue;
        }
        nh_logf("listening on 127.0.0.1:%d%s", g_port, fails ? " (after failed tries)" : "");
        fails = 0;
        {   // accept co timeout 1 s de thoat nhanh khi SIGTERM
            struct timeval tv = { 1, 0 };
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        }
        while (!g_stop) {
            int c = accept(s, NULL, NULL);
            if (c < 0) {
                if (errno == EINTR || errno == ECONNABORTED || errno == EAGAIN || errno == EWOULDBLOCK) continue;
                if (++errs > 20) break;
                usleep(100000);
                continue;
            }
            errs = 0;
            fcntl(c, F_SETFD, FD_CLOEXEC);
            serve_one(c);
            close(c);
        }
        close(s);
    }
    wake_all();
    pthread_join(ts, NULL);
    pthread_join(tt, NULL);
    nh_logf("navigation_hud_svc stop");
    return 0;
}
