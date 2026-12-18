/* usercfg.c — chương trình `usercfg`: chủ sở hữu CÀI ĐẶT NGƯỜI DÙNG của mod (không phải cài đặt hệ thống Mazda).
 *
 * Chạy sớm do service manager của Mazda (entry <service type="process" name="usercfg"> trong sm.conf).
 * Lắng nghe 127.0.0.1:47650 (HTTP, xem usercfg/usercfg_logic.h), ghi /data_persist/usercfg/config nguyên tử,
 * đẩy thay đổi (HTTP POST) tới các subscriber (vd drive_assist_svc ở 127.0.0.1:47661, btle_svc ở 127.0.0.1:47662), và áp
 * Speed Limit Alert xuống hệ thống Mazda qua D-Bus (logic chuyển từ .so cũ).
 *
 * Luồng: main = accept (nhanh, không bao giờ chờ D-Bus); `push` = worker đẩy callback;
 * `alert` = worker RIÊNG cho /speedalert (GET đọc / PUT ghi qua D-Bus Mazda, chậm tới ~3-4 s): luồng accept chuyển socket
 * cho worker; mỗi lần 1 thao tác, yêu cầu thứ hai khi đang bận -> 409. /settings, /settings/listen luôn trả ngay.
 *
 * C99/POSIX + pthread. Build xe: musl tĩnh ARMv7 (make usercfg). Host: xem Makefile. */
#define _GNU_SOURCE
#include "single_inst.h"
#include "crash_log.h"
#include "dbus_wire.h"
#include "splim_config.h"
#include "splim_util.h"
#include "usercfg_logic.h"
#include "usercfg_net.h"

#include <arpa/inet.h>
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

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

#define LOG_MAX 65536L

static const char *g_dir = "/data_persist/usercfg";
static const char *g_legacy = "/data_persist/splimd/config";
static const char *g_logpath = "/tmp/usercfg.log";
static char g_cfgpath[512];
static int g_port = UC_PORT;

/* ------------------------------------------------------------ log (bị chặn, xoay .1) */
static pthread_mutex_t g_logmu = PTHREAD_MUTEX_INITIALIZER;
static long g_logsz = -1;

static void ulog(const char *fmt, ...)
{
    char line[400], path1[600];
    va_list ap;
    int n;
    FILE *f;
    n = snprintf(line, sizeof line, "[%ld] ", splim_now_ms() / 1000);
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - (size_t)n - 2, fmt, ap);
    va_end(ap);
    strcat(line, "\n");
    pthread_mutex_lock(&g_logmu);
    if (g_logsz < 0) { struct stat st; g_logsz = stat(g_logpath, &st) == 0 ? (long)st.st_size : 0; }
    if (g_logsz > LOG_MAX) {
        snprintf(path1, sizeof path1, "%s.1", g_logpath);
        rename(g_logpath, path1);
        g_logsz = 0;
    }
    f = fopen(g_logpath, "a");
    if (f) { fputs(line, f); fclose(f); g_logsz += (long)strlen(line); }
    pthread_mutex_unlock(&g_logmu);
}

/* ------------------------------------------------------------ trạng thái chung */
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;   /* g_set, g_subs, các cờ job */
static pthread_cond_t g_cv_push = PTHREAD_COND_INITIALIZER;
static pthread_cond_t g_cv_alert = PTHREAD_COND_INITIALIZER;
static int g_al_fd = -1, g_al_busy, g_al_op, g_al_target;   /* job cho worker alert (g_mu) */
static pthread_mutex_t g_cfgmu = PTHREAD_MUTEX_INITIALIZER; /* ghi file config */
static UcSettings g_set;
static UcSubs g_subs;
static int g_job_all;
static struct { int port; char path[UC_PATH_MAX + 1]; } g_job_one[UC_MAX_SUBS];
static int g_njob_one;

static void notify_all(void)
{
    pthread_mutex_lock(&g_mu);
    g_job_all = 1;
    pthread_cond_signal(&g_cv_push);
    pthread_mutex_unlock(&g_mu);
}

static void notify_one(int port, const char *path)
{
    pthread_mutex_lock(&g_mu);
    if (g_njob_one < UC_MAX_SUBS) {
        g_job_one[g_njob_one].port = port;
        strcpy(g_job_one[g_njob_one].path, path);
        g_njob_one++;
    }
    pthread_cond_signal(&g_cv_push);
    pthread_mutex_unlock(&g_mu);
}

static void *push_main(void *arg)
{
    (void)arg;
    crash_log_thread_init();
    for (;;) {
        UcSubs snap;
        int all, one_n, i;
        struct { int port; char path[UC_PATH_MAX + 1]; } one[UC_MAX_SUBS];
        char line[160];
        pthread_mutex_lock(&g_mu);
        while (!g_job_all && !g_njob_one) pthread_cond_wait(&g_cv_push, &g_mu);
        all = g_job_all; g_job_all = 0;
        one_n = g_njob_one; memcpy(one, g_job_one, sizeof one[0] * (size_t)one_n); g_njob_one = 0;
        snap = g_subs;
        if (uc_format(line, sizeof line, &g_set) < 0) line[0] = 0;
        pthread_mutex_unlock(&g_mu);
        if (!line[0]) continue;
        if (all)
            for (i = 0; i < UC_MAX_SUBS; i++) {
                int code, dropped = 0;
                if (!snap.s[i].port) continue;
                code = uc_net_call(snap.s[i].port, "POST", snap.s[i].path, line, NULL, 0, 1000);
                pthread_mutex_lock(&g_mu);
                dropped = uc_subs_result(&g_subs, snap.s[i].port, snap.s[i].path, code == 200);
                pthread_mutex_unlock(&g_mu);
                if (code != 200) ulog("push %d%s -> %d%s", snap.s[i].port, snap.s[i].path, code, dropped ? " (subscriber dropped)" : "");
            }
        for (i = 0; i < one_n; i++) {
            int code = uc_net_call(one[i].port, "POST", one[i].path, line, NULL, 0, 1000);
            if (code != 200) {
                int dropped;
                pthread_mutex_lock(&g_mu);
                dropped = uc_subs_result(&g_subs, one[i].port, one[i].path, 0);
                pthread_mutex_unlock(&g_mu);
                ulog("push(first) %d%s -> %d%s", one[i].port, one[i].path, code, dropped ? " (dropped)" : "");
            }
        }
    }
    return NULL;
}

/* ------------------------------------------------------------ Speed Limit Alert (D-Bus tới Mazda) */
/* Chế độ registry 1..3 (Off/Visual/Audio&Visual); 4 = Demo chỉ là trạng thái cục bộ trên nền 3. */
enum { A_NONE = 0, A_OFF = 1, A_VISUAL = 2, A_AV = 3, A_DEMO = 4 };

static pthread_mutex_t g_alert_mu = PTHREAD_MUTEX_INITIALIZER;   /* tuần tự hoá D-Bus + g_demo */
static int g_demo;

#ifndef UC_HOST_STUB
static size_t put_dbus_string(uint8_t *body, size_t off, const char *str)
{
    uint32_t len = (uint32_t)strlen(str);
    off = (off + 3) & ~(size_t)3;
    memcpy(body + off, &len, sizeof len);
    memcpy(body + off + 4, str, len + 1);
    return off + 4 + len + 1;
}
#endif

#ifdef UC_HOST_STUB   /* test host: registry giả + độ trễ (ms) lấy từ $UC_STUB_DELAY_MS */
static int g_stub_mode = A_AV;
static int mazda_alert_call(DbusConn *bus, int wanted)
{
    const char *d = getenv("UC_STUB_DELAY_MS");
    (void)bus;
    if (d) usleep((useconds_t)atoi(d) * 1000);
    if (wanted) g_stub_mode = wanted;
    return g_stub_mode;
}
static void alert_open_read(DbusConn *bus, int *reg) { memset(bus, 0, sizeof *bus); bus->fd = -1; *reg = mazda_alert_call(bus, 0); }
#else
/* Get (wanted == 0): trả chế độ xác nhận 1..3, 0 nếu lỗi. Set: trả wanted nếu được nhận, 0 nếu lỗi. */
static int mazda_alert_call(DbusConn *bus, int wanted)
{
    const char service[] = "com.jci.settings";
    uint8_t body[128], reply[12];
    size_t off;
    uint32_t actions = 0x00690204, len = 0, status;
    char error[128];
    int rc;
    int16_t mode;
    memset(body, 0, sizeof body); memset(reply, 0, sizeof reply);
    off = put_dbus_string(body, 0, "com/jci/blm/settings");
    off = put_dbus_string(body, off, "SpeedLimitInformation");
    off = put_dbus_string(body, off, "SpeedLimitCaution");
    if (wanted) {
        int16_t value = (int16_t)wanted;
        off = (off + 1) & ~(size_t)1;
        memcpy(body + off, &value, sizeof value);
        off += sizeof value;
    }
    off = (off + 3) & ~(size_t)3;
    memcpy(body + off + 4, &actions, sizeof actions);   /* user_fun (0) đứng trước key_actions */
    rc = dbus_call_sync(bus, service, "/com/jci/settings", service,
                        wanted ? "Set_Settings_S16" : "Get_Settings_S16",
                        wanted ? "sssnuu" : "sssuu", body, (uint32_t)off + 8,
                        reply, sizeof reply, &len, error, sizeof error);
    memcpy(&status, reply + 8, sizeof status);
    if (rc != 0 || len != sizeof reply || (status != 100 && !(wanted && status == 236))) {
        ulog("Mazda speed alert %s failed (rc=%d status=%u)", wanted ? "set" : "get", rc, (unsigned)status);
        return A_NONE;
    }
    if (wanted) return wanted;
    memcpy(&mode, reply, sizeof mode);
    return (mode >= A_OFF && mode <= A_AV) ? mode : A_NONE;
}

/* Mở bus (hmi rồi service) tới khi đọc được chế độ registry. *reg = 0 nếu không. Bus mở trả qua *bus (caller đóng). */
static void alert_open_read(DbusConn *bus, int *reg)
{
    const char *sockets[] = { "/tmp/dbus_hmi_socket", "/tmp/dbus_service_socket" };
    size_t i;
    SplimLog nolog = { NULL, NULL };
    dbus_conn_init(bus, nolog);
    *reg = A_NONE;
    for (i = 0; i < sizeof sockets / sizeof sockets[0]; i++) {
        if (dbus_conn_open(bus, sockets[i], 1) == 0) *reg = mazda_alert_call(bus, 0);
        if (*reg) break;
        dbus_conn_close(bus);
    }
}

#endif

/* Đọc: trả chế độ hiển thị 1..4, 0 nếu không đọc được. Registry khác 3, hoặc 3 mà không ở Demo -> bỏ Demo
 * (đổi trực tiếp trong Mazda Settings). Cần g_alert_mu của caller. */
static int alert_read_locked(void)
{
    DbusConn bus;
    int reg;
    alert_open_read(&bus, &reg);
    dbus_conn_close(&bus);
    if (!reg) return g_demo ? A_DEMO : A_NONE;
    if (reg == A_AV && g_demo) return A_DEMO;
    g_demo = 0;
    return reg;
}

/* Set rồi đọc lại tới khi khớp (tối đa 10 lần, 300 ms) — 236 = đã gửi tới VBS, chỉ tin sau khi Get xác nhận. */
static int alert_set_verify(DbusConn *bus, int wanted)
{
    int attempt, mode;
    if (!mazda_alert_call(bus, wanted)) return mazda_alert_call(bus, 0);
    mode = A_NONE;
    for (attempt = 0; attempt < 10; ++attempt) {
        mode = mazda_alert_call(bus, 0);
        if (!mode || mode == wanted) break;
        if (attempt != 9) usleep(300000);
    }
    return mode;
}

/* Áp chế độ đích 1..4. Trả chế độ hiển thị mới (0 = không đọc được); *failed = kết quả != đích. */
static int alert_apply(int target, int *failed)
{
    DbusConn bus;
    int reg, mode;
    pthread_mutex_lock(&g_alert_mu);
    if (target != A_DEMO) g_demo = 0;   /* bỏ override HUD ngay, kể cả khi bus lỗi */
    alert_open_read(&bus, &reg);
    if (!reg) { *failed = 1; mode = A_NONE; if (g_demo) mode = A_DEMO; }
    else if (target == A_DEMO) {
        if (reg != A_AV) reg = alert_set_verify(&bus, A_AV);
        if (reg == A_AV) { g_demo = 1; mode = A_DEMO; *failed = 0; }
        else { mode = reg; *failed = 1; }
    } else {
        if (reg != target) reg = alert_set_verify(&bus, target);
        mode = reg;
        *failed = (mode != target);
    }
    dbus_conn_close(&bus);
    pthread_mutex_unlock(&g_alert_mu);
    return mode;
}

/* Đồng bộ g_set.alertdemo theo g_demo; đổi -> broadcast. Gọi KHÔNG giữ g_mu. */
static void sync_demo(void)
{
    int ch, d;
    pthread_mutex_lock(&g_alert_mu);
    d = g_demo;
    pthread_mutex_lock(&g_mu);
    ch = g_set.alertdemo != d;
    g_set.alertdemo = d;
    pthread_mutex_unlock(&g_mu);
    pthread_mutex_unlock(&g_alert_mu);
    if (ch) { ulog("alertdemo -> %d", d); notify_all(); }
}

static void reply(int c, int code, const char *body);

static void *alert_main(void *arg)
{
    (void)arg;
    crash_log_thread_init();
    for (;;) {
        int fd, op, target, mode, failed = 0;
        char out[64];
        pthread_mutex_lock(&g_mu);
        while (g_al_fd < 0) pthread_cond_wait(&g_cv_alert, &g_mu);
        fd = g_al_fd; op = g_al_op; target = g_al_target;
        pthread_mutex_unlock(&g_mu);
        if (op == 1) mode = alert_apply(target, &failed);
        else { pthread_mutex_lock(&g_alert_mu); mode = alert_read_locked(); pthread_mutex_unlock(&g_alert_mu); failed = mode == A_NONE; }
        ulog("%s alert target=%d -> mode=%d failed=%d", op == 1 ? "PUT" : "GET", target, mode, failed);
        uc_alert_format(out, sizeof out, mode, failed);
        reply(fd, 200, out);
        close(fd);
        sync_demo();
        pthread_mutex_lock(&g_mu);
        g_al_fd = -1; g_al_busy = 0;
        pthread_mutex_unlock(&g_mu);
    }
    return NULL;
}

/* Giao socket cho worker alert. 1 = đã nhận (worker đóng fd), 0 = đang bận. */
static int alert_dispatch(int fd, int op, int target)
{
    int ok = 0;
    pthread_mutex_lock(&g_mu);
    if (!g_al_busy) {
        g_al_busy = 1; g_al_fd = fd; g_al_op = op; g_al_target = target;
        pthread_cond_signal(&g_cv_alert);
        ok = 1;
    }
    pthread_mutex_unlock(&g_mu);
    return ok;
}

/* ------------------------------------------------------------ HTTP handler */
static void reply(int c, int code, const char *body)
{
    char out[1024];
    size_t n = uc_http_reply(out, sizeof out, code, body);
    if (n) send(c, out, n, MSG_NOSIGNAL);
}

/* Trả 1 nếu socket đã giao cho worker alert (caller KHÔNG đóng). */
static int handle(int c, const UcHttpReq *rq)
{
    char line[200];
    UcSettings cur, nxt;
    switch (uc_route(rq)) {
    case UC_A_PREFLIGHT:   reply(c, 204, NULL); return 0;
    case UC_A_NOTFOUND:    reply(c, 404, "not found"); return 0;
    case UC_A_BADMETHOD:   reply(c, 405, "method not allowed"); return 0;
    case UC_A_ALERT_READ:
        if (!alert_dispatch(c, 0, 0)) { reply(c, 409, "busy"); return 0; }
        return 1;
    case UC_A_ALERT_PUT: {
        int alert = 0;
        char form[UC_BODY_MAX + 2];
        uc_req_form(rq, form, sizeof form);
        if (uc_form_alert(form, &alert) != 1) { reply(c, 400, "bad alert"); return 0; }
        if (!alert_dispatch(c, 1, alert)) { reply(c, 409, "busy"); return 0; }
        return 1;
    }
    case UC_A_SETTINGS_GET:
        pthread_mutex_lock(&g_mu);
        cur = g_set;
        pthread_mutex_unlock(&g_mu);
        if (uc_format(line, sizeof line, &cur) < 0) { reply(c, 400, "error"); return 0; }
        reply(c, 200, line);
        return 0;
    case UC_A_SETTINGS_PUT: {
        int changed;
        char form[UC_BODY_MAX + 2];
        uc_req_form(rq, form, sizeof form);
        pthread_mutex_lock(&g_mu);
        cur = g_set;
        changed = uc_apply_update(form, &cur, &nxt);
        if (changed > 0) g_set = nxt;
        pthread_mutex_unlock(&g_mu);
        if (changed < 0) { reply(c, 400, "bad key"); return 0; }
        if (changed) {
            int wr;
            pthread_mutex_lock(&g_cfgmu);
            wr = splim_config_write(g_cfgpath, &nxt.cfg);
            pthread_mutex_unlock(&g_cfgmu);
            ulog("PUT enabled=%d source=%s lanes=%d autostreet=%d%s", nxt.cfg.enabled, splim_source_name(nxt.cfg.source),
                 nxt.cfg.lanes, nxt.cfg.autostreet, wr == 0 ? "" : " (config write FAILED)");
        }
        pthread_mutex_lock(&g_mu);
        cur = g_set;
        pthread_mutex_unlock(&g_mu);
        if (uc_format(line, sizeof line, &cur) < 0) { reply(c, 400, "error"); return 0; }
        reply(c, 200, line);
        if (changed) notify_all();
        return 0;
    }
    case UC_A_LISTEN:
    case UC_A_UNLISTEN: {
        char url[160], path[UC_PATH_MAX + 1];
        int port, rc, listen = uc_route(rq) == UC_A_LISTEN;
        if (!uc_form_get(rq->body, "url", url, sizeof url) || !uc_url_parse(url, &port, path, sizeof path)) {
            reply(c, 400, "bad url");
            return 0;
        }
        pthread_mutex_lock(&g_mu);
        rc = listen ? uc_subs_add(&g_subs, port, path) : uc_subs_remove(&g_subs, port, path);
        cur = g_set;
        pthread_mutex_unlock(&g_mu);
        if (listen && rc < 0) { reply(c, 409, "too many subscribers"); return 0; }
        if (rc == 1) ulog("%s %d%s", listen ? "listen" : "unlisten", port, path);
        if (uc_format(line, sizeof line, &cur) < 0) { reply(c, 400, "error"); return 0; }
        reply(c, 200, line);
        if (listen && rc == 1) notify_one(port, path);   /* đẩy ngay 1 lần cho subscriber mới */
        return 0;
    }
    }
    reply(c, 400, "error");
    return 0;
}

/* 1 = socket đã giao cho worker alert (không đóng) */
static int serve_one(int c)
{
    char buf[UC_REQ_MAX + 1];
    size_t n = 0;
    int handed = 0;
    UcHttpReq *rq = malloc(sizeof *rq);
    long deadline = splim_now_ms() + 3000;
    UcHttpState st = UC_HTTP_MORE;
    struct timeval tv;
    if (!rq) return 0;
    tv.tv_sec = 1; tv.tv_usec = 0;   /* mỗi recv/send <= 1 s, tổng đọc request <= 3 s -> client im lặng không treo accept */
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    tv.tv_sec = 3;
    setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    { int one = 1; setsockopt(c, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif
    while (st == UC_HTTP_MORE && n < UC_REQ_MAX && splim_now_ms() < deadline) {
        ssize_t r = recv(c, buf + n, UC_REQ_MAX - n, 0);
        if (r < 0 && (errno == EINTR)) continue;
        if (r <= 0) break;
        n += (size_t)r;
        st = uc_http_parse(buf, n, rq);
    }
    if (st == UC_HTTP_OK) handed = handle(c, rq);
    else if (n > 0) reply(c, 400, "bad request");
    free(rq);
    return handed;
}

static int listen_loopback(void)
{
    struct sockaddr_in a;
    int one = 1, s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    fcntl(s, F_SETFD, FD_CLOEXEC);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   /* CHỈ 127.0.0.1 */
    a.sin_port = htons((unsigned short)g_port);
    if (bind(s, (struct sockaddr *)&a, sizeof a) != 0 || listen(s, 16) != 0) { close(s); return -1; }
    return s;
}

int main(int argc, char **argv)
{
    pthread_t t1, t2;
    int i, had, fails = 0;
    SplimConfig cfg;
    for (i = 1; i + 1 < argc; i += 2) {   /* chỉ để test host */
        if (!strcmp(argv[i], "--port")) g_port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--dir")) g_dir = argv[i + 1];
        else if (!strcmp(argv[i], "--legacy")) g_legacy = argv[i + 1];
        else if (!strcmp(argv[i], "--log")) g_logpath = argv[i + 1];
    }
    {   /* one instance only: a second copy (restart race, manual start) exits quietly */
        char lk[640];
        snprintf(lk, sizeof lk, "%s.lock", g_logpath);
        if (!single_inst_acquire(lk)) { fprintf(stderr, "already running\n"); return 0; }
    }
    signal(SIGPIPE, SIG_IGN);
    snprintf(g_cfgpath, sizeof g_cfgpath, "%s/config", g_dir);
    mkdir(g_dir, 0755);
    {   /* crash/kill-signal log: /tmp log + persistent <dir>/crash.log (capped, survives reboot) */
        char cp[320], cp1[330];
        struct stat cs;
        const char *paths[2];
        snprintf(cp, sizeof cp, "%s/crash.log", g_dir);
        if (stat(cp, &cs) == 0 && cs.st_size > 64 * 1024) {
            snprintf(cp1, sizeof cp1, "%s.1", cp);
            rename(cp, cp1);
        }
        paths[0] = g_logpath; paths[1] = cp;
        if (crash_log_install(paths, 2, "usercfg") < 2)
            ulog("ERROR crash_log: only some of the 2 log paths accepted (path too long?)");
        crash_log_thread_init();   /* main thread uses the install-time stack; harmless */
        if (stat(cp, &cs) == 0 && cs.st_size > 0 && crash_log_has_crash(cp))
            ulog("crash.log present: %ld bytes, mtime=%ld (%s) contains CRASH", (long)cs.st_size, (long)cs.st_mtime, cp);
    }
    if (uc_config_migrate(g_cfgpath, g_legacy)) ulog("config migrated from %s", g_legacy);
    had = splim_config_read(g_cfgpath, &cfg);
    if (!had && splim_config_write(g_cfgpath, &cfg) != 0) ulog("cannot create %s (%s)", g_cfgpath, strerror(errno));
    memset(&g_set, 0, sizeof g_set);
    g_set.cfg = cfg;
    uc_subs_init(&g_subs);
    {
        char pst[512]; long long st = 0; long hz = sysconf(_SC_CLK_TCK);
        int ok = 0;
        FILE *pf = fopen("/proc/self/stat", "r");
        if (pf) {
            if (fgets(pst, sizeof pst, pf)) {
                char *rp = strrchr(pst, ')');
                if (rp && rp[1] == ' ' &&
                    sscanf(rp + 2, "%*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %lld", &st) == 1) ok = 1;
            }
            fclose(pf);
        }
        if (ok && hz > 0) ulog("usercfg pid=%d proc_start=%llds (clk %ld)", (int)getpid(), st / hz, hz);
        else ulog("usercfg pid=%d proc_start=? (clk %ld)", (int)getpid(), hz);
    }
    ulog("usercfg start: config %s enabled=%d source=%s lanes=%d autostreet=%d port=%d", had ? "loaded" : "defaulted",
         cfg.enabled, splim_source_name(cfg.source), cfg.lanes, cfg.autostreet, g_port);
    if (pthread_create(&t1, NULL, push_main, NULL) != 0 || pthread_create(&t2, NULL, alert_main, NULL) != 0) {
        ulog("cannot start worker threads");
        return 1;
    }
    pthread_detach(t1); pthread_detach(t2);
    for (;;) {
        int s = listen_loopback(), errs = 0;
        if (s < 0) {
            if (fails == 0 || fails % 6 == 0) ulog("bind/listen 127.0.0.1:%d failed (%s) -> retry every 10s", g_port, strerror(errno));
            fails++;
            sleep(10);
            continue;
        }
        ulog("listening on 127.0.0.1:%d%s", g_port, fails ? " (after failed tries)" : "");
        fails = 0;
        for (;;) {
            int c = accept(s, NULL, NULL);
            if (c < 0) {
                if (errno == EINTR || errno == ECONNABORTED) continue;
                if (++errs > 20) break;
                usleep(100000);
                continue;
            }
            errs = 0;
            fcntl(c, F_SETFD, FD_CLOEXEC);
            if (!serve_one(c)) close(c);
        }
        close(s);
    }
}
