/* nh_http.h - HTTP loopback toi thieu cho navigation_hud_svc (server parse/reply + client).
 * C99, khong trang thai, gioi han co dinh. Dung chung cho service va .so (client).
 * Gioi han lon hon usercfg vi ten duong UTF-8 (<=255 byte) bi percent-encode (x3). */
#ifndef NH_HTTP_H
#define NH_HTTP_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef NH_PORT
#define NH_PORT      47660   /* test host ghi đè bằng -DNH_PORT */
#endif
#define NH_REQ_MAX   4096
#define NH_BODY_MAX  1600

typedef struct {
    char   method[8];
    char   path[48];
    char   body[NH_BODY_MAX + 1];
    size_t body_len;
} NhHttpReq;

typedef enum { NH_HTTP_MORE = 0, NH_HTTP_OK = 1, NH_HTTP_BAD = -1 } NhHttpState;

/* buf/len = byte da doc; OK khi du header + body (Content-Length). BAD: sai cu phap / qua gioi han. */
NhHttpState nh_http_parse(const char *buf, size_t len, NhHttpReq *r);

/* Tao response day du (Connection: close). Tra so byte, 0 neu khong du cap. */
size_t nh_http_reply(char *out, size_t cap, int status, const char *body);

/* Tao request client. Tra so byte, 0 neu khong du cap. */
size_t nh_http_request(char *out, size_t cap, const char *method, const char *path, const char *body);

/* Duyet cac cap k=v cua body form (percent-decode, '+' -> ' '). *pos bat dau = 0.
 * Tra 1 co cap, 0 het, -1 sai dinh dang/qua dai (key<=kcap-1, value<=vcap-1). */
int nh_form_next(const char *body, size_t *pos, char *k, size_t kcap, char *v, size_t vcap);

/* Lay 1 key. 1 co, 0 khong co, -1 loi. */
int nh_form_get(const char *body, const char *key, char *out, size_t cap);

/* Percent-encode (giu A-Za-z0-9-_.~). Tra do dai, 0 neu khong du cap. */
size_t nh_url_encode(const char *src, char *dst, size_t cap);

/* Client: gui 1 request toi 127.0.0.1:port; tra ma HTTP hoac -1. body (NUL-terminated) co the NULL. */
int nh_http_call(int port, const char *method, const char *path, const char *reqbody,
                 char *body, size_t cap, int timeout_ms);

#ifdef __cplusplus
}
#endif
#endif
