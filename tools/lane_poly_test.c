/* lane_poly_test.c — regression test cho lane_lookup_poly (luat "nut noi tiep phia truoc").
 * Khoa loi Vo Chi Cong: nut tren duong song song ke ben (chieu vao THAN way match) phai bi
 * loai; chi nhan nut noi tiep nam o/qua MUT CUOI way match.
 * Build+chay: make lane_test  (native cc). */
#include "lane_index.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static int fails = 0;
#define CHECK(cond, msg) do { \
    if (cond) printf("  ok   %s\n", msg); \
    else { printf("  FAIL %s\n", msg); fails++; } \
} while (0)

static const double LAT0 = 21.06, LON0 = 105.80;
static double MLAT, MLON;

static void mk_node(LaneNode *n, double north_m, double east_m, double bearing_deg){
    n->lat = LAT0 + north_m / MLAT;
    n->lon = LON0 + east_m  / MLON;
    n->bearing_d = (uint16_t)(fmod(bearing_deg + 360.0, 360.0) * 10.0 + 0.5);
    n->lane_count = 2;
    memset(n->dirs, 0, sizeof n->dirs);
    n->dirs[0] = LANE_D_STRAIGHT;
    n->dirs[1] = LANE_D_RIGHT;
}

int main(void){
    MLAT = 111320.0;
    MLON = 111320.0 * cos(LAT0 * M_PI / 180.0);

    /* way match: di thang BAC tu xe, dai 200 m (5 dinh: 0,50,100,150,200 m). */
    double plat[5], plon[5];
    for (int i = 0; i < 5; i++){ plat[i] = LAT0 + (i*50.0)/MLAT; plon[i] = LON0; }
    double ext_dx = 0.0, ext_dy = 1.0;          /* keo dai huong bac */
    double car_lat = LAT0, car_lon = LON0, course = 0.0;

    LaneHint h; LaneState st;

    /* 1) Nut TRONG LONG way (song song ke ben): +100 m bac, 8 m dong -> LOAI. */
    { LaneNode n; mk_node(&n, 100.0, 8.0, 0.0); LaneIndex ix = { &n, 1, NULL, 0, 3 };
      lane_state_init(&st);
      int r = lane_lookup_poly(&ix, plat, plon, 5, car_lat, car_lon, ext_dx, ext_dy, course, 1, &st, &h);
      CHECK(r == 0 && st.locked < 0, "nut trong long way (song song) bi loai"); }

    /* 2) Nut NOI TIEP qua mut cuoi: +240 m bac, 5 m dong -> NHAN @~240 m. */
    { LaneNode n; mk_node(&n, 240.0, 5.0, 0.0); LaneIndex ix = { &n, 1, NULL, 0, 3 };
      lane_state_init(&st);
      int r = lane_lookup_poly(&ix, plat, plon, 5, car_lat, car_lon, ext_dx, ext_dy, course, 1, &st, &h);
      CHECK(r == 1 && st.locked == 0 && h.distance_m > 220 && h.distance_m < 260,
            "nut noi tiep qua mut cuoi duoc nhan @~240m"); }

    /* 3) Nut noi tiep nhung XA qua tam nhin (+340 m) -> khong hien. */
    { LaneNode n; mk_node(&n, 340.0, 5.0, 0.0); LaneIndex ix = { &n, 1, NULL, 0, 3 };
      lane_state_init(&st);
      int r = lane_lookup_poly(&ix, plat, plon, 5, car_lat, car_lon, ext_dx, ext_dy, course, 1, &st, &h);
      CHECK(r == 0, "nut noi tiep >300 m khong hien"); }

    /* 4) Nut qua mut nhung NGUOC HUONG (bearing nam) -> loai theo huong. */
    { LaneNode n; mk_node(&n, 230.0, 5.0, 180.0); LaneIndex ix = { &n, 1, NULL, 0, 3 };
      lane_state_init(&st);
      int r = lane_lookup_poly(&ix, plat, plon, 5, car_lat, car_lon, ext_dx, ext_dy, course, 1, &st, &h);
      CHECK(r == 0, "nut nguoc huong bi loai"); }

    /* 5) MAU CHOT: ca hai nut cung co mat -> phai chon nut NOI TIEP (idx 1), KHONG chon
     *    nut trong long way (idx 0) du no gan hon. (Truoc khi sua se chon nham idx 0.) */
    { LaneNode ns[2];
      mk_node(&ns[0], 100.0, 8.0, 0.0);   /* trong long, gan hon */
      mk_node(&ns[1], 240.0, 5.0, 0.0);   /* noi tiep, xa hon */
      LaneIndex ix = { ns, 2, NULL, 0, 3 };
      lane_state_init(&st);
      int r = lane_lookup_poly(&ix, plat, plon, 5, car_lat, car_lon, ext_dx, ext_dy, course, 1, &st, &h);
      CHECK(r == 1 && st.locked == 1, "chon nut noi tiep thay vi nut trong long way"); }

    /* ---- lane_idle_man / lane_marks_for / lane_idle_frame / lane_hud_bytes ---- */
    {
        LaneHint q; LaneIdleFrame f; uint8_t b[8]; int i;
        #define MK2(a,c,d) do { memset(&q, 0, sizeof q); q.lane_count = 2; q.dirs[0] = (a); q.dirs[1] = (c); q.distance_m = (d); } while (0)
        MK2(LANE_D_STRAIGHT, LANE_D_RIGHT, 100);
        CHECK(lane_idle_man(&q) == LANE_MAN_STRAIGHT, "idle_man: co lan thang -> THANG");
        MK2(LANE_D_RIGHT, LANE_D_SHARP_RIGHT, 100);
        CHECK(lane_idle_man(&q) == LANE_MAN_RIGHT, "idle_man: R+SHARP_R -> PHAI");
        MK2(LANE_D_LEFT, LANE_D_LEFT, 100);
        CHECK(lane_idle_man(&q) == LANE_MAN_LEFT, "idle_man: toan trai -> TRAI");
        MK2(LANE_D_RIGHT, LANE_D_SLIGHT_RIGHT, 100);
        CHECK(lane_idle_man(&q) == LANE_MAN_SLIGHT_RIGHT, "idle_man: {R,SLIGHT_R} -> CHECH PHAI");
        MK2(LANE_D_SLIGHT_LEFT, LANE_D_SLIGHT_LEFT, 100);
        CHECK(lane_idle_man(&q) == LANE_MAN_SLIGHT_LEFT, "idle_man: toan chech trai -> CHECH TRAI");
        MK2(LANE_D_UTURN, LANE_D_UTURN, 100);
        CHECK(lane_idle_man(&q) == LANE_MAN_UTURN, "idle_man: toan quay dau -> UTURN");
        MK2(LANE_D_LEFT, LANE_D_RIGHT, 100);
        CHECK(lane_idle_man(&q) == -1, "idle_man: {L,R} -> -1");
        MK2(LANE_D_STRAIGHT, LANE_D_STRAIGHT, 100); q.lane_count = 1;
        CHECK(lane_idle_man(&q) == -1, "idle_man: lane_count<2 -> -1");
        CHECK(lane_idle_man(NULL) == -1, "idle_man: NULL -> -1");
        memset(&q, 0, sizeof q); q.lane_count = 200;
        for (i = 0; i < LANE_MAX_LANES; i++) q.dirs[i] = LANE_D_RIGHT;
        CHECK(lane_idle_man(&q) == LANE_MAN_RIGHT, "idle_man: lane_count>16 clamp an toan");
        q.distance_m = 50;
        CHECK(lane_marks_for(&q, 0, 0, -1, -1) == 0xFFFFu, "marks_for: lane_count>16 clamp 16 lan");

        MK2(LANE_D_RIGHT, LANE_D_RIGHT, 100);
        CHECK(lane_marks_for(&q, 0, 0, -1, -1) == 0x3u, "marks_for guid=0: both-right -> 0x3");
        MK2(LANE_D_STRAIGHT | LANE_D_LEFT, LANE_D_RIGHT, 100);
        CHECK(lane_marks_for(&q, 0, 0, -1, -1) == 0x1u, "marks_for guid=0: {S|L,R} -> 0x1");
        MK2(LANE_D_LEFT, LANE_D_RIGHT, 100);
        CHECK(lane_marks_for(&q, 0, 0, -1, -1) == 0u, "marks_for guid=0: {L,R} -> 0");

        MK2(LANE_D_STRAIGHT, LANE_D_RIGHT, 100);
        CHECK(lane_marks_for(&q, 1, 1, LANE_MAN_RIGHT, 100) == 0x2u, "marks_for guid=1: man tai nut -> lan re");
        CHECK(lane_marks_for(&q, 1, 1, LANE_MAN_RIGHT, 30) == 0u, "marks_for guid=1: man truoc nut -> 0");
        CHECK(lane_marks_for(&q, 1, 1, LANE_MAN_RIGHT, 300) == 0x1u, "marks_for guid=1: man sau nut -> lan thang");
        CHECK(lane_marks_for(&q, 1, 0, -1, -1) == 0x1u, "marks_for guid=1 !has_man -> lan thang");

        /* lane_idle_frame */
        MK2(LANE_D_RIGHT, LANE_D_RIGHT, 0);
        q.distance_m = 0;   CHECK(lane_idle_frame(&q, &f) == 0, "idle_frame: d=0 -> none");
        q.distance_m = 4;   CHECK(lane_idle_frame(&q, &f) == 0 && f.distance_dec == 0, "idle_frame: 4 -> none (< LANE_PASS_M)");
        q.distance_m = 5;   CHECK(lane_idle_frame(&q, &f) == 1 && f.distance_dec == 50 && f.distance_unit == 1, "idle_frame: 5 -> exact 5 m (dec 50)");
        q.distance_m = 9;   CHECK(lane_idle_frame(&q, &f) == 1 && f.distance_dec == 90, "idle_frame: 9 -> exact 9 m (dec 90)");
        q.distance_m = 10;  CHECK(lane_idle_frame(&q, &f) == 1 && f.distance_dec == 100, "idle_frame: 10 -> 10 m");
        q.distance_m = 12;  CHECK(lane_idle_frame(&q, &f) == 1 && f.distance_dec == 100, "idle_frame: 12 -> 10 m (rounded)");
        q.distance_m = 15;  CHECK(lane_idle_frame(&q, &f) == 1 && f.distance_dec == 200, "idle_frame: 15 -> 20 m");
        q.distance_m = 296; CHECK(lane_idle_frame(&q, &f) == 1 && f.distance_dec == 3000 && f.distance_unit == 1, "idle_frame: 296 -> 300 m");
        q.distance_m = 450; CHECK(lane_idle_frame(&q, &f) == 1 && f.distance_dec == 4500, "idle_frame: 450 ve");
        q.distance_m = 600; CHECK(lane_idle_frame(&q, &f) == 1, "idle_frame: 600 ve");
        q.distance_m = 601; f.man = 99;
        CHECK(lane_idle_frame(&q, &f) == 0 && f.man == 0 && f.marks == 0 && f.turn_event == 0 && f.distance_dec == 0, "idle_frame: 601 -> 0 va out zero");
        q.distance_m = -1;  CHECK(lane_idle_frame(&q, &f) == 0, "idle_frame: am -> 0");
        CHECK(lane_idle_frame(NULL, &f) == 0, "idle_frame: NULL -> 0");

        MK2(LANE_D_STRAIGHT, LANE_D_RIGHT, 120);
        CHECK(lane_idle_frame(&q, &f) == 1 && f.man == LANE_MAN_STRAIGHT && f.turn_event == 14 && f.turn_side == 3 &&
              f.marks == lane_select(q.dirs, 2, LANE_MAN_STRAIGHT) && f.marks == 0x1u && f.distance_dec == 1200, "idle_frame: THANG ev14 s3");
        MK2(LANE_D_LEFT, LANE_D_LEFT, 50);
        CHECK(lane_idle_frame(&q, &f) == 1 && f.turn_event == 4 && f.turn_side == 1 && f.marks == 0x3u, "idle_frame: TRAI ev4 s1");
        MK2(LANE_D_RIGHT, LANE_D_RIGHT, 50);
        CHECK(lane_idle_frame(&q, &f) == 1 && f.turn_event == 4 && f.turn_side == 2, "idle_frame: PHAI ev4 s2");
        MK2(LANE_D_SLIGHT_LEFT, LANE_D_SLIGHT_LEFT, 50);
        CHECK(lane_idle_frame(&q, &f) == 1 && f.turn_event == 3 && f.turn_side == 1, "idle_frame: CHECH TRAI ev3 s1");
        MK2(LANE_D_RIGHT, LANE_D_SLIGHT_RIGHT, 50);
        CHECK(lane_idle_frame(&q, &f) == 1 && f.turn_event == 3 && f.turn_side == 2 && f.marks == 0x2u, "idle_frame: CHECH PHAI ev3 s2");
        MK2(LANE_D_UTURN, LANE_D_UTURN, 50);
        CHECK(lane_idle_frame(&q, &f) == 1 && f.turn_event == 6 && f.turn_side == 1, "idle_frame: UTURN ev6 s1");
        MK2(LANE_D_LEFT, LANE_D_RIGHT, 50);
        CHECK(lane_idle_frame(&q, &f) == 0, "idle_frame: {L,R} -> 0");

        /* lane_hud_bytes: danh dau = 1, con lai = 22, phan du = 0 */
        { static const uint8_t e1[8] = {1,1,0,0,0,0,0,0}, e2[8] = {1,1,22,0,0,0,0,0};
          int n = lane_hud_bytes(2, 0x3u, b);
          CHECK(n == 2 && !memcmp(b, e1, 8), "hud_bytes: 2 lan both-right -> {1,1,0..}");
          memset(&q, 0, sizeof q); q.lane_count = 3; q.distance_m = 100;
          q.dirs[0] = LANE_D_STRAIGHT; q.dirs[1] = LANE_D_STRAIGHT; q.dirs[2] = LANE_D_RIGHT;
          n = lane_hud_bytes(3, lane_marks_for(&q, 0, 0, -1, -1), b);
          CHECK(n == 3 && !memcmp(b, e2, 8), "hud_bytes: 3 lan {S,S,R} -> {1,1,22,0..}"); }
    }

    printf(fails ? "\n%d FAIL\n" : "\nAll pass\n", fails);
    return fails ? 1 : 0;
}
