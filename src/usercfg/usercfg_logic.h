/* usercfg_logic.h — logic thuần của chương trình `usercfg` (cài đặt người dùng của mod) và phía client trong .so.
 *
 * C99, không trạng thái ẩn, không socket (mạng nằm ở usercfg_net.*). API HTTP của usercfg
 * (127.0.0.1:47650, loopback). Cài đặt người dùng — KHÔNG đụng D-Bus, luôn trả ngay:
 *   GET    /settings         -> "source=hkt;fallback=1;autostreet=0;alertdemo=0"
 *   PUT    /settings         body form, giá trị TƯỜNG MINH, tuỳ chọn từng khoá: "source=waze|hkt&fallback=0|1&autostreet=0|1|2"
 *                            (khoá `alert`/`alertdemo` -> 400, không đổi gì). Trả dòng settings mới.
 *   POST   /settings/listen  body "url=http://127.0.0.1:<port>/<path>"  -> đăng ký callback (đẩy ngay 1 lần)
 *   DELETE /settings/listen  body "url=..."                              -> huỷ đăng ký
 * Speed Limit Alert của Mazda (cần D-Bus, chậm) — luồng worker riêng, mỗi lần 1 thao tác (đang bận -> 409):
 *   GET    /speedalert       -> "alert=<0..4>;alertfailed=0|1"  (0 = không đọc được; 1 Off, 2 Visual, 3 Audio&Visual, 4 Demo 10 km/h)
 *   PUT    /speedalert       body "alert=<1..4>" (đích tường minh) -> "alert=<mode>;alertfailed=0|1"
 *   OPTIONS <đường dẫn đã biết> -> 204 + CORS (preflight của XHR PUT/DELETE từ GUI Mazda)
 * Demo 10 km/h là trạng thái của usercfg (không nằm ở registry Mazda): tới .so qua trường `alertdemo` của settings.
 * Callback tới subscriber: HTTP POST, body = dòng settings. */
#ifndef USERCFG_LOGIC_H
#define USERCFG_LOGIC_H

#include <stddef.h>
#include "splim_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef UC_PORT
#define UC_PORT          47650   /* usercfg lắng nghe (test host ghi đè bằng -DUC_PORT) */
#endif
#define UC_DA_CB_PORT    47661   /* drive_assist_svc nhận callback */
#define UC_BT_CB_PORT    47662   /* btle_svc nhận callback */
#define UC_CB_PATH       "/usercfg-cb"
#define UC_MAX_SUBS      8
#define UC_SUB_FAIL_MAX  3       /* thất bại liên tiếp -> bỏ subscriber */
#define UC_PATH_MAX      64
#define UC_QUERY_MAX     256
#define UC_BODY_MAX      512
#define UC_REQ_MAX       2048    /* header + body tối đa */

typedef struct {
    SplimConfig cfg;
    int alertdemo;   /* 0/1: Demo 10 km/h của Speed Limit Alert (trạng thái tạm, KHÔNG ghi file; .so hiện biển 10) */
} UcSettings;

/* "source=hkt;fallback=1;autostreet=0;alertdemo=0". Trả độ dài, -1 nếu cap nhỏ. */
int  uc_format(char *out, size_t cap, const UcSettings *s);
/* Phân tích nghiêm ngặt dòng trên (source/fallback/autostreet bắt buộc; `enabled=`/`lanes=` cũ = khoá lạ, bỏ qua, alertdemo mặc định 0 (0/1),
 * khoá lạ bỏ qua, giá trị ngoài miền -> từ chối). 1 = OK. */
int  uc_parse(const char *body, UcSettings *out);

/* Áp body form (PUT /settings) vào cur. Trả 1 nếu khác cur, 0 nếu không đổi, -1 nếu form chứa khoá `alert`/`alertdemo` (cấm ở /settings). alertdemo giữ nguyên. */
int  uc_apply_update(const char *form, const UcSettings *cur, UcSettings *out);

/* "alert=<mode>;alertfailed=<0|1>" (trả lời /speedalert). */
int  uc_alert_format(char *out, size_t cap, int mode, int failed);

/* Khoá alert trong form PUT: 0 = vắng, 1 = hợp lệ (*alert = 1..4), -1 = sai (không phải 1..4). */
int  uc_form_alert(const char *form, int *alert);

/* Giá trị khoá trong chuỗi form "a=b&c=d" (giải mã %XX và '+'). 1 nếu có và vừa cap. */
int  uc_form_get(const char *form, const char *key, char *out, size_t cap);

/* URL callback: chỉ "http://127.0.0.1:<port>/<path>"; port 1..65535 khác UC_PORT; path = [A-Za-z0-9/_.-], <= UC_PATH_MAX, không "..". 1 = hợp lệ. */
int  uc_url_parse(const char *url, int *port, char *path, size_t pathcap);

/* ---- bảng subscriber ---- */
typedef struct { int port; char path[UC_PATH_MAX + 1]; int fails; } UcSub;   /* port == 0: ô trống */
typedef struct { UcSub s[UC_MAX_SUBS]; } UcSubs;
void uc_subs_init(UcSubs *t);
int  uc_subs_add(UcSubs *t, int port, const char *path);      /* 1 mới, 0 đã có (reset fails), -1 đầy */
int  uc_subs_remove(UcSubs *t, int port, const char *path);   /* 1 đã xoá, 0 không có */
int  uc_subs_result(UcSubs *t, int port, const char *path, int ok);   /* ok: reset fails. thất bại: ++; trả 1 nếu bị bỏ */
int  uc_subs_count(const UcSubs *t);

/* ---- HTTP ---- */
typedef enum { UC_HTTP_MORE = 0, UC_HTTP_OK = 1, UC_HTTP_BAD = -1 } UcHttpState;
typedef struct {
    char   method[8];
    char   path[UC_PATH_MAX];
    char   query[UC_QUERY_MAX];
    char   body[UC_BODY_MAX + 1];
    size_t body_len;
} UcHttpReq;

/* Phân tích request từ buf[n] (có thể mới nhận 1 phần). MORE = chưa đủ header/body (đọc tiếp);
 * BAD = sai cú pháp / Content-Length sai / body > UC_BODY_MAX / Transfer-Encoding. */
UcHttpState uc_http_parse(const char *buf, size_t n, UcHttpReq *r);

typedef enum {
    UC_A_NOTFOUND = 0, UC_A_BADMETHOD, UC_A_PREFLIGHT,
    UC_A_SETTINGS_GET, UC_A_SETTINGS_PUT, UC_A_LISTEN, UC_A_UNLISTEN,
    UC_A_ALERT_READ, UC_A_ALERT_PUT
} UcAction;
UcAction uc_route(const UcHttpReq *r);
/* query co cap "set=1" (ghi qua GET). */
int uc_query_has_set(const char *query);
/* Form cua yeu cau ghi: body neu co, nguoc lai query bo cap t= va set=1. */
void uc_req_form(const UcHttpReq *r, char *out, size_t cap);

/* Phản hồi. code 200/204/400/404/405/409/503. body có thể NULL. Trả độ dài, 0 nếu cap nhỏ. */
size_t uc_http_reply(char *out, size_t cap, int code, const char *body);
/* Request client (GET không body: body NULL). Trả độ dài, 0 nếu cap nhỏ. */
size_t uc_http_request(char *out, size_t cap, const char *method, const char *path, const char *body);

/* Di trú config: nếu `path` chưa có mà `legacy` đọc được -> ghi 1 lần nguyên tử (legacy giữ nguyên). 1 = đã chép. */
int  uc_config_migrate(const char *path, const char *legacy);

#ifdef __cplusplus
}
#endif
#endif
