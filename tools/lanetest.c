/* lanetest.c — công cụ dò mã làn (lane guidance) của HUD Mazda Connect (CMU150).
 *
 * KHÔNG chạy lúc khởi động. Chỉ chạy khi chọn "Lane Test" trong menu USB
 * (installer/run.sh), chạy xong là thoát và xoá HUD.
 *
 * Gửi qua D-Bus service bus (/tmp/dbus_service_socket, $LANETEST_SOCK):
 *   com.jci.vbs.navi.SetRecommLaneReq   (ay)      8 byte = 8 làn (thô, vào CAN)
 *   com.jci.vbs.navi.SetHUDDisplayMsgReq (uqyqyy) mũi tên đi thẳng + khoảng cách
 *                                                 = số bước (để đọc trên video)
 *   com.jci.vbs.navi.tmc.SetHUD_Display_Msg2 (sy) dòng chữ "Txx a b c ..."
 *
 * Cách dùng:
 *   lanetest sweep [giây_mỗi_bước]     chạy toàn bộ kịch bản dò (mặc định 3s)
 *   lanetest mix [giây_mỗi_bước]       12 mẫu làn hỗn hợp có/không marker (mặc định 5s)
 *   lanetest set b0 b1 .. b7 [giây]    giữ 1 mẫu làn (mặc định 10s)
 *   lanetest clear                     xoá HUD (mũi tên + làn)
 *   --dry (đầu tiên)                   chỉ in, không kết nối D-Bus
 *   --navisig N                        gửi tmc.NaviSignal (y)=N 1 lần lúc đầu (không với
 *                                      clear), cuối gửi lại 0 nếu N>0 (navi gốc: 0=tắt,
 *                                      1/2=đang dẫn đường)
 *   --native                           kiểu navi gốc: Msg1+Msg2(sync mới)+lanes 1 lần/bước,
 *                                      rồi mỗi ~1000 ms chỉ gửi lại Msg1+Msg2 (cùng sync)
 *                                      và lanes ngay sau Msg2 (lanes không bao giờ đứng riêng)
 *   (--dry, --navisig, --native đứng trước lệnh)
 * Nhật ký từng bước ra stdout (installer ghi vào logs/lanetest.log trên USB).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "dbus_wire.h"

#define RESEND_MS 250   /* gửi lại khung trong lúc giữ (thắng keepalive của .so) */
#define NATIVE_RESEND_MS 1000  /* --native: chu kỳ gửi lại Msg1+Msg2(+lanes) */

typedef DbusConn Bus;

static volatile sig_atomic_t g_stop = 0;
static int g_dry = 0;
static int g_native = 0;
static int g_navisig = -1;   /* -1 = không gửi NaviSignal */

static void on_sig(int s){ (void)s; g_stop = 1; }

static long now_ms(void){
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}
static void sleep_ms(long ms){
    struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR && !g_stop) {}
}

static void wr_u32(uint8_t *p, uint32_t v){ memcpy(p, &v, 4); }
static void wr_u16(uint8_t *p, uint16_t v){ memcpy(p, &v, 2); }

/* log của src/core/dbus_wire -> stdout (installer ghi vào logs/lanetest.log) */
static void bus_log(void *ud, const char *lvl, const char *msg){
    (void)ud; (void)lvl; printf("lanetest: %s\n", msg);
}

/* 0 = method return (status = byte đầu của body nếu có, -1 nếu không),
 * -2 = D-Bus error, -1 = lỗi socket. */
static int bus_call_status(Bus *c, const char *dest, const char *path, const char *iface,
                           const char *member, const char *sig, const uint8_t *body,
                           uint32_t blen, int *status, char *err, size_t errcap){
    uint8_t rb[64]; uint32_t rl = 0;
    int r = dbus_call_sync(c, dest, path, iface, member, sig, body, blen, rb, sizeof rb, &rl, err, errcap);
    if (status) *status = (r == 0 && rl >= 1) ? rb[0] : -1;
    return r;
}

static int bus_connect(Bus *c, const char *sock){
    SplimLog lg = { bus_log, NULL };
    dbus_conn_init(c, lg);
    if (dbus_conn_open(c, sock, 2) < 0){
        printf("lanetest: ket noi %s that bai\n", sock);
        return -1;
    }
    return 0;
}

/* ---------------- các khung HUD ---------------- */
#define NAVI_DEST  "com.jci.vbs.navi"
#define NAVI_PATH  "/com/jci/vbs/navi"
#define NAVI_IF    "com.jci.vbs.navi"
#define TMC_IF     "com.jci.vbs.navi.tmc"

static Bus g_bus = { -1, 0, { NULL, NULL } };
static int g_errs = 0;

static void hexs(const uint8_t *b, size_t n, char *out){
    for (size_t i = 0; i < n; i++) sprintf(out + i * 3, "%02x ", b[i]);
    out[n ? n * 3 - 1 : 0] = 0;
}

static int do_call(const char *iface, const char *member, const char *sig,
                   const uint8_t *body, uint32_t blen, int verbose){
    if (g_dry){
        if (verbose){
            char h[256]; hexs(body, blen, h);
            printf("  [dry] %s.%s %s : %s\n", iface, member, sig, h);
        }
        return 0;
    }
    if (g_bus.fd < 0) return -1;
    int st = -1; char err[160];
    int r = bus_call_status(&g_bus, NAVI_DEST, NAVI_PATH, iface, member, sig, body, blen, &st, err, sizeof err);
    if (r == -2){
        if (verbose || g_errs < 20) printf("  %s: D-Bus error %s\n", member, err);
        g_errs++; return -2;
    }
    if (r < 0){                      /* mất kết nối -> dừng hẳn, không spam */
        printf("  %s: bus connection lost, stopping\n", member);
        g_errs++; dbus_conn_close(&g_bus); g_stop = 1; return -1;
    }
    if (verbose) printf("  %s -> status=%d\n", member, st);
    return 0;
}

static int send_lanes(const uint8_t l[8], int verbose){
    uint8_t body[12];
    wr_u32(body, 8);                 /* (ay): độ dài mảng */
    memcpy(body + 4, l, 8);
    return do_call(NAVI_IF, "SetRecommLaneReq", "(ay)", body, sizeof body, verbose);
}

static int send_disp(uint32_t icon, uint16_t dist, uint8_t unit, uint8_t sync, int verbose){
    uint8_t body[12] = {0};          /* (uqyqyy): u32@0 q@4 y@6 q@8 y@10 y@11 */
    wr_u32(body, icon);
    wr_u16(body + 4, dist);
    body[6] = unit;
    wr_u16(body + 8, 0);             /* không có biển tốc độ */
    body[10] = 0;
    body[11] = sync;
    return do_call(NAVI_IF, "SetHUDDisplayMsgReq", "(uqyqyy)", body, sizeof body, verbose);
}

static int send_text(const char *txt, uint8_t sync, int verbose){
    uint8_t body[128] = {0};
    uint32_t n = (uint32_t)strlen(txt);
    if (n > 64) n = 64;
    wr_u32(body, n);
    memcpy(body + 4, txt, n);
    body[4 + n] = 0;
    body[5 + n] = sync;              /* y căn 1 */
    return do_call(TMC_IF, "SetHUD_Display_Msg2", "(sy)", body, 6 + n, verbose);
}

/* tmc.NaviSignal (y): 0 = navi tắt, 1/2 = đang dẫn đường (như navi gốc) */
static int send_navisig(uint8_t v){
    printf("NaviSignal = %u\n", v);
    fflush(stdout);
    return do_call(TMC_IF, "NaviSignal", "y", &v, 1, 1);
}

static uint8_t g_sync = 0;

/* Giữ 1 mẫu trên HUD trong hold_ms, gửi lại mỗi RESEND_MS. */
static void show(int step, const char *tag, const uint8_t l[8], long hold_ms){
    char txt[64];
    g_sync = (uint8_t)((g_sync % 7) + 1);
    snprintf(txt, sizeof txt, "T%02d %u %u %u %u %u %u %u %u", step,
             l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7]);
    time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
    printf("%02d:%02d:%02d STEP %02d [%s] lanes= %u %u %u %u %u %u %u %u\n",
           tm.tm_hour, tm.tm_min, tm.tm_sec, step, tag,
           l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7]);
    fflush(stdout);
    /* mũi tên đi thẳng (1), khoảng cách = step mét (đơn vị 1 = m, giá trị = m*10) */
    uint16_t dist = (uint16_t)(step * 10);
    long end = now_ms() + hold_ms;
    int first = 1;
    if (g_native){
        /* Msg1 + Msg2 + lanes (1 lần), sau đó chỉ Msg1+Msg2 cùng sync, lanes ngay sau Msg2 */
        while (!g_stop){
            send_disp(1, dist, 1, g_sync, first);
            send_text(txt, g_sync, first);
            send_lanes(l, first);
            first = 0;
            long left = end - now_ms();
            if (left <= 0) break;
            sleep_ms(left < NATIVE_RESEND_MS ? left : NATIVE_RESEND_MS);
            if (!g_dry && g_bus.fd < 0) break;
        }
        fflush(stdout);
        return;
    }
    while (!g_stop){
        send_disp(1, dist, 1, g_sync, first);
        send_text(txt, g_sync, first);
        send_lanes(l, first);
        first = 0;
        long left = end - now_ms();
        if (left <= 0) break;
        sleep_ms(left < RESEND_MS ? left : RESEND_MS);
        if (!g_dry && g_bus.fd < 0) break;
    }
    fflush(stdout);
}

static void clear_hud(void){
    static const uint8_t z[8] = {0};
    g_sync = (uint8_t)((g_sync % 7) + 1);
    send_lanes(z, 1);
    send_disp(0, 0, 0, g_sync, 1);
    send_text("", g_sync, 1);
    printf("cleared HUD\n");
    fflush(stdout);
}

static void sweep(long hold_ms){
    uint8_t l[8];
    int step = 0;
    char tag[48];

    /* 0: không làn — mốc so sánh (chỉ mũi tên + số bước) */
    memset(l, 0, 8);
    show(step++, "baseline none", l, hold_ms);

    /* A: quét mã v = 1..62, cùng mã ở 3 làn đầu */
    for (int v = 1; v <= 62 && !g_stop; v++){
        memset(l, 0, 8); l[0] = l[1] = l[2] = (uint8_t)v;
        snprintf(tag, sizeof tag, "code %d x3", v);
        show(step++, tag, l, hold_ms);
    }
    /* B: số làn — mã 1 ở n làn đầu, n = 1..8 */
    for (int n = 1; n <= 8 && !g_stop; n++){
        memset(l, 0, 8);
        for (int i = 0; i < n; i++) l[i] = 1;
        snprintf(tag, sizeof tag, "count %d (code 1)", n);
        show(step++, tag, l, hold_ms);
    }
    /* C: thứ tự byte — 4 làn mã 1, làn i đổi thành mã 2 */
    for (int i = 0; i < 4 && !g_stop; i++){
        memset(l, 0, 8); l[0] = l[1] = l[2] = l[3] = 1; l[i] = 2;
        snprintf(tag, sizeof tag, "order: code2 at byte %d", i);
        show(step++, tag, l, hold_ms);
    }
    /* D: byte 0 bỏ trống, làn ở byte 1..3 (xem byte 0 có phải "số làn" không) */
    if (!g_stop){
        memset(l, 0, 8); l[1] = l[2] = l[3] = 1;
        show(step++, "gap: byte0=0 then 3x code1", l, hold_ms);
    }
    /* E: mã 63..70 và 255 (ngoài bảng — kỳ vọng ẩn hết) */
    {
        static const int extra[] = { 63, 64, 70, 128, 255 };
        for (size_t k = 0; k < sizeof extra / sizeof extra[0] && !g_stop; k++){
            memset(l, 0, 8); l[0] = l[1] = l[2] = (uint8_t)extra[k];
            snprintf(tag, sizeof tag, "out-of-range %d x3", extra[k]);
            show(step++, tag, l, hold_ms);
        }
    }
    /* F: làn mà KHÔNG gửi khung mũi tên (chỉ SetRecommLaneReq) */
    if (!g_stop){
        g_sync = (uint8_t)((g_sync % 7) + 1);
        send_disp(0, 0, 0, g_sync, 1);
        send_text("", g_sync, 1);
        memset(l, 0, 8); l[0] = l[1] = l[2] = 1;
        printf("STEP %02d [lanes only, no maneuver] lanes= 1 1 1 0 0 0 0 0\n", step++);
        fflush(stdout);
        long end = now_ms() + hold_ms * 2;
        int first = 1;
        if (g_native){   /* chỉ Msg2 (rỗng) + lanes ngay sau, không Msg1 */
            while (!g_stop && now_ms() < end){
                send_text("", g_sync, first);
                send_lanes(l, first); first = 0;
                sleep_ms(NATIVE_RESEND_MS);
                if (!g_dry && g_bus.fd < 0) break;
            }
        } else
        while (!g_stop && now_ms() < end){
            send_lanes(l, first); first = 0;
            sleep_ms(RESEND_MS);
        }
    }
    printf("sweep done, %d steps, %d errors\n", step, g_errs);
    fflush(stdout);
}

static void mix(long hold_ms){
    static const struct { const char *tag; uint8_t v[8]; } M[] = {
        {"mix 1 1 22",           {1,1,22}},
        {"mix 22 1 1 22",        {22,1,1,22}},
        {"mix 22 22 1",          {22,22,1}},
        {"mix 1 22",             {1,22}},
        {"mix 22 1 22 22 1",     {22,1,22,22,1}},
        {"mix 8x code1",         {1,1,1,1,1,1,1,1}},
        {"mix 22 22 22",         {22,22,22}},
        {"mix 1 2 3 4 5",        {1,2,3,4,5}},
        {"mix 6 10 15 21",       {6,10,15,21}},
        {"mix 36 40 50 56",      {36,40,50,56}},
        {"mix 22 25 30 35",      {22,25,30,35}},
        {"mix 1 1 22 22 1 1",    {1,1,22,22,1,1}},
    };
    uint8_t l[8];
    int step = 0;
    memset(l, 0, 8);
    show(step++, "mix baseline none", l, hold_ms);
    for (size_t k = 0; k < sizeof M / sizeof M[0] && !g_stop; k++)
        show(step++, M[k].tag, M[k].v, hold_ms);
    printf("mix done, %d steps, %d errors\n", step, g_errs);
    fflush(stdout);
}

int main(int argc, char **argv){
    setvbuf(stdout, NULL, _IOLBF, 0);   /* PHẢI là lệnh đầu tiên */
    int ai = 1;
    if (ai < argc && strcmp(argv[ai], "--dry") == 0){ g_dry = 1; ai++; }
    for (;;){
        if (ai < argc && strcmp(argv[ai], "--native") == 0){ g_native = 1; ai++; }
        else if (ai + 1 < argc && strcmp(argv[ai], "--navisig") == 0){
            g_navisig = atoi(argv[ai + 1]) & 0xff; ai += 2;
        } else break;
    }
    const char *cmd = ai < argc ? argv[ai++] : "sweep";

    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_sig;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    if (strcmp(cmd, "sweep") && strcmp(cmd, "mix") && strcmp(cmd, "set") && strcmp(cmd, "clear")){
        fprintf(stderr, "usage: lanetest [--dry] [--navisig N] [--native] sweep [sec] | mix [sec] | set b0..b7 [sec] | clear\n");
        return 2;
    }
    if (!g_dry){
        const char *sock = getenv("LANETEST_SOCK");
        if (!sock || !*sock) sock = "/tmp/dbus_service_socket";
        if (bus_connect(&g_bus, sock) < 0) return 1;
        printf("lanetest: connected %s\n", sock);
        fflush(stdout);
    }

    int rc = 0;
    printf("lanetest: mode=%s navisig=%d\n", g_native ? "native" : "v1", g_navisig);
    fflush(stdout);
    if (g_navisig >= 0 && strcmp(cmd, "clear") != 0){
        send_navisig((uint8_t)g_navisig);
        sleep_ms(1000);
    }
    if (strcmp(cmd, "clear") == 0){
        clear_hud();
    } else if (strcmp(cmd, "set") == 0){
        if (argc - ai < 8){ fprintf(stderr, "set needs 8 bytes\n"); return 2; }
        uint8_t l[8];
        for (int i = 0; i < 8; i++) l[i] = (uint8_t)strtoul(argv[ai + i], NULL, 0);
        long hold = (argc - ai > 8) ? atol(argv[ai + 8]) * 1000L : 10000L;
        if (hold < 500) hold = 500;
        show(1, "manual", l, hold);
        clear_hud();
    } else {
        long hold = (ai < argc) ? atol(argv[ai]) * 1000L : 3000L;
        if (hold < 1000 && !g_dry) hold = 1000;
        if (hold > 30000) hold = 30000;
        if (strcmp(cmd, "mix") == 0){
            if (ai >= argc) hold = 5000;
            mix(hold);
        } else sweep(hold);
        clear_hud();
    }
    if (g_navisig > 0 && strcmp(cmd, "clear") != 0 && (g_dry || g_bus.fd >= 0)){
        g_stop = 0;
        send_navisig(0);
    }
    if (g_errs) rc = 3;
    fflush(stdout);
    dbus_conn_close(&g_bus);
    return rc;
}
