// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Adapted from headunit (https://github.com/Trevelopment/headunit),
// licensed under GNU AGPL v3.
// See NOTICE.md at the repo root for the full attribution.
//
// HUD output module — converts the AAP nav events surfaced by nav.cpp
// into Mazda "Active Driving Display" HUD frames.
//
// === Transport: OEM libjcidbus (NOT dbus-c++) ================
//
// This module talks to com.jci.vbs.navi through the OEM's own
// libjcidbus + libjcivbsnaviclient C libraries (see oem/), NOT the
// vendored dbus-c++ proxies. Reasons (all observed on real cars during
// this project's own testing):
//   * libjcidbus disables libdbus exit-on-disconnect, so a private
//     service-bus teardown (e.g. an AndroidAuto<->CarPlay source
//     switch) is NON-FATAL — it no longer raises a self-directed
//     SIGSEGV that kills {L_jciCARPLAY} (= the "đi 1 lúc bị reboot" bug).
//   * libjcidbus runs its OWN I/O worker thread, so there is no
//     dispatcher WE own polling a dead socket after a drop (= the
//     "mất HUD sau 1 lúc" bug) and no use-after-free at teardown.
//   * All D-Bus bring-up happens on the sender thread, so creating an
//     AA session never blocks on a synchronous HUD probe.
// This replaces the previous dbus-c++ path and its hand-rolled
// reconnect/leak/outer-catch workarounds (the OEM lib handles it).
//
// === Producer / consumer ====================================
//
// On every 0x500 / 0x501 / 0x502 event nav.cpp pushes via the hud_on_*
// functions (SDK protobuf-decode thread — MUST NOT block): write the
// seqlock-protected snapshot, bump g_seq twice, notify the sender cv.
// The sender thread re-reads the snapshot, diffs vs the previous, and
// makes the warranted OEM calls (SetHUDDisplayMsgReq for the
// maneuver/distance block, SetHUD_Display_Msg2 for the road strip).
// Coalescing (seqlock + "latest wins") means a burst of updates folds
// into one send.

#include "../patch.h"
#include "hud_send.h"
#include "hud_logic.h"   // pure logic (unit-tested): icons, VN normalize, Vietmap map, settle, Msg1 fields
#include "../splim/splim_engine.h"   // [SPLIM-ENGINE] in-process speed-limit engine
#include "../splim/hudnav_switch.h"  // hudnav_lanes_ready()
#include "../splim/vmhud_rx.h"       // Vietmap BLE HUD nav fallback
#include "../oem/libjcivbsnaviclient.h"   // OEM transport (libjcidbus + VBS_NAVI_*)
#include "dbus_wire.h"   // [LANES] raw D-Bus client for SetRecommLaneReq / tmc.NaviSignal
#include "lane_index.h"
#include "splim_util.h"

#include <cstring>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <time.h>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>

// [2026-06-13 #3] Defined in nav.cpp — flags the nav-side selection/emit state for reset on the
// next maneuver (msgrcv thread) so the HUD repaints when a route is re-started after a nav-off.
extern "C" void nav_request_reset(void);

using namespace hudlogic;

namespace {


// Well-known name we acquire on the service bus (libjcidbus registers it
// via dbus_bus_request_name). A novel name avoids colliding with the real
// com.jci.vbs.navi service (which we only send method calls to). MUST also
// differ from the AA shim's name "com.jci.aapa.hud": on a unit where BOTH the
// AA (jciAAPA) and CarPlay (jciCARPLAY) shims run, the 2nd process to request
// the SAME well-known name fails dbus_bus_request_name -> JCIDBUS_conn_connect
// returns 0 -> sender thread exits -> no HUD. So CarPlay uses its own name.
constexpr const char *kBusName = "com.jci.carplay.hud";

// MazdaIcon, kTurnIcons, roundabout_icon, map_distance_unit, NaviSnapshot: see hud_logic.h.

NaviSnapshot            g_snapshot   = {};
std::atomic<uint32_t>   g_seq{0};
std::condition_variable g_cv;
std::mutex              g_cv_mu;
std::atomic<bool>       g_active{false};        // sender pipeline live (setup done)
std::atomic<bool>       g_stop{false};          // stop requested
std::atomic<uint32_t>   g_splim_tick{0};        // [VN-PATCH] ticker -> wakes sender to re-poll splim + re-assert
std::atomic<bool>       g_have_guidance{false}; // [KEEPALIVE] route active -> re-assert HUD frame each tick
std::atomic<long>       g_last_nav{0};          // [NAV-END] unix sec of last nav msg; sender clears HUD if stale
std::atomic<bool>       g_clear_req{false};     // [NAV-END] in-app nav-off (TBT off, CarPlay still connected) -> blank maneuver, KEEP sign
std::atomic<bool>       g_fullclear_req{false}; // [NAV-END] session gone / phone unplugged (cp_deactive_cb) -> FULL wipe incl sign
// [BOOT-HUD 2026-12-12] Sender started at boot (before/without CarPlay) to show the speed-limit
// sign alone. While true, yield the HUD whenever native nav (NNG, map SD card) is running so we
// never fight it. Cleared once CarPlay arms (hud_send_start) -> normal CarPlay behaviour.
std::atomic<bool>       g_boot_mode{false};

// === OEM connection state =====================================
//
// The connection handle is created and owned by the sender thread for
// its whole lifetime. libjcidbus runs its OWN I/O worker thread, so —
// unlike the old dbus-c++ path — we run no event loop ourselves and
// have nothing polling a dead socket after a source switch.
void *g_conn = nullptr;

// HUD-present gate, fail-OPEN. Default false (= "not known absent" -> send).
// A one-shot VBS_NAVI_GetHUDStatus reply flips this true only on a no-HUD
// car. Fail-open means a lost/late reply never silences us for the drive
// (replaces the old synchronous probe + background re-probe). The cost is a
// few harmless frames on a no-HUD car until the reply lands.
std::atomic<bool> g_hud_absent{false};

pthread_t g_sender_thread       = 0;
bool      g_sender_thread_up    = false;
pthread_t g_splim_ticker_thread = 0;
bool      g_splim_ticker_up     = false;

// libjcidbus connection error callback (stored at conn+0x10 and invoked
// as cb(conn, closure) on connection-level errors). Must be non-NULL —
// the library dereferences and calls it. Trivial + non-throwing; with
// exit-on-disconnect disabled, a bus drop is no longer fatal.
extern "C" void hud_dbus_error_cb(void *conn, void *closure)
{
    (void)conn; (void)closure;
    LOGW("hud sender: libjcidbus signalled a service-bus connection error "
         "(non-fatal; exit-on-disconnect is off)");
}

// VBS_NAVI_GetHUDStatus async reply. ABI from the decompiled trampoline:
// cb(conn, status_byte, user). A zero status byte means no HUD installed.
extern "C" void hud_status_cb(void *conn, unsigned char status, void *user)
{
    (void)conn; (void)user;
    const bool absent = (status == 0);
    g_hud_absent.store(absent, std::memory_order_release);
    LOGI("hud sender: GetHUDStatus reply = %u (%s)",
         static_cast<unsigned>(status), absent ? "no HUD" : "HUD present");
}

// [VN-PATCH] Speed limit to paint, in km/h (0 = none / stale / implausible).
// [SPLIM-ENGINE] Primary source: the in-process engine (splim/splim_engine.cpp: LDS GPS ->
// map-match on /data_persist/splimd/vn_speed*.idx) — no file hand-off. It is "present" once a
// valid index was opened; it already returns 0 when disabled, GPS fix lost or data older than 8 s.
// No index installed -> engine not present -> 0 (no sign), except source=vietmap.
static uint16_t read_splim()
{
    return splim_engine_limit();
}

// ===== [LANES] Lane guide ===================================================================
// Lane bytes go out via a private raw D-Bus connection (core/dbus_wire, same wire bodies as
// tools/lanetest.c, verified on-car): com.jci.vbs.navi.SetRecommLaneReq (ay) 8 bytes, and once
// com.jci.vbs.navi.tmc.NaviSignal (y)=1. All of this runs on the sender thread only.
// Rules: lanes ALWAYS go out immediately after a Msg1+Msg2 pair (g_msg2_sent). With no CarPlay
// route we paint our own frame (lane mode: idle arrow from lane_idle_man + distance to the lane node, plus lane bars); with a CarPlay route we never touch
// its Msg1/Msg2, we only append lanes after them.
static long long mono_ms(void)
{
    // Raw syscall: libc clock_gettime lives in librt on the CMU's glibc (<2.17) -> avoid the dep.
    // Monotonic = immune to the CMU clock jumping from 01-01 to real time after boot.
    struct timespec ts;
    if (syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts) == 0)
        return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    return (long long)std::time(nullptr) * 1000;
}

static bool g_msg2_sent = false;   // a Msg2 went out this loop iteration (sender thread only)

static DbusConn  g_lane_bus       = { -1, 0, { nullptr, nullptr } };
static long long g_lane_bus_retry = 0;
static bool      g_lane_navisig   = false;
static uint8_t   g_lane_last[8]   = {0, 0, 0, 0, 0, 0, 0, 0};   // last bytes sent

static bool lane_nonzero(const uint8_t b[8])
{
    for (int i = 0; i < 8; i++) if (b[i]) return true;
    return false;
}

static void lane_bus_log(void *, const char *lvl, const char *msg)
{
    if (lvl[0] == 'E') LOGE("lanes: %s", msg); else LOGW("lanes: %s", msg);
}

static bool lane_bus_up()
{
    if (g_lane_bus.fd >= 0) return true;
    long long now = mono_ms();
    if (now < g_lane_bus_retry) return false;
    g_lane_bus_retry = now + 10000;   // retry at most every 10 s
    SplimLog lg; lg.fn = lane_bus_log; lg.ud = nullptr;
    dbus_conn_init(&g_lane_bus, lg);
    if (dbus_conn_open(&g_lane_bus, "/tmp/dbus_service_socket", 1) < 0) {
        dbus_conn_close(&g_lane_bus);
        return false;
    }
    LOGI("lanes: service bus connected");
    return true;
}

static bool lane_bus_call(const char *iface, const char *member, const char *sig,
                          const uint8_t *body, uint32_t blen)
{
    if (!lane_bus_up()) return false;
    uint8_t rb[64]; uint32_t rl = 0; char err[96];
    int r = dbus_call_sync(&g_lane_bus, "com.jci.vbs.navi", "/com/jci/vbs/navi", iface, member,
                           sig, body, blen, rb, sizeof rb, &rl, err, sizeof err);
    if (r == -1) { dbus_conn_close(&g_lane_bus); return false; }   // lost -> reconnect later
    if (r == -2) { LOGW("lanes: %s D-Bus error %s", member, err); return false; }
    return true;
}

static bool lane_send(const uint8_t b[8])
{
    uint8_t body[12] = {8, 0, 0, 0};       // (ay): u32 array length = 8, then 8 bytes
    std::memcpy(body + 4, b, 8);
    bool ok = lane_bus_call("com.jci.vbs.navi", "SetRecommLaneReq", "(ay)", body, sizeof body);
    if (ok) {
        if (std::memcmp(b, g_lane_last, 8) != 0)
            LOGI("lanes TX %u %u %u %u %u %u %u %u", b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
        std::memcpy(g_lane_last, b, 8);
    }
    return ok;
}

static void lane_navisig_once()
{
    if (g_lane_navisig) return;
    uint8_t v = 1;
    if (lane_bus_call("com.jci.vbs.navi.tmc", "NaviSignal", "y", &v, 1)) {
        g_lane_navisig = true;
        LOGI("lanes: NaviSignal=1 sent");
    }
}


// Bytes to show for hint `lh`. guid = CarPlay route active, m = the maneuver currently painted.
// *reason (static string) tells why/what was chosen; info gets a one-line description for the log.
static void lane_desired(bool guid, const NaviSnapshot &m, const LaneHint &lh, uint8_t out[8],
                         const char **reason, char *info, size_t infocap)
{
    lane_desired_calc(guid, m, lh, splim_engine_lanes_mode() == 2, out, reason, info, infocap);
}

// Log (only when the reason changes) why nothing / what is sent for an existing hint.
static const char *g_lane_logreason = "";
static void lane_log_reason(const char *reason, const char *info)
{
    if (strcmp(reason, g_lane_logreason) == 0) return;
    g_lane_logreason = reason;
    LOGI("lanes: %s %s", reason, info ? info : "");
}

// "Lanes wanted" stamp (splim_now_ms) for Auto Street/Lane: set every loop tick (~2 Hz ticker) while the
// desired lane frame has >=1 lane to paint; independent of hudnav_lanes_ready() and of Msg2 timing.
static std::atomic<long> g_lanes_wanted_ms(0);

// Called at the end of a loop iteration: if a Msg2 went out, append the lane frame.
// raw_hint = engine has a hint; ready = Auto Street/Lane layout allows painting.
static void lane_post(bool raw_hint, bool ready, bool lane_mode, const NaviSnapshot &painted, const LaneHint &lh)
{
    static long long wait_since = 0;
    static bool wait_logged = false;
    const bool guid = g_have_guidance.load(std::memory_order_relaxed);
    // Demo + CarPlay guidance: the node IS the next CarPlay maneuver (<=300 m); the 20 s timer is ignored.
    static LaneManDemo mdemo;
    static bool mdemo_init = false;
    LaneHint dh;
    const LaneHint *hp = &lh;
    const bool demo_guid = guid && splim_engine_lanes_mode() == 2;
    if (demo_guid) {
        if (!mdemo_init) { lane_mandemo_init(&mdemo, (uint32_t)mono_ms() ^ (uint32_t)time(nullptr)); mdemo_init = true; }
        uint32_t icon = snap_icon(painted);
        int man = icon ? lane_man_from_icon(icon) : -1;
        const int dmd = lane_dist_m(painted);
        raw_hint = lane_mandemo_step(&mdemo, man, (int)icon, dmd, &dh) != 0;
        if (raw_hint) hp = &dh;
        // Diagnose WHY the demo shows nothing (logged only on change).
        char dr[128];
        if (raw_hint) dr[0] = 0;
        else if (icon == 0)
            snprintf(dr, sizeof dr, "demo:no-maneuver ev=%u side=%u dd=%d du=%u", (unsigned)painted.turn_event,
                     (unsigned)painted.turn_side, (int)painted.distance_dec, (unsigned)painted.distance_unit);
        else if (man < 0)
            snprintf(dr, sizeof dr, "demo:no-lane-meaning icon=%u ev=%u side=%u dd=%d du=%u", (unsigned)icon,
                     (unsigned)painted.turn_event, (unsigned)painted.turn_side, (int)painted.distance_dec,
                     (unsigned)painted.distance_unit);
        else
            snprintf(dr, sizeof dr, "demo:>300m icon=%u man=%d mdist=%d dd=%d du=%u", (unsigned)icon, man, dmd,
                     (int)painted.distance_dec, (unsigned)painted.distance_unit);
        static char demo_last[128];
        if (strcmp(dr, demo_last) != 0) {
            snprintf(demo_last, sizeof demo_last, "%s", dr);
            if (dr[0]) LOGI("lanes: %s", dr);
        }
    } else if (mdemo_init) mdemo.have_layout = 0;
    const bool have_hint = raw_hint && ready;
    if (raw_hint && guid && !g_msg2_sent) {
        long long now = mono_ms();
        if (wait_since == 0) wait_since = now;
        else if (!wait_logged && now - wait_since > 3000) {
            wait_logged = true;
            LOGI("lanes: hint present during guidance but no Msg2 sent for >3s (node=%d lanes=%d)",
                 hp->distance_m, hp->lane_count);
        }
    }
    if (!raw_hint) { g_lane_logreason = ""; wait_since = 0; wait_logged = false; }
    if (raw_hint && !g_hud_absent.load(std::memory_order_acquire)) {
        uint8_t wb[8]; const char *wr = ""; char wi[256];
        lane_desired(guid, painted, *hp, wb, &wr, wi, sizeof wi);
        if (lane_nonzero(wb)) { long t = splim_now_ms(); g_lanes_wanted_ms.store(t ? t : 1, std::memory_order_release); }
    }
    if (!g_msg2_sent) return;
    wait_since = 0; wait_logged = false;
    g_msg2_sent = false;
    char info[256]; info[0] = 0;
    if (raw_hint) {
        snprintf(info, sizeof info, "guid=%d node=%d lanes=%d", guid ? 1 : 0, hp->distance_m, hp->lane_count);
        if (g_hud_absent.load(std::memory_order_acquire)) lane_log_reason("hud-absent", info);
        else if (!ready) lane_log_reason("lanes-not-ready(autostreet)", info);
    }
    if (g_hud_absent.load(std::memory_order_acquire)) return;
    uint8_t want[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    if (have_hint && (guid || lane_mode)) {
        const char *reason = "";
        lane_desired(guid, painted, *hp, want, &reason, info, sizeof info);
        lane_log_reason(reason, info);
    } else if (raw_hint && ready && !guid && !lane_mode) {
        lane_log_reason("no-guidance-no-lanemode", info);
    }
    bool nz = lane_nonzero(want);
    if (!nz && !lane_nonzero(g_lane_last)) return;
    if (nz) lane_navisig_once();
    lane_send(want);
}

// [BOOT-HUD] Is the native nav engine (NNG, only started by jcinavi when a map SD card is present)
// alive? /proc scan, cached ~3s so the 2Hz loop stays cheap.
static bool nng_running(void)
{
    static long long last_ms = -100000;
    static bool cached = false;
    long long now = mono_ms();
    if (now - last_ms < 3000 && now >= last_ms) return cached;
    last_ms = now;
    bool found = false;
    DIR *d = opendir("/proc");
    if (d) {
        struct dirent *e;
        while (!found && (e = readdir(d)) != nullptr) {
            char *end = nullptr;
            long pid = std::strtol(e->d_name, &end, 10);
            if (pid <= 0 || *end != '\0') continue;
            char path[64], buf[256];
            snprintf(path, sizeof(path), "/proc/%ld/cmdline", pid);
            int fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            ssize_t n = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (n <= 0) continue;
            buf[n] = '\0';   // argv[0] is the first NUL-terminated string
            if (std::strstr(buf, "jci-linux_imx6_volans-release")) found = true;
        }
        closedir(d);
    }
    if (found != cached)
        LOGI("hud: native nav (NNG) %s", found ? "running -> boot-mode sender yields HUD" : "not running");
    cached = found;
    return found;
}

// [BOOT-HUD] True -> this tick must not touch the HUD (boot mode + native nav owns it).
static bool boot_yield(void)
{
    return g_boot_mode.load(std::memory_order_relaxed) && nng_running();
}


// Snap vs prev -> which OEM HUD calls to make. The sender loop owns the prev/sync_bit state and
// threads them through. Returns false on a send error (logged); the periodic re-assert retries.
// Every sync_bit change makes the cluster re-page (blank for a few hundred ms, then redraw), so
// the sender coalesces noisy inputs: one re-page per real maneuver change, not per iOS jitter.
bool send_one(const NaviSnapshot &cur,
              const NaviSnapshot &prev,
              uint8_t            &sync_bit,
              uint16_t            splim,
              bool                splim_changed,
              bool                force)
{
    // HUD reported absent by GetHUDStatus — drain the snapshot but emit
    // nothing (producers keep updating it regardless).
    if (g_hud_absent.load(std::memory_order_acquire)) return true;

    // Any maneuver-field change (road, turn type/side/number) must still trigger a SEND so the
    // Msg1 maneuver block (icon/distance) repaints. This is the SEND gate, NOT the re-page gate.
    bool maneuver_changed = (std::strncmp(cur.road_name, prev.road_name,
                                          sizeof(cur.road_name)) != 0) ||
                            cur.turn_event  != prev.turn_event ||
                            cur.turn_side   != prev.turn_side  ||
                            cur.turn_number != prev.turn_number;
    // [2026-06-13 REAL-DRIVE REVERT of the BUILD-9 road-only sync gate] On a real drive the HUD
    // LAGGED: when the maneuver changed but the road name stayed the same/blank (consecutive turns,
    // road-less turns), the road-only sync_bit gate did NOT bump, so the cluster did NOT refresh and
    // held the OLD maneuver ("map đổi mà HUD không đổi" + arrow shows blank/stale). The sync_bit now
    // bumps on ANY maneuver change (maneuver_changed) so the cluster re-renders every time the turn
    // changes. Cost: the minor street re-page "nháy" on a maneuver change returns — but a
    // correct+prompt maneuver beats a smooth-but-stale one. (Pure distance ticks still don't bump.)
    bool distance_changed = maneuver_changed ||
                            cur.distance_dec  != prev.distance_dec  ||
                            cur.distance_unit != prev.distance_unit ||
                            cur.turn_angle    != prev.turn_angle;

    // [KEEPALIVE] `force` = periodic re-assert (re-send the same frame so the
    // cluster ECU doesn't age out the maneuver). Skip only if nothing changed
    // AND this is not a forced re-assert.
    if (!maneuver_changed && !distance_changed && !splim_changed && !force)
        return true;  // nothing to send = OK (not a failure)

    // Plain-C OEM wire structs (no dbus-c++ marshalling types).
    //   VbsNaviHudDisplay (uqyqyy): maneuver icon + distance + speed-limit.
    //   VbsNaviHudMsg2    (sy):     street-name strip.
    VbsNaviHudDisplay disp = {};
    VbsNaviHudMsg2    msg2 = {};
    std::string       road;   // owns the bytes msg2.guidancePointName points at

    // [MIRROR NATIVE — verified by decompile RE of thUpdateGuidanceChangeToHUD]
    // Native re-sends Msg1 (SetHUDDisplayMsgReq) AND Msg2 (SetHUD_Display_Msg2) as an
    // INSEPARABLE PAIR, UNCONDITIONALLY, on every guidance push — Msg2 is NEVER gated on
    // road-name change and is NEVER sent without Msg1. So we COUPLE Msg2 to Msg1: build+send
    // the street strip on the SAME condition as the maneuver frame (distance_changed ||
    // splim_changed || force), NOT only on a road-name change. This stops the street strip aging
    // out on the cluster between turns ("tên đường lúc hiện lúc không") and keeps the whole
    // TBT alive while driving straight (a distance-only push used to send Msg1 ALONE).
    if (distance_changed || splim_changed || force) {
        // sync_bit (cluster refresh hint) bumps on ANY maneuver change (road OR turn type/side/
        // number) — NOT on distance-only refreshes / keep-alives (those keep the same sync_bit).
        // This forces the cluster to re-render whenever the turn changes (fixes the real-drive
        // "HUD didn't update / blank arrow" lag).
        if (maneuver_changed) {
            // Per reference: bump 1..7 cyclically. The HUD treats a sync_bit
            // change as a hint to refresh the street-name page.
            sync_bit = static_cast<uint8_t>((sync_bit % 7) + 1);
            LOGI("hud: re-page sync=%u (maneuver ev %u->%u side %u->%u road \"%.24s\"->\"%.24s\")",
                 (unsigned)sync_bit, (unsigned)prev.turn_event, (unsigned)cur.turn_event,
                 (unsigned)prev.turn_side, (unsigned)cur.turn_side, prev.road_name, cur.road_name);
        }

        // [VN-PATCH] Normalize Vietnamese 3-byte UTF-8 to 2-byte equivalents
        // the HUD font can render. E.g. "về hướng" -> "vê hương".
        char hud_name[sizeof(cur.road_name)];
        normalize_vn(cur.road_name, hud_name, sizeof(hud_name));
        road = hud_name;
        // [VN-PATCH] An EMPTY road-name makes the Mazda HUD cluster ECU render
        // GARBAGE (uninitialised font memory) in the street slot. VietMap never
        // populates the AA Step.road field (Step.Builder hard-codes road=null),
        // so emit a single space -> HUD draws a clean blank slot, not garbage.
        if (road.empty()) road = " ";
        msg2.guidancePointName = road.c_str();
        msg2.syncBit           = sync_bit;
    }

    if (distance_changed || splim_changed || force) {
        // Msg1 field computation is pure: see build_msg1 (hud_logic.cpp).
        const Msg1Fields m1 = build_msg1(cur, splim,
            splim && splim_engine_overspeed(), (g_splim_tick.load(std::memory_order_relaxed) & 1u) != 0);
        uint32_t icon = m1.icon;

#ifdef DEBUG
        // Debug aid: when our mapping produced no glyph, hijack the street
        // strip to show the raw codes so an observer can record + extend the
        // table later. Stripped in release builds.
        char dbg_label[33];
        if (icon == 0 && cur.turn_event != 0) {   // blank frame (turn_event 0) never hijacks
            snprintf(dbg_label, sizeof(dbg_label), "EV=%u S=%u A=%d",
                     static_cast<unsigned>(cur.turn_event),
                     static_cast<unsigned>(cur.turn_side),
                     static_cast<int>(cur.turn_angle));
            // The dbg_label tracks the raw turn fields, so re-page when it changes even
            // though the maneuver fields did not already trigger a bump above.
            if (!maneuver_changed) {
                sync_bit = static_cast<uint8_t>((sync_bit % 7) + 1);
            }
            road = dbg_label;
            msg2.guidancePointName = road.c_str();
            msg2.syncBit           = sync_bit;
            icon = MazdaIcon::HUD_STRAIGHT;
            // Msg2 is sent below on (distance_changed || splim_changed || force), already true here.
        }
#endif

        disp.nextManeuverInfo  = icon;
        disp.distanceValue     = m1.distanceValue;
        disp.distanceUnit      = m1.distanceUnit;
        disp.displaySpeedLimit = m1.displaySpeedLimit;                   // [VN-PATCH] km/h
        disp.displaySpeedUnit  = m1.displaySpeedUnit;                    // [VN-PATCH] 1=km/h, 0=none
        disp.text_ID3          = sync_bit;
    }

    if (distance_changed || splim_changed || force) {
        // [CPHUD-LOG] Always-on: every REAL change (not the 2Hz keepalive re-assert), plus one
        // keepalive frame every ~30s as a heartbeat, so a drive log shows exactly what the HUD got.
        static time_t s_last_hb = 0;
        time_t now = std::time(nullptr);
        // Log real changes only: a blinking (inferred) limit flips splim 50<->0 every second, which
        // used to log 1 line/s and rotate the useful history out. hb every 30s still shows splim.
        static uint16_t s_last_nz_splim = 0;
        bool splim_news = splim != 0 && splim != s_last_nz_splim;
        if (splim != 0) s_last_nz_splim = splim;
        if ((!force && (distance_changed || splim_news)) || (force && now - s_last_hb >= 30)) {
            if (force) s_last_hb = now;
            LOGI("hud TX%s icon=%u dist=%u unit=%u splim=%u sync=%u road=\"%s\"",
                 force ? "(hb)" : "",
                 static_cast<unsigned>(disp.nextManeuverInfo),
                 static_cast<unsigned>(disp.distanceValue),
                 static_cast<unsigned>(disp.distanceUnit),
                 static_cast<unsigned>(disp.displaySpeedLimit),
                 static_cast<unsigned>(disp.text_ID3), road.c_str());
        }
        LOGV("hud_send: SetHUDDisplayMsgReq icon=%u dist=%u unit=%u splim=%u sync=%u",
             static_cast<unsigned>(disp.nextManeuverInfo),
             static_cast<unsigned>(disp.distanceValue),
             static_cast<unsigned>(disp.distanceUnit),
             static_cast<unsigned>(disp.displaySpeedLimit),
             static_cast<unsigned>(disp.text_ID3));
        int rc = VBS_NAVI_SetHUDDisplayMsgReq(g_conn, &disp, nullptr, nullptr, nullptr);
        if (rc != 0) { LOGE("hud_send: SetHUDDisplayMsgReq failed rc=%d", rc); return false; }
    }
    if (distance_changed || splim_changed || force) {   // [MIRROR NATIVE] Msg2 ALWAYS paired with Msg1, every push
        LOGV("hud_send: SetHUD_Display_Msg2 road=\"%s\" sync=%u",
             road.c_str(), static_cast<unsigned>(msg2.syncBit));
        int rc = VBS_NAVI_TMC_SetHUD_Display_Msg2(g_conn, &msg2, nullptr, nullptr, nullptr);
        if (rc != 0) { LOGE("hud_send: SetHUD_Display_Msg2 failed rc=%d", rc); return false; }
        g_msg2_sent = true;   // [LANES] lanes follow right after this Msg2
    }
    return true;
}

// Push a blank maneuver frame + blank street strip to WIPE the HUD (startup clear and full wipe
// on session end; the cluster ECU keeps the last frame across a cold boot / source switch and we
// never get a teardown to undo it). Returns false on a send error so the caller can retry next
// tick. Bumps sync_bit so the cluster re-pages the strip.
bool send_clear(uint8_t &sync_bit)
{
    if (g_conn == nullptr) return false;
    if (g_hud_absent.load(std::memory_order_acquire)) return true;   // no HUD -> nothing to wipe

    VbsNaviHudDisplay disp = {};                 // all-zero -> blank maneuver/distance/splim
    int rc = VBS_NAVI_SetHUDDisplayMsgReq(g_conn, &disp, nullptr, nullptr, nullptr);
    if (rc != 0) { LOGE("hud_send: clear Msg1 failed rc=%d", rc); return false; }

    sync_bit = static_cast<uint8_t>((sync_bit % 7) + 1);   // bump -> cluster re-pages the strip
    VbsNaviHudMsg2 msg2 = {};
    const char *blank = " ";                     // empty -> ECU draws garbage; a space = clean blank
    msg2.guidancePointName = blank;
    msg2.syncBit           = sync_bit;
    rc = VBS_NAVI_TMC_SetHUD_Display_Msg2(g_conn, &msg2, nullptr, nullptr, nullptr);
    if (rc != 0) { LOGE("hud_send: clear Msg2 failed rc=%d", rc); return false; }
    g_msg2_sent = true;   // [LANES] zero lanes follow the wipe

    LOGI("hud_send: HUD cleared (blank maneuver + street)");
    return true;
}

// Bring up the OEM service-bus connection. Runs ON the sender thread so
// session start stays cheap. Creates+connects the libjcidbus connection
// (which disables exit-on-disconnect), starts its worker, fires a one-shot
// fail-open HUD-presence probe. Returns true once the connection is up.
bool sender_setup()
{
    if (g_stop.load(std::memory_order_relaxed)) return false;

    g_conn = JCIDBUS_conn_create(reinterpret_cast<void *>(&hud_dbus_error_cb), 0);
    if (g_conn == nullptr) {
        LOGC("hud sender: JCIDBUS_conn_create failed (OEM symbols unavailable?) "
             "— no HUD this session");
        return false;
    }

    LOGD("hud sender: connecting to service bus as %s", kBusName);
    if (JCIDBUS_conn_connect(g_conn, kBusName, kJciServiceBus, nullptr) == 0) {
        LOGE("hud sender: JCIDBUS_conn_connect failed — no HUD this session");
        JCIDBUS_conn_free(g_conn);
        g_conn = nullptr;
        return false;
    }

    JCIDBUS_worker_start(g_conn);
    LOGI("hud sender: service bus connected, worker started");

    if (g_stop.load(std::memory_order_relaxed)) return false;

    VBS_NAVI_GetHUDStatus(g_conn, reinterpret_cast<void *>(&hud_status_cb), nullptr);
    LOGD("hud sender: HUD-status probe sent (sending enabled, fail-open)");
    return true;
}

// Clear the HUD and release the OEM connection. Runs on the sender thread as
// it winds down (it owns the connection). Safe when setup never completed
// (NULL g_conn skips everything). CLEAN teardown — the thing the old dbus-c++
// dispatcher never did (it was left polling a dead socket). No leak needed.
void sender_teardown()
{
    if (g_conn == nullptr) return;

    if (lane_nonzero(g_lane_last)) { uint8_t z[8] = {0, 0, 0, 0, 0, 0, 0, 0}; lane_send(z); }
    dbus_conn_close(&g_lane_bus);
    if (!g_hud_absent.load(std::memory_order_acquire)) {
        VbsNaviHudDisplay clear = {};   // all fields zero -> blank the HUD
        int rc = VBS_NAVI_SetHUDDisplayMsgReq(g_conn, &clear, nullptr, nullptr, nullptr);
        if (rc != 0) LOGE("hud sender: clear-frame send failed rc=%d", rc);
        else         LOGD("hud sender: sent HUD clear frame");
        usleep(50 * 1000);   // let the worker flush the clear before we stop it
    }

    JCIDBUS_worker_stop(g_conn);
    JCIDBUS_conn_disconnect(g_conn);
    JCIDBUS_conn_free(g_conn);
    g_conn = nullptr;
    LOGD("hud sender: worker stopped, connection freed");
}

// [VN-PATCH] ~2Hz ticker: nudges the sender to re-read the speed limit (engine / legacy file) and
// re-assert the HUD frame even when the AA snapshot is static. Uses usleep()
// (libc, relative) + a plain cv notify — deliberately NOT
// condition_variable::wait_for, whose std::chrono dependency needs
// GLIBCXX_3.4.19, a libstdc++ symbol the CMU's older libstdc++ lacks.
void *splim_ticker_main(void *)
{
    while (!g_stop.load(std::memory_order_relaxed)) {
        usleep(500 * 1000);   // ~2Hz native cadence
        g_splim_tick.fetch_add(1, std::memory_order_relaxed);
        g_cv.notify_one();
    }
    return nullptr;
}

// ---- sender loop (sender thread only) ----------------------------------------------------------

// Per-thread loop state, owned by sender_main's stack.
struct SenderState {
    NaviSnapshot prev;              // last frame painted
    uint8_t      sync_bit;
    uint32_t     last_processed;    // g_seq value already consumed
    uint16_t     prev_splim;
    uint32_t     last_tick;
    bool         was_lane_mode;     // [LANES] previous iteration painted our own lane frame
    bool         was_vm_nav_mode;   // previous iteration painted Vietmap BLE nav frame
};


// Nav-off clear debounce. Static in sender_main (survives a sender restart, as before).
struct ClearState {
    long long ms;
};

// [LANES] Per-iteration lane context.
struct LaneCtx {
    LaneHint     hint;
    NaviSnapshot snap;    // idle frame: arrow (lane_idle_man) + distance to lane node
    bool         raw;     // engine has a hint
    bool         ready;   // Auto Street/Lane layout allows painting
    bool         mode;    // lane mode: paint our own frame
};

// Seqlock read of g_snapshot. Consistent iff seq is even before AND after the memcpy AND they
// match. Retry on tear. Returns the sequence the copy was taken at.
static uint32_t snapshot_read(NaviSnapshot &snap)
{
    uint32_t s1, s2;
    for (;;) {
        s1 = g_seq.load(std::memory_order_acquire);
        if (s1 & 1u) { sched_yield(); continue; }
        std::memcpy(&snap, &g_snapshot, sizeof(snap));
        std::atomic_thread_fence(std::memory_order_acquire);
        s2 = g_seq.load(std::memory_order_relaxed);
        if (s1 == s2) break;
    }
    return s2;
}

// Predicated wait — wake on stop, a snapshot change, or a splim ticker tick. Plain wait()
// (no timeout/clock): wait_for would pull std::chrono::steady_clock::now@GLIBCXX_3.4.19.
static void wait_for_wake(SenderState &st)
{
    st.last_tick = g_splim_tick.load(std::memory_order_relaxed);
    std::unique_lock<std::mutex> lk(g_cv_mu);
    g_cv.wait(lk, [&]() {
        return g_stop.load(std::memory_order_relaxed) ||
               g_seq.load(std::memory_order_acquire) != st.last_processed ||
               g_splim_tick.load(std::memory_order_relaxed) != st.last_tick;
    });
}

static bool clear_pending()
{
    return g_clear_req.load(std::memory_order_relaxed) ||
           g_fullclear_req.load(std::memory_order_relaxed);
}

// Vietmap BLE nav frame, only with no CarPlay route and no clear pending.
static bool vm_nav_select(bool guid_now, NaviSnapshot *vmSnap)
{
    VmhudNav vm_nav = {};
    if (!guid_now && !clear_pending()) {
        if (vmhud_rx_get_nav(&vm_nav))
            return vm_build_snap(vm_nav, vmSnap);
    }
    return false;
}

// [LANES] Lane hint from the engine. Lane mode (idle arrow + distance + lane bars) only with NO CarPlay
// route and no clear pending; with a route we only append lanes after CarPlay's Msg2.
static void lane_prepare(SenderState &st, bool guid_now, LaneCtx &lc)
{
    // Auto Street/Lane: after the layout switch to 3 is written, wait ~1 s before painting lanes.
    lc.raw = lane_engine_get(&lc.hint);
    lc.ready = hudnav_lanes_ready();
    const bool lane_hint = lc.raw && lc.ready;
    if (lane_hint && !guid_now && !clear_pending()) {
        LaneIdleFrame f;
        if (lane_idle_frame(&lc.hint, &f)) {
            lc.mode = true;
            lc.snap = {};
            lc.snap.turn_event = f.turn_event;
            lc.snap.turn_side = f.turn_side;
            lc.snap.distance_unit = f.distance_unit;
            lc.snap.distance_dec = f.distance_dec;
        }
    }
    if (st.was_lane_mode && guid_now) {
        // CarPlay guidance took over: no lane remnants -> zero lanes first, forget our frame so
        // the first CarPlay frame paints immediately (no settle hold against our idle frame).
        if (lane_nonzero(g_lane_last)) { uint8_t z[8] = {0, 0, 0, 0, 0, 0, 0, 0}; lane_send(z); }
        st.prev = {};
        st.was_lane_mode = false;
    }
    // lc.mode: lc.snap = idle arrow + distance (lane_idle_frame); lane bars (SetRecommLaneReq) go after Msg2.
}

// [ANTI-FLICKER SETTLE] logic lives in hud_logic.cpp (settle_decide, clock injected).
static bool settle_hold(SettleState &ss, const NaviSnapshot &cur, const NaviSnapshot &prev)
{
    return settle_decide(ss, cur, prev, mono_ms());
}


// Re-assert the last frame (+ current limit).
static void reassert_frame(SenderState &st, uint16_t splim, bool splim_changed)
{
    send_one(st.prev, st.prev, st.sync_bit, splim, splim_changed, /*force=*/true);
}

// Decide what to paint this iteration and send it: settle hold / new frame / keepalive.
static void paint_frame(SenderState &st, SettleState &ss, const NaviSnapshot &cur,
                        uint32_t s2, uint16_t splim, bool lane_mode, bool vm_nav_mode)
{
    const bool splim_changed = (splim != st.prev_splim);
    const bool hold = settle_hold(ss, cur, st.prev);
    const NaviSnapshot &prev = st.prev;

    if (hold) {
        st.last_processed = s2;   // consumed; re-evaluated on the next 2Hz tick via `pend`
        reassert_frame(st, splim, splim_changed);
        st.prev_splim = splim;
        return;
    }

    const bool lane_diff = lane_diff_pred(lane_mode, st.was_lane_mode, cur, prev);
    const bool vm_diff = vm_diff_pred(vm_nav_mode, st.was_vm_nav_mode, cur, prev);

    if (s2 != st.last_processed || splim_changed || ss.pend || lane_diff || vm_diff) {
        ss.pend = false;
        send_one(cur, st.prev, st.sync_bit, splim, splim_changed, /*force=*/false);
        st.prev = cur;
        st.prev_splim = splim;
        st.last_processed = s2;
    } else if (g_have_guidance.load(std::memory_order_relaxed) || st.prev_splim != 0 ||
               lane_mode || st.was_lane_mode || vm_nav_mode) {
        // [KEEPALIVE] Ticker woke us with no change -> re-assert the last frame so the cluster
        // ECU doesn't age out the maneuver OR the speed-limit (native re-asserts ~2Hz).
        reassert_frame(st, splim, false);
    }
}

// After a completed clear: no route, our frame forgotten, limit state set to `splim_now`.
static void clear_done(SenderState &st, const NaviSnapshot &prev_new, uint16_t splim_now)
{
    g_have_guidance.store(false, std::memory_order_relaxed);
    st.prev       = prev_new;
    st.prev_splim = splim_now;
    st.last_processed = g_seq.load(std::memory_order_acquire);
    nav_request_reset();   // so a re-started route re-emits even stationary/same-route
}

// [NAV-END] Two clear intents from the OEM CarPlay HMI cbs (devmgr_shim; the cbs only set the
// flag + wake us, the wipe happens HERE so the seqlock snapshot keeps a single writer):
//   g_fullclear_req (cp_deactive_cb = session gone / phone UNPLUGGED) -> wipe EVERYTHING incl
//     the speed-limit sign.
//   g_clear_req     (cp_tbt_entity_cb = TBT off but CarPlay STILL connected = in-app nav-end)
//     -> blank ONLY the maneuver and KEEP the live sign; no prev_splim reset -> the keepalive
//     sustains blank-maneuver+sign with NO flash. Falls back to full clear if no limit.
// Neither fires on a mere stop (entity stays CARPLAY), so a paused nav stream never wipes the HUD.
static void handle_clears(SenderState &st, ClearState &cs, uint16_t splim,
                          const NaviSnapshot &blankSnap)
{
    bool full_req = g_fullclear_req.exchange(false, std::memory_order_relaxed);
    // [ANTI-FLICKER] TBT entity can drop to NONE and come straight back (reroute / iOS
    // hand-over): only blank the maneuver if it STAYS off for kClearDelayMs.
    // hud_cancel_clear() (entity back to CARPLAY) withdraws a pending request.
    static const long long kClearDelayMs = 1500;
    bool nav_req = false;
    if (g_clear_req.load(std::memory_order_relaxed)) {
        long long now_c = mono_ms();
        if (cs.ms == 0 || now_c < cs.ms) cs.ms = now_c;
        if (now_c - cs.ms >= kClearDelayMs) {
            nav_req = g_clear_req.exchange(false, std::memory_order_relaxed);
            cs.ms = 0;
        }
    } else {
        cs.ms = 0;
    }
    if (full_req) {
        LOGI("hud: CarPlay session gone -> full HUD wipe (incl sign)");
        if (send_clear(st.sync_bit)) clear_done(st, blankSnap, 0);
    } else if (nav_req) {
        LOGI("hud: CarPlay TBT off (still connected) -> maneuver off, keep sign");
        if (splim > 0) {
            if (send_one(blankSnap, st.prev, st.sync_bit, splim, /*splim_changed=*/true, /*force=*/true))
                clear_done(st, blankSnap, splim);
        } else if (send_clear(st.sync_bit)) {
            clear_done(st, blankSnap, 0);
        }
    }
}

// One loop iteration (everything between wakeups).
static void sender_iteration(SenderState &st, SettleState &ss, ClearState &cs)
{
    NaviSnapshot snap;
    const uint32_t s2 = snapshot_read(snap);

    // [BOOT-HUD] Native nav owns the HUD (boot mode, no CarPlay yet): send nothing, forget our
    // frame so we repaint from scratch once NNG is gone, and drop any pending clear.
    if (boot_yield()) {
        st.prev = {};
        st.prev_splim = 0;
        st.was_vm_nav_mode = false;
        st.last_processed = s2;
        g_clear_req.store(false, std::memory_order_relaxed);
        g_fullclear_req.store(false, std::memory_order_relaxed);
        wait_for_wake(st);
        return;
    }

    const bool guid_now = g_have_guidance.load(std::memory_order_relaxed);
    NaviSnapshot vmSnap = {};
    const bool vm_nav_mode = vm_nav_select(guid_now, &vmSnap);

    LaneCtx lc = {};
    lane_prepare(st, guid_now, lc);

    const uint16_t splim = read_splim();

    // With no live route of ours, paint a BLANK maneuver (or idle-lane/Vietmap frame), never the STALE
    // g_snapshot: at in-app nav-end the phone keeps sending the limit, so painting `snap` would
    // leave the old maneuver lingering. Sender-local: g_snapshot stays single-writer.
    const NaviSnapshot blankSnap = {};
    const NaviSnapshot &idleSnap = lc.mode ? lc.snap : blankSnap;
    const NaviSnapshot &curSnap = guid_now ? snap : (vm_nav_mode ? vmSnap : idleSnap);

    paint_frame(st, ss, curSnap, s2, splim, lc.mode, vm_nav_mode);
    handle_clears(st, cs, splim, blankSnap);

    // [LANES] lanes right after the Msg2 that went out this iteration (CarPlay's or ours).
    lane_post(lc.raw, lc.ready, lc.mode, st.prev, lc.hint);
    st.was_lane_mode = lc.mode;
    st.was_vm_nav_mode = vm_nav_mode;

    // A send error (rc!=0) is logged inside send_one; we do NOT reconnect. libjcidbus keeps
    // exit-on-disconnect off and the periodic re-assert re-sends once the service bus recovers.
    wait_for_wake(st);
}

void *sender_main(void *)
{
    // All D-Bus bring-up on this thread -> session start is never blocked.
    // [BOOT-HUD] At boot the service bus may not be ready yet -> retry every 3s instead of exiting
    // (an exited thread would leave g_sender_thread_up set and block the CarPlay start too).
    for (int attempt = 1; !sender_setup(); ++attempt) {
        sender_teardown();
        if (g_stop.load(std::memory_order_relaxed)) {
            LOGD("hud sender: stop requested during setup; thread exiting");
            return nullptr;
        }
        if (attempt == 1 || attempt % 20 == 0)
            LOGW("hud sender: setup failed (attempt %d) -> retry in 3s", attempt);
        sleep(3);
    }
    g_active.store(true, std::memory_order_release);
    LOGI("hud sender: HUD plumbing ready (OEM transport)");

    // Start the ~2Hz splim/keep-alive ticker now the pipeline is live.
    if (pthread_create(&g_splim_ticker_thread, nullptr, splim_ticker_main, nullptr) == 0) {
        g_splim_ticker_up = true;
    } else {
        LOGC("hud sender: failed to spawn splim ticker (HUD still works on CarPlay changes)");
    }

    SenderState st = {};
    static SettleState settle = {};
    static ClearState  clr = {};

    // [NAV-END] Fresh bring-up: if no route is active, wipe any maneuver the cluster ECU
    // retained from a previous session / cold boot (we get no teardown across a power cycle
    // or a source switch). A live route (intra-process resume) leaves g_have_guidance set,
    // so this skips and the snapshot paints normally.
    if (!g_have_guidance.load(std::memory_order_relaxed) && !boot_yield()) {
        if (send_clear(st.sync_bit))
            LOGI("hud sender: startup HUD clear (no active route)");
    }

    while (!g_stop.load(std::memory_order_relaxed)) {
      try {  // [STABILITY] no exception may escape this thread (std::terminate -> SIGABRT -> reboot)
        sender_iteration(st, settle, clr);
      } catch (...) {
        // Swallow everything: a thrown exception escaping this thread aborts jciCARPLAY
        // (-> reboot). Log, brief back-off, keep looping.
        LOGE("hud: sender loop exception swallowed — continuing (no thread escape)");
        usleep(200 * 1000);
      }
    }

    // Wind down: stop producers from mattering, join the ticker, clear + free.
    g_active.store(false, std::memory_order_release);
    if (g_splim_ticker_up) {
        pthread_join(g_splim_ticker_thread, nullptr);
        g_splim_ticker_up     = false;
        g_splim_ticker_thread = 0;
    }
    sender_teardown();
    LOGD("hud sender: thread exiting cleanly");
    return nullptr;
}

// Seqlock write helpers used by hud_on_* below.
inline void seqlock_begin() { g_seq.fetch_add(1, std::memory_order_acq_rel); }
inline void seqlock_end()   { g_seq.fetch_add(1, std::memory_order_acq_rel);
                              g_cv.notify_one(); }

} // namespace

bool hud_lanes_wanted(long now_ms)
{
    long t = g_lanes_wanted_ms.load(std::memory_order_acquire);
    return t != 0 && now_ms - t >= 0 && now_ms - t <= 1500;
}

// === Lifecycle (called from lifecycle.cpp PLT shims) ==========

static std::mutex g_start_mu;   // [BOOT-HUD] boot thread and arm_navi may race to start

static void hud_send_start_locked(void)
{
    if (g_sender_thread_up) {
        LOGD("hud_send_start: already running");
        return;
    }
    // Keep session start cheap: spawn the sender thread and return
    // immediately. ALL D-Bus work (connect, HUD-presence probe, bus attach)
    // happens on that thread (sender_setup). If the HUD is absent the thread
    // just keeps draining snapshots with sends gated off.
    g_stop.store(false, std::memory_order_release);
    g_active.store(false, std::memory_order_release);

    if (pthread_create(&g_sender_thread, nullptr, sender_main, nullptr) != 0) {
        LOGC("hud_send_start: failed to spawn sender thread");
        return;
    }
    g_sender_thread_up = true;
    LOGI("hud_send_start: sender thread spawned (OEM D-Bus setup deferred to thread)");
}

// Called when CarPlay arms (devmgr_shim arm_navi): leave boot mode, start if not yet running.
void hud_send_start(void)
{
    std::lock_guard<std::mutex> lk(g_start_mu);
    if (g_boot_mode.exchange(false, std::memory_order_relaxed))
        LOGI("hud: CarPlay armed -> leaving boot mode (sender already running)");
    hud_send_start_locked();
}

// [BOOT-HUD] Called from main.cpp ~15s after load, without CarPlay: show the speed-limit sign
// alone (blank maneuver). No-op if CarPlay already started the sender.
void hud_send_start_boot(void)
{
    std::lock_guard<std::mutex> lk(g_start_mu);
    if (g_sender_thread_up) return;
    g_boot_mode.store(true, std::memory_order_relaxed);
    LOGI("hud: boot mode -> starting sender for speed-limit sign without CarPlay");
    hud_send_start_locked();
}

void hud_send_stop(void)
{
    if (!g_sender_thread_up) return;

    // Signal stop + wake the sender from its cv wait. The sender thread sends
    // the HUD clear frame and releases the D-Bus client itself on its way out
    // (sender_teardown), and joins the ticker — so here we only signal + join.
    g_stop.store(true, std::memory_order_release);
    g_have_guidance.store(false, std::memory_order_relaxed);
    g_cv.notify_all();

    pthread_join(g_sender_thread, nullptr);
    g_sender_thread_up = false;
    g_sender_thread    = 0;
    g_active.store(false, std::memory_order_release);
    LOGI("hud_send_stop: sender thread stopped, OEM D-Bus released");
}

// [NAV-END] Request an immediate HUD wipe. Called from the OEM CarPlay TBT-status callback
// (devmgr_shim cp_*_cb, running on the HMI D-Bus worker thread) when CarPlay nav goes inactive
// (TurnByTurnEntity != CARPLAY, or session deactivated). Cross-thread safe: it ONLY sets an
// atomic flag and wakes the sender; the sender does the actual send_clear on its own thread, so
// there is never a second writer to the seqlock-protected snapshot.
void hud_request_clear(void)
{
    g_clear_req.store(true, std::memory_order_relaxed);
    g_cv.notify_one();
}

void hud_cancel_clear(void)
{
    if (g_clear_req.exchange(false, std::memory_order_relaxed))
        LOGI("hud: TBT back to CarPlay before clear delay -> clear cancelled (no flicker)");
}

void hud_request_fullclear(void)
{
    g_fullclear_req.store(true, std::memory_order_relaxed);
    g_cv.notify_one();
}

// === Producer side (runs on the SDK callback thread) ==========

void hud_on_status(uint32_t status)
{
    // [RESUME-FIX] Always keep g_snapshot current (no g_active gate) so a
    // late-starting sender replays the live maneuver on HUD bring-up after a
    // mid-nav power-cycle.
    if (status != 1u) {
        g_have_guidance.store(false, std::memory_order_relaxed);  // [KEEPALIVE] route ended
        seqlock_begin();
        std::memset(&g_snapshot, 0, sizeof(g_snapshot));
        seqlock_end();
    } else {
        g_have_guidance.store(true, std::memory_order_relaxed);   // [KEEPALIVE] route active
        g_cv.notify_one();   // wake sender to re-evaluate promptly on route start
    }
}

void hud_on_next_turn(const char *road_name,
                      uint32_t    turn_side,
                      uint32_t    turn_event,
                      int32_t     turn_angle,
                      int32_t     turn_number)
{
    seqlock_begin();
    if (road_name) {
        // [VN-PATCH] Smart UTF-8 truncation: don't cut mid multi-byte sequence
        // (VN diacritic chars are 2-3 bytes; a mid-sequence cut -> invalid UTF-8).
        const size_t max = sizeof(g_snapshot.road_name) - 1;
        size_t n = strnlen(road_name, max + 1);
        if (n > max) {
            n = max;
            while (n > 0 &&
                   (static_cast<unsigned char>(road_name[n]) & 0xC0) == 0x80) {
                n--;
            }
        }
        std::memcpy(g_snapshot.road_name, road_name, n);
        g_snapshot.road_name[n] = '\0';
    } else {
        g_snapshot.road_name[0] = '\0';
    }
    g_snapshot.turn_side   = turn_side;
    g_snapshot.turn_event  = turn_event;
    g_snapshot.turn_angle  = turn_angle;
    g_snapshot.turn_number = turn_number;
    seqlock_end();
    g_have_guidance.store(true, std::memory_order_relaxed);  // [KEEPALIVE] maneuver live
    g_last_nav.store((long)std::time(nullptr), std::memory_order_relaxed);  // [NAV-END]
}

void hud_on_distance(int32_t  /*distance_meters*/,
                     int32_t  time_until_seconds,
                     int32_t  display_distance,
                     uint32_t display_distance_unit)
{
    seqlock_begin();
    g_snapshot.distance_dec  = display_distance / 100;   // raw*1000 (proto) -> raw*10 (HUD)
    g_snapshot.distance_unit = map_distance_unit(display_distance_unit);
    g_snapshot.time_until    = time_until_seconds;
    g_last_nav.store((long)std::time(nullptr), std::memory_order_relaxed);  // [NAV-END]
    seqlock_end();
}
