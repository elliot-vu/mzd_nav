/* nh_http.c - xem nh_http.h. */
#define _GNU_SOURCE
#include "nh_http.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

NhHttpState nh_http_parse(const char *buf, size_t len, NhHttpReq *r)
{
    const char *he, *p, *le;
    size_t hl, cl = 0, n;
    int have_cl = 0;
    if (len > NH_REQ_MAX) return NH_HTTP_BAD;
    he = NULL;
    for (size_t i = 0; i + 3 < len; i++)
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') { he = buf + i; break; }
    if (!he) return len >= NH_REQ_MAX ? NH_HTTP_BAD : NH_HTTP_MORE;
    hl = (size_t)(he - buf) + 4;
    memset(r, 0, sizeof *r);
    /* request line */
    p = buf;
    le = memchr(buf, '\r', hl);
    if (!le) return NH_HTTP_BAD;
    n = 0;
    while (p < le && *p != ' ') { if (n >= sizeof r->method - 1) return NH_HTTP_BAD; r->method[n++] = *p++; }
    if (p >= le || n == 0) return NH_HTTP_BAD;
    p++;
    n = 0;
    while (p < le && *p != ' ') { if (n >= sizeof r->path - 1) return NH_HTTP_BAD; r->path[n++] = *p++; }
    if (p >= le || n == 0 || r->path[0] != '/') return NH_HTTP_BAD;
    /* headers */
    p = le + 2;
    while (p < buf + hl - 2) {
        const char *e = memchr(p, '\r', (size_t)(buf + hl - p));
        if (!e) return NH_HTTP_BAD;
        if (e - p > 15 && strncasecmp(p, "Content-Length:", 15) == 0) {
            const char *q = p + 15;
            char tmp[16];
            size_t k = 0;
            while (q < e && (*q == ' ' || *q == '\t')) q++;
            while (q < e && *q >= '0' && *q <= '9' && k < sizeof tmp - 1) tmp[k++] = *q++;
            tmp[k] = 0;
            if (k == 0 || q != e) return NH_HTTP_BAD;
            cl = (size_t)atol(tmp);
            have_cl = 1;
        }
        p = e + 2;
    }
    if (!have_cl) cl = 0;
    if (cl > NH_BODY_MAX) return NH_HTTP_BAD;
    if (len < hl + cl) return NH_HTTP_MORE;
    memcpy(r->body, buf + hl, cl);
    r->body[cl] = 0;
    r->body_len = cl;
    return NH_HTTP_OK;
}

size_t nh_http_reply(char *out, size_t cap, int status, const char *body)
{
    const char *txt = status == 200 ? "OK" : status == 204 ? "No Content" : status == 400 ? "Bad Request" :
                      status == 404 ? "Not Found" : status == 405 ? "Method Not Allowed" :
                      status == 409 ? "Conflict" : "Error";
    int n;
    if (!body) body = "";
    n = snprintf(out, cap, "HTTP/1.1 %d %s\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: %u\r\n"
                 "Access-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n%s",
                 status, txt, (unsigned)strlen(body), body);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

size_t nh_http_request(char *out, size_t cap, const char *method, const char *path, const char *body)
{
    int n;
    if (!body) body = "";
    n = snprintf(out, cap, "%s %s HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/x-www-form-urlencoded\r\n"
                 "Content-Length: %u\r\nConnection: close\r\n\r\n%s", method, path, (unsigned)strlen(body), body);
    return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
}

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* decode [s, e) vao out; -1 neu sai/qua dai */
static int decode(const char *s, const char *e, char *out, size_t cap)
{
    size_t n = 0;
    while (s < e) {
        int c = (unsigned char)*s++;
        if (c == '+') c = ' ';
        else if (c == '%') {
            int a, b;
            if (e - s < 2 || (a = hexv(s[0])) < 0 || (b = hexv(s[1])) < 0) return -1;
            c = a * 16 + b; s += 2;
        }
        if (n + 1 >= cap) return -1;
        out[n++] = (char)c;
    }
    out[n] = 0;
    return 0;
}

int nh_form_next(const char *body, size_t *pos, char *k, size_t kcap, char *v, size_t vcap)
{
    const char *s, *amp, *eq;
    size_t len = strlen(body);
    if (*pos >= len) return 0;
    s = body + *pos;
    amp = strchr(s, '&');
    if (!amp) amp = body + len;
    eq = memchr(s, '=', (size_t)(amp - s));
    if (!eq || eq == s) return -1;
    if (decode(s, eq, k, kcap) < 0 || decode(eq + 1, amp, v, vcap) < 0) return -1;
    *pos = (size_t)(amp - body) + (*amp ? 1 : 0);
    return 1;
}

int nh_form_get(const char *body, const char *key, char *out, size_t cap)
{
    size_t pos = 0;
    char k[32];
    for (;;) {
        int r = nh_form_next(body, &pos, k, sizeof k, out, cap);
        if (r <= 0) { if (cap) out[0] = 0; return r; }
        if (strcmp(k, key) == 0) return 1;
    }
}

size_t nh_url_encode(const char *src, char *dst, size_t cap)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t n = 0;
    for (; *src; src++) {
        unsigned char c = (unsigned char)*src;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            if (n + 2 > cap) return 0;
            dst[n++] = (char)c;
        } else {
            if (n + 4 > cap) return 0;
            dst[n++] = '%'; dst[n++] = hx[c >> 4]; dst[n++] = hx[c & 15];
        }
    }
    if (n + 1 > cap) return 0;
    dst[n] = 0;
    return n;
}

static int connect_to(int port, int timeout_ms)
{
    struct sockaddr_in a;
    struct timeval tv;
    struct pollfd p;
    int fl, rc, err = 0;
    socklen_t el = sizeof err;
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    fcntl(s, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    { int one = 1; setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif
    tv.tv_sec = timeout_ms / 1000; tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((unsigned short)port);
    fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);
    rc = connect(s, (struct sockaddr *)&a, sizeof a);
    if (rc != 0) {
        if (errno != EINPROGRESS) { close(s); return -1; }
        p.fd = s; p.events = POLLOUT; p.revents = 0;
        do rc = poll(&p, 1, timeout_ms); while (rc < 0 && errno == EINTR);
        if (rc <= 0 || getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) { close(s); return -1; }
    }
    fcntl(s, F_SETFL, fl);
    return s;
}

int nh_http_call(int port, const char *method, const char *path, const char *reqbody,
                 char *body, size_t cap, int timeout_ms)
{
    char req[NH_REQ_MAX], resp[1024];
    size_t rl = nh_http_request(req, sizeof req, method, path, reqbody), off = 0, sent = 0;
    int s, code;
    const char *hb;
    if (body && cap) body[0] = 0;
    if (!rl || port < 1 || port > 65535) return -1;
    s = connect_to(port, timeout_ms);
    if (s < 0) return -1;
    while (sent < rl) {
        ssize_t w = send(s, req + sent, rl - sent, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { close(s); return -1; }
        sent += (size_t)w;
    }
    for (;;) {
        ssize_t r;
        if (off >= sizeof resp - 1) break;
        r = recv(s, resp + off, sizeof resp - 1 - off, 0);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        off += (size_t)r;
    }
    close(s);
    resp[off] = 0;
    if (off < 12 || strncmp(resp, "HTTP/1.", 7) != 0) return -1;
    code = atoi(resp + 9);
    if (code < 100 || code > 599) return -1;
    hb = strstr(resp, "\r\n\r\n");
    if (body && cap) {
        size_t bl = hb ? strlen(hb + 4) : 0;
        if (bl >= cap) bl = cap - 1;
        if (hb) memcpy(body, hb + 4, bl);
        body[bl] = 0;
    }
    return code;
}
