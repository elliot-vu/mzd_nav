/* usercfg_net.c — xem usercfg_net.h. */
#define _GNU_SOURCE
#include "usercfg_net.h"
#include "usercfg_logic.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0   /* macOS host: dùng SO_NOSIGPIPE bên dưới */
#endif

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

int uc_net_call(int port, const char *method, const char *path, const char *reqbody,
                char *body, size_t cap, int timeout_ms)
{
    char req[UC_REQ_MAX], resp[UC_REQ_MAX + 1];
    size_t rl = uc_http_request(req, sizeof req, method, path, reqbody), off = 0, sent = 0;
    int s, code = -1;
    char *hb;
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
        if (off >= UC_REQ_MAX) break;
        r = recv(s, resp + off, UC_REQ_MAX - off, 0);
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
