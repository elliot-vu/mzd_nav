// nh_merge.cpp - xem nh_merge.h.
#include "nh_merge.h"
#include "nh_http.h"
#include "h50_lanes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using hudlogic::NaviSnapshot;

namespace nh {

static const char *kNames[S_COUNT] = { "carplay", "vietmap", "lane", "splim" };

const char *src_name(int s) { return (s >= 0 && s < S_COUNT) ? kNames[s] : "none"; }
int src_from(const char *name)
{
    for (int i = 0; i < S_COUNT; i++) if (strcmp(name, kNames[i]) == 0) return i;
    return S_NONE;
}

bool frame_eq(const Frame &a, const Frame &b)
{
    return a.nav_owner == b.nav_owner && a.limit_owner == b.limit_owner && a.lanes_owner == b.lanes_owner &&
           a.limit == b.limit && memcmp(a.lanes, b.lanes, 8) == 0 &&
           a.nav.turn_side == b.nav.turn_side && a.nav.turn_event == b.nav.turn_event &&
           a.nav.turn_angle == b.nav.turn_angle && a.nav.turn_number == b.nav.turn_number &&
           a.nav.distance_dec == b.nav.distance_dec && a.nav.distance_unit == b.nav.distance_unit &&
           strcmp(a.nav.road_name, b.nav.road_name) == 0;
}

void init(State *st, long long lease_ms)
{
    memset(st, 0, sizeof *st);
    st->lease_ms = lease_ms;
}

// Vietmap H50 lanes against the WINNING nav `g` (carplay or vietmap). Distance of the lane node = Vietmap's own
// maneuver distance; when Vietmap has no maneuver glyph, lane_decide_h50 uses the guidance distance and the
// drive_assist node: same lane count -> can exclude an intermediate junction; same directions too -> can confirm it. No marked lane -> neutral lanes (22):
// CMD 05 has no recommended-lane bit, so all-22 means "no lane fits the near turn"; without a near turn the idle rule marks straight lanes.
static bool h50_lanes(const SrcData &vm, const hudlogic::LaneGuide &g, const LaneHint *hint, Frame *f)
{
    uint8_t dirs[LANE_MAX_LANES] = {};
    const int count = static_cast<int>(h50_lane_directions(vm.h50_lanes, sizeof vm.h50_lanes, dirs));
    if (count < 2) return false;
    LaneHint h;
    memset(&h, 0, sizeof h);
    h.lane_count = count;
    memcpy(h.dirs, dirs, sizeof dirs);
    const hudlogic::LaneGuide own = hudlogic::lane_guide_from_nav(vm.has_nav, vm.nav);
    h.distance_m = own.present ? own.mdist : -1;
    const char *why = "";
    const bool same_count = hint && hint->lane_count == count;
    const bool same_dirs = same_count && memcmp(hint->dirs, dirs, count) == 0;
    const unsigned marks = hudlogic::lane_decide_h50(h, g, same_count ? hint->distance_m : -1, same_dirs, &why);
    if (lane_hud_bytes(count, marks, f->lanes) == 0) {
        memset(f->lanes, 0, 8);
        memset(f->lanes, 22, count > 7 ? 7 : count);
        why = "h50-neutral";
    }
    f->lane_reason = why;
    f->lane_marks = marks;
    f->lane_node = h.distance_m;
    f->lane_count = count;
    f->lane_man = g.present ? g.man : -1;
    f->lane_mdist = g.present ? g.mdist : -1;
    f->lane_guid = g.present ? 1 : 0;
    return true;
}

void resolve(const State &st, Frame *f)
{
    memset(f, 0, sizeof *f);
    f->lane_reason = "";
    f->nav_owner = f->limit_owner = f->lanes_owner = S_NONE;
    hudlogic::LaneGuide guide = {false, -1, -1, 0, LANE_MAN_TOL_M};
    static const int navp[2] = { S_CARPLAY, S_VIETMAP };
    for (int i = 0; i < 2; i++) {
        const SrcData &d = st.s[navp[i]];
        if (d.active && d.has_nav) {
            f->nav = d.nav; f->nav_owner = navp[i];
            guide = hudlogic::lane_guide_from_nav(true, d.nav, navp[i] == S_CARPLAY);
            break;
        }
    }
    const SrcData &ls = st.s[S_LANE];
    const bool hint = ls.active && ls.has_hint && ls.hint.lane_count >= 2;
    LaneIdleFrame idle;
    const bool have_idle = hint && lane_idle_frame(&ls.hint, &idle);
    if (f->nav_owner == S_NONE && have_idle) {   // no carplay/vietmap nav: the lane guide paints its own arrow + distance
        f->nav.turn_event = idle.turn_event;
        f->nav.turn_side = idle.turn_side;
        f->nav.distance_unit = idle.distance_unit;
        f->nav.distance_dec = idle.distance_dec;
        f->nav_owner = S_LANE;
    }
    static const int limp[2] = { S_VIETMAP, S_SPLIM };
    for (int i = 0; i < 2; i++) {
        const SrcData &d = st.s[limp[i]];
        if (d.active && d.has_limit && d.limit != 0) { f->limit = d.limit; f->limit_owner = limp[i]; break; }
    }
    const SrcData &vm = st.s[S_VIETMAP];
    if (vm.active && h50_lanes(vm, guide, hint ? &ls.hint : NULL, f)) {
        f->lanes_owner = S_VIETMAP;
    } else if (hint) {
        unsigned marks = 0;
        const char *why = "idle-none";
        if (guide.present) marks = hudlogic::lane_decide(ls.hint, guide, &why);
        else if (have_idle) { marks = idle.marks; why = "ok-idle"; }
        f->lane_reason = why;
        f->lane_marks = marks;
        f->lane_node = ls.hint.distance_m;
        f->lane_count = ls.hint.lane_count;
        f->lane_man = guide.present ? guide.man : -1;
        f->lane_mdist = guide.present ? guide.mdist : -1;
        f->lane_guid = guide.present ? 1 : 0;
        if (lane_hud_bytes(ls.hint.lane_count, marks, f->lanes) > 0) f->lanes_owner = S_LANE;
        else memset(f->lanes, 0, sizeof f->lanes);
    }
}

static void deactivate(State *st, int s)
{
    SrcData &d = st->s[s];
    d.active = false;
    d.has_nav = d.has_limit = d.has_hint = false;
    d.hint_ms = 0;
    memset(&d.hint, 0, sizeof d.hint);
    memset(&d.nav, 0, sizeof d.nav);
    d.limit = 0;
    memset(d.h50_lanes, 0, sizeof d.h50_lanes);
}

bool expire(State *st, long long now_ms)
{
    bool ch = false;
    for (int i = 0; i < S_COUNT; i++) {
        if (i == S_CARPLAY) continue;                     // carplay khong co lease
        SrcData &d = st->s[i];
        if (d.active && now_ms - d.seen_ms > st->lease_ms) { deactivate(st, i); ch = true; }
        else if (d.active && d.has_hint && now_ms - d.hint_ms > NH_HINT_STALE_MS) {
            d.has_hint = false; memset(&d.hint, 0, sizeof d.hint); ch = true;   // raw hint stale = no hint
        }
    }
    return ch;
}

// ---- truong ----------------------------------------------------------------------------------
enum Field { F_TURN_EVENT, F_TURN_SIDE, F_TURN_ANGLE, F_TURN_NUMBER, F_DIST, F_UNIT, F_STREET, F_LIMIT, F_LANE_COUNT, F_LANE_DIRS, F_NODE_DIST, F_H50_LANES, F_CLEAR, F_NONE };
static Field field_of(const char *k)
{
    if (!strcmp(k, "turn_event"))  return F_TURN_EVENT;
    if (!strcmp(k, "turn_side"))   return F_TURN_SIDE;
    if (!strcmp(k, "turn_angle"))  return F_TURN_ANGLE;
    if (!strcmp(k, "turn_number")) return F_TURN_NUMBER;
    if (!strcmp(k, "dist"))        return F_DIST;
    if (!strcmp(k, "unit"))        return F_UNIT;
    if (!strcmp(k, "street"))      return F_STREET;
    if (!strcmp(k, "limit"))       return F_LIMIT;
    if (!strcmp(k, "lane_count"))  return F_LANE_COUNT;
    if (!strcmp(k, "lane_dirs"))   return F_LANE_DIRS;
    if (!strcmp(k, "node_dist"))   return F_NODE_DIST;
    if (!strcmp(k, "h50_lanes"))   return F_H50_LANES;
    if (!strcmp(k, "clear"))       return F_CLEAR;
    return F_NONE;
}
static bool is_nav(Field f) { return f <= F_STREET; }
static bool allowed(int src, Field f)
{
    if (f == F_CLEAR) return true;
    switch (src) {
    case S_CARPLAY: return is_nav(f);
    case S_VIETMAP: return is_nav(f) || f == F_LIMIT || f == F_H50_LANES;
    case S_LANE:    return f == F_LANE_COUNT || f == F_LANE_DIRS || f == F_NODE_DIST;
    case S_SPLIM:   return f == F_LIMIT;
    }
    return false;
}

static bool parse_int(const char *s, long lo, long hi, long *out)
{
    char *e;
    long v;
    if (!*s) return false;
    v = strtol(s, &e, 10);
    if (*e || v < lo || v > hi) return false;
    *out = v;
    return true;
}

static int hex1(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// Cat chuoi UTF-8 khong cat giua ky tu nhieu byte.
static void set_street(NaviSnapshot *n, const char *v)
{
    const size_t max = sizeof(n->road_name) - 1;
    size_t len = strlen(v);
    if (len > max) {
        len = max;
        while (len > 0 && ((unsigned char)v[len] & 0xC0) == 0x80) len--;
    }
    memcpy(n->road_name, v, len);
    n->road_name[len] = 0;
}

static const char *status_of(bool touched, int owner, int src)
{
    if (!touched) return "-";
    return owner == src ? "shown" : "hidden";
}

static int handle_data(State *st, const char *body, long long now, char *out, size_t cap)
{
    char srcs[16] = "";
    int src;
    size_t pos = 0;
    char k[32], v[NH_BODY_MAX + 1];
    int r;
    SrcData tmp;
    bool t_nav = false, t_lim = false, t_lan = false, t_hint = false, clr_nav = false, clr_lim = false, clr_lan = false;
    if (nh_form_get(body, "source", srcs, sizeof srcs) != 1 || (src = src_from(srcs)) == S_NONE) {
        snprintf(out, cap, "bad source");
        return 400;
    }
    if (!st->s[src].active) { snprintf(out, cap, "source not active"); return 409; }
    tmp = st->s[src];
    while ((r = nh_form_next(body, &pos, k, sizeof k, v, sizeof v)) > 0) {
        Field f;
        long n;
        if (!strcmp(k, "source")) continue;
        f = field_of(k);
        if (f == F_NONE || !allowed(src, f)) { snprintf(out, cap, "field not allowed: %.20s", k); return 400; }
        switch (f) {
        case F_TURN_EVENT:  if (!parse_int(v, 0, 255, &n)) goto bad; tmp.nav.turn_event = (uint32_t)n; t_nav = true; break;
        case F_TURN_SIDE:   if (!parse_int(v, 0, 255, &n)) goto bad; tmp.nav.turn_side = (uint32_t)n; t_nav = true; break;
        case F_TURN_ANGLE:  if (!parse_int(v, -100000, 100000, &n)) goto bad; tmp.nav.turn_angle = (int32_t)n; t_nav = true; break;
        case F_TURN_NUMBER: if (!parse_int(v, -100000, 100000, &n)) goto bad; tmp.nav.turn_number = (int32_t)n; t_nav = true; break;
        case F_DIST:        if (!parse_int(v, 0, 100000000, &n)) goto bad; tmp.nav.distance_dec = (int32_t)n; t_nav = true; break;
        case F_UNIT:        if (!parse_int(v, 0, 5, &n)) goto bad; tmp.nav.distance_unit = (uint8_t)n; t_nav = true; break;
        case F_STREET:      set_street(&tmp.nav, v); t_nav = true; break;
        case F_LIMIT:       if (!parse_int(v, 0, 255, &n)) goto bad; tmp.limit = (uint16_t)n; tmp.has_limit = true; t_lim = true; break;
        case F_LANE_COUNT:  if (!parse_int(v, 0, LANE_MAX_LANES, &n)) goto bad; tmp.hint.lane_count = (int)n; t_hint = true; break;
        case F_NODE_DIST:   if (!parse_int(v, 0, 100000, &n)) goto bad; tmp.hint.distance_m = (int)n; t_hint = true; break;
        case F_LANE_DIRS:
        case F_H50_LANES: {
            uint8_t *lanes = f == F_H50_LANES ? tmp.h50_lanes : tmp.hint.dirs;
            const size_t count = f == F_H50_LANES ? sizeof tmp.h50_lanes : (size_t)LANE_MAX_LANES;
            if (strlen(v) != 2 * count) goto bad;
            for (size_t i = 0; i < count; i++) {
                int a = hex1(v[2 * i]), b = hex1(v[2 * i + 1]);
                if (a < 0 || b < 0) goto bad;
                lanes[i] = (uint8_t)(a * 16 + b);
            }
            if (f == F_LANE_DIRS) t_hint = true;
            t_lan = true;
            break;
        }
        case F_CLEAR:
            if (!strcmp(v, "nav") && (src == S_CARPLAY || src == S_VIETMAP)) clr_nav = true;
            else if (!strcmp(v, "limit") && (src == S_VIETMAP || src == S_SPLIM)) clr_lim = true;
            else if (!strcmp(v, "lanes") && (src == S_LANE || src == S_VIETMAP)) clr_lan = true;
            else goto bad;
            break;
        default: goto bad;
        }
    }
    if (r < 0) goto bad;
    if (t_nav) tmp.has_nav = true;
    if (clr_nav) { tmp.has_nav = false; memset(&tmp.nav, 0, sizeof tmp.nav); t_nav = true; }
    if (clr_lim) { tmp.has_limit = false; tmp.limit = 0; t_lim = true; }
    if (t_hint) {
        t_lan = true;
        tmp.hint_ms = now;
        tmp.has_hint = tmp.hint.lane_count >= 2;
    }
    if (clr_lan) {
        tmp.has_hint = false;
        tmp.hint_ms = 0;
        memset(&tmp.hint, 0, sizeof tmp.hint);
        memset(tmp.h50_lanes, 0, sizeof tmp.h50_lanes);
        t_lan = true;
    }
    tmp.seen_ms = now;
    st->s[src] = tmp;
    {
        Frame f;
        resolve(*st, &f);
        snprintf(out, cap, "ok;nav=%s;limit=%s;lanes=%s",
                 status_of(t_nav, f.nav_owner, src), status_of(t_lim, f.limit_owner, src),
                 status_of(t_lan, f.lanes_owner, src));
    }
    return 200;
bad:
    snprintf(out, cap, "bad value");
    return 400;
}

void snapshot_text(const State &st, char *out, size_t cap)
{
    Frame f;
    char act[64] = "";
    char lanes[17];
    resolve(st, &f);
    for (int i = 0; i < S_COUNT; i++)
        if (st.s[i].active) {
            if (act[0]) strncat(act, ",", sizeof act - strlen(act) - 1);
            strncat(act, kNames[i], sizeof act - strlen(act) - 1);
        }
    for (int i = 0; i < 8; i++) snprintf(lanes + 2 * i, 3, "%02x", f.lanes[i]);
    snprintf(out, cap,
             "active=%s\nnav_owner=%s\nlimit_owner=%s\nlanes_owner=%s\nlane_reason=%s\nlane_marks=%u\n"
             "turn_event=%u\nturn_side=%u\nturn_angle=%d\nturn_number=%d\ndist=%d\nunit=%u\nlimit=%u\nlanes=%s\nstreet=%s",
             act, src_name(f.nav_owner), src_name(f.limit_owner), src_name(f.lanes_owner),
             f.lane_reason, f.lane_marks,
             (unsigned)f.nav.turn_event, (unsigned)f.nav.turn_side, (int)f.nav.turn_angle, (int)f.nav.turn_number,
             (int)f.nav.distance_dec, (unsigned)f.nav.distance_unit, (unsigned)f.limit, lanes, f.nav.road_name);
}

// Per-source raw latest data (not the resolved frame): `<src>.<field>=value` lines. age_ms = time since the
// last request of that source (active/data/heartbeat), -1 if the source never sent one.
void sources_text(const State &st, long long now_ms, char *out, size_t cap)
{
    size_t n = 0;
    Frame rf;
    resolve(st, &rf);
    out[0] = 0;
    for (int i = 0; i < S_COUNT && n + 1 < cap; i++) {
        const SrcData &d = st.s[i];
        char lanes[17], dirs[33];
        const bool has_lanes = rf.lanes_owner == i;
        for (int k = 0; k < 8; k++) snprintf(lanes + 2 * k, 3, "%02x", has_lanes ? rf.lanes[k] : 0);
        for (int k = 0; k < 16; k++) snprintf(dirs + 2 * k, 3, "%02x", d.hint.dirs[k]);
        long long age = d.seen_ms > 0 || d.active ? now_ms - d.seen_ms : -1;
        int w = snprintf(out + n, cap - n,
                 "%s.active=%d\n%s.age_ms=%lld\n%s.has_nav=%d\n%s.turn_event=%u\n%s.turn_side=%u\n%s.turn_angle=%d\n"
                 "%s.turn_number=%d\n%s.dist=%d\n%s.unit=%u\n%s.has_limit=%d\n%s.limit=%u\n%s.has_lanes=%d\n%s.lanes=%s\n%s.street=%s\n",
                 kNames[i], d.active ? 1 : 0, kNames[i], age, kNames[i], d.has_nav ? 1 : 0,
                 kNames[i], (unsigned)d.nav.turn_event, kNames[i], (unsigned)d.nav.turn_side, kNames[i], (int)d.nav.turn_angle,
                 kNames[i], (int)d.nav.turn_number, kNames[i], (int)d.nav.distance_dec, kNames[i], (unsigned)d.nav.distance_unit,
                 kNames[i], d.has_limit ? 1 : 0, kNames[i], (unsigned)d.limit, kNames[i], has_lanes ? 1 : 0, kNames[i], lanes,
                 kNames[i], d.nav.road_name);
        if (w < 0 || (size_t)w >= cap - n) { out[n] = 0; return; }
        n += (size_t)w;
        if (i == S_LANE) {
            w = snprintf(out + n, cap - n, "lane.has_hint=%d\nlane.lane_count=%d\nlane.lane_dirs=%s\nlane.node_dist=%d\n"
                         "lane.reason=%s\nlane.marks=%u\nlane.guid=%d\nlane.man=%d\nlane.mdist=%d\n",
                         d.has_hint ? 1 : 0, d.hint.lane_count, dirs, d.hint.distance_m,
                         rf.lane_reason, rf.lane_marks, rf.lane_guid, rf.lane_man, rf.lane_mdist);
            if (w < 0 || (size_t)w >= cap - n) { out[n] = 0; return; }
            n += (size_t)w;
        }
    }
    if (n > 0 && out[n - 1] == '\n') out[n - 1] = 0;
}

int handle(State *st, const char *method, const char *path, const char *body, long long now,
           char *out, size_t cap, bool *changed)
{
    Frame before, after;
    int code;
    const bool is_act = !strcmp(path, "/hud/active"), is_deact = !strcmp(path, "/hud/deactive");
    const bool is_data = !strcmp(path, "/hud/data"), is_snap = !strcmp(path, "/hud/snapshot"), is_srcs = !strcmp(path, "/hud/sources");
    resolve(*st, &before);
    out[0] = 0;
    if (changed) *changed = false;
    if (!is_act && !is_deact && !is_data && !is_snap && !is_srcs) { snprintf(out, cap, "not found"); return 404; }
    if (!strcmp(method, "OPTIONS")) return 204;
    if (is_srcs) {
        if (strcmp(method, "GET") != 0) { snprintf(out, cap, "method not allowed"); return 405; }
        sources_text(*st, now, out, cap);
        return 200;
    }
    if (is_snap) {
        if (strcmp(method, "GET") != 0) { snprintf(out, cap, "method not allowed"); return 405; }
        snapshot_text(*st, out, cap);
        return 200;
    }
    if (strcmp(method, is_data ? "PUT" : "POST") != 0) { snprintf(out, cap, "method not allowed"); return 405; }
    if (is_data) {
        code = handle_data(st, body, now, out, cap);
    } else {
        char s[16] = "";
        int src;
        if (nh_form_get(body, "source", s, sizeof s) != 1 || (src = src_from(s)) == S_NONE) {
            snprintf(out, cap, "bad source");
            return 400;
        }
        if (is_act) {
            if (!st->s[src].active) { deactivate(st, src); st->s[src].active = true; }
            st->s[src].seen_ms = now;
            if (src == S_CARPLAY) st->carplay_armed = true;
        } else if (st->s[src].active) {
            deactivate(st, src);
        }
        snprintf(out, cap, "ok");
        code = 200;
    }
    resolve(*st, &after);
    if (changed) *changed = !frame_eq(before, after);
    return code;
}

} // namespace nh
