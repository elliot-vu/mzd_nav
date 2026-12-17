/* lane_index.c — xem lane_index.h. */
#define _GNU_SOURCE
#include "lane_index.h"
#include "splim_util.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HDR_SZ 12u
#define HDR3_SZ 16u
#define WAY_SZ 12u
#define REC_SZ 28u

#define LOOKAHEAD_M     300.0   /* bắt đầu hiện hint khi còn <= 300 m */
#define HEADING_TOL     35.0    /* |heading - bearing nút| */
#define BEARING_TOL     30.0    /* hướng xe->nút so với heading */
#define BEARING_RELAX_M 30.0    /* gần hơn thì bỏ kiểm tra này */
#define CROSS_M         25.0    /* lệch ngang so với đường thẳng qua nút theo bearing */
#define LANE_POLY_PERP_M 12.0
#define LANE_POLY_DIR_TOL 55.0
#define LANE_POLY_END_TOL 20.0   /* nut phai o/qua mut cuoi way match (noi tiep phia truoc); xa hon vao than = duong song song ke ben -> loai */
#define DIVERGE_DEG     60.0
#define DROP_DIST_M     350.0
#define CROSS_DROP_M    40.0
#define STOP_HOLD_MS    60000L

static void seterr(char *e, size_t cap, const char *m){
    if (e && cap) snprintf(e, cap, "%s", m);
}

static uint32_t rd32(const uint8_t *p){
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint16_t rd16(const uint8_t *p){ return (uint16_t)(p[0] | (p[1] << 8)); }

int lane_index_parse(LaneIndex *ix, const uint8_t *buf, size_t len, char *err, size_t errcap){
    if (!ix || !buf || len < HDR_SZ || len > LANE_MAX_FILE){ seterr(err, errcap, "size"); return -1; }
    if (memcmp(buf, "VNLN", 4) != 0){ seterr(err, errcap, "magic"); return -1; }
    uint32_t ver = rd32(buf + 4);
    if (ver == 3u){
        if (len < HDR3_SZ){ seterr(err, errcap, "size"); return -1; }
        uint32_t nc = rd32(buf + 8), wc = rd32(buf + 12);
        if (nc > LANE_MAX_FILE / REC_SZ || wc > LANE_MAX_FILE / WAY_SZ ||
            (uint64_t)HDR3_SZ + (uint64_t)nc * REC_SZ + (uint64_t)wc * WAY_SZ != (uint64_t)len){
            seterr(err, errcap, "count/size mismatch"); return -1;
        }
        LaneNode *n = (LaneNode *)malloc((nc ? nc : 1) * sizeof *n);
        LaneWay *w = (LaneWay *)malloc((wc ? wc : 1) * sizeof *w);
        if (!n || !w){ free(n); free(w); seterr(err, errcap, "oom"); return -1; }
        for (uint32_t i = 0; i < nc; i++){
            const uint8_t *r = buf + HDR3_SZ + (size_t)i * REC_SZ;
            int32_t la = (int32_t)rd32(r), lo = (int32_t)rd32(r + 4);
            uint16_t b = rd16(r + 8);
            unsigned lc = r[10], tail = 0;
            for (unsigned k = lc < LANE_MAX_LANES ? lc : LANE_MAX_LANES; k < LANE_MAX_LANES; k++) tail |= r[12 + k];
            if (la < -900000000 || la > 900000000 || lo < -1800000000 || lo > 1800000000 ||
                b >= 3600 || lc < 2 || lc > LANE_MAX_LANES || r[11] != 0 || tail != 0){
                free(n); free(w); seterr(err, errcap, "bad record"); return -1;
            }
            n[i].lat = la / 1e7; n[i].lon = lo / 1e7;
            n[i].bearing_d = b; n[i].lane_count = (uint8_t)lc;
            memcpy(n[i].dirs, r + 12, LANE_MAX_LANES);
        }
        const uint8_t *wb = buf + HDR3_SZ + (size_t)nc * REC_SZ;
        for (uint32_t k = 0; k < wc; k++){
            const uint8_t *r = wb + (size_t)k * WAY_SZ;
            uint32_t way = rd32(r);
            int32_t f = (int32_t)rd32(r + 4), v = (int32_t)rd32(r + 8);
            if ((f != -1 && (f < 0 || (uint32_t)f >= nc)) ||
                (v != -1 && (v < 0 || (uint32_t)v >= nc)) ||
                (k > 0 && way <= w[k - 1].way)){
                free(n); free(w); seterr(err, errcap, "bad way entry"); return -1;
            }
            w[k].way = way; w[k].fwd_node = f; w[k].rev_node = v;
        }
        ix->nodes = n; ix->count = nc; ix->ways = w; ix->way_count = wc; ix->ver = 3;
        return 0;
    }
    if (ver != 2u){ seterr(err, errcap, "version"); return -1; }
    uint32_t count = rd32(buf + 8);
    if (count > (LANE_MAX_FILE - HDR_SZ) / REC_SZ || (size_t)count * REC_SZ + HDR_SZ != len){
        seterr(err, errcap, "count/size mismatch"); return -1;
    }
    LaneNode *n = (LaneNode *)malloc((count ? count : 1) * sizeof *n);
    if (!n){ seterr(err, errcap, "oom"); return -1; }
    for (uint32_t i = 0; i < count; i++){
        const uint8_t *r = buf + HDR_SZ + (size_t)i * REC_SZ;
        int32_t la = (int32_t)rd32(r), lo = (int32_t)rd32(r + 4);
        uint16_t b = rd16(r + 8);
        unsigned lc = r[10];
        unsigned any = 0, tail = 0;
        for (unsigned k = 0; k < LANE_MAX_LANES; k++){
            if (k < lc) any |= r[12 + k]; else tail |= r[12 + k];
        }
        if (la < -900000000 || la > 900000000 || lo < -1800000000 || lo > 1800000000 ||
            b >= 3600 || lc < 2 || lc > LANE_MAX_LANES ||
            any == 0 || tail != 0){
            free(n); seterr(err, errcap, "bad record"); return -1;
        }
        n[i].lat = la / 1e7; n[i].lon = lo / 1e7;
        n[i].bearing_d = b; n[i].lane_count = (uint8_t)lc;
        memcpy(n[i].dirs, r + 12, LANE_MAX_LANES);
    }
    ix->nodes = n; ix->count = count; ix->ways = NULL; ix->way_count = 0; ix->ver = 2;
    return 0;
}

int lane_index_open(LaneIndex *ix, const char *path, char *err, size_t errcap){
    FILE *f = fopen(path, "rb");
    if (!f){ seterr(err, errcap, "cannot open"); return -1; }
    uint8_t *buf = (uint8_t *)malloc(LANE_MAX_FILE + 1);
    if (!buf){ fclose(f); seterr(err, errcap, "oom"); return -1; }
    size_t n = fread(buf, 1, LANE_MAX_FILE + 1, f);
    int bad = ferror(f);
    fclose(f);
    int rc = -1;
    if (bad) seterr(err, errcap, "read error");
    else if (n > LANE_MAX_FILE) seterr(err, errcap, "file too large");
    else {
        LaneIndex t; memset(&t, 0, sizeof t);
        rc = lane_index_parse(&t, buf, n, err, errcap);
        if (rc == 0){ lane_index_close(ix); *ix = t; }
    }
    free(buf);
    return rc;
}

void lane_index_close(LaneIndex *ix){
    if (!ix) return;
    free(ix->nodes); free(ix->ways);
    ix->nodes = NULL; ix->count = 0;
    ix->ways = NULL; ix->way_count = 0; ix->ver = 0;
}

void lane_state_init(LaneState *st){ st->locked = -1; st->last_move_ms = 0; }

static double angdiff(double a, double b){
    double d = fmod(a - b + 540.0, 360.0) - 180.0;
    return fabs(d);
}

/* hình học của nút n so với xe: d = khoảng cách, along = phần còn lại theo bearing nút (<0: đã qua),
 * cross = lệch ngang, brg = hướng xe->nút (độ) */
static void geom(const LaneNode *n, double lat, double lon,
                 double *d, double *along, double *cross, double *brg){
    double dy = (n->lat - lat) * 111320.0;
    double dx = (n->lon - lon) * 111320.0 * cos(lat * (M_PI / 180.0));
    double b = n->bearing_d / 10.0 * (M_PI / 180.0);
    double ux = sin(b), uy = cos(b);
    *d = sqrt(dx * dx + dy * dy);
    *along = dx * ux + dy * uy;
    *cross = fabs(dx * uy - dy * ux);
    *brg = (*d > 0.5) ? fmod(atan2(dx, dy) * (180.0 / M_PI) + 360.0, 360.0) : 0.0;
}

static void fill(const LaneNode *n, double d, LaneHint *out){
    out->lane_count = n->lane_count;
    memcpy(out->dirs, n->dirs, LANE_MAX_LANES);
    out->distance_m = (int)(d + 0.5);
    if (out->distance_m < 0) out->distance_m = 0;
}

/* Giữ nút đã khoá khi lookup bình thường hỏng 1 fix (xe dừng/bò, mất chain): 1 = còn hiệu lực. */
int lane_hold(const LaneIndex *ix, int node, double lat, double lon, double heading_deg,
              int have_heading, LaneHint *out){
    if (!ix || !ix->nodes || !out || node < 0 || (uint32_t)node >= ix->count) return 0;
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) return 0;
    const LaneNode *n = &ix->nodes[node];
    if (n->lane_count < 2 || n->lane_count > LANE_MAX_LANES) return 0;
    double d, al, cr, br;
    geom(n, lat, lon, &d, &al, &cr, &br);
    /* Node reached/passed (along < LANE_PASS_M) -> drop at once, also when stopped at the node. */
    if (al < LANE_PASS_M || d > DROP_DIST_M || cr > CROSS_DROP_M) return 0;
    if (have_heading && angdiff(heading_deg, n->bearing_d / 10.0) > DIVERGE_DEG) return 0;
    fill(n, d, out);
    return 1;
}

int lane_node_passed(const LaneIndex *ix, int node, double lat, double lon){
    if (!ix || !ix->nodes || node < 0 || (uint32_t)node >= ix->count) return 0;
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) return 0;
    double d, al, cr, br;
    geom(&ix->nodes[node], lat, lon, &d, &al, &cr, &br);
    return al < LANE_PASS_M;
}

void lane_hold_guard_init(LaneHoldGuard *g){ if (g) memset(g, 0, sizeof *g); }
void lane_hold_guard_set_chain(LaneHoldGuard *g, const uint32_t *ways, int n){
    if (!g) return;
    if (!ways || n < 0) n = 0;
    if (n > LANE_HOLD_WAYS) n = LANE_HOLD_WAYS;
    for (int i = 0; i < n; i++) g->ways[i] = ways[i];
    g->n = n; g->have0 = 0; g->mism = 0;
}
void lane_hold_guard_start(LaneHoldGuard *g, double lat, double lon){
    if (!g) return;
    g->lat0 = lat; g->lon0 = lon; g->have0 = 1; g->mism = 0;
}
int lane_hold_guard_step(LaneHoldGuard *g, int have_mway, uint32_t mway, double lat, double lon){
    if (!g || !have_mway) return 1;                 /* không có way: giữ nguyên bộ đếm */
    for (int i = 0; i < g->n && i < LANE_HOLD_WAYS; i++)
        if (g->ways[i] == mway){ g->mism = 0; return 1; }
    if (g->mism < 1000) g->mism++;
    if (g->mism < 3 || !g->have0) return 1;
    double dy = (lat - g->lat0) * 111320.0;
    double dx = (lon - g->lon0) * 111320.0 * cos(g->lat0 * (M_PI / 180.0));
    return (dx * dx + dy * dy >= 100.0) ? 0 : 1;
}

int lane_lookup(const LaneIndex *ix, double lat, double lon, double heading_deg,
                int have_heading, LaneState *st, LaneHint *out){
    if (!ix || !ix->nodes || !st || !out) return 0;
    long now = splim_now_ms();
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) return 0;
    if (have_heading) st->last_move_ms = now;

    /* 1. nút đang khoá: giữ cho tới khi qua / lệch hướng / quá xa */
    if (st->locked >= 0){
        if ((uint32_t)st->locked >= ix->count) st->locked = -1;
        else {
            const LaneNode *n = &ix->nodes[st->locked];
            double d, al, cr, br;
            geom(n, lat, lon, &d, &al, &cr, &br);
            int drop = al < LANE_PASS_M || d > DROP_DIST_M || cr > CROSS_DROP_M;
            if (have_heading && angdiff(heading_deg, n->bearing_d / 10.0) > DIVERGE_DEG) drop = 1;
            if (!have_heading && now - st->last_move_ms > STOP_HOLD_MS) drop = 1;
            if (drop) st->locked = -1;
            else { fill(n, d, out); return 1; }
        }
    }
    if (!have_heading) return 0;

    /* 2. tìm nút gần nhất thoả điều kiện */
    int best = -1; double bd = 1e9;
    const double dlat = 0.0035, dlon = 0.0035 / (cos(lat * (M_PI / 180.0)) > 0.1 ? cos(lat * (M_PI / 180.0)) : 0.1);
    for (uint32_t i = 0; i < ix->count; i++){
        const LaneNode *n = &ix->nodes[i];
        if (fabs(n->lat - lat) > dlat || fabs(n->lon - lon) > dlon) continue;
        double d, al, cr, br;
        geom(n, lat, lon, &d, &al, &cr, &br);
        if (d > LOOKAHEAD_M || al < LANE_PASS_M || cr > CROSS_M) continue;
        if (angdiff(heading_deg, n->bearing_d / 10.0) > HEADING_TOL) continue;
        if (d >= BEARING_RELAX_M && angdiff(heading_deg, br) > BEARING_TOL) continue;
        if (d < bd){ bd = d; best = (int)i; }
    }
    if (best < 0) return 0;
    st->locked = best;
    fill(&ix->nodes[best], bd, out);
    return 1;
}

static double poly_bearing(double dx, double dy){ return fmod(atan2(dx, dy)*(180.0/M_PI) + 360.0, 360.0); }

int lane_lookup_poly(const LaneIndex *ix, const double *plat, const double *plon, int npts,
                     double car_lat, double car_lon, double ext_dx, double ext_dy,
                     double heading_deg, int have_heading, LaneState *st, LaneHint *out){
    if (!ix || !ix->nodes || !st || !out || !plat || !plon || npts < 1) return 0;
    long now = splim_now_ms();
    if (!(car_lat >= -90 && car_lat <= 90 && car_lon >= -180 && car_lon <= 180)) return 0;
    if (have_heading) st->last_move_ms = now;
    double cl = cos(car_lat*(M_PI/180.0));
    double mlat = 111320.0, mlon = 111320.0*cl;
    int m = npts < LANE_POLY_MAX_PTS ? npts : LANE_POLY_MAX_PTS;
    double Px[LANE_POLY_MAX_PTS], Py[LANE_POLY_MAX_PTS], A[LANE_POLY_MAX_PTS];
    for (int i = 0; i < m; i++){
        Px[i] = (plon[i]-car_lon)*mlon; Py[i] = (plat[i]-car_lat)*mlat;
        A[i] = i ? A[i-1] + hypot(Px[i]-Px[i-1], Py[i]-Py[i-1]) : 0.0;
    }
    int have_ext = (ext_dx != 0.0 || ext_dy != 0.0);

#define PROJ_NODE(N, perp, arc, dirbrg, d) do { \
        double nx_ = ((N)->lon-car_lon)*mlon, ny_ = ((N)->lat-car_lat)*mlat; \
        (perp) = 1e30; (arc) = 0; (dirbrg) = 0; \
        for (int i_ = 0; i_ < m-1; i_++){ \
            double vx_ = Px[i_+1]-Px[i_], vy_ = Py[i_+1]-Py[i_], L2_ = vx_*vx_+vy_*vy_, t_ = 0; \
            if (L2_ > 1e-9){ t_ = ((nx_-Px[i_])*vx_+(ny_-Py[i_])*vy_)/L2_; if (t_<0) t_=0; else if (t_>1) t_=1; } \
            double pd_ = hypot(nx_-(Px[i_]+t_*vx_), ny_-(Py[i_]+t_*vy_)); \
            if (pd_ < (perp)){ (perp)=pd_; (arc)=A[i_]+t_*sqrt(L2_); (dirbrg)=poly_bearing(vx_,vy_); } \
        } \
        if (have_ext && m >= 1){ \
            double tr_ = (nx_-Px[m-1])*ext_dx + (ny_-Py[m-1])*ext_dy; \
            if (tr_ > 0){ \
                double pd_ = hypot(nx_-(Px[m-1]+tr_*ext_dx), ny_-(Py[m-1]+tr_*ext_dy)); \
                if (pd_ < (perp)){ (perp)=pd_; (arc)=A[m-1]+tr_; (dirbrg)=poly_bearing(ext_dx,ext_dy); } \
            } \
        } \
        (d) = hypot(nx_, ny_); \
    } while (0)

    if (st->locked >= 0){
        if ((uint32_t)st->locked >= ix->count) st->locked = -1;
        else {
            const LaneNode *n = &ix->nodes[st->locked];
            double perp, arc, db, d;
            PROJ_NODE(n, perp, arc, db, d);
            int drop = arc < LANE_PASS_M || d > DROP_DIST_M || perp > CROSS_DROP_M;
            if (have_heading && angdiff(n->bearing_d/10.0, db) > DIVERGE_DEG) drop = 1;
            if (!have_heading && now - st->last_move_ms > STOP_HOLD_MS) drop = 1;
            if (!drop){ fill(n, arc, out); return 1; }
            st->locked = -1;
        }
    }
    if (!have_heading) return 0;

    int best = -1; double best_arc = 1e30;
    const double dlat = 0.0035, dlon = 0.0035/(cl > 0.1 ? cl : 0.1);
    for (uint32_t i = 0; i < ix->count; i++){
        const LaneNode *n = &ix->nodes[i];
        if (fabs(n->lat-car_lat) > dlat || fabs(n->lon-car_lon) > dlon) continue;
        double perp, arc, db, d;
        PROJ_NODE(n, perp, arc, db, d);
        if (perp > LANE_POLY_PERP_M) continue;
        if (arc < LANE_PASS_M || arc > LOOKAHEAD_M) continue;
        /* chi nhan nut chieu vao doan keo dai qua mut cuoi way match (noi tiep), loai nut
           chieu vao THAN way (duong song song cung chieu ke ben, vd Vo Chi Cong 2228573). */
        if (m >= 2 && arc < A[m-1] - LANE_POLY_END_TOL) continue;
        if (angdiff(n->bearing_d/10.0, db) > LANE_POLY_DIR_TOL) continue;
        if (arc < best_arc){ best_arc = arc; best = (int)i; }
    }
#undef PROJ_NODE
    if (best < 0) return 0;
    st->locked = best;
    fill(&ix->nodes[best], best_arc, out);
    return 1;
}

int lane_lookup_way(const LaneIndex *ix, uint32_t way, double lat, double lon, double heading_deg,
                    int have_heading, LaneState *st, LaneHint *out){
    if (!st) return 0;
    if (!ix || !ix->nodes || !ix->ways || ix->ver != 3 || !out){ st->locked = -1; return 0; }
    long now = splim_now_ms();
    if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)){ st->locked = -1; return 0; }
    if (have_heading) st->last_move_ms = now;
    /* nhị phân tìm way */
    uint32_t lo = 0, hi = ix->way_count;
    while (lo < hi){
        uint32_t mid = lo + (hi - lo) / 2;
        if (ix->ways[mid].way < way) lo = mid + 1; else hi = mid;
    }
    if (lo >= ix->way_count || ix->ways[lo].way != way){ st->locked = -1; return 0; }
    int32_t cand[2] = { ix->ways[lo].fwd_node, ix->ways[lo].rev_node };
    for (int c = 0; c < 2; c++)
        if (cand[c] < 0 || (uint32_t)cand[c] >= ix->count) cand[c] = -1;

    /* 1. nút đang khoá: giữ nếu vẫn là ứng viên của way và chưa bị drop */
    if (st->locked >= 0){
        if ((uint32_t)st->locked < ix->count && (st->locked == cand[0] || st->locked == cand[1])){
            const LaneNode *n = &ix->nodes[st->locked];
            double d, al, cr, br;
            geom(n, lat, lon, &d, &al, &cr, &br);
            int drop = al < LANE_PASS_M || d > DROP_DIST_M || cr > CROSS_DROP_M;
            if (have_heading && angdiff(heading_deg, n->bearing_d / 10.0) > DIVERGE_DEG) drop = 1;
            if (!have_heading && now - st->last_move_ms > STOP_HOLD_MS) drop = 1;
            if (!drop){ fill(n, d, out); return 1; }
        }
        st->locked = -1;
    }
    if (!have_heading) return 0;

    /* 2. ứng viên phía trước, thẳng hướng, gần nhất */
    int best = -1; double bd = 1e9;
    for (int c = 0; c < 2; c++){
        if (cand[c] < 0 || (c == 1 && cand[1] == cand[0])) continue;
        const LaneNode *n = &ix->nodes[cand[c]];
        double d, al, cr, br;
        geom(n, lat, lon, &d, &al, &cr, &br);
        if (d > LOOKAHEAD_M || al < LANE_PASS_M || cr > CROSS_M) continue;
        if (angdiff(heading_deg, n->bearing_d / 10.0) > HEADING_TOL) continue;
        if (d >= BEARING_RELAX_M && angdiff(heading_deg, br) > BEARING_TOL) continue;
        if (d < bd){ bd = d; best = cand[c]; }
    }
    if (best < 0) return 0;
    st->locked = best;
    fill(&ix->nodes[best], bd, out);
    return 1;
}

double lane_lookahead_m(double speed_mps, int have_speed){
    if (!have_speed || !(speed_mps > 0.0)) return LANE_LOOKAHEAD_MIN_M;
    double m = speed_mps * LANE_LOOKAHEAD_SEC;
    if (m < LANE_LOOKAHEAD_MIN_M) m = LANE_LOOKAHEAD_MIN_M;
    if (m > LANE_LOOKAHEAD_MAX_M) m = LANE_LOOKAHEAD_MAX_M;
    return m;
}

#define LANE_NODE_SNAP_M 8.0
int lane_lookup_chain(const LaneIndex *ix,
                      const uint32_t *ways, const double *end_lat, const double *end_lon,
                      const double *cum_m, int n, int have_heading, double lookahead_m,
                      LaneState *st, LaneHint *out, uint32_t *out_way){
    if (out_way) *out_way = 0;
    double gate = (lookahead_m > 0.0) ? lookahead_m : LANE_LOOKAHEAD_MIN_M;
    if (!ix || !ix->nodes || !ix->ways || ix->ver != 3 || !st || !out){ if (st) st->locked = -1; return 0; }
    if (!have_heading || n < 1 || !ways || !end_lat || !end_lon || !cum_m){ st->locked = -1; return 0; }
    double best_cum = 1e30; int best_node = -1; uint32_t best_way = 0;
    for (int i = 0; i < n; i++){
        if (!(cum_m[i] >= LANE_PASS_M && cum_m[i] <= gate)) continue;
        if (cum_m[i] >= best_cum) continue;
        uint32_t way = ways[i];
        uint32_t lo = 0, hi = ix->way_count;
        while (lo < hi){ uint32_t mid = (lo + hi) / 2;
            if (ix->ways[mid].way < way) lo = mid + 1; else hi = mid; }
        if (lo >= ix->way_count || ix->ways[lo].way != way) continue;
        int32_t cand[2] = { ix->ways[lo].fwd_node, ix->ways[lo].rev_node };
        for (int c = 0; c < 2; c++){
            int32_t ni = cand[c];
            if (ni < 0 || (uint32_t)ni >= ix->count) continue;
            const LaneNode *nd = &ix->nodes[ni];
            double dy = (nd->lat - end_lat[i]) * 111320.0;
            double dx = (nd->lon - end_lon[i]) * 111320.0 * cos(end_lat[i] * (M_PI / 180.0));
            if (sqrt(dx*dx + dy*dy) > LANE_NODE_SNAP_M) continue;   /* nút phải ở mút cuối way này */
            if (cum_m[i] < best_cum){ best_cum = cum_m[i]; best_node = ni; best_way = way; }
        }
    }
    if (best_node < 0){ st->locked = -1; return 0; }
    st->locked = best_node;
    fill(&ix->nodes[best_node], best_cum, out);
    if (out_way) *out_way = best_way;
    return 1;
}

unsigned lane_select(const uint8_t dirs[LANE_MAX_LANES], int count, int man){
    unsigned want = 0, alt = 0, r = 0;
    switch (man){
    case LANE_MAN_STRAIGHT:    want = LANE_D_STRAIGHT; break;
    case LANE_MAN_LEFT:        want = LANE_D_LEFT | LANE_D_SHARP_LEFT; break;
    case LANE_MAN_RIGHT:       want = LANE_D_RIGHT | LANE_D_SHARP_RIGHT; break;
    case LANE_MAN_SLIGHT_LEFT: want = LANE_D_SLIGHT_LEFT; alt = LANE_D_LEFT | LANE_D_SHARP_LEFT; break;
    case LANE_MAN_SLIGHT_RIGHT:want = LANE_D_SLIGHT_RIGHT; alt = LANE_D_RIGHT | LANE_D_SHARP_RIGHT; break;
    case LANE_MAN_UTURN:       want = LANE_D_UTURN; break;
    default: return 0;
    }
    if (count > LANE_MAX_LANES) count = LANE_MAX_LANES;
    for (int i = 0; i < count; i++) if (dirs[i] & want) r |= 1u << i;
    if (!r && alt) for (int i = 0; i < count; i++) if (dirs[i] & alt) r |= 1u << i;
    return r;
}

int lane_hud_bytes(int count, unsigned marks, uint8_t out[8]){
    memset(out, 0, 8);
    if (count < 2 || count > LANE_MAX_LANES) return 0;
    marks &= (count >= 32) ? ~0u : ((1u << count) - 1u);
    if (!marks) return 0;
    int start = 0, n = count;
    if (count > 7){
        int lo = 0, hi = count - 1;
        while (!(marks & (1u << lo))) lo++;
        while (!(marks & (1u << hi))) hi--;
        start = (lo + hi) / 2 - 3;
        if (hi - lo + 1 <= 7){
            if (lo < start) start = lo;
            if (hi >= start + 7) start = hi - 6;
        }
        if (start < 0) start = 0;
        if (start > count - 7) start = count - 7;
        n = 7;
    }
    for (int i = 0; i < n; i++) out[i] = (marks & (1u << (start + i))) ? 1 : 22;
    return n;
}

/* ---- demo ---- */
static uint32_t demo_rnd(LaneDemo *d){
    uint32_t x = d->rng ? d->rng : 0x9E3779B9u;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;      /* xorshift32 */
    d->rng = x;
    return x;
}

void lane_demo_init(LaneDemo *d, uint32_t seed){
    memset(d, 0, sizeof *d);
    d->rng = seed ? seed : 0x9E3779B9u;
    d->cycle = -1;
}

static void demo_layout(LaneDemo *d){
    int n = 2 + (int)(demo_rnd(d) % 6u);            /* 2..7 */
    LaneHint *h = &d->hint;
    memset(h, 0, sizeof *h);
    h->lane_count = n;
    int has_l = (demo_rnd(d) % 2u) != 0;
    int has_r = (demo_rnd(d) % 2u) != 0;
    if (!has_l && !has_r) { if (demo_rnd(d) % 2u) has_l = 1; else has_r = 1; }   /* luôn có làn không-thẳng để thấy khác biệt */
    for (int i = 1; i < n - 1; i++) h->dirs[i] = LANE_D_STRAIGHT;
    if (has_l) {
        h->dirs[0] = LANE_D_LEFT;
        if (demo_rnd(d) % 4u == 0) h->dirs[0] |= LANE_D_UTURN;
        else if (demo_rnd(d) % 3u == 0) h->dirs[0] |= LANE_D_STRAIGHT;
    } else h->dirs[0] = LANE_D_STRAIGHT;
    if (has_r) {
        h->dirs[n - 1] = LANE_D_RIGHT;
        if (demo_rnd(d) % 3u == 0) h->dirs[n - 1] |= LANE_D_STRAIGHT;
    } else h->dirs[n - 1] = LANE_D_STRAIGHT;
    int any = 0;
    for (int i = 0; i < n; i++) if (h->dirs[i] & LANE_D_STRAIGHT) any = 1;
    if (!any) h->dirs[n / 2] |= LANE_D_STRAIGHT;
    d->new_layout = 1;
}

int lane_demo_step(LaneDemo *d, long t_ms, LaneHint *out){
    if (t_ms < 0) t_ms = 0;
    long cyc = t_ms / LANE_DEMO_CYCLE_MS, ph = t_ms % LANE_DEMO_CYCLE_MS;
    if (cyc != d->cycle){ d->cycle = cyc; demo_layout(d); }
    if (ph >= LANE_DEMO_ACTIVE_MS) return 0;
    *out = d->hint;
    out->distance_m = (int)(300 - (300L * ph) / LANE_DEMO_ACTIVE_MS);
    return 1;
}

void lane_mandemo_init(LaneManDemo *m, uint32_t seed){
    memset(m, 0, sizeof *m);
    lane_demo_init(&m->d, seed);
    m->key = -1;
}

static void mandemo_layout(LaneDemo *d, int man){
    LaneHint *h = &d->hint;
    int n = 2 + (int)(demo_rnd(d) % 6u);            /* 2..7 */
    memset(h, 0, sizeof *h);
    h->lane_count = n;
    for (int i = 0; i < n; i++) h->dirs[i] = LANE_D_STRAIGHT;
    switch (man){
    case LANE_MAN_LEFT:
    case LANE_MAN_UTURN:
    case LANE_MAN_SLIGHT_LEFT: {
        uint8_t f = man == LANE_MAN_LEFT ? LANE_D_LEFT
                  : man == LANE_MAN_UTURN ? (LANE_D_UTURN | LANE_D_LEFT) : LANE_D_SLIGHT_LEFT;
        h->dirs[0] = f;
        if (man != LANE_MAN_UTURN && demo_rnd(d) % 3u == 0) h->dirs[0] |= LANE_D_STRAIGHT;
        if (man != LANE_MAN_UTURN && n >= 4 && demo_rnd(d) % 2u) h->dirs[1] = f;
        if (demo_rnd(d) % 2u) h->dirs[n - 1] = LANE_D_RIGHT | LANE_D_STRAIGHT;
        break; }
    case LANE_MAN_RIGHT:
    case LANE_MAN_SLIGHT_RIGHT: {
        uint8_t f = man == LANE_MAN_RIGHT ? LANE_D_RIGHT : LANE_D_SLIGHT_RIGHT;
        h->dirs[n - 1] = f;
        if (demo_rnd(d) % 3u == 0) h->dirs[n - 1] |= LANE_D_STRAIGHT;
        if (n >= 4 && demo_rnd(d) % 2u) h->dirs[n - 2] = f;
        if (demo_rnd(d) % 2u) h->dirs[0] = LANE_D_LEFT | LANE_D_STRAIGHT;
        break; }
    default:                                        /* straight: giữa là thẳng, mép có thể rẽ */
        if (n >= 3 && demo_rnd(d) % 2u) h->dirs[0] = LANE_D_LEFT;
        if (n >= 3 && demo_rnd(d) % 2u) h->dirs[n - 1] = LANE_D_RIGHT;
        break;
    }
}

int lane_mandemo_step(LaneManDemo *m, int man, int key, int mdist_m, LaneHint *out){
    if (man < 0){ m->have_layout = 0; m->key = -1; m->last_dist = -1; return 0; }
    /* Khoảng cách chưa biết (Google Maps gửi manoeuvre không có số) = sắp tới: hiện với 0 m.
     * Biết <-> chưa biết KHÔNG sinh lại bố cục (chỉ key/đổi manoeuvre hoặc nhảy khoảng cách). */
    const int known = mdist_m >= 0;
    if (!known) mdist_m = 0;
    if (!m->have_layout || key != m->key || (known && m->last_dist >= 0 && mdist_m > m->last_dist + 60)){
        mandemo_layout(&m->d, man);
        m->key = key; m->have_layout = 1;
    }
    m->last_dist = known ? mdist_m : -1;
    if (mdist_m > LANE_DEMO_MAN_MAX_M) return 0;
    *out = m->d.hint;
    out->distance_m = mdist_m;
    return 1;
}

int lane_idle_man(const LaneHint *h){
    static const struct { unsigned mask; int man; } cls[5] = {
        { LANE_D_RIGHT | LANE_D_SHARP_RIGHT, LANE_MAN_RIGHT },
        { LANE_D_LEFT | LANE_D_SHARP_LEFT, LANE_MAN_LEFT },
        { LANE_D_RIGHT | LANE_D_SHARP_RIGHT | LANE_D_SLIGHT_RIGHT, LANE_MAN_SLIGHT_RIGHT },
        { LANE_D_LEFT | LANE_D_SHARP_LEFT | LANE_D_SLIGHT_LEFT, LANE_MAN_SLIGHT_LEFT },
        { LANE_D_UTURN, LANE_MAN_UTURN } };
    int n, i, c;
    if (!h || h->lane_count < 2) return -1;
    n = h->lane_count > LANE_MAX_LANES ? LANE_MAX_LANES : h->lane_count;
    for (i = 0; i < n; i++) if (h->dirs[i] & LANE_D_STRAIGHT) return LANE_MAN_STRAIGHT;
    for (c = 0; c < 5; c++){
        int all = 1;
        for (i = 0; i < n; i++) if (!(h->dirs[i] & cls[c].mask)) { all = 0; break; }
        if (all) return cls[c].man;
    }
    return -1;
}

unsigned lane_marks_for(const LaneHint *h, int guid, int has_man, int man, int mdist_m, int demo){
    int use = LANE_MAN_STRAIGHT;
    if (!guid){
        int im = lane_idle_man(h);
        return im < 0 ? 0 : lane_select(h->dirs, h->lane_count, im);
    }
    if (guid && has_man){
        if (demo){
            /* Demo: nút giả không liên quan tuyến -> không bao giờ ẩn. */
            if (mdist_m < 0) mdist_m = 0;
            if (man >= 0 &&
                mdist_m >= h->distance_m - 40 && mdist_m <= h->distance_m + 40){
                unsigned m = lane_select(h->dirs, h->lane_count, man);
                if (m) return m;
            }
            return lane_select(h->dirs, h->lane_count, LANE_MAN_STRAIGHT);
        }
        if (mdist_m < 0){
            /* Khoảng cách manoeuvre không rõ: nút <= 300 m và có làn khớp -> làn manoeuvre, không thì không làn. */
            if (h->distance_m > LANE_DEMO_MAN_MAX_M) return 0;
            /* man<0 (không ánh xạ được hướng, vd bùng binh) -> làn thẳng, không ẩn. */
            return lane_select(h->dirs, h->lane_count, man < 0 ? LANE_MAN_STRAIGHT : man);
        }
        if (mdist_m < h->distance_m - 40) return 0;
        if (mdist_m <= h->distance_m + 40){
            if (man >= 0) use = man;   /* man<0: không ánh xạ -> làn thẳng */
        }
    }
    return lane_select(h->dirs, h->lane_count, use);
}

int lane_idle_frame(const LaneHint *h, LaneIdleFrame *out){
    int man, d;
    unsigned marks;
    memset(out, 0, sizeof *out);
    if (!h) return 0;
    man = lane_idle_man(h);
    if (man < 0 || h->distance_m < 0 || h->distance_m > LANE_IDLE_MAX_M) return 0;
    marks = lane_select(h->dirs, h->lane_count, man);
    if (!marks) return 0;
    switch (man){
    case LANE_MAN_LEFT:         out->turn_event = 4;  out->turn_side = 1; break;
    case LANE_MAN_RIGHT:        out->turn_event = 4;  out->turn_side = 2; break;
    case LANE_MAN_SLIGHT_LEFT:  out->turn_event = 3;  out->turn_side = 1; break;
    case LANE_MAN_SLIGHT_RIGHT: out->turn_event = 3;  out->turn_side = 2; break;
    case LANE_MAN_UTURN:        out->turn_event = 6;  out->turn_side = 1; break;
    default:                    out->turn_event = 14; out->turn_side = 3; break;
    }
    d = h->distance_m > 0 ? h->distance_m : 0;
    if (d < LANE_PASS_M) return 0;                 /* reached/passed: lanes off at once */
    if (d >= LANE_EXACT_M) d = (d + 5) / 10 * 10;  /* < LANE_EXACT_M: exact metres */
    if (d < 1000){ out->distance_unit = 1; out->distance_dec = d * 10; }
    else         { out->distance_unit = 3; out->distance_dec = (d + 50) / 100; }
    out->man = man;
    out->marks = marks;
    return 1;
}
