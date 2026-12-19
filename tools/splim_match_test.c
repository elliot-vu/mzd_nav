/* splim_match_test.c — host unit test cho src/core/splim_index.c (VNSL ver 1):
 * splim_index_open (validate), splim_match, splim_way_forward, splim_way_chain.
 * Index TONG HOP dung trong bo nho -> file tam ($TMPDIR). Khong phu thuoc idx that.
 * Build+chay: make match_test */
#define _GNU_SOURCE
#include "splim_index.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("  ok   %s\n", msg); \
    else { printf("  FAIL %s (line %d)\n", msg, __LINE__); fails++; } \
} while (0)

/* ---- goc toa do + doi met -> e7 ---- */
static const double OLAT = 21.005, OLON = 105.805;
static double mlat(void){ return 111320.0; }
static double mlon(void){ return 111320.0 * cos(OLAT * M_PI / 180.0); }
static double LAT(double n){ return OLAT + n / mlat(); }
static double LON(double e){ return OLON + e / mlon(); }
static int32_t E7(double deg){ return (int32_t)llround(deg * 1e7); }

typedef struct { double n1, e1, n2, e2; int val, fl; uint32_t way; } TSeg;
/* fl: bit0 = explicit (STEADY, khong thi BLINK), bit1 = mot chieu A->B */

static void w32(uint8_t *p, uint32_t v){ memcpy(p, &v, 4); }
static void w64(uint8_t *p, uint64_t v){ memcpy(p, &v, 8); }

typedef struct { uint32_t key, si; } Pair;
static int cmp_pair(const void *a, const void *b){
    const Pair *x = a, *y = b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->si < y->si ? -1 : (x->si > y->si);
}

/* Dung file VNSL: header 64B, cell dir (12B), segids (u32), segs (22B).
 * Luoi: LAT0=7 LON0=101 CELL=0.01, ncols=1200, nrows=1800; key = row*ncols+col. */
static uint8_t *build_vnsl(const TSeg *s, int ns, size_t *outlen){
    const uint32_t NC = 1200, NR = 1800;
    size_t cap = 16; Pair *pr = malloc(cap * sizeof *pr); size_t np = 0;
    for (int i = 0; i < ns; i++){
        double len = hypot(s[i].n2 - s[i].n1, s[i].e2 - s[i].e1);
        int steps = (int)ceil(len / 5.0) + 1;
        for (int k = 0; k <= steps; k++){
            double t = (double)k / steps;
            double la = LAT(s[i].n1 + t * (s[i].n2 - s[i].n1));
            double lo = LON(s[i].e1 + t * (s[i].e2 - s[i].e1));
            uint32_t c = (uint32_t)floor((lo - 101.0) / 0.01), r = (uint32_t)floor((la - 7.0) / 0.01);
            Pair p = { r * NC + c, (uint32_t)i };
            if (np == cap){ cap *= 2; pr = realloc(pr, cap * sizeof *pr); }
            pr[np++] = p;
        }
    }
    qsort(pr, np, sizeof *pr, cmp_pair);
    size_t m = 0;
    for (size_t i = 0; i < np; i++) if (!m || pr[i].key != pr[m-1].key || pr[i].si != pr[m-1].si) pr[m++] = pr[i];
    np = m;
    uint32_t ncells = 0;
    for (size_t i = 0; i < np; i++) if (!i || pr[i].key != pr[i-1].key) ncells++;
    size_t off_cells = 64, off_segids = off_cells + (size_t)ncells * 12, off_segs = off_segids + np * 4;
    size_t len = off_segs + (size_t)ns * 22;
    uint8_t *b = calloc(1, len);
    memcpy(b, "VNSL", 4); b[4] = 1;
    w32(b + 8, (uint32_t)E7(7.0)); w32(b + 12, (uint32_t)E7(101.0)); w32(b + 16, (uint32_t)E7(0.01));
    w32(b + 20, NC); w32(b + 24, NR); w32(b + 28, ncells); w32(b + 32, (uint32_t)np); w32(b + 36, (uint32_t)ns);
    w64(b + 40, off_cells); w64(b + 48, off_segids); w64(b + 56, off_segs);
    {
        uint32_t ci = 0; size_t i = 0;
        while (i < np){
            size_t j = i;
            while (j < np && pr[j].key == pr[i].key) j++;
            w32(b + off_cells + (size_t)ci * 12, pr[i].key);
            w32(b + off_cells + (size_t)ci * 12 + 4, (uint32_t)i);
            w32(b + off_cells + (size_t)ci * 12 + 8, (uint32_t)(j - i));
            ci++; i = j;
        }
        for (i = 0; i < np; i++) w32(b + off_segids + i * 4, pr[i].si);
    }
    for (int i = 0; i < ns; i++){
        uint8_t *q = b + off_segs + (size_t)i * 22;
        w32(q, (uint32_t)E7(LAT(s[i].n1))); w32(q + 4, (uint32_t)E7(LON(s[i].e1)));
        w32(q + 8, (uint32_t)E7(LAT(s[i].n2))); w32(q + 12, (uint32_t)E7(LON(s[i].e2)));
        q[16] = (uint8_t)s[i].val; q[17] = (uint8_t)s[i].fl; w32(q + 18, s[i].way);
    }
    free(pr);
    *outlen = len;
    return b;
}

/* ---- tien ich: ghi buffer ra file tam, mo, xoa ---- */
static int open_buf(SplimIndex *ix, const uint8_t *buf, size_t len, char *err, size_t ecap){
    const char *td = getenv("TMPDIR");
    char path[512];
    snprintf(path, sizeof path, "%s/splimmt.XXXXXX", td && *td ? td : "/tmp");
    int fd = mkstemp(path);
    if (fd < 0){ perror("mkstemp"); exit(2); }
    if (len && write(fd, buf, len) != (ssize_t)len){ perror("write"); exit(2); }
    close(fd);
    int rc = splim_index_open(ix, path, err, ecap);
    unlink(path);               /* mmap van song sau unlink */
    return rc;
}

static uint8_t *dup_buf(const uint8_t *b, size_t n){ uint8_t *c = malloc(n); memcpy(c, b, n); return c; }

/* 1 fix: tra ve val, mode, way */
typedef struct { int val, mode; uint32_t way; } R;
static R fix(const SplimIndex *ix, SplimMatchState *ms, double n, double e, double crs, int hdg){
    R r; splim_match(ix, ms, LAT(n), LON(e), crs, hdg, &r.val, &r.mode, &r.way); return r;
}

static int build_open(SplimIndex *ix, const TSeg *s, int ns){
    size_t len; uint8_t *b = build_vnsl(s, ns, &len);
    char err[128];
    int rc = open_buf(ix, b, len, err, sizeof err);
    free(b);
    if (rc) printf("  open loi: %s\n", err);
    return rc;
}

static void test_open(void){
    printf("[open/validate]\n");
    TSeg s[] = {{0, -100, 0, 100, 50, 1, 7}};
    size_t len; uint8_t *g = build_vnsl(s, 1, &len);
    SplimIndex ix; char err[128] = "";
    CHECK(open_buf(&ix, g, len, err, sizeof err) == 0 && ix.nsegs == 1 && fabs(ix.cell - 0.01) < 1e-9,
          "file hop le -> mo duoc");
    splim_index_close(&ix);

    uint8_t *b;
    b = dup_buf(g, len); b[0] = 'X';
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1 && strstr(err, "magic"), "magic sai bi tu choi"); free(b);
    b = dup_buf(g, len); b[4] = 2;
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "ver != 1 bi tu choi"); free(b);
    b = dup_buf(g, len); w32(b + 16, 0);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "cell <= 0 bi tu choi"); free(b);
    b = dup_buf(g, len); w32(b + 20, 0);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "ncols = 0 bi tu choi"); free(b);
    b = dup_buf(g, len); w32(b + 24, 100001);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "nrows > 100000 bi tu choi"); free(b);
    b = dup_buf(g, len); w32(b + 28, 1200u * 1800u + 1u);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "ncells > ncols*nrows bi tu choi"); free(b);
    b = dup_buf(g, len); w32(b + 36, 0xFFFFFFFFu);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "nsegs khong lo vuot file bi tu choi"); free(b);
    b = dup_buf(g, len); w32(b + 32, 0xFFFFFFFFu);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "nsegrefs khong lo vuot file bi tu choi"); free(b);
    b = dup_buf(g, len); w64(b + 40, 10);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "off_cells nam trong header bi tu choi"); free(b);
    b = dup_buf(g, len); w64(b + 48, len + 1000);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "off_segids ngoai file bi tu choi"); free(b);
    b = dup_buf(g, len); w64(b + 56, 0xFFFFFFFFFFFFFFF0ull);
    CHECK(open_buf(&ix, b, len, err, sizeof err) == -1, "off_segs overflow 64-bit bi tu choi"); free(b);
    CHECK(open_buf(&ix, g, len - 1, err, sizeof err) == -1, "cat cut 1 byte (segs vuot file) bi tu choi");
    CHECK(open_buf(&ix, g, 63, err, sizeof err) == -1, "file < header 64B bi tu choi");
    CHECK(open_buf(&ix, g, 0, err, sizeof err) == -1, "file rong bi tu choi");
    CHECK(splim_index_open(&ix, "/nonexistent/dir/x.idx", err, sizeof err) == -1, "file khong ton tai -> -1");
    CHECK(splim_index_open(&ix, "/nonexistent/dir/x.idx", NULL, 0) == -1, "err NULL khong sap");

    /* hop le ve cau truc nhung noi dung hong: match/way_* phai bo qua, khong sap */
    {   /* segid tro ngoai nsegs */
        b = dup_buf(g, len);
        uint32_t np; memcpy(&np, b + 32, 4);
        uint64_t off; memcpy(&off, b + 48, 8);
        for (uint32_t i = 0; i < np; i++) w32(b + off + i * 4, 99);
        SplimMatchState ms; splim_match_init(&ms);
        CHECK(open_buf(&ix, b, len, err, sizeof err) == 0, "segid hong van mo duoc (validate cau truc)");
        R r = fix(&ix, &ms, 3, 0, 90, 1);
        CHECK(r.val == 0 && r.mode == SPLIM_MODE_NONE && r.way == 0, "match: segid >= nsegs bi bo qua -> khong khop");
        SplimWayPath wp; SplimChain ch;
        CHECK(splim_way_forward(&ix, 7, LAT(3), LON(0), 90, 1, 300, &wp) == -1, "way_forward tren segid hong -> -1");
        CHECK(splim_way_chain(&ix, 7, LAT(3), LON(0), 90, 1, 300, &ch) == -1, "way_chain tren segid hong -> -1");
        splim_index_close(&ix); free(b);
    }
    {   /* cell {start,count} vuot nsegrefs */
        b = dup_buf(g, len);
        uint32_t nc; memcpy(&nc, b + 28, 4);
        uint64_t off; memcpy(&off, b + 40, 8);
        for (uint32_t i = 0; i < nc; i++){ w32(b + off + i * 12 + 4, 0xFFFFFFF0u); w32(b + off + i * 12 + 8, 100); }
        SplimMatchState ms; splim_match_init(&ms);
        CHECK(open_buf(&ix, b, len, err, sizeof err) == 0, "cell dir hong van mo duoc");
        R r = fix(&ix, &ms, 3, 0, 90, 1);
        CHECK(r.val == 0 && r.mode == SPLIM_MODE_NONE, "match: cell start+cnt > nsegrefs bi bo qua");
        splim_index_close(&ix); free(b);
    }
    free(g);
}

static void test_match_basic(void){
    printf("[match co ban]\n");
    SplimIndex ix; SplimMatchState ms; R r;
    /* duong Dong-Tay (bearing 90), 2 chieu, STEADY (fl bit0) */
    TSeg a[] = {{0, -100, 0, 100, 50, 1, 100}};
    if (build_open(&ix, a, 1)){ fails++; return; }
    splim_match_init(&ms);
    r = fix(&ix, &ms, 3, 0, 90, 1);
    CHECK(r.val == 50 && r.mode == SPLIM_MODE_STEADY && r.way == 100, "tren duong, huong doc -> val 50, STEADY, way 100");
    splim_match_init(&ms);
    r = fix(&ix, &ms, 3, 0, 270, 1);
    CHECK(r.val == 50 && r.way == 100, "duong 2 chieu: huong nguoc (270) van khop (fmin 2 chieu)");
    splim_match_init(&ms);
    r = fix(&ix, &ms, 3, 0, 0, 1);
    CHECK(r.val == 0 && r.mode == SPLIM_MODE_NONE && r.way == 0, "huong vuong goc (90 do > MAX_ANG 60) -> khong khop");
    splim_match_init(&ms);
    r = fix(&ix, &ms, 3, 0, 40, 1);
    CHECK(r.val == 50, "lech huong 50 do (< 60) van khop");
    splim_match_init(&ms);
    r = fix(&ix, &ms, 3, 0, 0, 0);
    CHECK(r.val == 50 && r.way == 100, "have_hdg=0: bo qua loc huong (SPLIM_MIN_SPEED_HDG thuoc caller)");
    CHECK(SPLIM_MIN_SPEED_HDG == 2.5, "SPLIM_MIN_SPEED_HDG = 2.5 m/s");
    splim_match_init(&ms);
    r = fix(&ix, &ms, 35, 0, 90, 1);
    CHECK(r.val == 50, "cach 35 m (<= MAX_DIST 40) khop");
    splim_match_init(&ms);
    r = fix(&ix, &ms, 45, 0, 90, 1);
    CHECK(r.val == 0 && r.mode == SPLIM_MODE_NONE && r.way == 0, "cach 45 m (> 40) -> khong khop");
    splim_match_init(&ms);
    r = fix(&ix, &ms, 0, 200, 90, 1);
    CHECK(r.val == 0, "vuot qua dau mut 100 m (cach 100 m) -> khong khop");
    r = fix(&ix, &ms, 3, 0, 90, 1);
    CHECK(r.val == 50 && ms.cur_way == 100, "khop xong cur_way = 100");
    r = fix(&ix, &ms, 500, 0, 90, 1);
    CHECK(r.val == 0 && ms.cur_way == -1 && ms.pending_cnt == 0, "mat khop -> reset trang thai (cur_way -1)");
    r = fix(&ix, &ms, NAN, 0, 90, 1);
    CHECK(r.val == 0 && r.mode == SPLIM_MODE_NONE, "toa do NaN -> khong khop, khong sap");
    {
        int v, m; uint32_t w = 5;
        splim_match(&ix, &ms, 1e12, 1e12, 0, 0, &v, &m, &w);
        CHECK(v == 0 && m == SPLIM_MODE_NONE && w == 0, "toa do ngoai luoi vo ly -> khong khop");
        splim_match(&ix, &ms, LAT(3), LON(0), 90, 1, &v, &m, NULL);
        CHECK(v == 50, "out_way = NULL duoc phep");
        splim_match(&ix, &ms, 100.0, 0.0, 0, 0, &v, &m, &w);   /* lat 100: ngoai luoi (row > nrows) */
        CHECK(v == 0, "lat ngoai luoi (chi so o >= nrows) -> khong khop");
    }
    splim_index_close(&ix);

    /* mot chieu (fl bit1): chi khop khi cung chieu A->B (Tay->Dong = bearing 90) */
    TSeg o[] = {{0, -100, 0, 100, 40, 1 | 2, 200}};
    if (build_open(&ix, o, 1)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 3, 0, 90, 1);
    CHECK(r.val == 40 && r.way == 200, "mot chieu: di cung chieu A->B khop");
    splim_match_init(&ms); r = fix(&ix, &ms, 3, 0, 270, 1);
    CHECK(r.val == 0 && r.way == 0, "mot chieu: di nguoc chieu bi loai (ang 180 > 60)");
    splim_match_init(&ms); r = fix(&ix, &ms, 3, 0, 270, 0);
    CHECK(r.val == 40, "mot chieu + khong tin huong: van khop");
    splim_index_close(&ix);

    /* blink: fl bit0 = 0 -> suy luan -> SPLIM_MODE_BLINK */
    TSeg bl[] = {{0, -100, 0, 100, 60, 0, 300}};
    if (build_open(&ix, bl, 1)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 1, 0, 90, 1);
    CHECK(r.val == 60 && r.mode == SPLIM_MODE_BLINK && r.way == 300, "fl bit0 = 0 -> MODE_BLINK, val van tra ve");
    splim_index_close(&ix);
}

static void test_match_parallel(void){
    printf("[match duong song song / hysteresis]\n");
    SplimIndex ix; SplimMatchState ms; R r;
    /* way 100 tai 0 m Bac (50 km/h), way 200 tai 25 m Bac (70 km/h), cung huong Dong-Tay */
    TSeg a[] = {{0, -200, 0, 200, 50, 1, 100}, {25, -200, 25, 200, 70, 1, 200}};
    if (build_open(&ix, a, 2)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 5, 0, 90, 1);
    CHECK(r.val == 50 && r.way == 100, "o 5 m Bac -> chon way 100 (score 5 < 20)");
    splim_match_init(&ms); r = fix(&ix, &ms, 20, 0, 90, 1);
    CHECK(r.val == 70 && r.way == 200, "o 20 m Bac -> chon way 200 (khoang cach 5)");

    /* hysteresis: dang bam 100; way 200 phai thang hon > SWITCH_MARGIN 15 m trong 3 fix lien tiep */
    splim_match_init(&ms); r = fix(&ix, &ms, 5, 0, 90, 1);
    r = fix(&ix, &ms, 15, 0, 90, 1);   /* best 200: 10; cur 100: 15 -> 10+15 < 15? khong -> giu */
    CHECK(r.way == 100 && ms.pending_cnt == 0, "chua hon 15 m -> giu way 100, khong dem streak");
    r = fix(&ix, &ms, 22, 0, 90, 1);   /* 200: 3; 100: 22 -> 3+15=18 < 22 -> pending 1 */
    CHECK(r.way == 100 && ms.pending_cnt == 1 && ms.pending_way == 200, "fix 1 thang ro -> pending=1, van giu 100");
    r = fix(&ix, &ms, 22, 0, 90, 1);
    CHECK(r.way == 100 && ms.pending_cnt == 2, "fix 2 -> pending=2, van giu 100");
    r = fix(&ix, &ms, 5, 0, 90, 1);
    CHECK(r.way == 100 && ms.pending_cnt == 0 && ms.pending_way == -1, "quay lai 100 -> reset streak");
    r = fix(&ix, &ms, 22, 0, 90, 1); r = fix(&ix, &ms, 22, 0, 90, 1);
    CHECK(r.way == 100 && ms.pending_cnt == 2, "dem lai tu dau: 2 fix chua du");
    r = fix(&ix, &ms, 22, 0, 90, 1);
    CHECK(r.way == 200 && r.val == 70 && ms.cur_way == 200 && ms.pending_cnt == 0, "fix 3 lien tiep (SWITCH_STREAK) -> doi sang way 200");

    /* mat duong cu (ra khoi 40 m) -> bam ngay duong tot nhat khong cho streak */
    splim_match_init(&ms); r = fix(&ix, &ms, 0, 0, 90, 1);
    TSeg far2[] = {{0, -200, 0, 200, 50, 1, 100}, {60, -200, 60, 200, 80, 1, 300}};
    splim_index_close(&ix);
    if (build_open(&ix, far2, 2)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 0, 0, 90, 1);
    CHECK(r.way == 100, "bat dau tren way 100");
    r = fix(&ix, &ms, 55, 0, 90, 1);
    CHECK(r.way == 300 && r.val == 80, "mat way cu (55 m > 40) -> bam ngay way 300");
    splim_index_close(&ix);

    /* chon theo huong: 1 chieu nguoc bi loai du gan hon */
    TSeg d[] = {{0, -200, 0, 200, 50, 1, 100}, {10, 200, 10, -200, 90, 1 | 2, 400}};
    if (build_open(&ix, d, 2)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 8, 0, 90, 1);
    CHECK(r.way == 100 && r.val == 50, "duong 1 chieu nguoc (gan hon, 2 m) bi loai theo huong -> chon way 100");
    splim_match_init(&ms); r = fix(&ix, &ms, 8, 0, 270, 1);
    CHECK(r.way == 400 && r.val == 90, "di huong Tay (270): way 400 1 chieu Tay thang (2 m < 8 m)");
    splim_index_close(&ix);
}

static int near(double a, double b, double tol){ return fabs(a - b) <= tol; }

static void test_way_forward_chain(void){
    printf("[way_forward / way_chain]\n");
    SplimIndex ix; SplimWayPath wp; SplimChain ch;
    /* way 1: (0,-300)->(0,-100)->(0,0)  (2 segment); way 2: (0,0)->(0,300); way 3: (0,300)->(0,600) */
    TSeg a[] = {{0, -300, 0, -100, 50, 1, 1}, {0, -100, 0, 0, 50, 1, 1},
                {0, 0, 0, 300, 60, 1, 2}, {0, 300, 0, 600, 70, 1, 3}};
    if (build_open(&ix, a, 4)){ fails++; return; }

    CHECK(splim_way_forward(&ix, 1, LAT(0), LON(-150), 90, 0, 300, &wp) == -1, "way_forward: khong co huong -> -1");
    CHECK(splim_way_forward(&ix, 99, LAT(0), LON(-150), 90, 1, 300, &wp) == -1, "way_forward: way khong ton tai -> -1");
    CHECK(splim_way_forward(&ix, 1, LAT(0), LON(-150), 90, 1, 300, NULL) == -1, "way_forward: out NULL -> -1");
    CHECK(splim_way_forward(&ix, 1, LAT(0), LON(-150), 90, 1, 1000, &wp) == 0 && wp.n == 3,
          "huong Dong, xe o -150: [foot, (-100), (0)] n=3");
    CHECK(wp.n == 3 && near((wp.lon[0] - OLON) * mlon(), -150, 0.5) && near((wp.lat[0] - OLAT) * mlat(), 0, 0.5),
          "p[0] = hinh chieu cua xe len duong");
    CHECK(wp.n == 3 && near((wp.lon[2] - OLON) * mlon(), 0, 0.2), "p[cuoi] = mut phia truoc (0 m)");
    CHECK(near(wp.ext_dx, 1.0, 1e-3) && near(wp.ext_dy, 0.0, 1e-3), "ext = don vi huong Dong (1,0)");
    CHECK(splim_way_forward(&ix, 1, LAT(0), LON(-150), 90, 1, 40, &wp) == 0 && wp.n == 2,
          "max_m=40: dung ngay sau dinh dau (arc 50 >= 40) -> n=2");
    CHECK(splim_way_forward(&ix, 1, LAT(0), LON(-150), 270, 1, 1000, &wp) == 0 && wp.n == 2 &&
          near((wp.lon[1] - OLON) * mlon(), -300, 0.2) && near(wp.ext_dx, -1.0, 1e-3),
          "huong Tay: dao chieu, mut truoc = -300 m, ext = (-1,0)");

    CHECK(splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 0, 550, &ch) == -1, "way_chain: khong co huong -> -1");
    CHECK(splim_way_chain(&ix, 99, LAT(0), LON(-100), 90, 1, 550, &ch) == -1, "way_chain: way khong ton tai -> -1");
    CHECK(splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 550, NULL) == -1, "way_chain: out NULL -> -1");
    int rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n == 3 && ch.way[0] == 1 && ch.way[1] == 2 && ch.way[2] == 3,
          "chuoi noi tiep thang qua mut chung: way 1 -> 2 -> 3 (dung khi cum 700 >= max 550)");
    CHECK(ch.n == 3 && near(ch.cum_m[0], 100, 1.0) && near(ch.cum_m[1], 400, 1.5) && near(ch.cum_m[2], 700, 2.0),
          "cum_m = 100, 400, 700 m (cu ly xe -> mut moi buoc)");
    CHECK(ch.n == 3 && near((ch.end_lon[1] - OLON) * mlon(), 300, 0.3), "end_lon[1] = mut way 2 (300 m)");
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 100, &ch);
    CHECK(rc == 0 && ch.n == 1 && ch.way[0] == 1, "gioi han chieu dai: cum 100 >= max_m 100 -> chi 1 buoc");
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 300, &ch);
    CHECK(rc == 0 && ch.n == 2 && ch.way[1] == 2, "max_m 300: them 1 buoc (cum 100 < 300), dung o 400");
    splim_index_close(&ix);

    /* re gat: tai (0,0) chi con way 4 huong Bac (re 90 do > TURN_TOL 55) -> khong noi */
    TSeg t[] = {{0, -300, 0, 0, 50, 1, 1}, {0, 0, 300, 0, 50, 1, 4}};
    if (build_open(&ix, t, 2)){ fails++; return; }
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n == 1, "re 90 do (> SPLIM_CHAIN_TURN_TOL 55) -> chuoi dung o way 1");
    splim_index_close(&ix);

    /* re 45 do duoc noi; nhieu nhanh -> chon goc lech nho nhat */
    TSeg t2[] = {{0, -300, 0, 0, 50, 1, 1},
                 {0, 0, 212.13, 212.13, 50, 1, 5},    /* 45 do */
                 {0, 0, 100, 173.2, 50, 1, 6},         /* 30 do */
                 {0, 0, 150, 150, 50, 1, 7}};          /* ~45 do */
    if (build_open(&ix, t2, 4)){ fails++; return; }
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 150, &ch);
    CHECK(rc == 0 && ch.n >= 2 && ch.way[1] == 6, "nhieu nhanh: chon nhanh lech nho nhat (30 do -> way 6)");
    splim_index_close(&ix);

    TSeg t3[] = {{0, -300, 0, 0, 50, 1, 1}, {0, 0, 212.13, 212.13, 50, 1, 5}};
    if (build_open(&ix, t3, 2)){ fails++; return; }
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n == 2 && ch.way[1] == 5, "re 45 do (< 55) van noi duoc");
    splim_index_close(&ix);

    /* mut khong trung chinh xac (lech 1e-7 do) -> khong noi (so sanh e7 chinh xac) */
    TSeg t4[] = {{0, -300, 0, 0, 50, 1, 1}, {0, 0.5, 0, 300, 50, 1, 2}};
    if (build_open(&ix, t4, 2)){ fails++; return; }
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n == 1, "mut khong trung chinh xac (lech 0.5 m) -> khong noi");
    splim_index_close(&ix);

    /* khong quay dau (U-turn): way 8 la doan quay lai tu mut ve phia truoc -> khong duoc chon */
    TSeg t5[] = {{0, -300, 0, 0, 50, 1, 1}, {0, -300, 0, 0, 50, 1, 8}};
    if (build_open(&ix, t5, 2)){ fails++; return; }
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n == 1, "doan chung 2 mut (quay lai) bi loai (o == prv)");
    splim_index_close(&ix);
}

static void test_chain_past_end(void){
    printf("[way_chain: xe vuot mut way]\n");
    SplimIndex ix; SplimChain ch; SplimWayPath wp;
    /* A (-300..0), B (0..300), C (300..600), thang hang, mut chung chinh xac */
    TSeg a[] = {{0, -300, 0, 0, 50, 1, 1}, {0, 0, 0, 300, 50, 1, 2}, {0, 300, 0, 600, 50, 1, 3}};
    if (build_open(&ix, a, 3)){ fails++; return; }
    /* xe 15 m qua mut A, matcher con giu A */
    CHECK(splim_way_forward(&ix, 1, LAT(0), LON(15), 90, 1, 550, &wp) == 0 && wp.n == 2 &&
          near(wp.ext_dx, 1.0, 1e-3) && near(wp.ext_dy, 0.0, 1e-3), "way_forward vuot mut: ext = huong doan that cuoi (1,0)");
    int rc = splim_way_chain(&ix, 1, LAT(0), LON(15), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n == 3 && ch.way[1] == 2 && ch.way[2] == 3, "vuot mut A 15 m: chuoi van co B, C");
    CHECK(ch.n == 3 && near(ch.cum_m[0], -15, 1.5) && near(ch.cum_m[1], 285, 2.0) && near(ch.cum_m[2], 585, 2.5),
          "cum: A=-15, B=len(B)-15=285, C=585");
    rc = splim_way_chain(&ix, 1, LAT(0), LON(25), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n >= 2 && near(ch.cum_m[1], 275, 2.0), "vuot 25 m: cum B = 275");
    /* xe tren way (khong suy bien): khong doi */
    rc = splim_way_chain(&ix, 1, LAT(0), LON(-100), 90, 1, 550, &ch);
    CHECK(rc == 0 && ch.n == 3 && near(ch.cum_m[0], 100, 1.0) && near(ch.cum_m[1], 400, 1.5), "tren way: cum = 100, 400 (khong doi)");
    splim_index_close(&ix);
}

static void test_topo_switch(void){
    printf("[match: doi way ngay tai mut noi]\n");
    SplimIndex ix; SplimMatchState ms; R r;
    /* a) A (-300..0, 50) noi B (0..300, 70) thang hang */
    TSeg a[] = {{0, -300, 0, 0, 50, 1, 1}, {0, 0, 0, 300, 70, 1, 2}};
    if (build_open(&ix, a, 2)){ fails++; return; }
    splim_match_init(&ms);
    int first_b = -1;
    for (int i = 0; i < 20; i++){
        double e = -60 + 10.0*i;   /* 10 m/s, 1 Hz */
        r = fix(&ix, &ms, 0, e, 90, 1);
        if (e < -3.5) CHECK(r.way == 1 && r.val == 50, "a) truoc mut: van A");
        if (first_b < 0 && r.way == 2) first_b = i;
    }
    CHECK(first_b >= 6 && first_b <= 7, "a) doi sang B ngay fix dau tien qua mut");
    splim_index_close(&ix);

    /* b) duong song song P 10 m, khong noi: van can margin+streak */
    TSeg b[] = {{0, -300, 0, 300, 50, 1, 1}, {10, -300, 10, 300, 70, 1, 2}};
    if (build_open(&ix, b, 2)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 0, 0, 90, 1);
    for (int i = 0; i < 5; i++){ r = fix(&ix, &ms, 9, 10.0*i, 90, 1); }
    CHECK(r.way == 1, "b) song song khong noi: khong doi ngay");
    splim_index_close(&ix);
    TSeg b2[] = {{0, -300, 0, 0, 50, 1, 1}, {8, -5, 8, 300, 70, 1, 2}};
    if (build_open(&ix, b2, 2)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 0, -10, 90, 1);
    r = fix(&ix, &ms, 6, 2, 90, 1);   /* qua mut A nhung B khong chung mut */
    CHECK(r.way == 1, "b) B khong chung mut chinh xac: khong doi ngay");
    splim_index_close(&ix);

    /* c) nga re: B thang, R re 90 do */
    TSeg c[] = {{0, -300, 0, 0, 50, 1, 1}, {0, 0, 0, 300, 70, 1, 2}, {0, 0, 300, 0, 30, 1, 3}};
    if (build_open(&ix, c, 3)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 0, -20, 90, 1);
    int sawR = 0; r = fix(&ix, &ms, 0, -10, 90, 1);
    for (int i = 0; i < 6; i++){ r = fix(&ix, &ms, 0, 0.0 + 10*i, 90, 1); if (r.way == 3) sawR = 1; }
    CHECK(!sawR && r.way == 2 && r.val == 70, "c) nga re: di thang -> B, khong bao gio R");
    splim_match_init(&ms); r = fix(&ix, &ms, 0, -20, 90, 1);
    for (int i = 0; i < 6; i++) r = fix(&ix, &ms, 10.0*i, 0.0, 0, 1);
    CHECK(r.way == 3, "c) re trai/Bac -> R");
    splim_index_close(&ix);

    /* d) giua A, B bat dau o mut A: khong doi truoc mut */
    if (build_open(&ix, a, 2)){ fails++; return; }
    splim_match_init(&ms); r = fix(&ix, &ms, 0, -40, 90, 1);
    r = fix(&ix, &ms, 0, -20, 90, 1);
    CHECK(r.way == 1 && r.val == 50, "d) cach mut 20 m: van A");
    r = fix(&ix, &ms, 0, -6, 90, 1);
    CHECK(r.way == 1, "d) cach mut 6 m: van A");
    splim_index_close(&ix);
}

int main(void){
    test_open();
    test_match_basic();
    test_match_parallel();
    test_way_forward_chain();
    test_chain_past_end();
    test_topo_switch();
    printf(fails ? "\n%d FAIL\n" : "\nAll pass\n", fails);
    return fails ? 1 : 0;
}
