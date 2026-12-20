/* core_test.c — unit test host cho src/core/ (nmea, lds_gps, dbus_wire, splim_config, splim_util,
 * vbs_bcm, lane_log, autostreet).
 *
 * Build + chạy:
 *   cc -std=gnu99 -Wall -Wextra -Isrc/core -o build/core_test tools/core_test.c src/core/nmea.c \
 *      src/core/lds_gps.c src/core/dbus_wire.c src/core/splim_config.c src/core/splim_util.c src/core/vbs_bcm.c \
 *      src/core/lane_log.c src/core/autostreet.c -lm && build/core_test
 * Trả 0 nếu mọi check pass, 1 nếu có FAIL. */
#define _GNU_SOURCE
#define LOG_TIME_HOST_TEST 1   /* log_time.h: env hooks for the RTC fallback test */
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "autostreet.h"
#include "dbus_wire.h"
#include "gps_filter.h"
#include "lane_loss.h"
#include "lane_log.h"
#include "hudlog.h"
#include "log_time.h"
#include "lds_gps.h"
#include "nmea.h"
#include "splim_config.h"
#include "splim_util.h"
#include "vbs_bcm.h"

static int g_pass, g_fail;
#define CHECK(cond, name) do { \
    if (cond) { g_pass++; printf("ok   %s\n", name); } \
    else { g_fail++; printf("FAIL %s  (%s:%d)\n", name, __FILE__, __LINE__); } } while (0)
#define NEAR(a, b, eps) (fabs((a) - (b)) <= (eps))

static void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* ------------------------------------------------------------------ NMEA */
static int rmc(const char *s, GpsFix *o) {
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", s);
    return nmea_parse_rmc(buf, o);
}
static void test_nmea(void) {
    GpsFix f; memset(&f, 0, sizeof f);
    CHECK(rmc("$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A", &f) == 1, "nmea valid GPRMC");
    CHECK(NEAR(f.lat, 48.0 + 7.038 / 60.0, 1e-9), "nmea lat ddmm.mmm -> deg");
    CHECK(NEAR(f.lon, 11.0 + 31.0 / 60.0, 1e-9), "nmea lon dddmm.mmm -> deg");
    CHECK(NEAR(f.spd, 22.4 * 0.514444, 1e-6), "nmea speed knots -> m/s");
    CHECK(f.have_crs == 1 && NEAR(f.crs, 84.4, 1e-9), "nmea course");
    CHECK(rmc("$GNRMC,1,A,1000.000,N,10600.000,E,0,0,1,,", &f) == 1, "nmea GNRMC accepted");
    CHECK(NEAR(f.lat, 10.0, 1e-9) && NEAR(f.lon, 106.0, 1e-9), "nmea GNRMC position");
    CHECK(rmc("$GPRMC,1,A,3351.000,S,15112.000,W,1,1,1,,", &f) == 1 && f.lat < 0 && f.lon < 0, "nmea S/W negative");
    CHECK(NEAR(f.lat, -(33.0 + 51.0 / 60.0), 1e-9) && NEAR(f.lon, -(151.0 + 12.0 / 60.0), 1e-9), "nmea S/W magnitude");
    CHECK(rmc("$GPRMC,1,A,1000.000,N,10600.000,E,5.0,,1,,", &f) == 1 && f.have_crs == 0 && f.crs == 0.0, "nmea empty course -> have_crs 0");
    CHECK(rmc("$GPRMC,1,A,1000.000,N,10600.000,E,,10,1,,", &f) == 1 && f.spd == 0.0 && f.have_crs == 1, "nmea empty speed -> 0");
    /* mới 9 trường (0..8) vẫn đủ */
    CHECK(rmc("$GPRMC,1,A,1000.000,N,10600.000,E,1,2", &f) == 1, "nmea exactly 9 fields ok");
    CHECK(rmc("$GPRMC,1,A,1000.000,N,10600.000,E,1", &f) == 0, "nmea 8 fields rejected");
    f.lat = 123.0;
    CHECK(rmc("$GPRMC,1,V,1000.000,N,10600.000,E,1,2,1,,", &f) == 0, "nmea status V rejected");
    CHECK(f.lat == 123.0, "nmea out untouched on reject");
    CHECK(rmc("$GPRMC,1,,1000.000,N,10600.000,E,1,2,1,,", &f) == 0, "nmea empty status rejected");
    CHECK(rmc("$GPRMC,1,A,,N,10600.000,E,1,2,1,,", &f) == 0, "nmea missing lat rejected");
    CHECK(rmc("$GPRMC,1,A,1000.000,N,,E,1,2,1,,", &f) == 0, "nmea missing lon rejected");
    CHECK(rmc("$GPGGA,1,A,1000.000,N,10600.000,E,1,2,1,,", &f) == 0, "nmea non-RMC sentence rejected");
    CHECK(rmc("", &f) == 0, "nmea empty line");
    CHECK(rmc("$GPRMC", &f) == 0, "nmea truncated header only");
    CHECK(rmc("$GPRM", &f) == 0, "nmea truncated prefix");
    CHECK(rmc("garbage,,,,,,,,,,,", &f) == 0, "nmea garbage");
    CHECK(rmc(",,,,,,,,,,,,,,,,,,", &f) == 0, "nmea only commas");
    /* overlong: > 16 trường và dòng dài, không tràn bộ nhớ */
    char big[900];
    strcpy(big, "$GPRMC,1,A,1000.000,N,10600.000,E,1,2,1,,");
    for (int i = 0; i < 60; i++) strcat(big, ",xxxxxxxxxx");
    CHECK(rmc(big, &f) == 1 && NEAR(f.lat, 10.0, 1e-9), "nmea overlong line (>16 fields) still parses");
    /* NOTE: parser KHÔNG kiểm checksum (*hh): hành vi hiện tại, ghi nhận để refactor không đổi ngầm. */
    CHECK(rmc("$GPRMC,1,A,1000.000,N,10600.000,E,1,2,1,,*00", &f) == 1, "nmea checksum not validated (documented behavior)");
}

/* --------------------------------------------------------------- LDS decode */
static void lds_body(uint8_t *b, int32_t acc, uint64_t utc, double la, double lo, double hdg, double vel) {
    memset(b, 0, 72);
    memcpy(b + 0, &acc, 4); memcpy(b + 8, &utc, 8);
    memcpy(b + 16, &la, 8); memcpy(b + 24, &lo, 8);
    memcpy(b + 40, &hdg, 8); memcpy(b + 48, &vel, 8);
}
static void test_lds_decode(void) {
    uint8_t b[72]; GpsFix f; memset(&f, 0, sizeof f);
    lds_body(b, 5, 1700000000ULL, 10.5, 106.25, 90.0, 36.0);
    CHECK(lds_gps_decode(b, 72, &f) == 1, "lds valid fix");
    CHECK(NEAR(f.lat, 10.5, 1e-12) && NEAR(f.lon, 106.25, 1e-12), "lds lat/lon");
    CHECK(NEAR(f.spd, 10.0, 1e-9), "lds km/h -> m/s");
    CHECK(f.have_crs == 1 && NEAR(f.crs, 90.0, 1e-12), "lds heading");
    CHECK(lds_gps_decode(b, 71, &f) == 0, "lds truncated body 71");
    CHECK(lds_gps_decode(b, 0, &f) == 0, "lds empty body");
    CHECK(lds_gps_decode(b, 200, &f) == 1, "lds longer body ok");
    lds_body(b, 0, 1, 10.5, 106.25, 90, 10);   CHECK(lds_gps_decode(b, 72, &f) == 0, "lds acc=0 no fix");
    lds_body(b, -1, 1, 10.5, 106.25, 90, 10);  CHECK(lds_gps_decode(b, 72, &f) == 0, "lds acc<0 no fix");
    lds_body(b, 5, 0, 10.5, 106.25, 90, 10);   CHECK(lds_gps_decode(b, 72, &f) == 0, "lds utc=0 no fix");
    lds_body(b, 5, 1, NAN, 106.25, 90, 10);    CHECK(lds_gps_decode(b, 72, &f) == 0, "lds NaN lat");
    lds_body(b, 5, 1, 10.5, NAN, 90, 10);      CHECK(lds_gps_decode(b, 72, &f) == 0, "lds NaN lon");
    lds_body(b, 5, 1, 90.5, 106.25, 90, 10);   CHECK(lds_gps_decode(b, 72, &f) == 0, "lds lat>90");
    lds_body(b, 5, 1, -91.0, 106.25, 90, 10);  CHECK(lds_gps_decode(b, 72, &f) == 0, "lds lat<-90");
    lds_body(b, 5, 1, 10.5, 180.5, 90, 10);    CHECK(lds_gps_decode(b, 72, &f) == 0, "lds lon>180");
    lds_body(b, 5, 1, 0.0, 0.0, 90, 10);       CHECK(lds_gps_decode(b, 72, &f) == 0, "lds null island rejected");
    lds_body(b, 5, 1, 0.0005, -0.0005, 90, 10);CHECK(lds_gps_decode(b, 72, &f) == 0, "lds near null island rejected");
    lds_body(b, 5, 1, 0.0, 106.0, 90, 10);     CHECK(lds_gps_decode(b, 72, &f) == 1, "lds equator ok");
    lds_body(b, 5, 1, -33.0, -151.0, 90, 10);  CHECK(lds_gps_decode(b, 72, &f) == 1 && f.lat < 0 && f.lon < 0, "lds negative coords");
    lds_body(b, 5, 1, 10.5, 106.25, 90, -5);   CHECK(lds_gps_decode(b, 72, &f) == 1 && f.spd == 0.0, "lds negative speed -> 0");
    lds_body(b, 5, 1, 10.5, 106.25, 90, NAN);  CHECK(lds_gps_decode(b, 72, &f) == 1 && f.spd == 0.0, "lds NaN speed -> 0");
    lds_body(b, 5, 1, 10.5, 106.25, 360.0, 1); CHECK(lds_gps_decode(b, 72, &f) == 1 && f.have_crs == 1, "lds heading 360 ok");
    lds_body(b, 5, 1, 10.5, 106.25, 361.0, 1); CHECK(lds_gps_decode(b, 72, &f) == 1 && f.have_crs == 0 && f.crs == 0.0, "lds heading 361 invalid");
    lds_body(b, 5, 1, 10.5, 106.25, -1.0, 1);  CHECK(lds_gps_decode(b, 72, &f) == 1 && f.have_crs == 0, "lds heading <0 invalid");
    lds_body(b, 5, 1, 10.5, 106.25, NAN, 1);   CHECK(lds_gps_decode(b, 72, &f) == 1 && f.have_crs == 0, "lds heading NaN invalid");
}

/* ------------------------------------------------- D-Bus: message builders */
static size_t build_msg(uint8_t *b, int type, int with_ser, uint32_t rser, const uint8_t *body, uint32_t blen) {
    memset(b, 0, 64);
    b[0] = 'l'; b[1] = (uint8_t)type; b[2] = 0; b[3] = 1;
    wr32(b + 4, blen); wr32(b + 8, 77);
    size_t pos = 16;
    if (with_ser) { b[pos] = 5; b[pos + 1] = 1; b[pos + 2] = 'u'; b[pos + 3] = 0; wr32(b + pos + 4, rser); pos += 8; }
    wr32(b + 12, (uint32_t)(pos - 16));
    if (blen) memcpy(b + pos, body, blen);
    return pos + blen;
}
static size_t str_body(uint8_t *b, const char *s) {
    uint32_t l = (uint32_t)strlen(s);
    wr32(b, l); memcpy(b + 4, s, l + 1);
    return 4 + l + 1;
}

/* reply do server giả */
typedef struct { int type; uint8_t body[96]; uint32_t blen; } Rep;   /* type 2 return, 3 error */
static void rep_ret(Rep *r, const uint8_t *body, uint32_t blen) { r->type = 2; r->blen = blen; if (blen) memcpy(r->body, body, blen); }
static void rep_err(Rep *r, const char *msg) { r->type = 3; r->blen = (uint32_t)str_body(r->body, msg); }

static int read_n(int fd, void *buf, size_t n) {
    uint8_t *p = buf; size_t o = 0;
    while (o < n) { ssize_t k = read(fd, p + o, n - o); if (k <= 0) return -1; o += (size_t)k; }
    return 0;
}
static int read_line(int fd, char *out, size_t cap) {
    size_t n = 0; char ch;
    while (n + 1 < cap && read(fd, &ch, 1) == 1) { out[n++] = ch; if (ch == '\n') break; }
    out[n] = 0; return (int)n;
}
/* fork 1 server: AUTH (tuỳ chọn REJECT trước) rồi trả lời lần lượt n message bằng reps[] */
static pid_t start_server(const char *path, const Rep *reps, int n, int reject_first) {
    int ls = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un sa; memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX; snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path);
    unlink(path);
    if (bind(ls, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(ls, 1) < 0) { perror("bind"); exit(2); }
    pid_t pid = fork();
    if (pid != 0) { close(ls); return pid; }
    int fd = accept(ls, NULL, NULL);
    char line[256];
    read_line(fd, line, sizeof line);
    if (reject_first) { (void)!write(fd, "REJECTED EXTERNAL\r\n", 19); read_line(fd, line, sizeof line); }
    (void)!write(fd, "OK 0123\r\n", 9);
    read_line(fd, line, sizeof line);   /* BEGIN */
    for (int i = 0; i < n; i++) {
        uint8_t h[16];
        if (read_n(fd, h, 16) < 0) break;
        uint32_t blen = rd32(h + 4), alen = rd32(h + 12), ser = rd32(h + 8);
        size_t pad = (alen + 7u) & ~7u; uint8_t tmp[2048];
        if (pad + blen > sizeof tmp || read_n(fd, tmp, pad + blen) < 0) break;
        uint8_t out[256];
        size_t len = build_msg(out, reps[i].type, 1, ser, reps[i].body, reps[i].blen);
        (void)!write(fd, out, len);
    }
    close(fd); _exit(0);
}
static void stop_server(pid_t pid, const char *path) { int st; waitpid(pid, &st, 0); unlink(path); }

/* ------------------------------------------------------------- dbus_wire */
typedef struct { int n; char last[128]; } LogCap;
static void log_cb(void *ud, const char *lvl, const char *msg) { LogCap *c = ud; c->n++; snprintf(c->last, sizeof c->last, "%s:%s", lvl, msg); }

/* tìm field string của header message `m` (độ dài alen) theo code; 1 nếu thấy */
static int find_hdr_str(const uint8_t *m, uint32_t alen, int code, char *out, size_t cap, char *vsig_out) {
    size_t p = 16, end = 16 + alen;
    while (p < end) {
        p = (p + 7) & ~(size_t)7; if (p + 4 > end) break;
        int c = m[p]; char vs = (char)m[p + 2]; p += 4;
        if (vs == 'g') { uint8_t l = m[p]; if (c == code) { snprintf(out, cap, "%s", (const char *)m + p + 1); if (vsig_out) *vsig_out = vs; return 1; } p += 1 + l + 1; }
        else if (vs == 's' || vs == 'o') { p = (p + 3) & ~(size_t)3; uint32_t l = rd32(m + p);
            if (c == code) { snprintf(out, cap, "%s", (const char *)m + p + 4); if (vsig_out) *vsig_out = vs; return 1; }
            p += 4 + l + 1; }
        else return 0;
    }
    return 0;
}

static void test_dbus_send(void) {
    int sv[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    DbusConn c; SplimLog nolog = {NULL, NULL};
    dbus_conn_init(&c, nolog);
    CHECK(c.fd == -1 && c.serial == 0, "dbus init fd=-1");
    uint32_t ser = 0; uint8_t body[1] = {7};
    CHECK(dbus_send_call(&c, "d.x", "/p", NULL, "M", "y", body, 1, &ser) == -1, "dbus send on closed conn -> -1");
    c.fd = sv[0];
    CHECK(dbus_send_call(&c, "d.x", "/p", NULL, "M", "y", body, 1, &ser) == 0 && ser == 1, "dbus send ok serial=1");
    uint8_t m[512]; ssize_t n = read(sv[1], m, sizeof m);
    CHECK(n == 73, "dbus msg total length 73 (hdr 72 + 1 body)");
    CHECK(m[0] == 'l' && m[1] == 1 && m[2] == 0 && m[3] == 1, "dbus hdr endian/type/flags/version");
    CHECK(rd32(m + 4) == 1 && rd32(m + 8) == 1 && rd32(m + 12) == 55, "dbus hdr blen/serial/alen");
    char s[64] = ""; char vs = 0;
    CHECK(find_hdr_str(m, 55, 1, s, sizeof s, &vs) && !strcmp(s, "/p") && vs == 'o', "dbus PATH field");
    CHECK(find_hdr_str(m, 55, 3, s, sizeof s, &vs) && !strcmp(s, "M") && vs == 's', "dbus MEMBER field");
    CHECK(find_hdr_str(m, 55, 6, s, sizeof s, &vs) && !strcmp(s, "d.x"), "dbus DESTINATION field");
    CHECK(find_hdr_str(m, 55, 8, s, sizeof s, &vs) && !strcmp(s, "y") && vs == 'g', "dbus SIGNATURE field");
    CHECK(!find_hdr_str(m, 55, 2, s, sizeof s, &vs), "dbus no INTERFACE when NULL");
    CHECK(m[72] == 7, "dbus body at 8-aligned offset 72");

    /* iface + sig "(ay)" body: u32 len=3 + 3 byte */
    uint8_t ay[7]; wr32(ay, 3); ay[4] = 1; ay[5] = 2; ay[6] = 3;
    CHECK(dbus_send_call(&c, "com.jci.x", "/com/jci/x", "com.jci.x", "SetRecommLaneReq", "(ay)", ay, 7, &ser) == 0 && ser == 2, "dbus send (ay) ok serial=2");
    n = read(sv[1], m, sizeof m);
    uint32_t alen = rd32(m + 12);
    CHECK(find_hdr_str(m, alen, 2, s, sizeof s, &vs) && !strcmp(s, "com.jci.x"), "dbus INTERFACE field present");
    CHECK(find_hdr_str(m, alen, 8, s, sizeof s, &vs) && !strcmp(s, "(ay)"), "dbus sig (ay)");
    size_t body_off = (16 + alen + 7) & ~(size_t)7;
    CHECK((size_t)n == body_off + 7 && rd32(m + body_off) == 3 && m[body_off + 4] == 1 && m[body_off + 6] == 3, "dbus (ay) body bytes verbatim");
    /* không body / không sig */
    CHECK(dbus_send_call(&c, "d", "/p", NULL, "Hello", NULL, NULL, 0, NULL) == 0, "dbus send no body, NULL out_serial");
    n = read(sv[1], m, sizeof m);
    alen = rd32(m + 12);
    CHECK(rd32(m + 4) == 0 && !find_hdr_str(m, alen, 8, s, sizeof s, &vs), "dbus no SIGNATURE field when sig NULL");
    CHECK(((size_t)n & 7) == 0 && (size_t)n == ((16 + alen + 7) & ~(size_t)7), "dbus msg 8-aligned w/o body");
    CHECK(dbus_send_call(&c, "d", "/p", NULL, "Hello", "", NULL, 0, NULL) == 0, "dbus empty sig ok");
    n = read(sv[1], m, sizeof m); (void)n;
    /* quá cỡ */
    static uint8_t huge[2000];
    CHECK(dbus_send_call(&c, "d", "/p", NULL, "M", "y", huge, sizeof huge, &ser) == -1, "dbus oversize body -> -1");
    char longsig[300]; memset(longsig, 'y', 299); longsig[299] = 0;
    CHECK(dbus_send_call(&c, "d", "/p", NULL, "M", longsig, NULL, 0, &ser) == -1, "dbus sig > 255 -> -1");
    uint32_t before = c.serial;
    dbus_conn_close(&c);
    CHECK(c.fd == -1 && c.serial == 0 && before >= 4, "dbus close resets fd/serial");
    close(sv[1]);
}

static void test_dbus_read(void) {
    int sv[2]; socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    DbusConn c; SplimLog nolog = {NULL, NULL}; dbus_conn_init(&c, nolog); c.fd = sv[0];
    uint8_t m[512], out[16]; uint32_t olen; char err[64];
    uint8_t body[5] = {1, 2, 3, 4, 5};
    size_t l = build_msg(m, 2, 1, 9, body, 5); (void)!write(sv[1], m, l);
    memset(out, 0xEE, sizeof out);
    CHECK(dbus_read_reply(&c, 9, out, sizeof out, &olen, err, sizeof err) == 0 && olen == 5 && !memcmp(out, body, 5) && out[5] == 0xEE, "dbus reply return ok");
    /* body bị cắt theo cap, out_len = độ dài thật */
    l = build_msg(m, 2, 1, 9, body, 5); (void)!write(sv[1], m, l);
    memset(out, 0xEE, sizeof out);
    CHECK(dbus_read_reply(&c, 9, out, 2, &olen, err, sizeof err) == 0 && olen == 5 && out[1] == 2 && out[2] == 0xEE, "dbus reply truncated to cap, out_len real");
    /* bỏ qua signal + reply serial khác */
    l = build_msg(m, 4, 0, 0, NULL, 0); (void)!write(sv[1], m, l);
    l = build_msg(m, 2, 1, 99, body, 5); (void)!write(sv[1], m, l);
    l = build_msg(m, 2, 1, 10, body, 3); (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 10, out, sizeof out, &olen, err, sizeof err) == 0 && olen == 3, "dbus reply skips signal / other serial");
    /* error */
    uint8_t eb[64]; size_t el = str_body(eb, "Boom.Err");
    l = build_msg(m, 3, 1, 11, eb, (uint32_t)el); (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 11, out, sizeof out, &olen, err, sizeof err) == -2 && !strcmp(err, "Boom.Err"), "dbus error reply -> -2 + name");
    /* error với độ dài chuỗi giả lớn: err để trống, không đọc tràn */
    wr32(eb, 1000);
    l = build_msg(m, 3, 1, 12, eb, 12); (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 12, out, sizeof out, &olen, err, sizeof err) == -2 && err[0] == 0, "dbus error with bogus str len -> empty err");
    /* NULL out ptrs không sập */
    l = build_msg(m, 2, 1, 13, body, 5); (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 13, NULL, 0, NULL, NULL, 0) == 0, "dbus reply NULL out params ok");
    /* big-endian marker -> lỗi giao thức */
    l = build_msg(m, 2, 1, 14, NULL, 0); m[0] = 'B'; (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 14, out, sizeof out, &olen, err, sizeof err) == -1, "dbus reject non-little-endian");
    /* body quá lớn / header quá lớn */
    l = build_msg(m, 2, 1, 15, NULL, 0); wr32(m + 4, 70000); (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 15, out, sizeof out, &olen, err, sizeof err) == -1, "dbus reject body len > 64K");
    l = build_msg(m, 2, 1, 15, NULL, 0); wr32(m + 12, 20000); (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 15, out, sizeof out, &olen, err, sizeof err) == -1, "dbus reject header len > 16K");
    close(sv[1]); close(sv[0]);

    /* header field rác (vsig lạ, len giả) không sập, rồi EOF -> -1 */
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv); c.fd = sv[0];
    l = build_msg(m, 2, 1, 16, NULL, 0);
    m[16] = 5; m[17] = 1; m[18] = '?';   /* vsig không biết -> dừng parse, không có reply_ser hợp lệ */
    (void)!write(sv[1], m, l);
    l = build_msg(m, 2, 1, 16, NULL, 0);
    m[16] = 7; m[17] = 1; m[18] = 's'; wr32(m + 20, 0xFFFFFFF0u);   /* string len khổng lồ */
    (void)!write(sv[1], m, l);
    close(sv[1]);
    CHECK(dbus_read_reply(&c, 16, out, sizeof out, &olen, err, sizeof err) == -1, "dbus garbage header fields -> -1, no crash");
    close(sv[0]);
    /* EOF giữa chừng */
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv); c.fd = sv[0];
    l = build_msg(m, 2, 1, 17, body, 5); (void)!write(sv[1], m, l - 2); close(sv[1]);
    CHECK(dbus_read_reply(&c, 17, out, sizeof out, &olen, err, sizeof err) == -1, "dbus truncated message (EOF) -> -1");
    close(sv[0]);
    /* >64 message không khớp -> bỏ cuộc */
    socketpair(AF_UNIX, SOCK_STREAM, 0, sv); c.fd = sv[0];
    l = build_msg(m, 4, 0, 0, NULL, 0);
    for (int i = 0; i < 70; i++) (void)!write(sv[1], m, l);
    CHECK(dbus_read_reply(&c, 18, out, sizeof out, &olen, err, sizeof err) == -1, "dbus gives up after 64 unrelated msgs");
    close(sv[1]); close(sv[0]);
    c.fd = -1;
    CHECK(dbus_read_reply(&c, 1, out, sizeof out, &olen, err, sizeof err) == -1 && olen == 0, "dbus read on closed conn -> -1");
    uint8_t rb[8];
    CHECK(dbus_call_sync(&c, "d", "/p", NULL, "M", NULL, NULL, 0, rb, sizeof rb, &olen, err, sizeof err) == -1, "dbus call_sync on closed conn -> -1");
}

static void test_dbus_open(const char *dir) {
    char path[200]; snprintf(path, sizeof path, "%s/bus", dir);
    LogCap lc = {0, ""}; SplimLog lg = {log_cb, &lc};
    DbusConn c; dbus_conn_init(&c, lg);
    CHECK(dbus_conn_open(&c, "/nonexistent/sock", 1) == -1 && c.fd == -1 && lc.n >= 1, "dbus open nonexistent -> -1 + log");
    CHECK(errno == ENOENT, "dbus open keeps connect() errno");
    Rep r[1]; rep_ret(&r[0], NULL, 0);
    pid_t pid = start_server(path, r, 1, 0);
    CHECK(dbus_conn_open(&c, path, 2) == 0 && c.fd >= 0, "dbus open + AUTH EXTERNAL + Hello");
    CHECK(c.serial == 1, "dbus Hello consumed serial 1");
    CHECK(dbus_conn_open(&c, path, 2) == 0, "dbus open when already open = no-op");
    dbus_conn_close(&c); stop_server(pid, path);
    /* AUTH EXTERNAL bị từ chối -> fallback ANONYMOUS */
    pid = start_server(path, r, 1, 1);
    CHECK(dbus_conn_open(&c, path, 2) == 0, "dbus open falls back to ANONYMOUS");
    dbus_conn_close(&c); stop_server(pid, path);
    /* Hello bị D-Bus error -> trả -2 (<0) -> open fail */
    rep_err(&r[0], "x.Err");
    pid = start_server(path, r, 1, 0);
    CHECK(dbus_conn_open(&c, path, 2) == -1 && c.fd == -1, "dbus open fails when Hello errors");
    stop_server(pid, path);
}

/* ------------------------------------------------------------ lds_gps_get */
static void test_lds_get(const char *dir) {
    char path[200]; snprintf(path, sizeof path, "%s/lds", dir);
    LogCap lc = {0, ""}; SplimLog lg = {log_cb, &lc};
    LdsGps g; GpsFix f;
    lds_gps_init(&g, "/nonexistent/lds", lg);
    CHECK(!lds_gps_connected(&g) && g.last_try_ms == 0, "lds init not connected");
    CHECK(lds_gps_get(&g, 5000, &f) == -1 && g.last_try_ms == 5000, "lds get: connect fail -> -1, last_try set");
    int n0 = lc.n;
    CHECK(lds_gps_get(&g, 6000, &f) == -1 && g.last_try_ms == 5000 && lc.n == n0, "lds get: retry throttled < 2000 ms");
    CHECK(lds_gps_get(&g, 7000, &f) == -1 && g.last_try_ms == 7000, "lds get: retries after LDS_RETRY_MS");
    lds_gps_close(&g);
    lds_gps_init(&g, "/nonexistent/lds", lg);
    lds_gps_get(&g, 0, &f);
    CHECK(g.last_try_ms == 1, "lds get: now_ms=0 stored as 1 (so != 'never tried')");

    uint8_t good[72]; lds_body(good, 5, 1, 10.5, 106.25, 45.0, 72.0);
    Rep r[4]; rep_ret(&r[0], NULL, 0); rep_ret(&r[1], good, 72);
    rep_err(&r[2], "No.Fix"); rep_ret(&r[3], good, 40);
    pid_t pid = start_server(path, r, 4, 0);
    lds_gps_init(&g, path, lg);
    memset(&f, 0, sizeof f);
    CHECK(lds_gps_get(&g, 1000, &f) == 1 && lds_gps_connected(&g), "lds get: valid fix over D-Bus");
    CHECK(NEAR(f.lat, 10.5, 1e-9) && NEAR(f.spd, 20.0, 1e-9) && f.have_crs, "lds get: decoded values");
    int n1 = lc.n;
    CHECK(lds_gps_get(&g, 2000, &f) == 0 && g.err_logged == 1 && lc.n == n1 + 1, "lds get: D-Bus error -> 0, logged once");
    CHECK(lds_gps_get(&g, 3000, &f) == 0, "lds get: short body -> 0 (no fix)");
    CHECK(g.err_logged == 0, "lds get: err_logged cleared after success reply");
    /* server đóng sau 4 reply -> lần sau -1 và đóng kết nối */
    CHECK(lds_gps_get(&g, 4000, &f) == -1 && !lds_gps_connected(&g), "lds get: EOF -> -1, conn closed");
    lds_gps_close(&g); stop_server(pid, path);
}

/* ---------------------------------------------------------------- vbs_bcm */
static void test_vbs(const char *dir) {
    char path[200]; snprintf(path, sizeof path, "%s/bcm", dir);
    SplimLog nolog = {NULL, NULL};
    CHECK(vbs_bcm_get_speed_kmh(NULL) == -1, "vbs NULL conn -> -1");
    DbusConn c; dbus_conn_init(&c, nolog);
    CHECK(vbs_bcm_get_speed_kmh(&c) == -1, "vbs closed conn -> -1");
    uint8_t b[4]; Rep r[6];
    rep_ret(&r[0], NULL, 0);
    wr32(b, 87); rep_ret(&r[1], b, 4);
    wr32(b, 1000); rep_ret(&r[2], b, 4);
    wr32(b, 1001); rep_ret(&r[3], b, 4);
    rep_ret(&r[4], b, 3);
    rep_err(&r[5], "x.Err");
    pid_t pid = start_server(path, r, 6, 0);
    CHECK(dbus_conn_open(&c, path, 2) == 0, "vbs server connected");
    CHECK(vbs_bcm_get_speed_kmh(&c) == 87, "vbs speed 87");
    CHECK(vbs_bcm_get_speed_kmh(&c) == 1000, "vbs speed 1000 (max ok)");
    CHECK(vbs_bcm_get_speed_kmh(&c) == -1, "vbs speed 1001 -> -1");
    CHECK(vbs_bcm_get_speed_kmh(&c) == -1, "vbs short body (3B) -> -1");
    CHECK(vbs_bcm_get_speed_kmh(&c) == -1, "vbs D-Bus error -> -1");
    dbus_conn_close(&c); stop_server(pid, path);
}

/* ------------------------------------------------------------ splim_config */
static void slurp(const char *p, char *out, size_t cap) {
    FILE *f = fopen(p, "r"); size_t n = 0;
    if (f) { n = fread(out, 1, cap - 1, f); fclose(f); }
    out[n] = 0;
}
static void put(const char *p, const char *s) { FILE *f = fopen(p, "w"); fputs(s, f); fclose(f); }

static void test_config(const char *dir) {
    char path[200], txt[256]; snprintf(path, sizeof path, "%s/config", dir);
    SplimConfig c;
    CHECK(splim_config_read(path, &c) == 0, "cfg read missing file -> 0");
    CHECK(c.source == SPLIM_SRC_HKT && c.fallback == 1 && c.autostreet == 0, "cfg defaults (hkt, fallback on)");
    CHECK(!strcmp(splim_source_name(0), "waze") && !strcmp(splim_source_name(1), "hkt"), "cfg source names");
    CHECK(!strcmp(splim_source_name(-1), "hkt") && !strcmp(splim_source_name(99), "hkt"), "cfg source name out of range -> hkt");
    CHECK(SPLIM_SRC_HKT == 1 && SPLIM_NSOURCES == 2, "cfg source constants");
    put(path, "source=waze\nfallback=0\nautostreet=2\n");
    CHECK(splim_config_read(path, &c) == 1 && c.source == 0 && c.fallback == 0 && c.autostreet == 2, "cfg read all keys");
    put(path, "source=waze\r\n");
    splim_config_read(path, &c);
    CHECK(c.source == 0 && c.fallback == 1 && c.autostreet == 0, "cfg CRLF + missing keys -> defaults (fallback=1)");
    /* di cu: source=vietmap cu -> hkt, fallback mac dinh 1 */
    put(path, "enabled=1\nsource=vietmap\nlanes=1\nautostreet=0\n");
    splim_config_read(path, &c);
    CHECK(c.source == SPLIM_SRC_HKT && c.fallback == 1, "cfg legacy source=vietmap -> hkt + fallback=1");
    put(path, "source=vietmap\nfallback=0\n");
    splim_config_read(path, &c);
    CHECK(c.source == SPLIM_SRC_HKT && c.fallback == 0, "cfg legacy vietmap + explicit fallback=0 kept");
    /* di cu: enabled=0 cu khong co khoa fallback -> fallback=0 (moi thu tu dong) */
    put(path, "enabled=0\nsource=hkt\nlanes=1\nautostreet=1\n");
    splim_config_read(path, &c);
    CHECK(c.fallback == 0 && c.source == 1 && c.autostreet == 1, "cfg legacy enabled=0, no fallback -> fallback=0");
    put(path, "source=waze\nautostreet=0\nenabled=0\n");
    splim_config_read(path, &c);
    CHECK(c.fallback == 0 && c.source == 0, "cfg legacy enabled=0 AFTER source, no fallback -> fallback=0");
    put(path, "enabled=0\nfallback=1\nsource=hkt\n");
    splim_config_read(path, &c);
    CHECK(c.fallback == 1, "cfg legacy enabled=0 + fallback=1 BEFORE -> fallback=1");
    put(path, "fallback=1\nenabled=0\nsource=hkt\n");
    splim_config_read(path, &c);
    CHECK(c.fallback == 1, "cfg legacy enabled=0 + fallback=1 AFTER -> fallback=1");
    put(path, "enabled=0\nfallback=0\n");
    splim_config_read(path, &c);
    CHECK(c.fallback == 0, "cfg legacy enabled=0 + fallback=0");
    put(path, "enabled=1\nsource=waze\nlanes=0\n");
    splim_config_read(path, &c);
    CHECK(c.source == 0 && c.fallback == 1, "cfg old file enabled=1/lanes=0 -> lanes ignored, fallback=1");
    put(path, "source=hkt\n");
    splim_config_read(path, &c);
    CHECK(c.source == 1 && c.fallback == 1, "cfg old hkt file without fallback -> 1");
    put(path, "source=bogus\nautostreet=9\n");
    splim_config_read(path, &c);
    CHECK(c.source == SPLIM_SRC_HKT && c.autostreet == 1, "cfg invalid values: source->default hkt autostreet(9)->1");
    put(path, "autostreet=-3\n");
    splim_config_read(path, &c);
    CHECK(c.autostreet == 0, "cfg negative autostreet->0");
    put(path, "fallback=abc\nautostreet=abc\n");
    splim_config_read(path, &c);
    CHECK(c.fallback == 0 && c.autostreet == 0, "cfg non-numeric atoi -> 0");
    put(path, "  fallback=0\n#comment\nfoo=bar\n\nsource = waze\n");
    splim_config_read(path, &c);
    CHECK(c.fallback == 1 && c.source == SPLIM_SRC_HKT, "cfg leading space/unknown keys/spaced '=' ignored");
    put(path, "source=hkt\nsource=waze\n");
    splim_config_read(path, &c);
    CHECK(c.source == 0, "cfg last line wins");
    put(path, "source=waze\nsource=nope\n");
    splim_config_read(path, &c);
    CHECK(c.source == 0, "cfg invalid later source keeps earlier valid");
    put(path, "");
    CHECK(splim_config_read(path, &c) == 1 && c.source == SPLIM_SRC_HKT && c.fallback == 1, "cfg empty file -> defaults, returns 1");
    char longline[600]; memset(longline, 'a', 599); longline[599] = 0;
    char buf2[800]; snprintf(buf2, sizeof buf2, "%s\nfallback=0\n", longline);
    put(path, buf2);
    splim_config_read(path, &c);
    CHECK(c.fallback == 1 || c.fallback == 0, "cfg overlong line does not crash");

    /* write roundtrip + atomic (no leftover tmp); old enabled/lanes lines disappear */
    SplimConfig w = {1, 0, 2};
    CHECK(splim_config_write(path, &w) == 0, "cfg write ok");
    slurp(path, txt, sizeof txt);
    CHECK(!strcmp(txt, "source=hkt\nfallback=0\nautostreet=2\n"), "cfg write exact format");
    char tmp[220]; snprintf(tmp, sizeof tmp, "%s.tmp", path);
    CHECK(access(tmp, F_OK) != 0, "cfg write leaves no .tmp");
    SplimConfig r2; splim_config_read(path, &r2);
    CHECK(r2.source == 1 && r2.fallback == 0 && r2.autostreet == 2, "cfg roundtrip");
    put(path, "enabled=0\nsource=waze\nlanes=0\n");   /* migrated fallback=0 must survive the next write */
    splim_config_read(path, &r2); splim_config_write(path, &r2);
    slurp(path, txt, sizeof txt);
    CHECK(!strcmp(txt, "source=waze\nfallback=0\nautostreet=0\n"), "cfg legacy enabled=0 migrated + persisted by write");
    splim_config_read(path, &r2);
    CHECK(r2.fallback == 0 && r2.source == 0, "cfg migrated file reads back");
    SplimConfig w2 = {77, 7, 99};
    splim_config_write(path, &w2); slurp(path, txt, sizeof txt);
    CHECK(!strcmp(txt, "source=hkt\nfallback=1\nautostreet=1\n"), "cfg write normalizes source/fallback/autostreet");
    char bad[260]; snprintf(bad, sizeof bad, "%s/nodir/config", dir);
    CHECK(splim_config_write(bad, &w) == -1, "cfg write to missing dir -> -1");
    char longp[1200]; memset(longp, 'x', 1199); longp[1199] = 0;
    CHECK(splim_config_write(longp, &w) == -1, "cfg write path too long -> -1");

    /* query */
    SplimConfig q;
#define Q0() do { q.source = 0; q.fallback = 1; q.autostreet = 0; } while (0)
    Q0(); CHECK(splim_config_apply_query("GET /splimd HTTP/1.1", &q) == 0 && q.fallback == 1, "query no '?' -> 0, unchanged");
    Q0(); CHECK(splim_config_apply_query("GET /s? HTTP/1.1", &q) == 1, "query empty '?' -> 1");
    Q0(); splim_config_apply_query("GET /s?source=hkt HTTP/1.1", &q); CHECK(q.source == 1, "query source=hkt");
    Q0(); splim_config_apply_query("GET /s?source=vietmap HTTP/1.1", &q); CHECK(q.source == 0, "query source=vietmap ignored (unknown)");
    Q0(); splim_config_apply_query("GET /s?fallback=0 HTTP/1.1", &q); CHECK(q.fallback == 0, "query fallback=0");
    Q0(); q.fallback = 0; splim_config_apply_query("GET /s?fallback=1 HTTP/1.1", &q); CHECK(q.fallback == 1, "query fallback=1");
    Q0(); splim_config_apply_query("GET /s?fallback_toggle=1 HTTP/1.1", &q); CHECK(q.fallback == 0, "query fallback_toggle 1->0");
    Q0(); q.fallback = 0; splim_config_apply_query("GET /s?fallback_toggle=1 HTTP/1.1", &q); CHECK(q.fallback == 1, "query fallback_toggle 0->1");
    Q0(); splim_config_apply_query("GET /s?enabled=0&lanes=0&toggle=1 HTTP/1.1", &q); CHECK(q.fallback == 1 && q.source == 0 && q.autostreet == 0, "query enabled/lanes/toggle = unknown keys");
    Q0(); splim_config_apply_query("GET /s?source=nope HTTP/1.1", &q); CHECK(q.source == 0, "query unknown source ignored");
    Q0(); splim_config_apply_query("GET /s?source=cycle HTTP/1.1", &q); CHECK(q.source == 1, "query source=cycle 0->1");
    Q0(); q.source = 1; splim_config_apply_query("GET /s?source=cycle HTTP/1.1", &q); CHECK(q.source == 0, "query source=cycle wraps 1->0");
    Q0(); splim_config_apply_query("GET /s?autostreet=2 HTTP/1.1", &q); CHECK(q.autostreet == 2, "query autostreet=2");
    Q0(); splim_config_apply_query("GET /s?autostreet=-1 HTTP/1.1", &q); CHECK(q.autostreet == 0, "query autostreet=-1 -> 0");
    Q0(); splim_config_apply_query("GET /s?autostreet=8 HTTP/1.1", &q); CHECK(q.autostreet == 1, "query autostreet=8 -> 1");
    Q0(); splim_config_apply_query("GET /s?autostreet_toggle=1 HTTP/1.1", &q); CHECK(q.autostreet == 1, "query autostreet_toggle 0->1");
    Q0(); q.autostreet = 2; splim_config_apply_query("GET /s?autostreet_toggle=1 HTTP/1.1", &q); CHECK(q.autostreet == 0, "query autostreet_toggle 2->0");
    Q0(); splim_config_apply_query("GET /s?xfallback=0&fallbackx=0&foo HTTP/1.1", &q); CHECK(q.fallback == 1, "query key must match whole name");
    Q0(); splim_config_apply_query("GET /s?fallback=0&source=hkt&autostreet=2 HTTP/1.1", &q);
    CHECK(q.fallback == 0 && q.source == 1 && q.autostreet == 2, "query multiple params");
    Q0(); splim_config_apply_query("GET /s?fallback=0&&&source=hkt HTTP/1.1", &q); CHECK(q.fallback == 0 && q.source == 1, "query tolerates empty params");
    Q0(); splim_config_apply_query("GET /s?source=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa HTTP/1.1", &q);
    CHECK(q.source == 0, "query overlong value truncated safely");
#undef Q0
}

/* ------------------------------------------------------------- splim_util */
static void test_util(void) {
    long a = splim_now_ms(); long b = splim_now_ms();
    CHECK(a > 0 && b >= a, "util now_ms positive + monotonic");
    long t0 = splim_now_ms(); splim_sleep_ms(60); long dt = splim_now_ms() - t0;
    CHECK(dt >= 55 && dt < 1000, "util sleep_ms(60) ~60 ms");
    t0 = splim_now_ms(); splim_sleep_ms(0); splim_sleep_ms(-100); dt = splim_now_ms() - t0;
    CHECK(dt < 50, "util sleep_ms(<=0) returns immediately");
    t0 = splim_now_ms(); splim_sleep_ms(1500); dt = splim_now_ms() - t0;
    CHECK(dt >= 1450 && dt < 2500, "util sleep_ms spanning >1 s (sec+nsec split)");
}


/* --------------------------------------------------------------- gps_filter / lane_loss */
#define GF_LAT0 21.046
#define GF_LON0 105.8
static GpsFix gf_raw(double x_east, double y_north, double spd, double crs, int have_crs) {
    GpsFix g; g.lat = GF_LAT0 + y_north / 111320.0;
    g.lon = GF_LON0 + x_east / (111320.0 * cos(GF_LAT0 * M_PI / 180.0));
    g.spd = spd; g.crs = crs; g.have_crs = have_crs; return g;
}
static void gf_xy(const GpsFix *g, double *x, double *y) {
    *x = (g->lon - GF_LON0) * 111320.0 * cos(GF_LAT0 * M_PI / 180.0);
    *y = (g->lat - GF_LAT0) * 111320.0;
}
/* chạy thẳng hướng Đông 14 m/s, 1 Hz, n fix; trả t cuối */
static long gf_warm(GpsFilter *f, int n) {
    GpsFix r, o; long t = 0;
    for (int i = 0; i < n; i++) { t = 1000L * i; r = gf_raw(14.0 * i, 0, 14, 90, 1); gps_filter_step(f, t, &r, &o); }
    return t;
}
static void test_gps_filter(const char *dir) {
    GpsFilter f; GpsFix r, o; unsigned fl; double x, y;
    /* lệch ngang 15 m đơn lẻ -> bị loại */
    gps_filter_init(&f); long t = gf_warm(&f, 5);
    r = gf_raw(14.0 * 5, 15, 14, 90, 1); fl = gps_filter_step(&f, t + 1000, &r, &o);
    gf_xy(&o, &x, &y);
    CHECK((fl & GPSF_LAT_LIMIT) && fabs(y) < 0.5, "gps_filter: single lateral spike rejected");
    r = gf_raw(14.0 * 6, 0, 14, 90, 1); gps_filter_step(&f, t + 2000, &r, &o); gf_xy(&o, &x, &y);
    CHECK(fabs(y) < 1.0 && fabs(x - 84) < 2.0, "gps_filter: recovers after spike");
    /* lệch ngang bền 8 m >= 3 s -> chấp nhận */
    gps_filter_init(&f); t = gf_warm(&f, 5); int snapped = 0;
    for (int i = 1; i <= 6; i++) {
        r = gf_raw(14.0 * (4 + i), 8, 14, 90, 1); fl = gps_filter_step(&f, t + 1000L * i, &r, &o);
        if (fl & GPSF_SNAP) snapped = 1;
    }
    gf_xy(&o, &x, &y);
    CHECK(snapped && fabs(y - 8) < 1.5, "gps_filter: persistent lateral shift accepted");
    /* đổi làn từ từ 3.5 m / 3 s -> bám mượt (sai lệch < 1.6 m, không cờ giới hạn) */
    gps_filter_init(&f); t = gf_warm(&f, 5); double maxerr = 0; unsigned any = 0;
    for (int i = 1; i <= 8; i++) {
        double yy = i <= 3 ? 3.5 * i / 3.0 : 3.5;
        r = gf_raw(14.0 * (4 + i), yy, 14, 90, 1); any |= gps_filter_step(&f, t + 1000L * i, &r, &o);
        gf_xy(&o, &x, &y); if (fabs(y - yy) > maxerr) maxerr = fabs(y - yy);
    }
    CHECK(maxerr < 1.6 && !(any & (GPSF_LAT_LIMIT | GPSF_SNAP)), "gps_filter: gradual lane change followed");
    /* nhảy lùi 20 m đơn lẻ -> không đi lùi */
    gps_filter_init(&f); t = gf_warm(&f, 5);
    r = gf_raw(14.0 * 5 - 20, 0, 14, 90, 1); fl = gps_filter_step(&f, t + 1000, &r, &o); gf_xy(&o, &x, &y);
    CHECK((fl & GPSF_REJ_BACK) && x > 56.0 + 10.0, "gps_filter: backward jump rejected");
    /* heading spike 180° 1 fix -> giữ heading, rồi nhận lại */
    gps_filter_init(&f); t = gf_warm(&f, 5);
    r = gf_raw(14.0 * 5, 0, 14, 270, 1); fl = gps_filter_step(&f, t + 1000, &r, &o);
    CHECK((fl & GPSF_HDG_HOLD) && fabs(o.crs - 90) < 1.0, "gps_filter: heading spike held");
    r = gf_raw(14.0 * 6, 0, 14, 91, 1); fl = gps_filter_step(&f, t + 2000, &r, &o);
    CHECK(!(fl & GPSF_HDG_HOLD) && fabs(o.crs - 90.5) < 1.5, "gps_filter: heading resumes");
    /* khoảng trống > 3 s -> reset (pass-through) */
    gps_filter_init(&f); t = gf_warm(&f, 5);
    r = gf_raw(500, 30, 14, 90, 1); fl = gps_filter_step(&f, t + 5000, &r, &o);
    CHECK((fl & GPSF_RESET) && o.lat == r.lat && o.lon == r.lon, "gps_filter: gap resets");
    gps_filter_init(&f); r = gf_raw(0, 0, 14, 90, 1); fl = gps_filter_step(&f, 100, &r, &o);
    CHECK((fl & GPSF_RESET) && o.lat == r.lat, "gps_filter: first fix passes through");
    /* đứng yên: raw đi qua nguyên vẹn */
    gps_filter_init(&f); gf_warm(&f, 3);
    r = gf_raw(30, 0, 0, 0, 0); gps_filter_step(&f, 3000, &r, &o);
    r = gf_raw(28, 2, 0.2, 0, 0); fl = gps_filter_step(&f, 4000, &r, &o);
    CHECK(fl == 0 && o.lat == r.lat && o.lon == r.lon && o.have_crs == 0, "gps_filter: stationary passes raw");
    /* vòng 359 -> 0: không bị coi là nhảy 359° */
    gps_filter_init(&f); long tt = 0; double hmin = 999, hmax = -999; int held = 0;
    for (int i = 0; i < 6; i++) {
        double h = (i % 2) ? 1.0 : 359.0;
        r = gf_raw(0, 14.0 * i, 14, h, 1); fl = gps_filter_step(&f, tt, &r, &o); tt += 1000;
        if (fl & GPSF_HDG_HOLD) held = 1;
        double hh = o.crs > 180 ? o.crs - 360 : o.crs;
        if (hh < hmin) hmin = hh; if (hh > hmax) hmax = hh;
    }
    CHECK(!held && hmin > -3 && hmax < 3, "gps_filter: 359/0 wrap smooth");
    /* lane_loss: ring + EVENT + REACQ */
    char path[300]; snprintf(path, sizeof path, "%s/ll.log", dir);
    LaneLoss ll; lane_loss_init(&ll, path);
    LaneLossRec rec; memset(&rec, 0, sizeof rec);
    for (int i = 0; i < 25; i++) {
        rec.t_ms = 1000L * i; rec.lat = 21.0 + i * 1e-5; rec.lon = 105.8; rec.spd = 14; rec.crs = 90;
        rec.flat = rec.lat; rec.flon = rec.lon; rec.fcrs = 90; rec.trust = 1; rec.mway = 7;
        rec.res = (i == 24) ? LL_RES_HOLD : LL_RES_OK; rec.node = 3;
        lane_loss_push(&ll, 1700000000, &rec);
    }
    lane_loss_event(&ll, 1700000000, "chain", 3, 7);
    rec.t_ms = 25000; rec.res = LL_RES_NONE; lane_loss_push(&ll, 1700000001, &rec);
    rec.t_ms = 26000; rec.res = LL_RES_OK; lane_loss_push(&ll, 1700000002, &rec);
    hlg_flush_all();
    char lpath[300], lprev[300];
    hlg_latest_path(dir, "ll", lpath, sizeof lpath, lprev, sizeof lprev);
    FILE *fp = fopen(lpath, "r"); int nev = 0, nf = 0, nre = 0; char ln[512];
    while (fp && fgets(ln, sizeof ln, fp)) {
        const char *q = strlen(ln) > 27 ? ln + 27 : ln;   /* skip the UTC+7 timestamp */
        if (!strncmp(q, "EVENT ", 6)) nev++; else if (!strncmp(q, "F ", 2)) nf++; else if (!strncmp(q, "REACQ ", 6)) nre++;
    }
    if (fp) fclose(fp);
    CHECK(nev == 1 && nf == 22 && nre == 1 && !ll.active, "lane_loss: EVENT + 20 ring + tail + REACQ");
}

/* --------------------------------------------------------------- lane_log */
static long fsize(const char *p) { struct stat st; return stat(p, &st) == 0 ? (long)st.st_size : -1; }
static void test_lane_log(const char *dir) {
    LaneLogRec r; memset(&r, 0, sizeof r);
    r.epoch = 123; r.src = "waze"; r.lat = 10.5; r.lon = 106.25; r.hdg = 90; r.seg = 5; r.lim = 50; r.mode = 1;
    char o[512];
    int n = lane_log_format(o, sizeof o, &r);
    const char *e1 = "t=123 src=waze pos=10.500000,106.250000 hdg=90 seg=5 lim=50 mode=1 ahead=none\n";
    CHECK(!strcmp(o, e1) && n == (int)strlen(e1), "lanelog format no-lane exact");
    r.have_lane = 1; r.dist_m = 120; r.seg300 = 7; r.node_idx = 3; r.nlat = 10.51; r.nlon = 106.26; r.nbrg = 45.5; r.lanes = 3;
    r.dirs[0] = 1; r.dirs[1] = 0; r.dirs[2] = 2;
    n = lane_log_format(o, sizeof o, &r);
    const char *e2 = "t=123 src=waze pos=10.500000,106.250000 hdg=90 seg=5 lim=50 mode=1 ahead=lane dist=120m seg300=7 node=3 npos=10.510000,106.260000 nbrg=45.5 lanes=3 dirs=1:0:2\n";
    CHECK(!strcmp(o, e2) && n == (int)strlen(e2), "lanelog format with-lane exact");
    r.src = NULL; lane_log_format(o, sizeof o, &r);
    CHECK(strstr(o, "src=? ") != NULL, "lanelog NULL src -> '?'");
    r.src = "hkt"; r.lanes = 20; for (int i = 0; i < 16; i++) r.dirs[i] = (unsigned char)(i + 1);
    lane_log_format(o, sizeof o, &r);
    CHECK(strstr(o, "lanes=20 dirs=1:2:3:4:5:6:7:8:9:10:11:12:13:14:15:16\n") != NULL, "lanelog dirs clamped to 16 entries");
    r.lanes = -1; lane_log_format(o, sizeof o, &r);
    CHECK(strstr(o, "lanes=-1 dirs=\n") != NULL, "lanelog negative lanes -> empty dirs");
    r.lanes = 3;
    char small[40];
    n = lane_log_format(small, sizeof small, &r);
    CHECK(n == 39 && strlen(small) == 39, "lanelog truncation: returns cap-1, NUL-terminated");
    n = lane_log_format(small, 10, &r);
    CHECK(n == 9 && small[9] == 0, "lanelog tiny cap");
    CHECK(lane_log_format(NULL, 10, &r) == 0 && lane_log_format(o, 0, &r) == 0, "lanelog NULL out / cap 0");
    o[0] = 'x'; CHECK(lane_log_format(o, sizeof o, NULL) == 0 && o[0] == 0, "lanelog NULL rec -> empty");

    char p[200], p1[210]; snprintf(p, sizeof p, "%s/lane_match.log", dir); snprintf(p1, sizeof p1, "%s.1", p);
    lane_log_append(p, "line1\n", 256 * 1024); lane_log_append(p, "line2\n", 256 * 1024);
    char txt[64]; slurp(p, txt, sizeof txt);
    CHECK(!strcmp(txt, "line1\nline2\n"), "lanelog append accumulates");
    CHECK(access(p1, F_OK) != 0, "lanelog no rotation below threshold");
    /* đẩy file tới đúng ngưỡng 256 KiB */
    FILE *f = fopen(p, "w"); char blk[1024]; memset(blk, 'z', sizeof blk);
    for (int i = 0; i < 256; i++) fwrite(blk, 1, sizeof blk, f);
    fclose(f);
    CHECK(fsize(p) == 256 * 1024, "lanelog test file is exactly 256KB");
    lane_log_append(p, "NEW\n", 256 * 1024);
    CHECK(fsize(p1) == 256 * 1024, "lanelog rotated old -> .1 at 256KB");
    slurp(p, txt, sizeof txt);
    CHECK(!strcmp(txt, "NEW\n"), "lanelog fresh file after rotation");
    /* 255KB: chưa xoay */
    f = fopen(p, "w"); for (int i = 0; i < 255; i++) fwrite(blk, 1, sizeof blk, f); fclose(f);
    unlink(p1);
    lane_log_append(p, "X\n", 256 * 1024);
    CHECK(access(p1, F_OK) != 0 && fsize(p) == 255 * 1024 + 2, "lanelog no rotation at 255KB");
    /* .1 cũ bị ghi đè */
    put(p1, "OLDER\n");
    f = fopen(p, "w"); for (int i = 0; i < 256; i++) fwrite(blk, 1, sizeof blk, f); fclose(f);
    lane_log_append(p, "Y\n", 256 * 1024);
    CHECK(fsize(p1) == 256 * 1024, "lanelog rotation overwrites old .1");
    /* rotate_at = 0: không xoay */
    unlink(p1);
    lane_log_append(p, "Z\n", 0);
    CHECK(access(p1, F_OK) != 0, "lanelog rotate_at=0 never rotates");
    /* không sập khi lỗi */
    lane_log_append(NULL, "x\n", 10); lane_log_append(p, NULL, 10); lane_log_append(p, "", 10);
    lane_log_append("/nonexistent/dir/log", "x\n", 10);
    CHECK(1, "lanelog tolerates NULL / empty / unwritable path");
}

/* -------------------------------------------------------------- autostreet */
typedef struct { AutoStreet s; int op; } AS;
static int st(AS *a, long now, int active, int hint, int cur) { return as_step(&a->s, now, active, hint, cur, &a->op); }

static void test_autostreet(void) {
    AS a; as_init(&a.s);
    CHECK(a.s.mode == AS_MODE_HUD && a.s.last_write_ms == -1 && !a.s.switched, "as init defaults (mode HUD)");
    CHECK(as_lanes_ready(&a.s, 0, 0) == 1, "as lanes_ready: inactive -> always 1");
    CHECK(as_lanes_ready(&a.s, 0, 1) == 0, "as lanes_ready: not switched -> 0");
    /* chưa cần làn -> không đụng gì */
    CHECK(st(&a, 100, 1, 0, 4) == 0 && a.op == 0 && !a.s.engaged, "as: never wanted lanes -> no action");
    CHECK(st(&a, 100, 1, 0, 0) == 0 && a.s.need_read == 0, "as: not engaged -> no need_read");

    /* hint + getter=4 -> ghi 3 ngay */
    CHECK(st(&a, 1000, 1, 1, 4) == AS_LANE && a.op == 1 && a.s.switched && a.s.last_write_ms == 1000, "as: hint -> write 3 immediately, state_op=+1");
    CHECK(a.s.ev == AS_EV_NONE, "as: first write is not an enforce");
    CHECK(as_lanes_ready(&a.s, 1500, 1) == 0 && as_lanes_ready(&a.s, 1999, 1) == 0, "as: lanes not ready <1s after write 3");
    CHECK(as_lanes_ready(&a.s, 2000, 1) == 1, "as: lanes ready 1s after write 3");
    CHECK(st(&a, 1500, 1, 1, 4) == 0, "as: inside settle window -> ignore stale getter");
    CHECK(st(&a, 2500, 1, 1, 3) == 0 && a.op == 0, "as: getter==3 matches target -> no write");
    CHECK(st(&a, 4000, 1, 1, 3) == 0, "as: steady state, no writes");
    /* hint hết: giữ 2 s rồi về 4. hint cuối ở 4000 -> hold tới 6000 */
    CHECK(st(&a, 5000, 1, 0, 3) == 0 && a.s.switched, "as: hint gone, still holding 3 (<2s)");
    CHECK(st(&a, 5999, 1, 0, 3) == 0, "as: hold boundary 5999 still 3");
    CHECK(st(&a, 6000, 1, 0, 3) == AS_STREET && a.op == -1 && !a.s.switched, "as: hold elapsed + dwell ok -> write 4, state_op=-1");
    CHECK(as_lanes_ready(&a.s, 6100, 1) == 0, "as: lanes not ready at street layout");
    CHECK(st(&a, 10000, 1, 0, 4) == 0 && a.op == 0, "as: getter==4 steady -> no write");

    /* reset để kiểm throttle chính xác */
    as_init(&a.s);
    CHECK(st(&a, 0, 1, 1, 4) == 3, "as throttle: write 3 at t=0");
    CHECK(st(&a, 2500, 1, 1, 4) == 0, "as throttle: 2.5s after (echo still 4) -> no write");
    CHECK(st(&a, 3000, 1, 1, 4) == 3 && a.s.ev == AS_EV_ENFORCE && a.s.ev_retry == 1 && a.s.ev_cur == 4 && a.s.ev_want == 3, "as throttle: at 3.0s enforce retry 1");

    /* enforce tối đa 5 lần rồi nghỉ 60 s */
    int writes = 1;   /* t=3000 đã tính */
    long t = 3000;
    for (int i = 0; i < 4; i++) { t += 3000; if (st(&a, t, 1, 1, 4) == 3) writes++; }
    CHECK(writes == 5 && a.s.ev_retry == 5, "as enforce: 5 consecutive retries");
    t += 3000;
    CHECK(st(&a, t, 1, 1, 4) == 0 && a.s.ev == AS_EV_BACKOFF && a.s.backoff_until_ms == t + AS_BACKOFF_MS, "as enforce: 6th attempt -> BACKOFF, no write");
    CHECK(st(&a, t + 30000, 1, 1, 4) == 0, "as backoff: silent for 60 s");
    CHECK(st(&a, t + AS_BACKOFF_MS - 1, 1, 1, 4) == 0, "as backoff: boundary-1 still silent");
    CHECK(st(&a, t + AS_BACKOFF_MS, 1, 1, 4) == 3 && a.s.ev == AS_EV_ENFORCE, "as backoff: resumes after 60 s");
    /* getter về đích -> retries reset */
    CHECK(st(&a, t + AS_BACKOFF_MS + 3000, 1, 1, 3) == 0 && a.s.retries == 0, "as: getter==target resets retry counter");

    /* getter đã = đích từ đầu -> SKIP, không ghi */
    as_init(&a.s);
    CHECK(st(&a, 500, 1, 1, 3) == 0 && a.s.ev == AS_EV_SKIP && a.s.ev_cur == 3 && a.s.ev_want == 3, "as skip: already 3 -> no write, EV_SKIP");
    CHECK(a.op == 1 && a.s.switched && a.s.last_write_ms == -1, "as skip: still marks switched (+1), no write timestamp");
    CHECK(as_lanes_ready(&a.s, 500, 1) == 1, "as skip: lanes ready immediately");
    CHECK(st(&a, 600, 1, 1, 3) == 0 && a.s.ev == AS_EV_NONE, "as skip: reported once only");
    /* skip khi về 4: đang ở 4 từ đầu của kiểu 'hold elapsed' */
    as_init(&a.s); as_set_mode(&a.s, AS_MODE_HUD);
    st(&a, 0, 1, 1, 3);   /* skip -> switched */
    CHECK(st(&a, 3000, 1, 0, 4) == 0 && a.s.ev == AS_EV_SKIP && a.op == -1 && !a.s.switched, "as skip 4: getter already 4 after hold -> skip, state_op=-1");

    /* getter chưa biết (cur=0) -> need_read */
    as_init(&a.s);
    CHECK(st(&a, 100, 1, 1, 0) == 0 && a.s.need_read == 1, "as: cur=0 -> need_read, no write");
    CHECK(st(&a, 100, 1, 1, 9) == 0 && a.s.need_read == 1, "as: cur out of range 1..4 -> need_read");
    CHECK(st(&a, 100, 1, 1, -2) == 0 && a.s.need_read == 1, "as: negative cur -> need_read");
    CHECK(st(&a, 200, 1, 1, 4) == 3, "as: after fresh read, writes");

    /* tắt khi đang giữ 3 -> ghi 4 đúng 1 lần */
    as_init(&a.s);
    st(&a, 0, 1, 1, 4);               /* write 3 */
    CHECK(st(&a, 5000, 0, 0, 3) == AS_STREET && a.op == -1 && !a.s.switched, "as disable while holding 3 -> write 4 once");
    CHECK(st(&a, 9000, 0, 0, 4) == 0 && st(&a, 12000, 0, 0, 3) == 0 && a.op == 0, "as disabled: never writes again");
    CHECK(as_lanes_ready(&a.s, 9000, 0) == 1, "as disabled: lanes_ready 1");
    /* tắt khi chưa giữ 3 -> không làm gì kể cả hint */
    as_init(&a.s);
    CHECK(st(&a, 0, 0, 1, 4) == 0 && a.s.engaged == 0, "as inactive + hint -> nothing");
    /* tắt khi giữ 3 nhưng getter lệch/đọc chưa có */
    as_init(&a.s); st(&a, 0, 1, 1, 4);
    CHECK(st(&a, 5000, 0, 0, 0) == 0 && a.s.need_read == 1, "as disable holding: needs fresh getter first");
    CHECK(st(&a, 5100, 0, 0, 4) == 0 && a.s.ev == AS_EV_SKIP && !a.s.switched, "as disable holding: getter already 4 -> skip");

    /* resume sau crash */
    as_init(&a.s); as_resume(&a.s, AS_MODE_SETTINGS);
    CHECK(a.s.switched && a.s.engaged && a.s.mode == AS_MODE_SETTINGS, "as resume: switched/engaged/mode");
    CHECK(st(&a, 100000, 1, 0, 3) == AS_STREET && a.op == -1, "as resume: no lanes needed -> ensure 4");
    as_init(&a.s); as_resume(&a.s, AS_MODE_HUD);
    CHECK(st(&a, 100000, 1, 1, 3) == 0 && a.s.ev == AS_EV_SKIP && a.s.switched, "as resume + hint with getter 3 -> skip, stays 3");
    as_init(&a.s); as_resume(&a.s, 99);
    CHECK(a.s.mode == AS_MODE_HUD, "as resume: invalid mode keeps current");
    as_init(&a.s); as_resume(&a.s, AS_MODE_HUD);
    CHECK(st(&a, 5, 1, 0, 0) == 0 && a.s.need_read == 1, "as resume: needs getter before ensuring 4");
    as_reset(&a.s);
    CHECK(!a.s.switched && !a.s.engaged && a.s.tgt_done == 0 && a.s.retries == 0, "as reset: forgets held-3 state");
    CHECK(st(&a, 10, 1, 0, 3) == AS_STREET, "as reset: idle at 3 -> ensure 4 (new idle policy)");

    /* as_set_mode */
    as_init(&a.s);
    CHECK(as_set_mode(&a.s, AS_MODE_SETTINGS) == 1 && a.s.mode == AS_MODE_SETTINGS, "as set_mode switches when idle");
    st(&a, 0, 1, 1, 4);
    CHECK(as_set_mode(&a.s, AS_MODE_HUD) == 0 && a.s.mode == AS_MODE_SETTINGS, "as set_mode refused while holding 3");
    CHECK(as_set_mode(&a.s, 7) == 0 && a.s.mode == AS_MODE_SETTINGS, "as set_mode invalid value ignored");
    CHECK(as_set_mode(&a.s, AS_MODE_SETTINGS) == 1, "as set_mode same mode ok while holding");

    /* cửa sổ settle theo mode: HUD 2s, Settings 3s (dwell 3s) */
    as_init(&a.s); as_set_mode(&a.s, AS_MODE_HUD);
    st(&a, 0, 1, 1, 4);
    CHECK(st(&a, 1999, 1, 1, 4) == 0, "as settle HUD: 1.999s ignored");
    as_init(&a.s); as_set_mode(&a.s, AS_MODE_SETTINGS);
    st(&a, 0, 1, 1, 4);
    CHECK(st(&a, 2999, 1, 1, 4) == 0 && a.s.ev == AS_EV_NONE, "as settle Settings: 2.999s ignored");
    CHECK(st(&a, 3000, 1, 1, 4) == 3 && a.s.ev == AS_EV_ENFORCE, "as settle Settings: 3.0s enforce");

    /* chuyển 3 -> 4 -> 3 trọn vòng; tgt_done đổi nên retries reset, không phải enforce */
    as_init(&a.s);
    st(&a, 0, 1, 1, 4);
    st(&a, 3000, 1, 0, 3);                         /* hold tới 2000 đã hết */
    CHECK(a.s.switched == 0 && a.s.tgt_done == 4, "as cycle: back to 4 after hint gone");
    CHECK(st(&a, 6000, 1, 1, 4) == 3 && a.s.ev == AS_EV_NONE && a.op == 1, "as cycle: hint again -> new write 3 (not enforce)");
    /* hint giữa chừng hold: flicker không về 4 */
    as_init(&a.s);
    st(&a, 0, 1, 1, 4);
    st(&a, 3500, 1, 1, 3);
    CHECK(st(&a, 5499, 1, 0, 3) == 0 && a.s.switched, "as hold restarts on new hint");
    CHECK(st(&a, 5500, 1, 0, 3) == AS_STREET, "as hold expires 2s after last hint");
}

/* ---- log_time.h RTC fallback (env LOG_TIME_RTC_ROOT / LOG_TIME_SYS_SEC, host test only) ---- */
static void lt_put(const char *root, const char *rel, const char *txt) {
    char p[300], c[400]; FILE *f; char *sl;
    snprintf(p, sizeof p, "%s%s", root, rel);
    snprintf(c, sizeof c, "mkdir -p '%s'", p);
    sl = strrchr(c, '/'); *sl = '\''; sl[1] = 0;
    (void)!system(c);
    f = fopen(p, "w"); if (f) { fputs(txt, f); fclose(f); }
}
static void lt_clean(const char *root) { char c[300]; snprintf(c, sizeof c, "rm -rf '%s/sys' '%s/proc'", root, root); (void)!system(c); }
static void test_log_time(const char *dir) {
    char root[300], b[LOG_TIME_LEN + 1]; int64_t s, off; int ms;
    snprintf(root, sizeof root, "%s/lt", dir);
    setenv("LOG_TIME_RTC_ROOT", root, 1); setenv("LOG_TIME_SYS_SEC", "0", 1);
    log_time_reset_(); log_time_now(b);
    CHECK(!strncmp(b, "????", 4) && !strcmp(log_time_src_name(NULL), "none"), "log_time: no RTC -> none");
    lt_put(root, "/sys/class/rtc/rtc0/since_epoch", "1797588303\n");
    log_time_reset_(); log_time_wall_(&s, &ms, 1);
    CHECK(s >= 1797588303LL && s <= 1797588305LL && !strcmp(log_time_src_name(&off), "rtc(sysfs)") && off > 0, "log_time: sysfs since_epoch");
    log_time_now_nofile(b);
    CHECK(!strncmp(b, "2026-12-18 17:05:", 17) && b[23] == '+', "log_time: nofile uses cached offset (+07)");
    lt_clean(root);
    lt_put(root, "/sys/class/rtc/rtc0/since_epoch", "1797588303\n");
    log_time_reset_(); log_time_now_nofile(b);
    CHECK(!strncmp(b, "????", 4), "log_time: nofile never reads files");
    lt_clean(root);
    lt_put(root, "/proc/driver/rtc", "rtc_time\t: 10:05:03\nrtc_date\t: 2026-12-18\nalrm_time\t: 00:00:00\n");
    log_time_reset_(); log_time_wall_(&s, &ms, 1);
    CHECK(s >= 1797588303LL && s <= 1797588305LL && !strcmp(log_time_src_name(NULL), "rtc(proc)"), "log_time: /proc/driver/rtc");
    lt_clean(root);
    CHECK(log_time_parse_proc_("rtc_time : 00:00:00\nrtc_date : 2028-02-29\n") == 1835395200LL, "log_time: parse leap day");
    CHECK(log_time_parse_proc_("rtc_time : 25:00:00\nrtc_date : 2028-02-29\n") == 0 && log_time_parse_proc_("junk") == 0, "log_time: parse invalid");
    lt_put(root, "/sys/class/rtc/rtc0/since_epoch", "946684800\n");
    log_time_reset_(); log_time_now(b); CHECK(!strncmp(b, "????", 4), "log_time: RTC year 2000 invalid");
    lt_put(root, "/sys/class/rtc/rtc0/since_epoch", "9999999999\n");
    log_time_reset_(); log_time_now(b); CHECK(!strncmp(b, "????", 4), "log_time: RTC >= 2100 invalid");
    lt_clean(root);
    lt_put(root, "/proc/driver/rtc", "rtc_time : 00:00:00\nrtc_date : 1970-01-01\n");
    log_time_reset_(); log_time_now(b); CHECK(!strncmp(b, "????", 4), "log_time: proc RTC 1970 invalid");
    lt_put(root, "/sys/class/rtc/rtc0/since_epoch", "1797588303\n");
    log_time_now(b); CHECK(!strncmp(b, "????", 4), "log_time: retry limited to every 30 s");
    lt_clean(root);
    lt_put(root, "/sys/class/rtc/rtc0/since_epoch", "1797588303\n");
    setenv("LOG_TIME_SYS_SEC", "1800000000", 1); log_time_reset_(); log_time_wall_(&s, &ms, 1);
    CHECK(s == 1800000000LL && !strcmp(log_time_src_name(NULL), "system"), "log_time: valid system clock wins over RTC");
    setenv("LOG_TIME_SYS_SEC", "0", 1); log_time_reset_(); log_time_wall_(&s, &ms, 1);
    CHECK(!strcmp(log_time_src_name(NULL), "rtc(sysfs)"), "log_time: system 1970 -> rtc");
    setenv("LOG_TIME_SYS_SEC", "1800000100", 1); log_time_wall_(&s, &ms, 1);
    CHECK(s == 1800000100LL && !strcmp(log_time_src_name(NULL), "system"), "log_time: system takes over once valid");
    lt_clean(root);
    unsetenv("LOG_TIME_RTC_ROOT"); unsetenv("LOG_TIME_SYS_SEC"); log_time_reset_();
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    char dir[] = "/tmp/coretestXXXXXX";
    if (!mkdtemp(dir)) { perror("mkdtemp"); return 2; }
    test_nmea();
    test_lds_decode();
    test_dbus_send();
    test_dbus_read();
    test_dbus_open(dir);
    test_lds_get(dir);
    test_vbs(dir);
    test_config(dir);
    test_util();
    test_lane_log(dir);
    test_autostreet();
    test_gps_filter(dir);
    test_log_time(dir);
    char cmd[300]; snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir); (void)!system(cmd);
    printf("\n%d passed, %d failed (%d checks)\n", g_pass, g_fail, g_pass + g_fail);
    return g_fail ? 1 : 0;
}
