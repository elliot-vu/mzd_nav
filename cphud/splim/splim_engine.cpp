// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Speed-limit engine + control listener. See splim_engine.h.
//
// Device constraints (CMU150 glibc 2.11 / libstdc++ 6.0.14):
//   * only std::atomic for cross-thread data (no std::chrono / cv.wait_for -> GLIBCXX_3.4.19)
//   * pre-C++11 string ABI; no std::string / iostream here
//   * time via splim_now_ms() (raw syscall, no -lrt)
//   * sockets use MSG_NOSIGNAL so a dead peer can never raise SIGPIPE inside jciCARPLAY

#include "splim_engine.h"
#include "splim_engine_logic.h"
#include "../patch.h"

#include "dbus_wire.h"
#include "hudnav_switch.h"
#include "vmhud_rx.h"
#include "lane_index.h"
#include "lane_log.h"
#include "lane_loss.h"
#include "gps_filter.h"
#include "lds_gps.h"
#include "splim_config.h"
#include "splim_index.h"
#include "splim_types.h"
#include "splim_util.h"

#include <arpa/inet.h>
#include <atomic>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef SPLIM_DIR
#define SPLIM_DIR "/data_persist/splimd"
#endif
#ifndef SPLIM_LDS_SOCK
#define SPLIM_LDS_SOCK "/tmp/dbus_service_socket"
#endif
#ifndef SPLIM_CTL_PORT
#define SPLIM_CTL_PORT 47653
#endif

namespace {

const char kIdxWaze[]  = SPLIM_DIR "/vn_speed_waze.idx";   // logged only; path selection: splim_engine_logic
// Lanes are coupled to the speed source (matching gid spaces); vietmap uses the HKT pair. No cross-source fallback.
const char* lane_path_for(int src) { return splim_lane_idx_path(src); }
// Speed idx used for map-matching: vietmap publishes speed via BLE but still matches on HKT to gate lanes by way.
int gate_speed_src(int src) { return splim_gate_src(src); }
const char kCfgPath[]  = SPLIM_DIR "/config";
// Nhật ký chẩn đoán khớp làn: chỉ ghi khi tồn tại file cờ kLaneLogFlag.
const char kLaneLogFlag[] = SPLIM_DIR "/lane_log";
const char kLaneLogPath[] = SPLIM_DIR "/lane_match.log";

// Same constants as the old splimd.
const double kFixTimeoutS = SPLIM_FIX_TIMEOUT_MS / 1000.0;    // fix lost this long -> hide the sign
const long   kTickMs      = 100;    // engine loop period (config changes react within one tick)
const long   kLdsPollMs   = 500;    // GetPosition period
const long   kIdxRetryMs  = 30000;  // idx missing/corrupt/fallback: recheck every 30 s

// ---- cross-thread state (std::atomic only) ----
std::atomic<bool>     g_started(false);
std::atomic<bool>     g_alert_demo(false);  // transient HUD override, written by the control thread
std::atomic<bool>     g_present(false);   // idx opened
std::atomic<int>      g_enabled_a(1);
std::atomic<int>      g_source_a(0);      // 0 waze, 1 vietmap (BLE: no idx, published by vmhud_rx)
// Published value: bits 0..7 limit (0..200), bits 8..31 monotonic time in 100 ms units (wraps ~19 d).
std::atomic<uint32_t> g_pub(0);

// Lane guide. g_lane_index is engine-thread-private (reloaded when the source changes);
// the sender thread only sees the published hint copy below (g_lane_mu).
std::atomic<int>      g_lanes_a(1);       // setting lanes=0|1|2
std::atomic<int>      g_autostreet_a(0);  // setting autostreet=0|1|2 (hudnav_switch.cpp)
LaneIndex             g_lane_index = { nullptr, 0 };
int                   g_lane_src = -1;    // source of the loaded g_lane_index (engine thread only)
std::atomic<bool>     g_lane_ready(false);
// Published real-lane hint, guarded by a mutex (engine thread writes / sender thread reads).
pthread_mutex_t       g_lane_mu = PTHREAD_MUTEX_INITIALIZER;
bool                  g_lane_have = false;
LaneHint              g_lane_hint;
uint32_t              g_lane_hint_ts = 0;
// Demo hint (lanes=2), engine thread writes / sender thread reads, guarded by a mutex.
pthread_mutex_t       g_demo_mu = PTHREAD_MUTEX_INITIALIZER;
LaneHint              g_demo_hint;
bool                  g_demo_have = false;
uint32_t              g_demo_ts = 0;

void publish_lane_hint(const LaneHint *h, long now_ms)
{
    pthread_mutex_lock(&g_lane_mu);
    g_lane_have = (h != nullptr);
    if (h) g_lane_hint = *h;
    g_lane_hint_ts = splim_ts10(now_ms);
    pthread_mutex_unlock(&g_lane_mu);
}

// Engine thread only. Loads lane_path_for(src); closes a previously loaded index of another source.
bool open_lanes(int src, bool quiet)
{
    if (g_lane_ready.load() && g_lane_src == src) return true;
    if (g_lane_ready.load()) {          // different source: drop the old index and the published hint
        g_lane_ready.store(false, std::memory_order_release);
        publish_lane_hint(nullptr, splim_now_ms());
        lane_index_close(&g_lane_index);
        memset(&g_lane_index, 0, sizeof g_lane_index);
        g_lane_src = -1;
    }
    const char *lpath = lane_path_for(src);
    char err[160];
    if (access(lpath, F_OK) != 0) {
        if (!quiet) LOGI("splim: lanes index missing (%s) -> lane guide unavailable", lpath);
        return false;
    }
    LaneIndex t; memset(&t, 0, sizeof t);
    if (lane_index_open(&t, lpath, err, sizeof err) != 0) {
        if (!quiet) LOGE("splim: lanes index rejected (%s) -> lane guide unavailable", err);
        return false;
    }
    g_lane_index = t;
    g_lane_src = src;
    g_lane_ready.store(true, std::memory_order_release);
    LOGI("splim: lanes index loaded (%s, %u nodes)", lpath, t.count);
    return true;
}

pthread_mutex_t g_cfg_mu = PTHREAD_MUTEX_INITIALIZER;   // serialises config file writes

void publish(int limit, long now_ms)
{
    g_pub.store(splim_pack_value(limit, now_ms), std::memory_order_release);
}

// ---- core/ log -> cphud_log, de-duplicated (LDS retry loops would otherwise spam) ----
struct LogDedup { char last[256]; long at; };
LogDedup g_ld = { "", 0 };   // only touched from the engine thread

void core_log(void *ud, const char *lvl, const char *msg)
{
    LogDedup *d = static_cast<LogDedup *>(ud);
    long now = splim_now_ms();
    if (strcmp(d->last, msg) == 0 && now - d->at < 60000) return;
    snprintf(d->last, sizeof d->last, "%s", msg);
    d->at = now;
    if (lvl[0] == 'E')      LOGE("splim: %s", msg);
    else if (lvl[0] == 'W') LOGW("splim: %s", msg);
    else                    LOGI("splim: %s", msg);
}

// ------------------------------------------------------------------ ctl thread
// Every reply carries the current state (source of truth for the Settings UI), e.g.
//   enabled=1;source=waze;lanes=2;autostreet=0|1|2
// `?status=1` is a read-only query (no config write); unknown/absent queries just report.
size_t build_reply(char *out, size_t cap, const SplimConfig &c)
{
    // `ble=<age>` is extra diagnostics; the Settings JS (_splimdApply) ignores unknown keys.
    return splim_ctl_reply(out, cap, &c, vmhud_rx_age_s());
}

// Modes 1–3 are Mazda's registry values. Demo is only a local UI state.
enum { kAlertUnavailable = 0, kAlertOff = 1, kAlertVisual = 2, kAlertAudioVisual = 3, kAlertDemo = 4 };
const uint16_t kAlertDemoLimit = 10;

size_t put_dbus_string(uint8_t *body, size_t off, const char *str)
{
    off = (off + 3) & ~size_t(3);
    uint32_t len = strlen(str);
    memcpy(body + off, &len, sizeof len);
    memcpy(body + off + 4, str, len + 1);
    return off + 4 + len + 1;
}

// Returns the confirmed registry mode for Get, or nonzero for an accepted Set.
int mazda_alert_call(DbusConn *bus, int wanted)
{
    const char service[] = "com.jci.settings";
    uint8_t body[128] = {}, reply[12] = {};
    size_t off = put_dbus_string(body, 0, "com/jci/blm/settings");
    off = put_dbus_string(body, off, "SpeedLimitInformation");
    off = put_dbus_string(body, off, "SpeedLimitCaution");
    if (wanted) {
        off = (off + 1) & ~size_t(1);
        int16_t value = wanted;
        memcpy(body + off, &value, sizeof value);
        off += sizeof value;
    }
    off = (off + 3) & ~size_t(3);
    // The zero-filled user_fun precedes key_actions.
    const uint32_t actions = 0x00690204;
    memcpy(body + off + 4, &actions, sizeof actions);
    uint32_t len = 0;
    char error[128];
    int rc = dbus_call_sync(bus, service, "/com/jci/settings", service,
                           wanted ? "Set_Settings_S16" : "Get_Settings_S16",
                           wanted ? "sssnuu" : "sssuu", body, off + 8,
                           reply, sizeof reply, &len, error, sizeof error);
    uint32_t status;
    memcpy(&status, reply + 8, sizeof status);
    if (rc != 0 || len != sizeof reply || (status != 100 && !(wanted && status == 236))) {
        LOGW("splim: Mazda speed alert %s failed (rc=%d status=%u)", wanted ? "set" : "get", rc, status);
        return kAlertUnavailable;
    }
    if (wanted) return wanted;
    int16_t mode;
    memcpy(&mode, reply, sizeof mode);
    return mode >= kAlertOff && mode <= kAlertAudioVisual ? mode : kAlertUnavailable;
}

int mazda_alert_mode(bool toggle, bool *failed)
{
    // Drop the demo HUD override immediately on a click, even if the settings bus is down.
    const bool leaving_demo = toggle && g_alert_demo.exchange(false);
    DbusConn bus;
    dbus_conn_init(&bus, {nullptr, nullptr});
    int mode = kAlertUnavailable;
    const char *sockets[] = {"/tmp/dbus_hmi_socket", "/tmp/dbus_service_socket"};
    for (const char *socket : sockets) {
        if (dbus_conn_open(&bus, socket, 1) == 0) mode = mazda_alert_call(&bus, 0);
        if (mode) break;
        dbus_conn_close(&bus);
    }
    if (mode == kAlertAudioVisual && !leaving_demo && (toggle || g_alert_demo.load())) {
        // Audio & Visual was read back from Mazda. No separate registry value for Demo.
        g_alert_demo.store(true);
        mode = kAlertDemo;
    } else if (toggle && mode) {
        const int wanted = leaving_demo ? kAlertOff : mode + 1;
        if (mazda_alert_call(&bus, wanted)) {
            // 236 means sent to VBS. Show the new mode only after Get confirms it.
            for (int attempt = 0; attempt < 10; ++attempt) {
                mode = mazda_alert_call(&bus, 0);
                if (!mode || mode == wanted) break;
                if (attempt != 9) usleep(300000);
            }
        } else {
            mode = mazda_alert_call(&bus, 0);
        }
        *failed = mode != wanted;
    } else if (!toggle) {
        // A refresh can see a mode change made directly in Mazda Settings.
        g_alert_demo.store(false);
    }
    dbus_conn_close(&bus);
    return mode;
}

// This query runs only from the Settings row and never changes the threshold.
size_t alert_reply(const char *req, char *out, size_t cap)
{
    const char prefix[] = "GET /splimd?speedalert=";
    if (strncmp(req, prefix, sizeof prefix - 1) != 0) return 0;
    const char *value = req + sizeof prefix - 1;
    size_t len = strcspn(value, "& ");
    bool toggle = len == 6 && strncmp(value, "toggle", len) == 0;
    bool read = len == 4 && strncmp(value, "read", len) == 0;
    bool failed = false;
    int mode = read || toggle ? mazda_alert_mode(toggle, &failed) : kAlertUnavailable;
    char body[16];
    int bl = snprintf(body, sizeof body, "%d,%d", mode, failed ? 1 : 0);
    int n = snprintf(out, cap,
        "HTTP/1.1 200 OK\r\nContent-Length: %d\r\nContent-Type: text/plain\r\n"
        "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n%s", bl, body);
    return n > 0 && static_cast<size_t>(n) < cap ? static_cast<size_t>(n) : 0;
}

// Applies the request (if it changes anything) and returns the resulting config in *out.
void handle_request(const char *reqline, SplimConfig *out)
{
    SplimConfig cfg;
    cfg.enabled = g_enabled_a.load();
    cfg.source  = g_source_a.load();
    cfg.lanes   = g_lanes_a.load();
    cfg.autostreet = g_autostreet_a.load();
    if (!splim_ctl_apply(reqline, &cfg, out)) return;   // status / no-op query: nothing to store or write
    cfg = *out;
    g_enabled_a.store(cfg.enabled);     // the engine reacts on its next tick
    g_source_a.store(cfg.source);
    g_lanes_a.store(cfg.lanes);
    g_autostreet_a.store(cfg.autostreet);
    pthread_mutex_lock(&g_cfg_mu);
    int wr = splim_config_write(kCfgPath, &cfg);
    pthread_mutex_unlock(&g_cfg_mu);
    LOGI("splim: ctl -> enabled=%d source=%s lanes=%d autostreet=%d%s", cfg.enabled, splim_source_name(cfg.source), cfg.lanes, cfg.autostreet,
         wr == 0 ? "" : " (config write FAILED)");
}

void *ctl_main(void *)
{
    int fails = 0;
    for (;;) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        bool ok = false;
        if (s >= 0) {
            fcntl(s, F_SETFD, FD_CLOEXEC);
            int one = 1;
            setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            struct sockaddr_in a;
            memset(&a, 0, sizeof a);
            a.sin_family = AF_INET;
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);   // 127.0.0.1 ONLY
            a.sin_port = htons(SPLIM_CTL_PORT);
            ok = bind(s, reinterpret_cast<struct sockaddr *>(&a), sizeof a) == 0 && listen(s, 8) == 0;
            if (!ok) {
                int e = errno;
                // log the first failure, then about once a minute
                if (fails == 0 || fails % 6 == 0)
                    LOGE("splim: ctl bind/listen 127.0.0.1:%d failed (%s) -> retry every 10s",
                         SPLIM_CTL_PORT, strerror(e));
                fails++;
                close(s);
            }
        }
        if (!ok) { sleep(10); continue; }
        if (fails) LOGI("splim: ctl listening on 127.0.0.1:%d (after %d failed tries)", SPLIM_CTL_PORT, fails);
        else       LOGI("splim: ctl listening on 127.0.0.1:%d", SPLIM_CTL_PORT);
        fails = 0;

        int errs = 0;
        for (;;) {
            int c = accept(s, nullptr, nullptr);
            if (c < 0) {
                if (errno == EINTR || errno == ECONNABORTED) continue;
                if (++errs > 20) break;          // listener broken -> rebind
                usleep(100 * 1000);
                continue;
            }
            errs = 0;
            fcntl(c, F_SETFD, FD_CLOEXEC);
            // A silent client (e.g. browser preconnect) must not wedge the single-threaded accept loop.
            struct timeval tv; tv.tv_sec = 3; tv.tv_usec = 0;
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
            char buf[1024];
            ssize_t n = recv(c, buf, sizeof buf - 1, 0);
            char rep[320];
            size_t rl = 0;
            SplimConfig st;
            st.enabled = g_enabled_a.load(); st.source = g_source_a.load();
            st.lanes = g_lanes_a.load(); st.autostreet = g_autostreet_a.load();
            if (n > 0) {
                buf[n] = 0;
                splim_ctl_first_line(buf);
                rl = alert_reply(buf, rep, sizeof rep);
                if (!rl) handle_request(buf, &st);
            }
            if (!rl) rl = build_reply(rep, sizeof rep, st);
            if (rl) send(c, rep, rl, MSG_NOSIGNAL);
            close(c);
        }
        close(s);
    }
    return nullptr;
}

// ------------------------------------------------------------------ engine thread

// Open the speed index for gate_speed_src(src): waze (0) -> waze idx; hkt (2) and vietmap (1, BLE speed) -> hkt idx. On success *ix is replaced (old one unmapped) and *eff = source loaded.
// On failure *ix is left untouched. quiet: suppress the "missing/rejected" logs.
bool open_source(int src, SplimIndex *ix, int *eff, bool fallback, bool quiet)
{
    (void)fallback;
    char err[160];
    SplimIndex t;
    memset(&t, 0, sizeof t);
    src = gate_speed_src(src);                    // vietmap -> hkt idx (lane gating only)
    const char *path = splim_speed_idx_path(src);
    if (access(path, F_OK) != 0) {
        if (!quiet) LOGI("splim: speed index missing (%s)", path);
        return false;
    }
    if (splim_index_open(&t, path, err, sizeof err) == 0) {
        splim_index_close(ix);
        *ix = t; *eff = src;
        return true;
    }
    if (!quiet) LOGE("splim: speed index rejected (%s: %s)", path, err);
    return false;
}

void *engine_main(void *)
{
    // 1. config: read, or create the defaults (enabled=1 source=waze).
    {
        SplimConfig cfg;
        pthread_mutex_lock(&g_cfg_mu);
        int had = splim_config_read(kCfgPath, &cfg);
        if (!had) {
            if (splim_config_write(kCfgPath, &cfg) != 0)
                LOGW("splim: cannot create %s (%s)", kCfgPath, strerror(errno));
        }
        pthread_mutex_unlock(&g_cfg_mu);
        g_enabled_a.store(cfg.enabled);
        g_source_a.store(cfg.source);
        g_lanes_a.store(cfg.lanes);
        g_autostreet_a.store(cfg.autostreet);
        LOGI("splim: config %s enabled=%d source=%s lanes=%d autostreet=%d", had ? "loaded" : "defaulted",
             cfg.enabled, splim_source_name(cfg.source), cfg.lanes, cfg.autostreet);
    }

    // 2. control listener (independent of the index so the Settings row always works).
    pthread_t cth;
    if (pthread_create(&cth, nullptr, ctl_main, nullptr) == 0) pthread_detach(cth);
    else LOGE("splim: cannot start ctl thread");

    hudnav_switch_start();   // dormant unless autostreet=1|2 (or a crash-recovery state file exists)
    open_lanes(gate_speed_src(g_source_a.load()), false);   // optional; retried every 30 s from the main loop
    long next_lane_retry = splim_now_ms() + kIdxRetryMs;
    LaneState lst;
    lane_state_init(&lst);
    int lane_node = -1, lane_dist = 0, lane_prev_node = -2;
    uint32_t lane_way_cur = 0;
    bool have_lh = false;
    LaneHint saved_lh;
    int hold_node = -1;            // [LANE-HOLD] last good node (-1 none)
    long hold_ok_ms = 0;           // time of last successful chain lookup
    LaneHoldGuard hold_guard;      // [LANE-HOLD] off-chain (parallel road) guard
    lane_hold_guard_init(&hold_guard);
    bool hold_active = false;      // currently serving a held hint (log once)
    memset(&saved_lh, 0, sizeof saved_lh);
    int lanes_mode_prev = -1;
    LaneDemo demo;
    long demo_t0 = 0;
    lane_demo_init(&demo, static_cast<uint32_t>(splim_now_ms()) ^ static_cast<uint32_t>(time(nullptr)));

    // 3. wait for the speed index (installer copies it; /data_persist may also mount late).
    //    source=vietmap needs no idx (BLE vmhud_rx publishes independently) -> never block on it.
    SplimIndex ix;
    memset(&ix, 0, sizeof ix);
    int ix_eff = -1;
    bool have_ix = false;
    bool logged_wait = false;
    for (;;) {
        int want = g_source_a.load();
        if (open_source(want, &ix, &ix_eff, true, logged_wait || want == SPLIM_SRC_VIETMAP)) { have_ix = true; break; }
        if (want == SPLIM_SRC_VIETMAP) break;   // best-effort only: BLE speed path must not wait on the idx
        if (!logged_wait) {
            LOGI("splim: no usable index at %s -> engine idle, no limit shown (unless source=vietmap) "
                 "(recheck every 30s)", kIdxWaze);
            logged_wait = true;
        }
        for (long w = 0; w < kIdxRetryMs && g_source_a.load() != SPLIM_SRC_VIETMAP; w += kTickMs)
            { vmhud_rx_tick(false); splim_sleep_ms(kTickMs); }
    }
    int ix_want = g_source_a.load();
    long next_idx_retry = splim_now_ms() + kIdxRetryMs;
    if (have_ix) {
        LOGI("splim: index loaded (%s) segs=%u cells=%u", splim_source_name(ix_eff), ix.nsegs, ix.ncells);
        g_present.store(true);
    } else {
        LOGI("splim: source=vietmap -> HKT speed idx missing, lane gating off (BLE speed unaffected)");
    }

    SplimLog lg;
    lg.fn = core_log;
    lg.ud = &g_ld;
    LdsGps lds;
    lds_gps_init(&lds, SPLIM_LDS_SOCK, lg);
    SplimMatchState ms;
    splim_match_init(&ms);
    bool lane_log_on = (access(kLaneLogFlag, F_OK) == 0);
    long next_loglag_chk = splim_now_ms() + 10000;
    uint32_t log_prev_way = 0xFFFFFFFFu;
    int log_prev_node = -2;

    GpsFix fix;                      // RAW fix from LDS
    GpsFix ffix;                     // filtered fix (gps_filter) -> matcher + lane lookup
    memset(&fix, 0, sizeof fix);
    memset(&ffix, 0, sizeof ffix);
    GpsFilter gfilt;
    gps_filter_init(&gfilt);
    unsigned gf_flags = 0;
    bool new_fix = false;            // set on a fresh LDS fix only (not on re-match)
    LaneLoss loss;                   // always-on lane-loss GPS log
    lane_loss_init(&loss, LANE_LOSS_PATH_DEFAULT);
    bool have_fix = false, dirty = false, was_disabled = false, fix_ok_logged = false, nofix_logged = false;
    long last_fix_ms = 0, last_poll = 0;
    int  cur_val = 0, cur_mode = SPLIM_MODE_NONE, prev_val = -1, prev_mode = -1;

    for (;;) {
        long now = splim_now_ms();
        vmhud_rx_tick(g_enabled_a.load() != 0 && g_source_a.load() == SPLIM_SRC_VIETMAP);

        if (splim_fully_disabled(g_enabled_a.load() != 0, g_lanes_a.load())) {
            // Disabled: keep the GPS connection closed, publish 0 (HUD hides the sign).
            if (!was_disabled) {
                was_disabled = true;
                lds_gps_close(&lds);
                splim_match_init(&ms);
                have_fix = dirty = false; new_fix = false;
                gps_filter_init(&gfilt);
                cur_val = 0; cur_mode = SPLIM_MODE_NONE;
                prev_val = prev_mode = -1;
                lane_state_init(&lst); lane_node = -1; have_lh = false; hold_node = -1; hold_active = false; lane_hold_guard_init(&hold_guard);
                LOGI("splim: disabled -> sign hidden, GPS polling stopped");
            }
            publish(0, now);
            publish_lane_hint(nullptr, now);
            splim_sleep_ms(kTickMs);
            continue;
        }
        if (was_disabled) {
            was_disabled = false;
            fix_ok_logged = nofix_logged = false;
            LOGI("splim: enabled");
        }

        // source switch, or periodic retry when the wanted index could not be loaded.
        // The matcher always runs on gate_speed_src(want) (vietmap -> hkt, for lane gating only).
        int want = g_source_a.load();
        int need_ix = gate_speed_src(want);
        bool changed = want != ix_want;
        if (changed) {
            if (want == SPLIM_SRC_VIETMAP) {   // -> Vietmap: drop the stale sign; BLE (vmhud_rx) publishes from now on
                publish(0, now);
                LOGI("splim: source -> vietmap (BLE speed), map-match used for lane gating only");
            }
            cur_val = 0; cur_mode = SPLIM_MODE_NONE; prev_val = prev_mode = -1;
            lane_state_init(&lst); lane_node = -1; lane_prev_node = -2; hold_node = -1; hold_active = false; lane_hold_guard_init(&hold_guard);
            next_lane_retry = 0;               // reload the lane idx for the new source now
        }
        if (changed || (ix_eff != need_ix && now >= next_idx_retry)) {
            ix_want = want;
            next_idx_retry = now + kIdxRetryMs;
            int old_eff = ix_eff;
            bool quiet = !changed || want == SPLIM_SRC_VIETMAP;
            if (ix_eff == need_ix && have_ix) {
                splim_match_init(&ms);             // same idx (e.g. hkt <-> vietmap): just restart matching
                dirty = have_fix;
            } else if (open_source(want, &ix, &ix_eff, changed, quiet)) {
                have_ix = true;
                g_present.store(true);
                splim_match_init(&ms);             // gid space changed: restart matching on the new index
                dirty = have_fix;                  // re-match the last fix against the new index
                if (changed || ix_eff != old_eff)
                    LOGI("splim: index switched -> %s (segs=%u)", splim_source_name(ix_eff), ix.nsegs);
            } else if (ix_eff != need_ix) {
                have_ix = false;                   // never match/gate on another source's gid space
            }
        }

        // poll LDS
        if (last_poll == 0 || now - last_poll >= kLdsPollMs) {
            last_poll = now ? now : 1;
            GpsFix f;
            int gr = lds_gps_get(&lds, now, &f);
            if (gr == 1) {
                fix = f; have_fix = true; dirty = true; last_fix_ms = now;
                gf_flags = gps_filter_step(&gfilt, now, &f, &ffix);
                new_fix = true;
                if (!fix_ok_logged) {
                    fix_ok_logged = true; nofix_logged = false;
                    LOGI("splim: GPS fix (%.5f, %.5f, spd=%.1fm/s hdg=%.0f)", f.lat, f.lon, f.spd, f.crs);
                }
            } else if (!have_fix && !nofix_logged) {
                nofix_logged = true;
                LOGI("splim: waiting for a valid LDS GPS fix");
            }
        }

        if ((!g_lane_ready.load(std::memory_order_acquire) || g_lane_src != need_ix) && now >= next_lane_retry) {
            next_lane_retry = now + kIdxRetryMs;
            open_lanes(need_ix, true);
        }
        int lanes_mode = g_lanes_a.load();
        bool lanes_on = lanes_mode == 1 && g_lane_ready.load(std::memory_order_acquire);
        if (lanes_mode != lanes_mode_prev) {
            lanes_mode_prev = lanes_mode;
            lane_state_init(&lst); lane_node = -1; lane_prev_node = -2; have_lh = false; hold_node = -1; hold_active = false; lane_hold_guard_init(&hold_guard);
            if (lanes_mode == 2) {
                demo_t0 = now;
                lane_demo_init(&demo, static_cast<uint32_t>(now) ^ static_cast<uint32_t>(time(nullptr)));
                LOGI("splim: lanes DEMO on (20 s cycle: 10 s hint 300->0 m, 10 s none)");
            }
        }
        if (lanes_mode == 2) {
            // Demo: no GPS needed; the fake hint goes through the same HUD path as a real one.
            LaneHint dh;
            bool have = lane_demo_step(&demo, now - demo_t0, &dh) != 0;
            if (demo.new_layout) {
                demo.new_layout = 0;
                uint8_t b[8];
                unsigned marks = lane_select(demo.hint.dirs, demo.hint.lane_count, LANE_MAN_STRAIGHT);
                lane_hud_bytes(demo.hint.lane_count, marks, b);
                char m[96]; int o = 0;
                for (int i = 0; i < demo.hint.lane_count && o < 80; i++)
                    o += snprintf(m + o, sizeof m - o, "%02x ", demo.hint.dirs[i]);
                LOGI("splim: demo layout lanes=%d dirs=[%s] straight-bytes=%u %u %u %u %u %u %u %u",
                     demo.hint.lane_count, m, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
            }
            pthread_mutex_lock(&g_demo_mu);
            g_demo_have = have;
            if (have) g_demo_hint = dh;
            g_demo_ts = splim_ts10(now);
            pthread_mutex_unlock(&g_demo_mu);
        }
        uint32_t mway = 0;
        bool have_mway = false;
        if (dirty && have_fix && have_ix) {
            int trust = ffix.have_crs && ffix.spd >= SPLIM_MIN_SPEED_HDG;
            splim_match(&ix, &ms, ffix.lat, ffix.lon, ffix.crs, trust, &cur_val, &cur_mode, &mway);
            have_mway = cur_mode != SPLIM_MODE_NONE;
            bool lane_ok = false;
            int lres = LL_RES_NONE;
            const char *loss_reason = nullptr;
            int loss_node = -1;
            if (lanes_on && have_mway && trust) {
                LaneHint lh;
                SplimChain wc;
                uint32_t lane_way = 0;
                double look = lane_lookahead_m(ffix.spd, 1);
                if (splim_way_chain(&ix, mway, ffix.lat, ffix.lon, ffix.crs, trust, look + 20.0, &wc) == 0 &&
                    lane_lookup_chain(&g_lane_index, wc.way, wc.end_lat, wc.end_lon, wc.cum_m, wc.n,
                                      trust, look, &lst, &lh, &lane_way) && lst.locked >= 0) {
                    lane_node = lst.locked; lane_dist = lh.distance_m;
                    lane_way_cur = lane_way;
                    have_lh = true; saved_lh = lh;
                    hold_node = lane_node; hold_ok_ms = now; hold_active = false;
                    {   // remember ways up to and including the node-carrying way
                        int k = wc.n < 0 ? 0 : (wc.n > SPLIM_CHAIN_MAX ? SPLIM_CHAIN_MAX : wc.n);
                        int cnt = k;
                        for (int q = 0; q < k; q++) if (wc.way[q] == lane_way) { cnt = q + 1; break; }
                        lane_hold_guard_set_chain(&hold_guard, wc.way, cnt);
                    }
                    lane_ok = true; lres = LL_RES_OK;
                }
            }
            if (!lane_ok) {
                // [LANE-HOLD] car stopped/crawling (no trusted heading) or one chain miss: keep the
                // last node while still ahead (lane_hold re-checks passed/far/side/heading).
                bool held = false;
                if (lanes_on && have_lh && hold_node >= 0) {
                    
                    LaneHint hh;
                    if (splim_hold_allowed(trust != 0, now, hold_ok_ms) &&
                        lane_hold(&g_lane_index, hold_node, ffix.lat, ffix.lon, ffix.crs, trust ? 1 : 0, &hh)) {
                        saved_lh = hh; lane_dist = hh.distance_m; held = true;
                        if (!hold_active) lane_hold_guard_start(&hold_guard, ffix.lat, ffix.lon);
                        if (!lane_hold_guard_step(&hold_guard, have_mway ? 1 : 0, mway, ffix.lat, ffix.lon)) {
                            held = false;
                            loss_reason = "offchain"; loss_node = hold_node;
                            LOGI("splim: lanes hold drop node=%d reason=offchain way=%u", hold_node, mway);
                        }
                    }
                    if (held) {
                        if (!trust) hold_ok_ms = now;   // grace for the first chain miss on resume counts from here
                        if (!hold_active) {
                            hold_active = true;
                            if (trust) { loss_reason = "chain"; loss_node = hold_node; }
                            LOGI("splim: lanes hold node=%d reason=%s", hold_node, splim_hold_reason(trust != 0));
                        }
                    }
                }
                if (held) lres = LL_RES_HOLD;
                if (!held) {
                    if (!loss_reason && have_lh) {
                        loss_node = hold_node >= 0 ? hold_node : lane_node;
                        loss_reason = lane_node_passed(&g_lane_index, loss_node, ffix.lat, ffix.lon) ? "passed" : "none";
                    }
                    lane_node = -1; have_lh = false; lane_way_cur = 0;
                    hold_node = -1; hold_active = false; lane_hold_guard_init(&hold_guard);
                }
            }
            if (!lanes_on) { hold_node = -1; hold_active = false; lane_hold_guard_init(&hold_guard); }
            if (lane_node != lane_prev_node) {
                lane_prev_node = lane_node;
                if (have_lh) LOGI("splim: lanes way=%u node=%d count=%d dist=%dm", mway, lane_node,
                                  saved_lh.lane_count, lane_dist);
                else LOGI("splim: lanes none");
            }
            // Nhật ký chẩn đoán làn (1 dòng / thay đổi way hoặc nút); chi phí ~0 khi tắt cờ.
            if (now >= next_loglag_chk) {
                next_loglag_chk = now + 10000;
                lane_log_on = (access(kLaneLogFlag, F_OK) == 0);
            }
            if (lane_log_on && (mway != log_prev_way || lane_node != log_prev_node)) {
                log_prev_way = mway; log_prev_node = lane_node;
                LaneLogRec rec;
                memset(&rec, 0, sizeof rec);
                rec.epoch = static_cast<long>(time(nullptr));
                rec.src = splim_source_name(g_source_a.load());
                rec.lat = ffix.lat; rec.lon = ffix.lon;
                rec.hdg = trust ? static_cast<int>(ffix.crs + 0.5) : -1;
                rec.seg = mway; rec.lim = cur_val; rec.mode = cur_mode;
                if (have_lh && lane_node >= 0 && static_cast<uint32_t>(lane_node) < g_lane_index.count
                    && g_lane_index.nodes) {
                    const LaneNode &nd = g_lane_index.nodes[lane_node];
                    rec.have_lane = 1;
                    rec.dist_m = saved_lh.distance_m;
                    rec.node_idx = lane_node;
                    rec.nlat = nd.lat; rec.nlon = nd.lon;
                    rec.nbrg = nd.bearing_d / 10.0;
                    rec.lanes = nd.lane_count;
                    memcpy(rec.dirs, nd.dirs, sizeof rec.dirs);
                    rec.seg300 = lane_way_cur;
                }
                char lbuf[320];
                lane_log_format(lbuf, sizeof lbuf, &rec);
                lane_log_append(kLaneLogPath, lbuf, 256u * 1024u);
            }
            if (new_fix && lanes_on) {
                LaneLossRec lr;
                memset(&lr, 0, sizeof lr);
                lr.t_ms = now; lr.lat = fix.lat; lr.lon = fix.lon; lr.spd = fix.spd;
                lr.crs = fix.have_crs ? fix.crs : -1.0;
                lr.flat = ffix.lat; lr.flon = ffix.lon; lr.fcrs = ffix.crs; lr.fflags = gf_flags;
                lr.trust = trust; lr.mway = have_mway ? mway : 0; lr.res = lres;
                lr.node = lane_node; lr.dist = (lres != LL_RES_NONE) ? lane_dist : -1;
                long ep = static_cast<long>(time(nullptr));
                lane_loss_push(&loss, ep, &lr);
                if (loss_reason) lane_loss_event(&loss, ep, loss_reason, loss_node, mway);
            }
            new_fix = false;
            dirty = false;
        }
        if (splim_fix_lost(have_fix, now, last_fix_ms)) {
            cur_mode = SPLIM_MODE_NONE; cur_val = 0;
            if (fix_ok_logged) { fix_ok_logged = false; LOGI("splim: GPS fix lost > %ds -> sign hidden", (int)kFixTimeoutS); }
        }
        if (cur_val != prev_val || cur_mode != prev_mode) {
            prev_val = cur_val; prev_mode = cur_mode;
            LOGI("splim: val=%d mode=%d", cur_val, cur_mode);
        }

        int out = splim_blink_out(cur_mode, cur_val, now);
        {   // vietmap: BLE (vmhud_rx) owns the value while enabled; waze/hkt: matcher output is the speed
            int pv = 0;
            if (splim_publish_decision(want, g_enabled_a.load() != 0, have_ix, out, &pv)) publish(pv, now);
        }
        if (splim_lane_publish_ok(lanes_on, have_fix, now, last_fix_ms))
            publish_lane_hint(have_lh ? &saved_lh : nullptr, now);
        else
            publish_lane_hint(nullptr, now);

        splim_sleep_ms(kTickMs);
    }
    return nullptr;
}

} // namespace

void splim_engine_start(void)
{
    bool exp = false;
    if (!g_started.compare_exchange_strong(exp, true)) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, engine_main, nullptr) == 0) {
        pthread_detach(th);
    } else {
        g_started.store(false);
        LOGE("splim: cannot start engine thread");
    }
}

bool splim_engine_present(void)
{
    return splim_present(g_present.load(std::memory_order_acquire),
                         g_enabled_a.load(std::memory_order_relaxed) != 0,
                         g_source_a.load(std::memory_order_relaxed));
}

void splim_engine_publish_external(int limit)
{
    publish(splim_clamp_external(limit), splim_now_ms());
}

uint16_t splim_engine_limit(void)
{
    if (g_alert_demo.load()) return kAlertDemoLimit;
    return static_cast<uint16_t>(splim_unpack_limit(splim_engine_present(),
                                 g_pub.load(std::memory_order_acquire), splim_now_ms()));
}

int splim_engine_autostreet(void) { return g_autostreet_a.load(std::memory_order_relaxed); }
int splim_engine_lanes_mode(void) { return g_lanes_a.load(std::memory_order_relaxed); }

bool lane_engine_get(LaneHint *out)
{
    if (!out) return false;
    int mode = g_lanes_a.load(std::memory_order_relaxed);
    if (mode == 2) {
        pthread_mutex_lock(&g_demo_mu);
        bool ok = g_demo_have;
        if (ok) *out = g_demo_hint;
        uint32_t ts = g_demo_ts;
        pthread_mutex_unlock(&g_demo_mu);
        return splim_lane_hint_fresh(ok, ts, splim_now_ms());
    }
    if (mode != 1 || !g_lane_ready.load(std::memory_order_acquire)) return false;
    pthread_mutex_lock(&g_lane_mu);
    bool ok = g_lane_have;
    if (ok) *out = g_lane_hint;
    uint32_t ts = g_lane_hint_ts;
    pthread_mutex_unlock(&g_lane_mu);
    return splim_lane_hint_fresh(ok, ts, splim_now_ms());
}
