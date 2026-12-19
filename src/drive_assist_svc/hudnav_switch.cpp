// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Auto Street/Lane glue. Thread + atomics + pthread only (device libstdc++ is old: no chrono).
//
// CHudNavigation (S16 key: 1 Off, 2 Adaptive, 3 Lane+TBT, 4 Street+TBT) is owned by svcjciblmsettings.
// READ (current layout; checked before every write), resolved lazily from libjcisettings_client.so:
//   ExtConnect(name, cb(status), cb(status), &conn)    spawns the client worker; 100 = OK
//   ExtGet_CHudNavigation(conn, cb(value, status))     async, value 1..4
// WRITE, two methods (config autostreet=N):
//  1 "Settings": ExtSet_CHudNavigation(conn, v, cb(status)) via the same client; status 100 or 236 = OK. The
//    registry changes (Settings tick moves), so the getter then shows OUR value; core/autostreet (mode 1) expects it.
//  2 "HUD direct": NOT the registry. The layout goes straight to
// the HUD with the call svcjciblmsettings makes itself, on the service bus (own raw connection, this thread only):
//   com.jci.vbs.settings /com/jci/vbs/settings iface com.jci.vbs.settings SetHECCustomizeRequest1 (yyu)
//   (11, 0x20+(v-1), cookie) -> reply (u, y) with y = 100 = ok. v: 3 Lane -> 0x22, 4 Street -> 0x23.
// Method 2 does not write the registry itself, but svcjciblmsettings mirrors the HUD status back into it
// (the getter follows our writes ~0.4 s later) and stale echoes can flip it later -> logic is the same for both:
// target 3 while lanes are wanted (+2 s hold), else 4; getter re-read (<= ~1 s old) before every write, skip if already
// at the target, re-send if it drifts (see core/autostreet.h).
// Callbacks run on the client's worker thread -> they only touch atomics.
// Every failure is soft: the feature disables itself for the session (logged once), never crashes.

#include "hudnav_switch.h"
#include "hudnav_logic.h"
#include "da_engine.h"
#include "da_log.h"

#include "autostreet.h"
#include "dbus_wire.h"
#include "splim_util.h"

#include <atomic>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef SPLIM_DIR
#define SPLIM_DIR "/data_persist/splimd"
#endif

namespace {

const char kStatePath[] = SPLIM_DIR "/autostreet.state";
const long kTickMs      = 200;
const long kReadEveryMs = 1000;

typedef int (*ConnectFn)(char *name, void (*c1)(int), void (*c2)(int), void **conn);
typedef int (*GetFn)(void *conn, void (*cb)(int, int, void *, void *));
typedef int (*SetFn)(void *conn, int value, void (*cb)(int, int, void *, void *));

std::atomic<bool> g_started(false);
std::atomic<bool> g_ready(true);     // published for the HUD sender (true = do not gate lanes)
std::atomic<bool> g_dead(false);
std::atomic<int>  g_connected(0);    // set by the connect callback
std::atomic<int>  g_cur(0);          // last value read via Get
std::atomic<long> g_cur_ms(0);       // splim_now_ms() when g_cur was stored
std::atomic<int>  g_last_got(0);     // last getter value that was logged (log transitions only)
std::atomic<int>  g_set_done(0);     // set by the ExtSet callback
std::atomic<int>  g_set_a(0), g_set_b(0);   // its first two args (status position is not documented)

void cb_connect(int st)    { g_connected.store(1); LOGI("autostreet: settings connected (status=%d)", st); }
void cb_disconnect(int st) { g_connected.store(0); LOGW("autostreet: settings disconnected (status=%d)", st); }
void cb_get(int value, int status, void *, void *)
{
    if (hudnav_getter_value_ok(value)) {
        g_cur.store(value);
        g_cur_ms.store(splim_now_ms());
        if (g_last_got.exchange(value) != value)
            LOGI("autostreet: getter CHudNavigation=%d (status=%d)", value, status);
    } else {
        LOGW("autostreet: get cb value=%d status=%d (ignored)", value, status);
    }
}
void cb_set(int a, int b, void *, void *) { g_set_a.store(a); g_set_b.store(b); g_set_done.store(1); }
void stamp(char *out, size_t n)
{
    time_t t = time(nullptr);
    struct tm tmv;
    if (localtime_r(&t, &tmv)) snprintf(out, n, "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    else snprintf(out, n, "--:--:--");
}

// state file: "switched base=4 mode=<m>" (we hold 3), atomic (tmp + fsync + rename)
void state_save(int mode)
{
    char tmp[sizeof kStatePath + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", kStatePath);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    char ln[64];
    size_t ll = hudnav_state_format(ln, sizeof ln, mode);
    bool ok = ll > 0 && fputs(ln, f) >= 0;
    if (fflush(f) != 0) ok = false;
    if (ok && fsync(fileno(f)) != 0) ok = false;
    if (fclose(f) != 0) ok = false;
    if (!ok || rename(tmp, kStatePath) != 0) unlink(tmp);
}
void state_clear() { unlink(kStatePath); }
bool state_load(int *mode)   // true if a state file exists; *mode = method that switched (old files: 2 = HUD direct)
{
    *mode = 2;
    FILE *f = fopen(kStatePath, "r");
    if (!f) return false;
    char line[64] = "";
    bool ok = false;
    if (fgets(line, sizeof line, f)) ok = hudnav_state_parse(line, mode);
    fclose(f);
    return ok;
}

struct Api {
    ConnectFn conn_fn; GetFn get_fn; SetFn set_fn; void *conn;
    DbusConn bus;                 // service bus, owned by the autostreet thread only
    uint32_t cookie;
    Api() : conn_fn(nullptr), get_fn(nullptr), set_fn(nullptr), conn(nullptr), cookie(728602000u) { bus.fd = -1; bus.serial = 0; bus.log.fn = nullptr; bus.log.ud = nullptr; }
};

bool api_open(Api *a)
{
    if (!a->conn_fn) {
        LOGI("autostreet: opening settings client...");
        static const char *const kLibs[] = { "libjcisettings_client.so", "/jci/lib/libjcisettings_client.so",
                                             "/usr/lib/libjcisettings_client.so" };
        // libjcisettings_client uses JCIDBUS_* (libjcidbus) without DT_NEEDED; inside jciCARPLAY
        // they are already global. Standalone process: load libjcidbus GLOBAL first.
        {
            static const char *const kDeps[] = { "libjcidbus.so", "/jci/lib/libjcidbus.so", "/usr/lib/libjcidbus.so", "/lib/libjcidbus.so" };
            void *d = nullptr;
            for (size_t i = 0; i < sizeof kDeps / sizeof kDeps[0] && !d; i++) {
                d = dlopen(kDeps[i], RTLD_NOW | RTLD_GLOBAL);
                if (!d) { const char *e = dlerror(); LOGW("autostreet: preload dep %s failed: %s", kDeps[i], e ? e : "?"); }
                else LOGI("autostreet: preload dep libjcidbus ok (%s, RTLD_GLOBAL)", kDeps[i]);
            }
        }
        void *h = nullptr;
        for (size_t i = 0; i < sizeof kLibs / sizeof kLibs[0] && !h; i++) {
            h = dlopen(kLibs[i], RTLD_NOW | RTLD_GLOBAL);
            if (!h) { const char *e = dlerror(); LOGW("autostreet: dlopen %s failed: %s", kLibs[i], e ? e : "?"); }
            else LOGI("autostreet: dlopen %s ok", kLibs[i]);
        }
        if (!h) LOGI("autostreet: dlopen failed (using RTLD_DEFAULT)");
        void *scope = h ? h : RTLD_DEFAULT;
        a->conn_fn = reinterpret_cast<ConnectFn>(dlsym(scope, "BLM_SETTINGS_Client_ExtConnect"));
        a->get_fn  = reinterpret_cast<GetFn>(dlsym(scope, "SETTINGS_Client_ExtGet_CHudNavigation"));
        a->set_fn  = reinterpret_cast<SetFn>(dlsym(scope, "SETTINGS_Client_ExtSet_CHudNavigation"));   // optional (method 1 only)
        if (!a->conn_fn || !a->get_fn) {
            a->conn_fn = nullptr;
            LOGW("autostreet: settings client API not found");
            return false;
        }
    }
    if (!a->conn) {
        static char name[] = "com.jci.carplay.hudnavsw";
        void *conn = nullptr;
        LOGI("autostreet: ExtConnect...");
        int rc = a->conn_fn(name, cb_connect, cb_disconnect, &conn);
        LOGI("autostreet: ExtConnect rc=%d conn=%p", rc, conn);
        if (rc != 100 || !conn) return false;
        a->conn = conn;
    }
    for (int i = 0; i < 100 && !g_connected.load(); i++) usleep(50 * 1000);   // up to 5 s
    if (!g_connected.load()) {
        LOGW("autostreet: settings connect timeout");
        return false;
    }
    return true;
}

int fresh_cur(long now)
{
    return hudnav_fresh_cur(g_cur.load(), g_cur_ms.load(), now);
}

void bus_log(void *, const char *lvl, const char *msg)
{
    if (lvl[0] == 'E') LOGE("autostreet: bus: %s", msg); else LOGW("autostreet: bus: %s", msg);
}

// Method 1: registry write via the settings client. true = callback status 100/236.
bool api_write_settings(Api *a, int v, const char *why)
{
    char ts[16]; stamp(ts, sizeof ts);
    long now = splim_now_ms();
    int before = fresh_cur(now);
    if (v < 1 || v > 4) return false;
    if (!a->set_fn) { LOGW("autostreet: [method=1 settings] SET %d (%s): ExtSet symbol missing", v, why); return false; }
    g_set_done.store(0);
    int rc = a->set_fn(a->conn, v, cb_set);
    for (int i = 0; i < 40 && !g_set_done.load(); i++) usleep(50 * 1000);   // up to 2 s
    int done = g_set_done.load(), sa = g_set_a.load(), sb = g_set_b.load();
    bool ok = hudnav_set_cb_ok(done != 0, sa, sb);
    LOGI("autostreet: [method=1 settings] ExtSet_CHudNavigation layout=%d (%s) getter=%d rc=%d cb=%d/%d done=%d -> %s at %s t=%ldms",
         v, why, before, rc, sa, sb, done, ok ? "ok" : "FAIL", ts, now);
    return ok;
}

// Method 2: send HUD layout v (1..4) via VBS. true = reply byte 100.
bool api_write_hud(Api *a, int v, const char *why)
{
    char ts[16]; stamp(ts, sizeof ts);
    long now = splim_now_ms();
    int before = fresh_cur(now);
    if (v < 1 || v > 4) return false;
    if (a->bus.fd < 0) {
        SplimLog lg; lg.fn = bus_log; lg.ud = nullptr;
        dbus_conn_init(&a->bus, lg);
        if (dbus_conn_open(&a->bus, "/tmp/dbus_service_socket", 2) < 0) {
            dbus_conn_close(&a->bus);
            LOGW("autostreet: SET HUD=%d (%s): service bus connect failed", v, why);
            return false;
        }
    }
    uint32_t ck = a->cookie++;
    uint8_t body[8];
    hudnav_vbs_body(v, ck, body);
    uint8_t rb[32]; uint32_t rl = 0; char err[96] = "";
    int rc = dbus_call_sync(&a->bus, "com.jci.vbs.settings", "/com/jci/vbs/settings", "com.jci.vbs.settings",
                            "SetHECCustomizeRequest1", "yyu", body, sizeof body, rb, sizeof rb, &rl, err, sizeof err);
    int rep = hudnav_vbs_reply_byte(rc, rl, rb, sizeof rb);
    if (rc == -1) dbus_conn_close(&a->bus);          // reconnect next time
    LOGI("autostreet: [method=2 HUD direct] VBS SetHECCustomizeRequest1 layout=%d x=0x%02x (%s) getter=%d rc=%d reply=%d%s%s at %s t=%ldms",
         v, 0x20 + (v - 1), why, before, rc, rep, rc == -2 ? " err=" : "", rc == -2 ? err : "", ts, now);
    return hudnav_vbs_ok(rc, rep);
}

bool api_write(Api *a, int mode, int v, const char *why)
{
    return mode == AS_MODE_SETTINGS ? api_write_settings(a, v, why) : api_write_hud(a, v, why);
}

// Force a getter read and wait briefly (<= 1 s) for its callback. Returns the fresh value or 0.
int read_fresh(Api *a, long *last_read)
{
    long t0 = splim_now_ms();
    *last_read = t0;
    a->get_fn(a->conn, cb_get);
    for (int i = 0; i < 20; i++) {
        if (g_cur_ms.load() >= t0 && g_cur_ms.load() != 0) break;
        usleep(50 * 1000);
    }
    return fresh_cur(splim_now_ms());
}

void log_event(const AutoStreet &st, int w)
{
    if (st.ev == AS_EV_SKIP)
        LOGI("autostreet: skip (already %d)", st.ev_cur);
    else if (st.ev == AS_EV_ENFORCE)
        LOGI(st.ev_idle ? "autostreet: enforce idle layout=%d getter=%d want=%d (retry %d)" : "autostreet: enforce layout=%d getter=%d want=%d (retry %d)", w, st.ev_cur, st.ev_want, st.ev_retry);
    else if (st.ev == AS_EV_BACKOFF)
        LOGW("autostreet: enforce giving up: getter=%d want=%d after %d retries -> back off %d s",
             st.ev_cur, st.ev_want, st.ev_retry, AS_BACKOFF_MS / 1000);
}

void *worker(void *)
{
    Api api;
    bool open = false;
    AutoStreet st;
    as_init(&st);
    long last_read = -100000;
    int fails = 0;
    int rec_mode = 2;
    bool resumed = state_load(&rec_mode);   // crash recovery: we may have left the car on 3 (by method rec_mode)
    if (resumed) as_resume(&st, rec_mode);
    long recover_deadline = 0;
    bool prev_active = false;
    const long t0 = splim_now_ms();
    int attempts = 0;
    long next_try = 0;
    bool logged_wait = false;
    LOGI("autostreet: worker started (mode=%d, pending_recover=%d)", splim_engine_autostreet(), resumed ? 1 : 0);

    for (;;) {
        long now = splim_now_ms();
        int want = splim_engine_autostreet();
        want = hudnav_sanitize_want(want);
        // Method change while switched: stay on the old method (st.mode) until 4 is restored, then adopt.
        if (want != 0) as_set_mode(&st, want);
        bool active = hudnav_active(want, splim_engine_lanes_mode(), st.mode);

        // Dormant until the system has settled (settings service / jciCARPLAY init): uptime >= 30 s, thread age >= 5 s.
        if (hudnav_dormant(now, t0)) {
            g_ready.store(true);
            splim_sleep_ms(kTickMs);
            continue;
        }
        if (!logged_wait) { logged_wait = true; LOGI("autostreet: system settled (t=%ldms)", now); }
        if (g_dead.load()) { g_ready.store(true); splim_sleep_ms(5000); continue; }
        if (!active && !st.switched) {   // off: do nothing (method mismatch + !switched resolves itself above)
            g_ready.store(true);
            prev_active = false;
            splim_sleep_ms(kTickMs);
            continue;
        }
        if (!open) {
            g_ready.store(true);
            if (now < next_try) { splim_sleep_ms(kTickMs); continue; }
            if (!api_open(&api)) {
                if (now < HUDNAV_SETTLED_MS) { LOGW("autostreet: early open failed (uptime %ld ms), retry in 5 s", now); next_try = splim_now_ms() + 5000; }
                else if (hudnav_open_giveup(++attempts)) { LOGW("autostreet: settings client failed %d times -> feature disabled", attempts); g_dead.store(true); }
                else { LOGW("autostreet: open attempt %d/5 failed, retry in 30 s", attempts); next_try = splim_now_ms() + 30000; }
                continue;
            }
            open = true;
            recover_deadline = hudnav_recover_deadline(splim_now_ms());
            LOGI("autostreet: settings client open");
        }
        if (now - last_read >= kReadEveryMs) {
            last_read = now;
            api.get_fn(api.conn, cb_get);
        }
        int cur = fresh_cur(now);

        if (active && !prev_active) LOGI("autostreet: active");
        if (!active && prev_active)  LOGI("autostreet: inactive (writing 4 if we hold 3)");
        prev_active = active;

        int hint = 0;
        if (active) hint = hud_lanes_wanted(now) ? 1 : 0;   // what the HUD sender actually wants to paint
        int op = 0;
        int w = as_step(&st, now, active ? 1 : 0, hint, cur, &op);
        if (!w && st.need_read) {          // before ANY write: a fresh getter value (<= ~1 s old)
            cur = read_fresh(&api, &last_read);
            now = splim_now_ms();
            if (cur) w = as_step(&st, now, active ? 1 : 0, hint, cur, &op);
            else if (hudnav_recovery_timed_out(resumed, cur, now, recover_deadline)) {
                LOGW("autostreet: recovery read timed out -> forgetting state");
                as_reset(&st); state_clear(); resumed = false;
            }
        }
        if (st.ev) log_event(st, w);
        if (op > 0) state_save(st.mode);                           // persisted BEFORE the write goes out
        if (op < 0) state_clear();
        if (w) {
            const char *why = hudnav_write_why(w, active);
            if (api_write(&api, st.mode, w, why)) fails = 0;
            else if (now < HUDNAV_SETTLED_MS) LOGW("autostreet: early write failed (uptime %ld ms), will retry", now);
            else if (hudnav_write_fail_disable(++fails)) {
                LOGW("autostreet: %d write failures -> feature disabled", fails);
                g_dead.store(true);
            }
        }
        if (!st.switched) resumed = false;
        g_ready.store(as_lanes_ready(&st, now, active) != 0);
        splim_sleep_ms(kTickMs);
    }
    return nullptr;
}

} // namespace

void hudnav_switch_start(void)
{
    bool exp = false;
    if (!g_started.compare_exchange_strong(exp, true)) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, worker, nullptr) == 0) pthread_detach(th);
    else { g_started.store(false); LOGE("autostreet: cannot start thread"); }
}

bool hudnav_lanes_ready(void)
{
    return g_ready.load(std::memory_order_acquire);
}
