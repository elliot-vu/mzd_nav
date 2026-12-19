/* lane_lookup_test.c — host unit test cho src/core/lane_index.c:
 * lane_index_parse (ver2/ver3), lane_lookup_way, lane_lookup_chain, lane_lookahead_m,
 * lane_hold, LaneHoldGuard. Index tong hop dung trong bo nho. Build+chay: make lane_test */
#define _GNU_SOURCE
#include "lane_index.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("  ok   %s\n", msg); \
    else { printf("  FAIL %s (line %d)\n", msg, __LINE__); fails++; } \
} while (0)

static const double OLAT = 21.06, OLON = 105.80;
static double MLAT = 111320.0, MLON;
static double LAT(double n){ return OLAT + n / MLAT; }
static double LON(double e){ return OLON + e / MLON; }
static int32_t E7(double d){ return (int32_t)llround(d * 1e7); }
static int near(double a, double b, double tol){ return fabs(a - b) <= tol; }

typedef struct { double n, e, brg; int lc; uint8_t dirs[16]; } TNode;
typedef struct { uint32_t way; int32_t f, r; } TWay;

static void w32(uint8_t *p, uint32_t v){ memcpy(p, &v, 4); }

/* ver3: header 16B {VNLN, 3, nc, wc}; node 28B {lat,lon,u16 brg_deci,u8 lc,u8 0,dirs[16]}; way 12B */
static uint8_t *build3(const TNode *n, int nc, const TWay *w, int wc, size_t *len){
    *len = 16 + (size_t)nc * 28 + (size_t)wc * 12;
    uint8_t *b = calloc(1, *len + 1);
    memcpy(b, "VNLN", 4); w32(b + 4, 3); w32(b + 8, nc); w32(b + 12, wc);
    for (int i = 0; i < nc; i++){
        uint8_t *r = b + 16 + (size_t)i * 28;
        w32(r, (uint32_t)E7(LAT(n[i].n))); w32(r + 4, (uint32_t)E7(LON(n[i].e)));
        uint16_t bd = (uint16_t)(n[i].brg * 10.0 + 0.5); memcpy(r + 8, &bd, 2);
        r[10] = (uint8_t)n[i].lc; memcpy(r + 12, n[i].dirs, 16);
    }
    for (int i = 0; i < wc; i++){
        uint8_t *r = b + 16 + (size_t)nc * 28 + (size_t)i * 12;
        w32(r, w[i].way); w32(r + 4, (uint32_t)w[i].f); w32(r + 8, (uint32_t)w[i].r);
    }
    return b;
}
static uint8_t *build2(const TNode *n, int nc, size_t *len){
    *len = 12 + (size_t)nc * 28;
    uint8_t *b = calloc(1, *len + 1);
    memcpy(b, "VNLN", 4); w32(b + 4, 2); w32(b + 8, nc);
    for (int i = 0; i < nc; i++){
        uint8_t *r = b + 12 + (size_t)i * 28;
        w32(r, (uint32_t)E7(LAT(n[i].n))); w32(r + 4, (uint32_t)E7(LON(n[i].e)));
        uint16_t bd = (uint16_t)(n[i].brg * 10.0 + 0.5); memcpy(r + 8, &bd, 2);
        r[10] = (uint8_t)n[i].lc; memcpy(r + 12, n[i].dirs, 16);
    }
    return b;
}
static TNode mk(double n, double e, double brg){
    TNode x; memset(&x, 0, sizeof x);
    x.n = n; x.e = e; x.brg = brg; x.lc = 3;
    x.dirs[0] = LANE_D_LEFT; x.dirs[1] = LANE_D_STRAIGHT; x.dirs[2] = LANE_D_STRAIGHT | LANE_D_RIGHT;
    return x;
}
static int parse(const uint8_t *b, size_t len){
    LaneIndex ix; memset(&ix, 0, sizeof ix);
    char err[64];
    int rc = lane_index_parse(&ix, b, len, err, sizeof err);
    if (rc == 0) lane_index_close(&ix);
    return rc;
}

static void test_parse(void){
    printf("[lane_index_parse]\n");
    TNode n[2] = { mk(100, 0, 0), mk(-100, 0, 180) };
    TWay w[2] = { {10, 0, -1}, {20, -1, 1} };
    size_t len; uint8_t *b = build3(n, 2, w, 2, &len);
    LaneIndex ix; memset(&ix, 0, sizeof ix);
    CHECK(lane_index_parse(&ix, b, len, NULL, 0) == 0 && ix.ver == 3 && ix.count == 2 && ix.way_count == 2 &&
          ix.nodes[0].lane_count == 3 && near(ix.nodes[0].lat, LAT(100), 1e-6) && ix.nodes[1].bearing_d == 1800,
          "ver3 hop le duoc nhan, truong dung");
    lane_index_close(&ix);
    CHECK(ix.nodes == NULL && ix.ways == NULL && ix.count == 0, "close giai phong + reset");

    uint8_t *c;
    c = calloc(1, len); memcpy(c, b, len); c[0] = 'X';
    CHECK(parse(c, len) == -1, "magic sai"); free(c);
    c = calloc(1, len); memcpy(c, b, len); w32(c + 4, 4);
    CHECK(parse(c, len) == -1, "version 4 khong ho tro"); free(c);
    CHECK(parse(b, len - 1) == -1, "cat cut 1 byte");
    CHECK(parse(b, 8) == -1, "nho hon header");
    c = calloc(1, len + 1); memcpy(c, b, len);
    CHECK(parse(c, len + 1) == -1, "du 1 byte (size mismatch)"); free(c);
    c = calloc(1, len); memcpy(c, b, len); c[16 + 10] = 1;
    CHECK(parse(c, len) == -1, "lane_count = 1 (< 2)"); free(c);
    c = calloc(1, len); memcpy(c, b, len); c[16 + 10] = 17;
    CHECK(parse(c, len) == -1, "lane_count = 17 (> 16)"); free(c);
    c = calloc(1, len); memcpy(c, b, len); c[16 + 11] = 1;
    CHECK(parse(c, len) == -1, "rsv != 0"); free(c);
    c = calloc(1, len); memcpy(c, b, len); c[16 + 12 + 5] = 1;   /* dirs ngoai lane_count */
    CHECK(parse(c, len) == -1, "dirs ngoai lane_count != 0"); free(c);
    c = calloc(1, len); memcpy(c, b, len); { uint16_t bd = 3600; memcpy(c + 16 + 8, &bd, 2); }
    CHECK(parse(c, len) == -1, "bearing >= 3600"); free(c);
    c = calloc(1, len); memcpy(c, b, len); w32(c + 16, (uint32_t)950000000);
    CHECK(parse(c, len) == -1, "lat ngoai [-90,90]"); free(c);
    c = calloc(1, len); memcpy(c, b, len); w32(c + 8, 0x10000000u);
    CHECK(parse(c, len) == -1, "node_count vo ly"); free(c);
    free(b);

    TWay wu[2] = { {20, 0, -1}, {10, -1, 1} };
    b = build3(n, 2, wu, 2, &len);
    CHECK(parse(b, len) == -1, "bang way khong tang dan"); free(b);
    TWay wd[2] = { {10, 0, -1}, {10, -1, 1} };
    b = build3(n, 2, wd, 2, &len);
    CHECK(parse(b, len) == -1, "way trung (khong tang ngat)"); free(b);
    TWay wr[1] = { {10, 2, -1} };
    b = build3(n, 2, wr, 1, &len);
    CHECK(parse(b, len) == -1, "fwd_node = count (ngoai pham vi)"); free(b);
    TWay wr2[1] = { {10, -1, -2} };
    b = build3(n, 2, wr2, 1, &len);
    CHECK(parse(b, len) == -1, "rev_node = -2 (am, khac -1)"); free(b);
    b = build3(n, 0, NULL, 0, &len);
    CHECK(parse(b, len) == 0, "ver3 rong (0 nut, 0 way) hop le"); free(b);

    b = build2(n, 2, &len);
    memset(&ix, 0, sizeof ix);
    CHECK(lane_index_parse(&ix, b, len, NULL, 0) == 0 && ix.ver == 2 && ix.count == 2 && ix.ways == NULL && ix.way_count == 0,
          "ver2 hop le duoc nhan (khong co bang way)");
    lane_index_close(&ix);
    CHECK(parse(b, len - 1) == -1, "ver2 cat cut"); 
    c = calloc(1, len); memcpy(c, b, len); c[12 + 10] = 1;
    CHECK(parse(c, len) == -1, "ver2 lane_count = 1"); free(c);
    c = calloc(1, len); memcpy(c, b, len); memset(c + 12 + 12, 0, 16);
    CHECK(parse(c, len) == -1, "ver2 dirs toan 0 (any == 0) bi tu choi"); free(c);
    free(b);
}

static void test_way(void){
    printf("[lane_lookup_way]\n");
    /* node 0: 200 m Bac, huong Bac (0). node 1: 150 m Nam, huong Nam (180).
       node 2: 100 m Bac huong Bac; node 3: 100 m Nam huong Nam; node 4: 400 m Bac; node 5: 200 m Bac lech ngang 30 m */
    TNode n[6] = { mk(200, 0, 0), mk(-150, 0, 180), mk(100, 0, 0), mk(-100, 0, 180), mk(400, 0, 0), mk(200, 30, 0) };
    size_t len; uint8_t *b; LaneIndex ix; memset(&ix, 0, sizeof ix);
    TWay w2[5] = { {10, 0, -1}, {11, -1, 1}, {12, 2, 3}, {13, 4, -1}, {14, 5, -1} };
    b = build3(n, 6, w2, 5, &len);
    if (lane_index_parse(&ix, b, len, NULL, 0)){ printf("  FAIL parse2\n"); fails++; free(b); return; }
    free(b);
    LaneState st; LaneHint h;

    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 10, LAT(0), LON(0), 0, 1, &st, &h) == 1 && near(h.distance_m, 200, 2) &&
          h.lane_count == 3 && h.dirs[0] == LANE_D_LEFT && h.dirs[2] == (LANE_D_STRAIGHT | LANE_D_RIGHT) && st.locked == 0,
          "nut phia truoc, cung huong: hint dist ~200, lane_count 3, dirs dung, khoa nut 0");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 10, LAT(250), LON(0), 0, 1, &st, &h) == 0, "nut o phia sau xe (along < 0) -> khong");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 10, LAT(0), LON(0), 180, 1, &st, &h) == 0, "huong nguoc nut (lech 180 > 35) -> khong");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 10, LAT(0), LON(0), 30, 1, &st, &h) == 1, "lech huong 30 (< 35) van nhan");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 10, LAT(0), LON(0), 0, 0, &st, &h) == 0, "khong tin huong, chua khoa -> khong");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 77, LAT(0), LON(0), 0, 1, &st, &h) == 0 && st.locked == -1, "way khong co trong bang -> khong");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 11, LAT(0), LON(0), 180, 1, &st, &h) == 1 && near(h.distance_m, 150, 2) && st.locked == 1,
          "way chi co rev_node: huong Nam chon rev (nut 1), dist ~150");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 11, LAT(0), LON(0), 0, 1, &st, &h) == 0, "way chi co rev_node, di huong Bac -> khong");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 12, LAT(0), LON(0), 0, 1, &st, &h) == 1 && st.locked == 2 && near(h.distance_m, 100, 2),
          "way co ca fwd lan rev: huong Bac chon fwd (nut 2)");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 12, LAT(0), LON(0), 180, 1, &st, &h) == 1 && st.locked == 3 && near(h.distance_m, 100, 2),
          "cung way: huong Nam chon rev (nut 3)");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 13, LAT(0), LON(0), 0, 1, &st, &h) == 0, "nut 400 m (> LOOKAHEAD 300) -> khong");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 14, LAT(0), LON(0), 0, 1, &st, &h) == 0, "nut lech ngang 30 m (> CROSS 25) -> khong");

    /* khoa nut: giu khi khong con huong, drop khi da qua > 15 m */
    lane_state_init(&st);
    lane_lookup_way(&ix, 10, LAT(0), LON(0), 0, 1, &st, &h);
    CHECK(lane_lookup_way(&ix, 10, LAT(100), LON(0), 0, 0, &st, &h) == 1 && near(h.distance_m, 100, 2),
          "da khoa: mat huong van giu nut, dist cap nhat ~100");
    CHECK(lane_lookup_way(&ix, 10, LAT(190), LON(0), 0, 1, &st, &h) == 1 && near(h.distance_m, 10, 2), "gan nut: dist ~10");
    CHECK(lane_lookup_way(&ix, 10, LAT(196), LON(0), 0, 1, &st, &h) == 0 && st.locked == -1,
          "con 4 m (< LANE_PASS_M) -> coi la da qua, drop ngay");
    CHECK(lane_lookup_way(&ix, 10, LAT(196), LON(0), 0, 1, &st, &h) == 0 && st.locked == -1,
          "nut da qua KHONG bi bat lai (khong nhap nhay)");
    CHECK(lane_lookup_way(&ix, 10, LAT(210), LON(0), 0, 1, &st, &h) == 0 && st.locked == -1,
          "qua nut 10 m -> khong con hint (khong duoi dist=0)");
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 10, LAT(194), LON(0), 0, 1, &st, &h) == 1 && near(h.distance_m, 6, 1),
          "con 6 m (>= LANE_PASS_M) van nhan");
    lane_state_init(&st);
    lane_lookup_way(&ix, 10, LAT(0), LON(0), 0, 1, &st, &h);
    CHECK(lane_lookup_way(&ix, 12, LAT(0), LON(0), 0, 1, &st, &h) == 1 && st.locked == 2,
          "nut khoa khong thuoc way moi -> bo khoa, chon nut cua way moi");
    CHECK(lane_lookup_way(&ix, 10, LAT(0), LON(0), 0, 1, NULL, &h) == 0, "st NULL khong sap");
    CHECK(lane_lookup_way(&ix, 10, 95.0, 0, 0, 1, &st, &h) == 0, "lat ngoai pham vi -> 0");

    /* ver2 (khong co bang way) -> khong dung duoc */
    lane_index_close(&ix);
    size_t l2; uint8_t *b2 = build2(n, 3, &l2);
    lane_index_parse(&ix, b2, l2, NULL, 0); free(b2);
    lane_state_init(&st);
    CHECK(lane_lookup_way(&ix, 10, LAT(0), LON(0), 0, 1, &st, &h) == 0, "index ver2 -> lane_lookup_way tra 0");
    lane_index_close(&ix);
}

static void test_chain(void){
    printf("[lane_lookup_chain]\n");
    /* node 0 (way 20) o 100 m Bac; node 1 (way 21) o 250 m Bac; node 2 (way 22) o 150 m Bac; node 3 (way 23) o 400 m */
    TNode n[4] = { mk(100, 0, 0), mk(250, 0, 0), mk(150, 0, 0), mk(400, 0, 0) };
    TWay w[4] = { {20, 0, -1}, {21, -1, 1}, {22, 2, -1}, {23, 3, -1} };
    size_t len; uint8_t *b = build3(n, 4, w, 4, &len);
    LaneIndex ix; memset(&ix, 0, sizeof ix);
    if (lane_index_parse(&ix, b, len, NULL, 0)){ printf("  FAIL parse\n"); fails++; free(b); return; }
    free(b);
    LaneState st; LaneHint h; uint32_t ow = 99;
    uint32_t ways[3]; double elat[3], elon[3], cum[3];

    /* chuoi: way 20 mut cuoi tai 100 m (cum 100), way 21 tai 250 m, way 22 tai 150 m */
    ways[0] = 20; elat[0] = LAT(100); elon[0] = LON(0); cum[0] = 100;
    ways[1] = 22; elat[1] = LAT(150); elon[1] = LON(0); cum[1] = 150;
    ways[2] = 21; elat[2] = LAT(250); elon[2] = LON(0); cum[2] = 250;
    lane_state_init(&st);
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 3, 1, 300, &st, &h, &ow) == 1 && h.distance_m == 100 && ow == 20 && st.locked == 0,
          "chon nut gan nhat doc chuoi (cum 100), out_way = 20, distance = cum_m");
    ways[0] = 99;   /* way 99 khong co node */
    lane_state_init(&st);
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 3, 1, 300, &st, &h, &ow) == 1 && h.distance_m == 150 && ow == 22,
          "way khong co trong bang bi bo qua -> nut ke tiep (cum 150, way 22)");
    ways[0] = 20; ways[1] = 22; elat[1] = LAT(150 + 20);   /* mut cuoi cach node 20 m (> snap 8) */
    lane_state_init(&st);
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 3, 1, 300, &st, &h, &ow) == 1 && ow == 20,
          "nut khong o mut cuoi way (lech 20 m > 8) bi loai; van chon way 20 (cum 100)");
    elat[0] = LAT(100 + 5); ways[0] = 20;
    lane_state_init(&st);
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 3, 1, 300, &st, &h, &ow) == 1 && ow == 20 && h.distance_m == 100,
          "nut lech mut 5 m (<= snap 8) van nhan; distance van = cum_m");
    elat[0] = LAT(100 + 12);
    lane_state_init(&st);
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 3, 1, 300, &st, &h, &ow) == 1 && ow == 21 && h.distance_m == 250,
          "20 va 22 deu lech > 8 m -> chon way 21 (cum 250)");
    elat[0] = LAT(100); elat[1] = LAT(150);

    /* ngoai tam */
    ways[0] = 23; elat[0] = LAT(400); elon[0] = LON(0); cum[0] = 400;
    lane_state_init(&st);
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 300, &st, &h, &ow) == 0 && ow == 0 && st.locked == -1,
          "cum 400 > lookahead 300 -> khong");
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 550, &st, &h, &ow) == 1 && ow == 23 && h.distance_m == 400,
          "lookahead 550 -> nhan cum 400");
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 0, &st, &h, &ow) == 0, "lookahead <= 0 -> san 300 -> khong thay 400");
    cum[0] = 0;
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 550, &st, &h, &ow) == 0, "cum = 0 bi loai");
    cum[0] = 4;
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 550, &st, &h, &ow) == 0 && st.locked == -1,
          "cum 4 (< LANE_PASS_M) -> nut coi la da qua, khong bat lai");
    cum[0] = 5;
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 550, &st, &h, &ow) == 1 && h.distance_m == 5,
          "cum 5 (= LANE_PASS_M) -> nhan");
    cum[0] = 9;
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 550, &st, &h, &ow) == 1 && h.distance_m == 9,
          "cum 9 -> nhan, distance 9 (khong lam tron)");
    {   /* qua nut: nut gan (cum 3) bi bo, chon nut ke tiep (way 21, cum 250) */
        uint32_t w2[2] = {20, 21}; double e2a[2] = {LAT(100), LAT(250)}, e2o[2] = {LON(0), LON(0)}, c2[2] = {3, 250};
        lane_state_init(&st);
        CHECK(lane_lookup_chain(&ix, w2, e2a, e2o, c2, 2, 1, 300, &st, &h, &ow) == 1 && ow == 21 && h.distance_m == 250,
              "nut cum 3 bi bo -> chon nut ke tiep (way 21)");
    }
    cum[0] = 400;
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 0, 550, &st, &h, &ow) == 0, "have_heading = 0 -> khong");
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 0, 1, 550, &st, &h, &ow) == 0, "n = 0 -> khong");
    CHECK(lane_lookup_chain(&ix, NULL, elat, elon, cum, 1, 1, 550, &st, &h, &ow) == 0, "ways NULL -> khong");
    CHECK(lane_lookup_chain(&ix, ways, elat, elon, cum, 1, 1, 550, &st, &h, NULL) == 1, "out_way NULL duoc phep");
    lane_index_close(&ix);
}

static void test_lookahead(void){
    printf("[lane_lookahead_m]\n");
    CHECK(lane_lookahead_m(30, 0) == 300.0, "have_speed=0 -> 300");
    CHECK(lane_lookahead_m(0, 1) == 300.0, "toc do 0 -> 300");
    CHECK(lane_lookahead_m(-5, 1) == 300.0, "toc do am -> 300");
    CHECK(lane_lookahead_m(NAN, 1) == 300.0, "NaN -> 300");
    CHECK(lane_lookahead_m(10, 1) == 300.0, "10 m/s * 22 = 220 -> nang len san 300");
    CHECK(near(lane_lookahead_m(20, 1), 440.0, 1e-9), "20 m/s -> 440 (khong cat)");
    CHECK(lane_lookahead_m(30, 1) == 550.0, "30 m/s = 660 -> tran 550");
    CHECK(lane_lookahead_m(1e9, 1) == 550.0, "toc do rat lon -> 550");
}

static void test_hold(void){
    printf("[lane_hold]\n");
    TNode n[1] = { mk(100, 0, 0) };
    size_t len; uint8_t *b = build2(n, 1, &len);
    LaneIndex ix; memset(&ix, 0, sizeof ix);
    if (lane_index_parse(&ix, b, len, NULL, 0)){ printf("  FAIL parse\n"); fails++; free(b); return; }
    free(b);
    LaneHint h;
    CHECK(lane_hold(&ix, 0, LAT(0), LON(0), 0, 1, &h) == 1 && near(h.distance_m, 100, 2) && h.lane_count == 3,
          "o truoc nut 100 m, cung huong -> giu, dist ~100");
    LaneIdleFrame frame;
    CHECK(lane_hold(&ix, 0, LAT(91), LON(0), 0, 1, &h) == 1 &&
          lane_idle_frame(&h, &frame) == 1 && frame.distance_dec == 90, "truoc nut 9 m -> HUD hien 9 m (dec 90)");
    CHECK(lane_hold(&ix, 0, LAT(88), LON(0), 0, 1, &h) == 1 &&
          lane_idle_frame(&h, &frame) == 1 && frame.distance_dec == 100 && frame.distance_unit == 1, "truoc nut 12 m -> 10 m");
    CHECK(lane_hold(&ix, 0, LAT(97), LON(0), 0, 1, &h) == 0, "truoc nut 3 m (< LANE_PASS_M) -> hold bo");
    CHECK(lane_hold(&ix, 0, LAT(100), LON(0), 0, 0, &h) == 0, "dung tai nut (slow) -> hold bo");
    CHECK(lane_hold(&ix, 0, LAT(110), LON(0), 0, 1, &h) == 0, "qua nut 10 m -> hold bo (khong giu dist=0)");
    CHECK(lane_node_passed(&ix, 0, LAT(97), LON(0)) == 1 && lane_node_passed(&ix, 0, LAT(110), LON(0)) == 1,
          "lane_node_passed: <5 m va sau nut -> 1");
    CHECK(lane_node_passed(&ix, 0, LAT(50), LON(0)) == 0 && lane_node_passed(&ix, 5, LAT(0), LON(0)) == 0,
          "lane_node_passed: con xa -> 0; node sai -> 0");
    CHECK(lane_hold(&ix, 0, LAT(-260), LON(0), 0, 1, &h) == 0, "xa 360 m (> 350) -> bo");
    CHECK(lane_hold(&ix, 0, LAT(-240), LON(0), 0, 1, &h) == 1, "xa 340 m (<= 350) -> giu");
    CHECK(lane_hold(&ix, 0, LAT(0), LON(45), 0, 1, &h) == 0, "lech ngang 45 m (> 40) -> bo");
    CHECK(lane_hold(&ix, 0, LAT(0), LON(35), 0, 1, &h) == 1, "lech ngang 35 m (<= 40) -> giu");
    CHECK(lane_hold(&ix, 0, LAT(0), LON(0), 70, 1, &h) == 0, "lech huong 70 (> 60) -> bo");
    CHECK(lane_hold(&ix, 0, LAT(0), LON(0), 50, 1, &h) == 1, "lech huong 50 (<= 60) -> giu");
    CHECK(lane_hold(&ix, 0, LAT(0), LON(0), 180, 0, &h) == 1, "khong tin huong -> bo qua kiem huong");
    CHECK(lane_hold(&ix, -1, LAT(0), LON(0), 0, 1, &h) == 0, "node -1 -> 0");
    CHECK(lane_hold(&ix, 1, LAT(0), LON(0), 0, 1, &h) == 0, "node >= count -> 0");
    CHECK(lane_hold(&ix, 0, 95.0, 0, 0, 1, &h) == 0, "lat ngoai pham vi -> 0");
    CHECK(lane_hold(NULL, 0, LAT(0), LON(0), 0, 1, &h) == 0, "ix NULL -> 0");
    lane_index_close(&ix);
}

static void test_guard(void){
    printf("[LaneHoldGuard]\n");
    LaneHoldGuard g; uint32_t ch[3] = {1, 2, 3};
    lane_hold_guard_init(&g);
    lane_hold_guard_set_chain(&g, ch, 3);
    lane_hold_guard_start(&g, LAT(0), LON(0));
    CHECK(lane_hold_guard_step(&g, 1, 2, LAT(50), LON(0)) == 1 && g.mism == 0, "way trong chuoi -> giu, mism 0");
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0)) == 1 && g.mism == 1, "ngoai chuoi lan 1 -> giu (mism 1)");
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0)) == 1 && g.mism == 2, "lan 2 -> giu (mism 2)");
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0)) == 0, "lan 3 + di chuyen 50 m (>= 10) -> bo");

    lane_hold_guard_start(&g, LAT(0), LON(0));
    CHECK(g.mism == 0, "start reset mism");
    lane_hold_guard_step(&g, 1, 9, LAT(5), LON(0)); lane_hold_guard_step(&g, 1, 9, LAT(5), LON(0));
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(5), LON(0)) == 1, "3 lan ngoai chuoi nhung chi di 5 m (< 10) -> van giu");
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(12), LON(0)) == 0, "sau do da di 12 m (>= 10) -> bo");

    lane_hold_guard_start(&g, LAT(0), LON(0));
    lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0)); lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0));
    CHECK(lane_hold_guard_step(&g, 0, 0, LAT(50), LON(0)) == 1 && g.mism == 2, "khong co way -> giu nguyen bo dem (mism 2)");
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0)) == 0, "bo dem duoc giu: lan ngoai chuoi ke tiep -> mism 3 -> bo");

    lane_hold_guard_start(&g, LAT(0), LON(0));
    lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0)); lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0));
    lane_hold_guard_step(&g, 1, 1, LAT(50), LON(0));
    CHECK(g.mism == 0, "way khop chuoi -> reset bo dem");
    lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0));
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(50), LON(0)) == 1, "dem lai tu 0: 2 lan chua du");

    lane_hold_guard_init(&g); lane_hold_guard_set_chain(&g, ch, 3);
    for (int i = 0; i < 5; i++) lane_hold_guard_step(&g, 1, 9, LAT(500), LON(0));
    CHECK(lane_hold_guard_step(&g, 1, 9, LAT(500), LON(0)) == 1, "chua goi start (have0=0) -> khong bao gio bo");

    uint32_t big[100]; for (int i = 0; i < 100; i++) big[i] = (uint32_t)i;
    lane_hold_guard_set_chain(&g, big, 100);
    CHECK(g.n == LANE_HOLD_WAYS, "set_chain chan n o LANE_HOLD_WAYS (48)");
    lane_hold_guard_set_chain(&g, NULL, 5);
    CHECK(g.n == 0, "set_chain ways NULL -> n = 0");
    CHECK(lane_hold_guard_step(NULL, 1, 1, 0, 0) == 1, "g NULL -> 1, khong sap");
}

int main(void){
    MLON = 111320.0 * cos(OLAT * M_PI / 180.0);
    test_parse();
    test_way();
    test_chain();
    test_lookahead();
    test_hold();
    test_guard();
    printf(fails ? "\n%d FAIL\n" : "\nAll pass\n", fails);
    return fails ? 1 : 0;
}
