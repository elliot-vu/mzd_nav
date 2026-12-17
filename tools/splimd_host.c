/* splimd_host.c — công cụ TEST trên máy host cho engine giới hạn tốc độ (core/).
 *
 * Thay thế splimd cũ khi cần thử thuật toán ngoài xe. Dùng đúng core/ mà .so dùng
 * (index + map-match + nmea + LDS), nhưng KHÔNG ghi file /data_persist/splim.
 *
 *   splimd_host <idx> --stdin        đọc NMEA RMC từ stdin
 *   splimd_host <idx> --lds [sock]   hỏi com.jci.lds.data qua D-Bus (mặc định /tmp/dbus_service_socket)
 *   splimd_host <idx> --check        chỉ mở + validate idx (exit 0 = tốt, 1 = hỏng)
 *   -v                               in thêm 1 dòng cho mỗi fix
 *   --lanes <vn_lanes_<nguồn>.idx>           bật tra cứu làn (kèm --stdin/--lds/--check); <idx> tốc độ có thể bỏ
 *   --maneuver <left|right|straight|slight_left|slight_right|uturn> --mdist <m>
 *                                    giả lập manoeuvre CarPlay đang hiển thị (cách `m` mét) để thử
 *                                    luật chọn làn khi có CarPlay guidance
 *   --autostreet                     mô phỏng máy trạng thái Auto Street/Lane (in các lần ghi CHudNavigation)
 *   --demo                           in chu kỳ DEMO làn (60 s mô phỏng, tua nhanh, không cần idx/GPS)
 *
 * Ra stdout (mỗi lần ĐỔI): "val=<km/h> mode=<0 none|1 steady|2 blink>" — cùng khuôn với
 * dòng log của splimd cũ (kể cả khi mất fix > 5s -> val=0 mode=0).
 * Build: make host */
#define _GNU_SOURCE
#include "lane_log.h"
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/select.h>
#include <unistd.h>
#include <time.h>

#include <math.h>
#include <ctype.h>
#include "splim_index.h"
#include "lds_gps.h"
#include "nmea.h"
#include "splim_util.h"
#include "lane_index.h"
#include "autostreet.h"
#include "gps_filter.h"
#include "lane_loss.h"

#define FIX_TIMEOUT_MS 5000
#define LDS_POLL_MS    500
#define TICK_MS        100

static volatile sig_atomic_t g_stop = 0;
static void on_sig(int s){ (void)s; g_stop = 1; }

static void to_stderr(void *ud, const char *lvl, const char *msg){
    (void)ud; fprintf(stderr, "splimd_host[%s]: %s\n", lvl, msg);
}

static const char *man_name(int m){
    static const char *n[] = { "straight", "left", "right", "slight_left", "slight_right", "uturn" };
    return (m >= 0 && m < 6) ? n[m] : "none";
}

static int man_parse(const char *v){
    for (int i = 0; i < 6; i++) if (!strcmp(v, man_name(i))) return i;
    return -2;
}

/* in dòng hint + 8 byte HUD, theo đúng luật của hud_send (guid = có CarPlay manoeuvre) */
static int g_demo_rule = 0;   /* --demo: luật demo của lane_marks_for */
static void print_lane(const char *tag, const LaneHint *h, int guid, int man, int mdist){
    unsigned marks = lane_marks_for(h, guid, guid, man, mdist, g_demo_rule);
    uint8_t b[8];
    lane_hud_bytes(h->lane_count, marks, b);
    char d[LANE_MAX_LANES * 3 + 1]; int o = 0;
    for (int i = 0; i < h->lane_count; i++) o += sprintf(d + o, "%02x ", h->dirs[i]);
    printf("%s lanes=%d dist=%dm dirs=[%s] marks=0x%x bytes=%u %u %u %u %u %u %u %u%s\n", tag,
           h->lane_count, h->distance_m, d, marks, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
           guid ? " (carplay)" : "");
}


/* Mô phỏng máy trạng thái Auto Street/Lane (core/autostreet.*), đồng hồ giả bước 100 ms, "xe" = registry/getter.
 * Mô hình xe: ghi (cả 2 mode) làm getter = giá trị ghi sau 300 ms (HUD echo -> registry). Getter đọc mỗi 1 s (mới <= 1,1 s).
 * Kịch bản chính: 0-60 s hint demo (10 s có / 10 s không), 60-75 s hint chớp 1 s/2 s (thử throttle).
 * Thêm: (a) xe đang sẵn 3 -> không ghi; (b) echo cũ: getter tự lật về 3 sau khi đã về 4 -> phải gửi lại 4;
 * (c) echo kẹt vĩnh viễn -> chỉ 5 lần gửi lại rồi nghỉ 60 s; (d) tắt autostreet khi đang giữ 3 -> ghi 4 đúng 1 lần. */
typedef struct { AutoStreet st; int car, pend; long apply_at; long last_read; int cur; int nw, gap_ok; long last_wr; } AsSim;

static void as_sim_init(AsSim *m, int mode, int car){
    as_init(&m->st); as_set_mode(&m->st, mode);
    m->car = car; m->pend = 0; m->apply_at = 0; m->last_read = -10000; m->cur = 0; m->nw = 0; m->gap_ok = 1; m->last_wr = -1;
}
/* 1 bước mô phỏng: trả về giá trị ghi (0 = không). stuck: ghi bị "xe" bỏ qua (echo cũ ghi đè). */
static int as_sim_tick(AsSim *m, long t, int active, int hint, int verbose, const char *tag){
    if (m->pend && t >= m->apply_at){ m->car = m->pend; m->pend = 0; }
    if (t - m->last_read >= 1000){ m->last_read = t; m->cur = m->car; }     /* getter: đọc mỗi 1 s */
    int cur = (t - m->last_read <= 1100) ? m->cur : 0;
    int op = 0, w = as_step(&m->st, t, active, hint, cur, &op);
    if (!w && m->st.need_read){ m->last_read = t; m->cur = m->car; w = as_step(&m->st, t, active, hint, m->car, &op); }   /* đọc ép */
    if (m->st.ev == AS_EV_SKIP && verbose) printf("%s t=%6ld  skip (already %d)\n", tag, t, m->st.ev_cur);
    if (m->st.ev == AS_EV_ENFORCE && verbose) printf("%s t=%6ld  enforce getter=%d want=%d (retry %d)\n", tag, t, m->st.ev_cur, m->st.ev_want, m->st.ev_retry);
    if (m->st.ev == AS_EV_BACKOFF && verbose) printf("%s t=%6ld  back off (getter=%d want=%d)\n", tag, t, m->st.ev_cur, m->st.ev_want);
    if (w){
        if (verbose) printf("%s t=%6ld  WRITE %d (hint=%d) state_op=%d\n", tag, t, w, hint, op);
        if (m->last_wr >= 0 && t - m->last_wr < AS_DWELL_MS) m->gap_ok = 0;
        m->last_wr = t; m->nw++;
        m->pend = w; m->apply_at = t + 300;
    }
    return w;
}

static int autostreet_sim_mode(int mode){
    AsSim m; as_sim_init(&m, mode, 4);
    LaneDemo d; lane_demo_init(&d, 12345u);
    int ok = 1, last_ready = -1;
    printf("=== mode %d (%s) ===\n", mode, mode == AS_MODE_SETTINGS ? "Settings / registry" : "HUD direct / VBS");
    for (long t = 0; t <= 100000; t += 100){
        LaneHint h; int hint;
        if (t < 60000) hint = lane_demo_step(&d, t, &h);
        else if (t < 75000) hint = (t % 2000) < 1000;
        else hint = 0;
        as_sim_tick(&m, t, 1, hint, 1, "main");
        int rd = as_lanes_ready(&m.st, t, 1);
        if (rd != last_ready){ printf("main t=%6ld  lanes_ready=%d (hint=%d car=%d)\n", t, rd, hint, m.car); last_ready = rd; }
    }
    if (!m.gap_ok) { printf("main: throttle VIOLATED\n"); ok = 0; }
    if (m.car != 4) { printf("main: end car=%d (want 4) VIOLATED\n", m.car); ok = 0; }

    /* (a) xe đang sẵn 3, cần làn: không được ghi; ready ngay. Hết hint+hold -> ghi 4 */
    AsSim a; as_sim_init(&a, mode, 3);
    int wa = 0, ready_now = 0;
    for (long t = 0; t <= 12000; t += 100){
        int hint = t < 5000;
        if (t == 1000) ready_now = 0;
        wa += as_sim_tick(&a, t, 1, hint, 1, "alr3") == 3;
        if (t == 1000) ready_now = as_lanes_ready(&a.st, t, 1);
    }
    int a_ok = wa == 0 && ready_now && a.car == 4 && a.nw == 1;
    printf("already-at-target (3): writes of 3=%d ready_immediately=%d total_writes=%d -> %s\n", wa, ready_now, a.nw, a_ok ? "OK" : "VIOLATED");
    /* sẵn 4, không cần làn: không đụng gì */
    AsSim a2; as_sim_init(&a2, mode, 4);
    for (long t = 0; t <= 20000; t += 100) as_sim_tick(&a2, t, 1, 0, 0, "idle");
    int a2_ok = a2.nw == 0;
    printf("idle on 4 without lanes: writes=%d -> %s\n", a2.nw, a2_ok ? "OK" : "VIOLATED");

    /* (b) echo cũ: sau khi về 4, getter lật về 3 không có ghi nào của ta -> gửi lại 4 */
    AsSim b; as_sim_init(&b, mode, 4);
    int rewr4 = 0, flipped = 0;
    for (long t = 0; t <= 40000; t += 100){
        int hint = t >= 1000 && t < 4000;
        if (t == 20000){ b.car = 3; flipped = 1; printf("stale t=%6ld  [stale echo] getter flips to 3\n", t); }
        int w = as_sim_tick(&b, t, 1, hint, 1, "stale");
        if (flipped && w == 4) rewr4++;
    }
    int b_ok = rewr4 == 1 && b.car == 4 && b.gap_ok;
    printf("stale echo -> resend 4: resends=%d final=%d -> %s\n", rewr4, b.car, b_ok ? "OK" : "VIOLATED");

    /* (c) echo kẹt: xe luôn lật về 3 -> tối đa 5 lần gửi lại liên tiếp rồi nghỉ 60 s */
    AsSim c; as_sim_init(&c, mode, 4);
    int c_w4 = 0, c_back = 0; long first_back = -1, next_w = -1;
    for (long t = 0; t <= 200000; t += 100){
        int hint = t >= 1000 && t < 4000;
        if (t > 8000 && c.pend == 0 && c.car == 4) c.car = 3;       /* mọi lần ghi 4 đều bị echo cũ kéo về 3 */
        int w = as_sim_tick(&c, t, 1, hint, 0, "stuck");
        if (c.st.ev == AS_EV_BACKOFF){ c_back++; if (first_back < 0) first_back = t; }
        if (t > 8000 && w == 4){ c_w4++; if (first_back >= 0 && next_w < 0) next_w = t; }
    }
    int c_ok = c_back >= 1 && c_w4 >= AS_ENFORCE_MAX && next_w - first_back >= AS_BACKOFF_MS && c.gap_ok;
    printf("stuck echo: resends=%d backoffs=%d first_backoff=%ld next_write=%ld -> %s\n", c_w4, c_back, first_back, next_w, c_ok ? "OK" : "VIOLATED");

    /* (d) tắt khi đang giữ 3 -> ghi 4 một lần rồi dừng; tắt khi chưa từng giữ 3 -> không ghi */
    AsSim e; as_sim_init(&e, mode, 4);
    for (long t = 0; t <= 20000; t += 100){
        int hint = t < 4000;
        int active = t < 3000;                                       /* autostreet bị tắt lúc 3 s (đang giữ 3) */
        as_sim_tick(&e, t, active, active ? hint : 0, 0, "off");
    }
    int e_ok = e.nw == 2 && e.car == 4 && !e.st.switched;           /* 1 lần ghi 3, 1 lần ghi 4 */
    AsSim f; as_sim_init(&f, mode, 3);
    for (long t = 0; t <= 20000; t += 100) as_sim_tick(&f, t, 0, 0, 0, "off0");
    int f_ok = f.nw == 0;
    printf("disable while holding 3: writes=%d final=%d; disabled never engaged: writes=%d -> %s\n", e.nw, e.car, f.nw, (e_ok && f_ok) ? "OK" : "VIOLATED");

    /* đổi phương pháp khi đang switched: as_set_mode không được đổi */
    AutoStreet s2; int op = 0; as_init(&s2); as_set_mode(&s2, mode);
    as_step(&s2, 0, 1, 1, 4, &op);                                   /* chuyển 3 */
    int kept = !as_set_mode(&s2, mode == 1 ? 2 : 1) && s2.mode == mode;
    printf("mode-switch-while-switched keeps old method: %s\n", kept ? "OK" : "VIOLATED");

    /* crash recovery: state file còn, không cần làn -> bảo đảm 4 (kiểm trước khi ghi) */
    AsSim r; as_sim_init(&r, mode, 3); as_resume(&r.st, mode);
    for (long t = 0; t <= 8000; t += 100) as_sim_tick(&r, t, 1, 0, 1, "recov");
    AsSim r2; as_sim_init(&r2, mode, 4); as_resume(&r2.st, mode);
    for (long t = 0; t <= 8000; t += 100) as_sim_tick(&r2, t, 1, 0, 1, "recov4");
    int r_ok = r.nw == 1 && r.car == 4 && r2.nw == 0 && !r.st.switched && !r2.st.switched;
    printf("crash recovery: from 3 writes=%d final=%d; already 4 writes=%d -> %s\n", r.nw, r.car, r2.nw, r_ok ? "OK" : "VIOLATED");

    printf("main writes=%d min_gap>=%dms: %s\n", m.nw, AS_DWELL_MS, m.gap_ok ? "OK" : "VIOLATED");
    return (ok && a_ok && a2_ok && b_ok && c_ok && e_ok && f_ok && kept && r_ok) ? 0 : 1;
}
static int autostreet_sim(void){
    int a = autostreet_sim_mode(AS_MODE_HUD);
    int b = autostreet_sim_mode(AS_MODE_SETTINGS);
    return a || b;
}

/* ---- --query: mỗi dòng stdin "lat lon [hdg]" -> 1 dòng JSON (dùng đúng matcher của engine) ---- */
#define Q_CAP 4000
static int q_rd_i32(const uint8_t *p){ int32_t v; memcpy(&v, p, 4); return v; }
static uint32_t q_rd_u32(const uint8_t *p){ uint32_t v; memcpy(&v, p, 4); return v; }
static void q_put_seg(const uint8_t *s, int *n){
    printf("%s[%.6f,%.6f,%.6f,%.6f]", *n ? "," : "",
           q_rd_i32(s) / 1e7, q_rd_i32(s + 4) / 1e7, q_rd_i32(s + 8) / 1e7, q_rd_i32(s + 12) / 1e7);
    (*n)++;
}
static void q_print_q(double lat, double lon, double hdg, int have, double look){
    printf("\"q\":{\"lat\":%.6f,\"lon\":%.6f,\"hdg\":", lat, lon);
    if (have) printf("%.1f", hdg); else printf("null");
    printf(",\"have_hdg\":%d,\"look\":%.0f}", have, look);
}
/* ---- bbox: phát MỌI segment có ít nhất 1 đầu mút nằm trong khung, duyệt qua lưới ---- */
#define BB_CAP 20000
static int bb_find(const SplimIndex *ix, int32_t key){        /* nhị phân trên cell dir (như cell_find) */
    int lo = 0, hi = (int)ix->ncells - 1;
    while (lo <= hi){
        int mid = (lo + hi) >> 1;
        int32_t k = q_rd_i32(ix->cells + (size_t)mid * 12);
        if (k == key) return mid;
        if (k < key) lo = mid + 1; else hi = mid - 1;
    }
    return -1;
}
static void run_bbox(const SplimIndex *ix, uint8_t *visited, double minlat, double minlon, double maxlat, double maxlon){
    int n = 0, trunc = 0;
    if (visited) memset(visited, 0, ix->nsegs);
    double cs = ix->cell;
    double fc0 = floor((minlon - ix->lon0) / cs), fc1 = floor((maxlon - ix->lon0) / cs);
    double fr0 = floor((minlat - ix->lat0) / cs), fr1 = floor((maxlat - ix->lat0) / cs);
    long c0 = fc0 < 0 ? 0 : (fc0 > (double)ix->ncols ? (long)ix->ncols : (long)fc0);
    long c1 = fc1 < 0 ? -1 : (fc1 >= (double)ix->ncols ? (long)ix->ncols - 1 : (long)fc1);
    long r0 = fr0 < 0 ? 0 : (fr0 > (double)ix->nrows ? (long)ix->nrows : (long)fr0);
    long r1 = fr1 < 0 ? -1 : (fr1 >= (double)ix->nrows ? (long)ix->nrows - 1 : (long)fr1);
    printf("{\"bbox\":1,\"segs\":[");
    for (long r = r0; r <= r1 && !trunc; r++){
        for (long c = c0; c <= c1 && !trunc; c++){
            int ci = bb_find(ix, (int32_t)(r * (long)ix->ncols + c));
            if (ci < 0) continue;
            const uint8_t *cp = ix->cells + (size_t)ci * 12;
            uint32_t start = q_rd_u32(cp + 4), cnt = q_rd_u32(cp + 8);
            if (start > ix->nsegrefs || cnt > ix->nsegrefs - start) continue;   /* bảo vệ biên */
            for (uint32_t k = 0; k < cnt; k++){
                uint32_t si = q_rd_u32(ix->segids + (size_t)(start + k) * 4);
                if (si >= ix->nsegs) continue;
                if (visited){ if (visited[si]) continue; visited[si] = 1; }
                const uint8_t *sg = ix->segs + (size_t)si * 22;
                double la1 = q_rd_i32(sg) / 1e7, lo1 = q_rd_i32(sg + 4) / 1e7;
                double la2 = q_rd_i32(sg + 8) / 1e7, lo2 = q_rd_i32(sg + 12) / 1e7;
                int in1 = la1 >= minlat && la1 <= maxlat && lo1 >= minlon && lo1 <= maxlon;
                int in2 = la2 >= minlat && la2 <= maxlat && lo2 >= minlon && lo2 <= maxlon;
                if (!in1 && !in2) continue;
                if (n >= BB_CAP){ trunc = 1; break; }
                printf("%s[%.6f,%.6f,%.6f,%.6f,%u,%u,%u]", n ? "," : "", la1, lo1, la2, lo2,
                       (unsigned)q_rd_u32(sg + 18), (unsigned)sg[16], (unsigned)sg[17]);
                n++;
            }
        }
    }
    printf("],\"n\":%d,\"truncated\":%d}\n", n, trunc);
    fflush(stdout);
}
static int run_query(const SplimIndex *ix, const LaneIndex *tix){
    char line[512];
    uint8_t *visited = ix->nsegs ? (uint8_t *)malloc(ix->nsegs) : NULL;   /* NULL -> bỏ dedup, vẫn có cap */
    while (fgets(line, sizeof line, stdin)){
        if (!strncmp(line, "bbox", 4) && (line[4] == ' ' || line[4] == '\t')){
            double a, b, c, d;
            if (sscanf(line + 4, "%lf %lf %lf %lf", &a, &b, &c, &d) == 4) run_bbox(ix, visited, a, b, c, d);
            continue;
        }
        char t3[64] = {0}, t4[64] = {0}; double lat, lon, hdg = 0, spd = 0; int have = 0, have_spd = 0;
        int n = sscanf(line, "%lf %lf %63s %63s", &lat, &lon, t3, t4);
        if (n < 2) continue;                               /* dòng hỏng: bỏ qua */
        if (n >= 3 && strcmp(t3, "nan") && strcmp(t3, "-")){
            char *e; hdg = strtod(t3, &e);
            if (e != t3 && hdg == hdg) have = 1; else hdg = 0;
        }
        if (n >= 4 && strcmp(t4, "nan") && strcmp(t4, "-")){
            char *e; spd = strtod(t4, &e);
            if (e != t4 && spd == spd && spd >= 0.0) have_spd = 1; else spd = 0;
        }
        double course = have ? hdg : 0;
        double look = lane_lookahead_m(spd, have_spd);
        SplimMatchState ms; splim_match_init(&ms);
        int val = 0, mode = 0; uint32_t gid = 0;
        splim_match(ix, &ms, lat, lon, course, have, &val, &mode, &gid);
        if (!gid){ printf("{\"ok\":0,"); q_print_q(lat, lon, hdg, have, look); printf("}\n"); fflush(stdout); continue; }
        LaneState tst; lane_state_init(&tst);
        LaneHint lh; memset(&lh, 0, sizeof lh);
        int present = 0; uint32_t gid2 = 0;
        SplimChain wc;
        if (tix && tix->count && splim_way_chain(ix, gid, lat, lon, course, have, look + 20.0, &wc) == 0
            && lane_lookup_chain(tix, wc.way, wc.end_lat, wc.end_lon, wc.cum_m, wc.n, have, look, &tst, &lh, &gid2) == 1
            && tst.locked >= 0 && (uint32_t)tst.locked < tix->count){
            present = 1;
        }
        printf("{\"ok\":1,"); q_print_q(lat, lon, hdg, have, look);
        printf(",\"speed\":{\"gid\":%u,\"limit\":%d,\"mode\":%d,\"segs\":[", (unsigned)gid, val, mode);
        /* quét 1 lượt: gom đoạn của way khớp và của seg300; mỗi danh sách tối đa Q_CAP */
        static uint32_t ns[Q_CAP]; static uint32_t nn = 0;      /* chỉ số segment node_segs */
        nn = 0;
        int cnt = 0;
        for (uint32_t i = 0; i < ix->nsegs; i++){
            const uint8_t *s = ix->segs + (size_t)i * 22;
            uint32_t w = q_rd_u32(s + 18);
            if (w == gid && cnt < Q_CAP) q_put_seg(s, &cnt);
            if (present && gid2 && w == gid2 && nn < Q_CAP) ns[nn++] = i;
        }
        printf("]},\"lane\":");
        if (!present) printf("{\"present\":0}");
        else {
            const LaneNode *nd = &tix->nodes[tst.locked];
            int lc = nd->lane_count; if (lc > LANE_MAX_LANES) lc = LANE_MAX_LANES;
            printf("{\"present\":1,\"dist\":%d,\"seg300\":%u,\"node_idx\":%d,\"node\":[%.6f,%.6f],\"nbrg\":%.1f,\"lanes\":%d,\"dirs\":[",
                   lh.distance_m, (unsigned)gid2, tst.locked, nd->lat, nd->lon, nd->bearing_d / 10.0, lc);
            for (int k = 0; k < lc; k++) printf("%s%d", k ? "," : "", nd->dirs[k]);
            printf("],\"node_segs\":[");
            int c2 = 0;
            for (uint32_t k = 0; k < nn; k++) q_put_seg(ix->segs + (size_t)ns[k] * 22, &c2);
            printf("]}");
        }
        printf("}\n"); fflush(stdout);
    }
    free(visited);
    return 0;
}


/* GPS filter (giống engine). --nofilter: pass-through. t_ms: đồng hồ ảo lấy từ trường giờ RMC. */
static int g_nofilter = 0;
static GpsFilter g_gf;
static unsigned g_gf_flags = 0;
static GpsFix g_rawfix;
static long rmc_time_ms(const char *line, long prev)
{
    const char *p = strchr(line, ',');
    if (p && isdigit((unsigned char)p[1]) && isdigit((unsigned char)p[2]) && isdigit((unsigned char)p[3]) &&
        isdigit((unsigned char)p[4]) && isdigit((unsigned char)p[5]) && isdigit((unsigned char)p[6])) {
        int hh = (p[1]-'0')*10 + (p[2]-'0'), mm = (p[3]-'0')*10 + (p[4]-'0');
        double ss = atof(p + 5);
        return (long)((hh * 3600.0 + mm * 60.0 + ss) * 1000.0 + 0.5);
    }
    return prev + 1000;
}
static void filter_fix(GpsFix *f, long t_ms)
{
    g_rawfix = *f;
    if (g_nofilter) { g_gf_flags = 0; return; }
    GpsFix o;
    g_gf_flags = gps_filter_step(&g_gf, t_ms, f, &o);
    *f = o;
}

int main(int argc, char **argv){
    if (argc > 1 && !strcmp(argv[1], "--marks-selftest")){   /* test lane_marks_for: man<0 -> làn thẳng */
        LaneHint h; memset(&h, 0, sizeof h);
        h.lane_count = 3; h.dirs[0] = LANE_D_LEFT; h.dirs[1] = LANE_D_STRAIGHT; h.dirs[2] = LANE_D_STRAIGHT | LANE_D_RIGHT;
        int bad = 0;
        h.distance_m = 118; bad += lane_marks_for(&h, 1, 1, -1, 100, 0) == 0;   /* in-window, man<0 */
        h.distance_m = 200; bad += lane_marks_for(&h, 1, 1, -1, -1, 0) == 0;    /* nodist, node 200 */
        h.distance_m = 350; bad += lane_marks_for(&h, 1, 1, -1, -1, 0) != 0;    /* nodist, node>300 */
        h.distance_m = 118; bad += lane_marks_for(&h, 1, 1, -1, 50, 0) != 0;    /* rẽ trước nút */
        h.distance_m = 118; bad += lane_marks_for(&h, 1, 1, LANE_MAN_STRAIGHT, 100, 0) == 0;
        {   /* lane_idle_man + guid=0 */
            LaneHint g; memset(&g, 0, sizeof g); g.lane_count = 2;
            g.dirs[0] = g.dirs[1] = LANE_D_RIGHT;
            bad += lane_idle_man(&g) != LANE_MAN_RIGHT || lane_marks_for(&g, 0, 0, -1, -1, 0) != 0x3;
            g.dirs[0] = LANE_D_STRAIGHT | LANE_D_LEFT; g.dirs[1] = LANE_D_RIGHT;
            bad += lane_idle_man(&g) != LANE_MAN_STRAIGHT || lane_marks_for(&g, 0, 0, -1, -1, 0) != 0x1;
            g.dirs[0] = LANE_D_LEFT; g.dirs[1] = LANE_D_RIGHT;
            bad += lane_idle_man(&g) != -1 || lane_marks_for(&g, 0, 0, -1, -1, 0) != 0;
            g.dirs[0] = LANE_D_RIGHT; g.dirs[1] = LANE_D_SLIGHT_RIGHT;
            bad += lane_idle_man(&g) != LANE_MAN_SLIGHT_RIGHT || lane_marks_for(&g, 0, 0, -1, -1, 0) != 0x2;
            g.dirs[0] = LANE_D_LEFT; g.dirs[1] = LANE_D_LEFT | LANE_D_UTURN;
            bad += lane_idle_man(&g) != LANE_MAN_LEFT;
        }
        {   /* lane_hold: nút bearing 0 (Bắc) tại (21.0, 105.0) */
            LaneNode nd; memset(&nd, 0, sizeof nd);
            nd.lat = 21.0; nd.lon = 105.0; nd.bearing_d = 0; nd.lane_count = 3;
            nd.dirs[0] = LANE_D_LEFT; nd.dirs[1] = LANE_D_STRAIGHT; nd.dirs[2] = LANE_D_STRAIGHT;
            LaneIndex ix; memset(&ix, 0, sizeof ix); ix.nodes = &nd; ix.count = 1;
            LaneHint o; double m = 1.0 / 111320.0;
            bad += !lane_hold(&ix, 0, 21.0 - 80 * m, 105.0, 0, 1, &o);           /* phía trước 80 m */
            bad += o.distance_m < 78 || o.distance_m > 82;
            bad += !lane_hold(&ix, 0, 21.0 - 80 * m, 105.0, 0, 0, &o);           /* dừng (không heading) */
            bad += lane_hold(&ix, 0, 21.0 + 20 * m, 105.0, 0, 1, &o);            /* đã qua > 15 m */
            bad += lane_hold(&ix, 0, 21.0 - 400 * m, 105.0, 0, 1, &o);           /* quá xa */
            bad += lane_hold(&ix, 0, 21.0 - 80 * m, 105.0, 180, 1, &o);          /* lệch hướng */
            bad += lane_hold(&ix, 5, 21.0, 105.0, 0, 1, &o);                      /* nút không hợp lệ */
        }
        {   /* LaneHoldGuard */
            LaneHoldGuard g; uint32_t ch[3] = {10, 11, 12};
            double m = 1.0 / 111320.0; int k, keep;
            lane_hold_guard_init(&g); lane_hold_guard_set_chain(&g, ch, 3); lane_hold_guard_start(&g, 21.0, 105.0);
            keep = 1; for (k = 0; k < 3; k++) keep = lane_hold_guard_step(&g, 1, 99, 21.0 + 20 * m, 105.0);
            bad += keep != 0;                                   /* (a) đường song song, đã đi 20 m -> bỏ */
            lane_hold_guard_set_chain(&g, ch, 3); lane_hold_guard_start(&g, 21.0, 105.0);
            keep = 1; for (k = 0; k < 10; k++) keep &= lane_hold_guard_step(&g, 1, 99, 21.0 + 3 * m, 105.0);
            bad += keep != 1;                                   /* (b) jitter < 10 m -> giữ */
            lane_hold_guard_set_chain(&g, ch, 3); lane_hold_guard_start(&g, 21.0, 105.0);
            keep = 1; for (k = 0; k < 6; k++) keep &= lane_hold_guard_step(&g, 1, 11, 21.0 + 30 * m, 105.0);
            bad += keep != 1;                                   /* (c) trong chuỗi -> giữ */
            lane_hold_guard_set_chain(&g, ch, 3); lane_hold_guard_start(&g, 21.0, 105.0);
            keep = lane_hold_guard_step(&g, 1, 99, 21.0 + 20 * m, 105.0);
            keep &= lane_hold_guard_step(&g, 1, 99, 21.0 + 20 * m, 105.0);
            keep &= lane_hold_guard_step(&g, 1, 10, 21.0 + 20 * m, 105.0);
            keep &= lane_hold_guard_step(&g, 1, 99, 21.0 + 20 * m, 105.0);
            keep &= lane_hold_guard_step(&g, 1, 99, 21.0 + 20 * m, 105.0);
            bad += keep != 1;                                   /* (d) 2 lệch, 1 đúng, 2 lệch -> giữ */
        }
        printf("marks-selftest %s\n", bad ? "FAIL" : "OK"); return bad ? 1 : 0;
    }
    const char *idx_path = NULL, *lds_sock = "/tmp/dbus_service_socket";
    int query = 0, lanes_check = 0, have_way = 0; unsigned long way_id = 0;
    int use_stdin = 0, use_lds = 0, check = 0, verbose = 0, demo = 0, as_sim = 0;
    const char *lanes_path = NULL; const char *track_path = NULL; const char *lane_log_path = NULL; const char *loss_log_path = NULL; long vt_ms = 0; const char *src_name = "hkt"; int man = -1, mdist = -1, mdist_set = 0;
    for (int i = 1; i < argc; i++){
        if (!strcmp(argv[i], "--stdin")) use_stdin = 1;
        else if (!strcmp(argv[i], "--lds")){
            use_lds = 1;
            if (i + 1 < argc && argv[i+1][0] != '-') lds_sock = argv[++i];
        }
        else if (!strcmp(argv[i], "--check")) check = 1;
        else if (!strcmp(argv[i], "--query")) query = 1;
        else if (!strcmp(argv[i], "--lanes-check")) lanes_check = 1;
        else if (!strcmp(argv[i], "--way") && i + 1 < argc){ way_id = strtoul(argv[++i], NULL, 10); have_way = 1; }
        else if (!strcmp(argv[i], "-v")) verbose = 1;
        else if (!strcmp(argv[i], "--demo")) demo = 1;
        else if (!strcmp(argv[i], "--autostreet")) as_sim = 1;
        else if (!strcmp(argv[i], "--lanes") && i + 1 < argc) lanes_path = argv[++i];
        else if (!strcmp(argv[i], "--lanes-track") && i + 1 < argc) track_path = argv[++i];
        else if (!strcmp(argv[i], "--lane-log") && i + 1 < argc) lane_log_path = argv[++i];
        else if (!strcmp(argv[i], "--loss-log") && i + 1 < argc) loss_log_path = argv[++i];
        else if (!strcmp(argv[i], "--nofilter")) g_nofilter = 1;
        else if (!strcmp(argv[i], "--src") && i + 1 < argc) src_name = argv[++i];
        else if (!strcmp(argv[i], "--maneuver") && i + 1 < argc){
            man = man_parse(argv[++i]);
            if (man == -2){ fprintf(stderr, "maneuver la\n"); return 2; }
        }
        else if (!strcmp(argv[i], "--mdist") && i + 1 < argc){ mdist = atoi(argv[++i]); mdist_set = 1; }
        else if (argv[i][0] != '-' && !idx_path) idx_path = argv[i];
        else { fprintf(stderr, "tham so la: %s\n", argv[i]); return 2; }
    }
    int guid = man >= 0;
    if (guid && mdist < 0 && !mdist_set) mdist = 0;   /* --mdist -1 = khoảng cách CHƯA BIẾT */
    if (as_sim) return autostreet_sim();
    if (demo && man >= 0){          /* demo có CarPlay: đếm ngược mdist (mặc định 350 -> 0) từng 25 m */
        g_demo_rule = 1;
        LaneManDemo md; lane_mandemo_init(&md, 777u);
        if (mdist_set && mdist <= 0){   /* chưa biết (-1) hoặc 0: vẫn phải có làn, không sinh lại khi biết<->chưa biết */
            static const int seq[] = { -1, 0, -1, 120, -1, 120, 0, -1 };
            for (unsigned k = 0; k < sizeof seq / sizeof *seq; k++){
                LaneHint h; char tag[32]; snprintf(tag, sizeof tag, "m=%4d", seq[k]);
                if (lane_mandemo_step(&md, man, 1 + man, seq[k], &h)) print_lane(tag, &h, 1, man, seq[k]);
                else printf("%s none\n", tag);
            }
            g_demo_rule = 0;     /* dữ liệu thật: nút <= 300 m + mdist chưa biết */
            LaneHint rh; memset(&rh, 0, sizeof rh);
            rh.lane_count = 3; rh.dirs[0] = LANE_D_LEFT; rh.dirs[1] = LANE_D_STRAIGHT; rh.dirs[2] = LANE_D_STRAIGHT | LANE_D_RIGHT;
            rh.distance_m = 120; print_lane("real node=120", &rh, 1, man, -1);
            rh.distance_m = 500; print_lane("real node=500", &rh, 1, man, -1);
            return 0;
        }
        for (int dist = mdist > 0 ? mdist : 350; dist >= 0; dist -= 25){
            LaneHint h; char tag[32]; snprintf(tag, sizeof tag, "m=%4d", dist);
            if (lane_mandemo_step(&md, man, 1 + man, dist, &h)) print_lane(tag, &h, 1, man, dist);
            else printf("%s none (>300m)\n", tag);
        }
        return 0;
    }
    if (demo){
        g_demo_rule = 1;
        LaneDemo d; lane_demo_init(&d, 12345u);
        for (long t = 0; t < 60000; t += 1000){
            LaneHint h;
            int have = lane_demo_step(&d, t, &h);
            if (d.new_layout){ d.new_layout = 0; printf("--- new layout at t=%lds\n", t / 1000); }
            if (have) { char tag[32]; snprintf(tag, sizeof tag, "t=%2lds", t / 1000);
                        print_lane(tag, &h, guid, man, mdist >= 0 ? mdist : -1); }
            else printf("t=%2lds none (lanes cleared)\n", t / 1000);
        }
        return 0;
    }
    if (lanes_check){
        const char *lp = lanes_path ? lanes_path : idx_path;
        LaneIndex t; char e2[160]; memset(&t, 0, sizeof t);
        if (!lp || lane_index_open(&t, lp, e2, sizeof e2) < 0){
            fprintf(stderr, "splimd_host: lanes idx KHONG HOP LE: %s\n", lp ? e2 : "thieu duong dan");
            return 1;
        }
        printf("lanes idx ver=%d nodes=%u ways=%u\n", t.ver, t.count, t.way_count);
        if (have_way){
            uint32_t lo = 0, hi = t.way_count;
            while (lo < hi){ uint32_t m = lo + (hi - lo) / 2; if (t.ways[m].way < (uint32_t)way_id) lo = m + 1; else hi = m; }
            if (t.ver == 3 && lo < t.way_count && t.ways[lo].way == (uint32_t)way_id)
                printf("way %lu fwd_node=%d rev_node=%d\n", way_id, (int)t.ways[lo].fwd_node, (int)t.ways[lo].rev_node);
            else printf("way %lu not found\n", way_id);
        }
        lane_index_close(&t);
        return 0;
    }
    if ((!idx_path && !lanes_path && !track_path) || (!check && !use_stdin && !use_lds)){
        fprintf(stderr, "dung: %s [<idx>] [--lanes <lanes.idx>] (--stdin | --lds [sock] | --check) [-v]\n"
                        "      [--lanes-track <lanes.idx> --lane-log <file> --loss-log <file> --src <name>] [--nofilter]\n"
                        "      %s <speed.idx> --lanes-track <lanes_v3.idx> --query [--src <nhan>] --stdin   (dong \"lat lon [hdg]\" -> JSON)\n"
                        "      %s --demo [--maneuver M --mdist N]\n", argv[0], argv[0], argv[0]);
        return 2;
    }

    SplimIndex ix; char err[160];
    memset(&ix, 0, sizeof ix);
    if (idx_path){
        if (splim_index_open(&ix, idx_path, err, sizeof err) < 0){
            fprintf(stderr, "splimd_host: idx KHONG HOP LE: %s\n", err);
            return 1;
        }
        fprintf(stderr, "splimd_host: idx %s segs=%u cells=%u\n", idx_path, ix.nsegs, ix.ncells);
    }
    LaneIndex lix; memset(&lix, 0, sizeof lix);
    LaneState lst; lane_state_init(&lst);
    int lane_prev_node = -2;
    if (lanes_path){
        if (lane_index_open(&lix, lanes_path, err, sizeof err) < 0){
            fprintf(stderr, "splimd_host: lanes idx KHONG HOP LE: %s\n", err);
            return 1;
        }
        fprintf(stderr, "splimd_host: lanes %s nodes=%u\n", lanes_path, lix.count);
    }
    LaneIndex tix; memset(&tix, 0, sizeof tix);
    LaneState tst; lane_state_init(&tst);
    if (track_path){
        if (lane_index_open(&tix, track_path, err, sizeof err) < 0){
            fprintf(stderr, "splimd_host: lanes-track idx KHONG HOP LE: %s\n", err);
            return 1;
        }
        fprintf(stderr, "splimd_host: lanes-track %s nodes=%u\n", track_path, tix.count);
    }
    if (check) return 0;
    if (query){
        if (!idx_path){ fprintf(stderr, "--query can <speed.idx>\n"); return 2; }
        (void)src_name;
        return run_query(&ix, track_path ? &tix : NULL);
    }

    signal(SIGINT, on_sig); signal(SIGTERM, on_sig); signal(SIGPIPE, SIG_IGN);
    setvbuf(stdout, NULL, _IOLBF, 0);

    SplimLog lg = { to_stderr, NULL };
    LdsGps lds; lds_gps_init(&lds, lds_sock, lg);
    SplimMatchState ms; splim_match_init(&ms);
    uint32_t mway = 0;

    gps_filter_init(&g_gf);
    LaneLoss loss; lane_loss_init(&loss, loss_log_path ? loss_log_path : "/dev/null");
    int loss_prev_ok = 0;
    GpsFix fix; memset(&fix, 0, sizeof fix);
    int have_fix = 0, dirty = 0, cur_val = 0, cur_mode = SPLIM_MODE_NONE;
    int pv = -1, pm = -1, eof = 0, nfix = 0;
    long last_fix = 0, last_poll = 0;
    char acc[4096]; size_t acclen = 0;

    while (!g_stop){
        long now = splim_now_ms();
        if (use_lds){
            splim_sleep_ms(TICK_MS);
            now = splim_now_ms();
            if (last_poll == 0 || now - last_poll >= LDS_POLL_MS){
                last_poll = now;
                GpsFix f;
                if (lds_gps_get(&lds, now, &f) == 1){ filter_fix(&f, now); fix = f; have_fix = 1; dirty = 1; last_fix = now; nfix++; }
            }
        } else {
            struct timeval tv = { 0, TICK_MS * 1000 };
            int rv = 0;
            if (!eof){
                fd_set rf; FD_ZERO(&rf); FD_SET(0, &rf);
                rv = select(1, &rf, NULL, NULL, &tv);
            } else {
                select(0, NULL, NULL, NULL, &tv);
                if (now - last_fix > FIX_TIMEOUT_MS + 1000) break;   /* đã in xong timeout -> thoát */
            }
            if (rv > 0){
                char buf[2048]; ssize_t n = read(0, buf, sizeof buf);
                if (n <= 0) eof = 1;
                else for (ssize_t i = 0; i < n; i++){
                    char ch = buf[i];
                    if (ch == '\n' || ch == '\r'){
                        if (acclen){
                            acc[acclen] = 0;
                            GpsFix f;
                            long ft = rmc_time_ms(acc, vt_ms);
                            if (nmea_parse_rmc(acc, &f)){
                                vt_ms = ft; filter_fix(&f, ft);
                                fix = f; have_fix = 1; dirty = 1; last_fix = splim_now_ms(); nfix++;
                                if (track_path && idx_path){   /* xử lý TỪNG fix (không gộp theo lần read) */
                                    int tr = fix.have_crs && fix.spd >= SPLIM_MIN_SPEED_HDG;
                                    splim_match(&ix, &ms, fix.lat, fix.lon, fix.crs, tr, &cur_val, &cur_mode, &mway);
                                    LaneHint lh; memset(&lh, 0, sizeof lh);
                                    uint32_t lane_way = 0;
                                    int got = (cur_mode != SPLIM_MODE_NONE) ?
                                        ({ SplimChain wc; double look = lane_lookahead_m(fix.spd, tr); (splim_way_chain(&ix, mway, fix.lat, fix.lon, fix.crs, tr, look+20.0, &wc)==0 && lane_lookup_chain(&tix, wc.way, wc.end_lat, wc.end_lon, wc.cum_m, wc.n, tr, look, &tst, &lh, &lane_way)); }) : 0;
                                    printf("TRACK lat=%.6f lon=%.6f crs=%.1f way=%u lane=%d dist=%d count=%d rawlat=%.6f rawlon=%.6f rawcrs=%.1f fl=%02x\n",
                                           fix.lat, fix.lon, fix.crs, mway, got ? 1 : 0,
                                           got ? lh.distance_m : -1, got ? lh.lane_count : 0,
                                           g_rawfix.lat, g_rawfix.lon, g_rawfix.crs, g_gf_flags);
                                    if (loss_log_path){
                                        LaneLossRec lr; memset(&lr, 0, sizeof lr);
                                        lr.t_ms = ft; lr.lat = g_rawfix.lat; lr.lon = g_rawfix.lon; lr.spd = g_rawfix.spd;
                                        lr.crs = g_rawfix.have_crs ? g_rawfix.crs : -1.0;
                                        lr.flat = fix.lat; lr.flon = fix.lon; lr.fcrs = fix.crs; lr.fflags = g_gf_flags;
                                        lr.trust = tr; lr.mway = mway; lr.res = got ? LL_RES_OK : LL_RES_NONE;
                                        lr.node = got ? tst.locked : -1; lr.dist = got ? lh.distance_m : -1;
                                        lane_loss_push(&loss, (long)time(NULL), &lr);
                                        if (loss_prev_ok && !got) lane_loss_event(&loss, (long)time(NULL), "none", lr.node, mway);
                                        loss_prev_ok = got;
                                    }
                                    if (lane_log_path){
                                        LaneLogRec rec; memset(&rec, 0, sizeof rec);
                                        rec.epoch = (long)time(NULL); rec.src = src_name;
                                        rec.lat = fix.lat; rec.lon = fix.lon;
                                        rec.hdg = tr ? (int)(fix.crs + 0.5) : -1;
                                        rec.seg = mway; rec.lim = cur_val; rec.mode = cur_mode;
                                        if (got && tst.locked >= 0 && (uint32_t)tst.locked < tix.count && tix.nodes){
                                            const LaneNode *nd = &tix.nodes[tst.locked];
                                            rec.have_lane = 1; rec.dist_m = lh.distance_m; rec.node_idx = tst.locked;
                                            rec.nlat = nd->lat; rec.nlon = nd->lon; rec.nbrg = nd->bearing_d / 10.0;
                                            rec.lanes = nd->lane_count; memcpy(rec.dirs, nd->dirs, sizeof rec.dirs);
                                            rec.seg300 = lane_way;
                                        }
                                        char lbuf[320];
                                        lane_log_format(lbuf, sizeof lbuf, &rec);
                                        lane_log_append(lane_log_path, lbuf, 0);
                                    }
                                    dirty = 0;
                                }
                            }
                            acclen = 0;
                        }
                    } else if (acclen < sizeof acc - 1) acc[acclen++] = ch;
                    else acclen = 0;
                }
            }
            now = splim_now_ms();
        }

        if (dirty && have_fix){
            int trust = fix.have_crs && fix.spd >= SPLIM_MIN_SPEED_HDG;
            if (lanes_path){
                LaneHint h;
                int got = lane_lookup(&lix, fix.lat, fix.lon, fix.crs, trust, &lst, &h) && lst.locked >= 0;
                int node = got ? lst.locked : -1;
                if (got){
                    char tag[48]; snprintf(tag, sizeof tag, "lane fix#%d node=%d", nfix, node);
                    print_lane(tag, &h, guid, man, mdist);
                } else if (node != lane_prev_node) printf("lane fix#%d none\n", nfix);
                lane_prev_node = node;
            }
            if (idx_path) splim_match(&ix, &ms, fix.lat, fix.lon, fix.crs, trust, &cur_val, &cur_mode, &mway);
            dirty = 0;
            if (verbose)
                printf("fix#%d %.6f %.6f spd=%.1f hdg=%.0f -> val=%d mode=%d way=%u\n",
                       nfix, fix.lat, fix.lon, fix.spd, fix.crs, cur_val, cur_mode, mway);
        }
        if (have_fix && (now - last_fix) > FIX_TIMEOUT_MS){ cur_mode = SPLIM_MODE_NONE; cur_val = 0; }
        if (cur_val != pv || cur_mode != pm){
            pv = cur_val; pm = cur_mode;
            printf("val=%d mode=%d way=%u\n", cur_val, cur_mode, mway);
        }
    }
    lds_gps_close(&lds);
    if (idx_path) splim_index_close(&ix);
    lane_index_close(&lix);
    lane_index_close(&tix);
    return 0;
}
