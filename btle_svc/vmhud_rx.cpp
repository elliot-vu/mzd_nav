// SPDX-License-Identifier: AGPL-3.0-or-later
//
// Vietmap BLE HUD UDP receiver (btle_svc). See vmhud_rx.h.
//
// Device constraints: std::atomic + pthread only, no std::chrono; time via splim_now_ms().
// Bound to loopback only; every datagram is strictly validated; garbage is ignored.

#include "vmhud_rx.h"
#include "vmhud_logic.h"
#include "vm_logic.h"
#include "splim_pack.h"
#include "bt_log.h"
#include "h50_lanes.h"

#include "splim_util.h"

#include <arpa/inet.h>
#include <atomic>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef BT_UDP_PORT
#define BT_UDP_PORT 47654   // libbtle_shim.so (in bds) -> btle_svc; host tests override with -DBT_UDP_PORT
#endif

namespace {

const int  kPort      = BT_UDP_PORT;
const size_t kMaxLen  = VMHUD_MAX_LEN;   // datagram must be < this

std::atomic<int>  g_started(0);
std::atomic<int>  g_active(0);
std::atomic<long> g_last_ble_ms(0);   // 0 = never / link down
std::atomic<int>  g_link(0);
std::atomic<uint32_t> g_lim(0);       // packed limit (splim_pack_value), 0 = none

pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
VmhudNav        g_nav = {0, 0, 0xFFFFFFFFu, "", 0, {}};   // guarded by g_mu
bool            g_lg_nav = false;
char            g_lg_street[160] = "";
bool            g_lg_dist_active = false;

void handle(const char *buf, size_t len)
{
    VmhudMsg m;
    if (!vmhud_parse_msg(buf, len, &m)) return;
    long now = splim_now_ms();
    if (m.link == 1) {
        if (now == 0) now = 1;
        g_last_ble_ms.store(now);
        if (g_link.exchange(1) == 0) LOGI("vmhud: BLE link up");
        g_lim.store(splim_pack_value(splim_clamp_external(static_cast<int>(m.lim)), now), std::memory_order_release);
        pthread_mutex_lock(&g_mu);
        g_nav.valid = 1;
        g_nav.icon  = m.icon_ok ? static_cast<int>(m.icon) : 0;
        g_nav.ndist = m.ndist;
        memcpy(g_nav.street, m.street, sizeof g_nav.street);
        memcpy(g_nav.lanes, m.lanes, sizeof g_nav.lanes);
        g_nav.at_ms = now;
        pthread_mutex_unlock(&g_mu);

        const bool dist_active = (m.ndist != 0xFFFFFFFFu);
        const bool has_nav = vmhud_has_nav(&m);
        if ((has_nav || g_lg_nav) &&
            (!g_lg_nav ||
             strcmp(g_lg_street, m.street) != 0 ||
             g_lg_dist_active != dist_active)) {
            g_lg_nav = true;
            g_lg_dist_active = dist_active;
            memcpy(g_lg_street, m.street, sizeof g_lg_street);
            LOGI("vmhud: NAV dist=%u street=\"%s\"",
                 static_cast<unsigned>(m.ndist), m.street);
        }
    } else {
        if (g_link.exchange(0) == 1) LOGI("vmhud: BLE link down");
        g_last_ble_ms.store(0);
        g_lim.store(0, std::memory_order_release);
        pthread_mutex_lock(&g_mu);
        memset(&g_nav, 0, sizeof g_nav);
        g_nav.ndist = 0xFFFFFFFFu;
        pthread_mutex_unlock(&g_mu);
        g_lg_nav = false;
        g_lg_street[0] = '\0';
        g_lg_dist_active = false;
    }
}

int open_sock()
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct timeval tv;
    tv.tv_sec = 1; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons(kPort);
    if (bind(fd, reinterpret_cast<struct sockaddr *>(&a), sizeof a) != 0) { close(fd); return -1; }
    return fd;
}

void *rx_main(void *)
{
    int fd = -1;
    long next_try = 0;
    bool logged_fail = false;
    for (;;) {
        if (!g_active.load()) {
            if (fd >= 0) {
                close(fd); fd = -1; LOGI("vmhud: receiver inactive");
                pthread_mutex_lock(&g_mu);
                memset(&g_nav, 0, sizeof g_nav);
                g_nav.ndist = 0xFFFFFFFFu;
                pthread_mutex_unlock(&g_mu);
                g_lg_nav = false;
                g_lg_street[0] = '\0';
                g_lg_dist_active = false;
            }
            g_last_ble_ms.store(0);
            g_link.store(0);
            splim_sleep_ms(200);
            continue;
        }
        if (fd < 0) {
            long now = splim_now_ms();
            if (now < next_try) { splim_sleep_ms(200); continue; }
            fd = open_sock();
            if (fd < 0) {
                next_try = now + 2000;
                if (!logged_fail) { LOGE("vmhud: cannot bind 127.0.0.1:%d (errno %d)", kPort, errno); logged_fail = true; }
                continue;
            }
            logged_fail = false;
            LOGI("vmhud: listening on 127.0.0.1:%d", kPort);
        }
        char buf[kMaxLen + 1];
        ssize_t n = recvfrom(fd, buf, sizeof buf - 1, 0, nullptr, nullptr);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;
            close(fd); fd = -1; next_try = splim_now_ms() + 2000;
            continue;
        }
        if (n < 8 || static_cast<size_t>(n) >= kMaxLen) continue;   // too short / too long (>= 512)
        buf[n] = 0;
        if (memcmp(buf, "VMHUD1 ", 7) != 0) continue;
        handle(buf, static_cast<size_t>(n));
    }
    return nullptr;
}

} // namespace

void vmhud_rx_tick(bool active)
{
    g_active.store(active ? 1 : 0, std::memory_order_relaxed);
    if (!active) return;
    int exp = 0;
    if (!g_started.compare_exchange_strong(exp, 1)) return;
    pthread_t th;
    if (pthread_create(&th, nullptr, rx_main, nullptr) == 0) pthread_detach(th);
    else { g_started.store(0); LOGE("vmhud: cannot start receiver thread"); }
}

int vmhud_rx_limit(void)
{
    return static_cast<int>(splim_unpack_limit(true, g_lim.load(std::memory_order_acquire), splim_now_ms()));
}

int vmhud_rx_age_s(void)
{
    return vmhud_age_s(g_last_ble_ms.load(std::memory_order_relaxed), splim_now_ms());
}

bool vmhud_rx_get_nav(VmhudNav *out)
{
    if (!out) return false;
    pthread_mutex_lock(&g_mu);
    VmhudNav snap = g_nav;
    pthread_mutex_unlock(&g_mu);
    if (!vmhud_nav_fresh(snap.valid, snap.at_ms, splim_now_ms())) {
        memset(out, 0, sizeof *out);
        out->ndist = 0xFFFFFFFFu;
        return false;
    }
    *out = snap;
    return true;
}

static void clean_copy(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src[i] && i + 1 < cap; i++) dst[i] = (src[i] == ';' || src[i] == '\n' || src[i] == '\r') ? ' ' : src[i];
    dst[i] = '\0';
}

void vmhud_rx_health(char *buf, size_t cap)
{
    VmhudNav n;
    hudlogic::NaviSnapshot sn;
    char street[160];
    char lane_dirs[2 * sizeof n.lanes + 1] = "";
    size_t l = strlen(buf);
    pthread_mutex_lock(&g_mu);
    n = g_nav;
    pthread_mutex_unlock(&g_mu);
    clean_copy(street, sizeof street, n.street);
    if (l + 1 >= cap) return;
    const long now = splim_now_ms();
    const int link = g_link.load();
    if (link && vmhud_nav_fresh(n.valid, n.at_ms, now)) {
        uint8_t dirs[sizeof n.lanes];
        const size_t count = h50_lane_directions(n.lanes, sizeof n.lanes, dirs);
        for (size_t i = 0; i < count; i++)
            snprintf(lane_dirs + 2 * i, 3, "%02x", static_cast<unsigned>(dirs[i]));
    }
    // Same mapping the HUD gets (vm_build_snap): the health UI must not re-derive arrows from the raw icon.
    if (!n.valid || !hudlogic::vm_build_snap(n, &sn)) { sn.turn_event = 0; sn.turn_side = 0; sn.turn_angle = 0; }
    snprintf(buf + l, cap - l, ";link=%d;nav_valid=%d;icon=%d;ndist=%ld;street=%s;nav_age_s=%ld;turn_event=%u;turn_side=%u;turn_angle=%d;lane_dirs=0x%s",
             link, n.valid, n.icon, n.ndist == 0xFFFFFFFFu ? -1L : (long)n.ndist, street,
             n.valid && n.at_ms ? (now - n.at_ms) / 1000 : -1L,
             (unsigned)sn.turn_event, (unsigned)sn.turn_side, (int)sn.turn_angle, lane_dirs);
}
