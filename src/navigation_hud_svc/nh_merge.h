// nh_merge.h - logic thuan (khong socket/D-Bus/thread/dong ho toan cuc) cua navigation_hud_svc:
// luu du lieu theo nguon, hop nhat theo nhom truong theo uu tien, lease, quy tac 409/400, API /hud/*.
// C++11, khong std::chrono (xem CLAUDE.md: rang buoc thiet bi). Dong ho duoc truyen vao (now ms).
#ifndef NH_MERGE_H
#define NH_MERGE_H

#include <stddef.h>
#include <stdint.h>
#include "hud_logic.h"

#ifndef NH_HINT_STALE_MS
#define NH_HINT_STALE_MS 3000   // raw lane hint older than this = no hint (client heartbeat 2 s)
#endif
#ifndef NH_LEASE_MS
#define NH_LEASE_MS 10000   // nguon khac carplay tu deactive sau chung nay ms khong co request
#endif

namespace nh {

enum Src { S_CARPLAY = 0, S_VIETMAP = 1, S_LANE = 2, S_SPLIM = 3, S_COUNT = 4, S_NONE = -1 };

const char *src_name(int s);
int         src_from(const char *name);   // S_NONE neu la

struct SrcData {
    bool                  active;
    long long             seen_ms;      // request cuoi (lease)
    bool                  has_nav;      // da ghi >=1 truong nav (carplay/vietmap/lane)
    hudlogic::NaviSnapshot nav;         // distance_dec = gia tri*10, distance_unit = enum Mazda 1..5
    bool                  has_limit;
    uint16_t              limit;
    uint8_t               h50_lanes[9]; // Vietmap CMD 05 direction slots
    // source `lane`: RAW lane hint of drive_assist_svc (lane_count/lane_dirs/node_dist); navhud decides the marks.
    bool                  has_hint;
    LaneHint              hint;
    long long             hint_ms;      // last PUT carrying hint fields (stale > NH_HINT_STALE_MS -> no hint)
};

// Frame da giai quyet (cai HUD phai ve).
struct Frame {
    hudlogic::NaviSnapshot nav;         // trong (0) khi khong co chu
    int                   nav_owner;    // Src hoac S_NONE
    uint16_t              limit;
    int                   limit_owner;
    uint8_t               lanes[8];
    int                   lanes_owner;
    // Lane decision (for log/snapshot; NOT part of frame_eq): static reason string + inputs.
    const char           *lane_reason;  // "" when no lane input
    unsigned              lane_marks;
    int                   lane_node, lane_count, lane_man, lane_mdist;
    int                   lane_guid;    // 1 = guidance (carplay/vietmap maneuver) drove the choice
};
bool frame_eq(const Frame &a, const Frame &b);

struct State {
    SrcData   s[S_COUNT];
    long long lease_ms;
    bool      carplay_armed;            // carplay da tung active (roi boot-mode nhuong NNG)
};

void init(State *st, long long lease_ms);
// Uu tien: nav carplay>vietmap>lane (chu phai ACTIVE va co nav), limit vietmap>splim (ACTIVE va limit != 0; limit 0 = khong co du lieu, nguon ke tiep duoc dung),
// lanes: vietmap H50 > lane (raw hint + decision here). Decision: winning nav carplay/vietmap with an icon = guidance
// -> lane_marks_for_tol(man, mdist; wider tolerance for CarPlay's 100 m rounding); else idle rule (+ lane source idle
// nav frame when no carplay/vietmap nav). H50 without own maneuver distance borrows the lane hint node distance.
void resolve(const State &st, Frame *f);
// Lease: deactive nguon khac carplay qua han; hint lane cu > NH_HINT_STALE_MS bi bo. Tra true neu co thay doi.
bool expire(State *st, long long now_ms);

// Xu ly 1 request (da parse). Tra ma HTTP; out = body tra ve; *changed = frame giai quyet doi.
//   POST /hud/active|/hud/deactive  body source=<carplay|vietmap|lane|splim>
//   PUT  /hud/data    body source=..&field=..  (409 neu nguon chua active, 400 neu truong khong thuoc nguon)
//   GET  /hud/snapshot
//   GET  /hud/sources   (per-source raw data, <src>.<field>=value)
int handle(State *st, const char *method, const char *path, const char *body, long long now_ms,
           char *out, size_t cap, bool *changed);

// Van ban snapshot (cung noi dung GET /hud/snapshot).
void snapshot_text(const State &st, char *out, size_t cap);
// GET /hud/sources: raw latest data per source (carplay/vietmap/lane/splim) + active flag + age of last request.
void sources_text(const State &st, long long now_ms, char *out, size_t cap);

} // namespace nh
#endif
