/* dbus_wire.c — xem dbus_wire.h. Tách từ splimd.c / lanetest.c cũ. */
#define _GNU_SOURCE
#include "dbus_wire.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#define MAX_MSG_BODY 65536u
#define MAX_MSG_HDR  16384u
#define MAX_SEND_BUF 1024u

static inline uint32_t rd_u32(const uint8_t *p){ uint32_t v; memcpy(&v,p,4); return v; }
static void wr_u32(uint8_t *p, uint32_t v){ memcpy(p, &v, 4); }
static size_t align_up(size_t p, size_t a){ return (p + a - 1) & ~(a - 1); }

/* ghi ra socket, KHÔNG sinh SIGPIPE (quan trọng khi chạy trong tiến trình jciCARPLAY) */
static int write_all(int fd, const void *buf, size_t len){
    const uint8_t *p = (const uint8_t *)buf;
    size_t off = 0;
    while (off < len){
#ifdef MSG_NOSIGNAL
        ssize_t n = send(fd, p + off, len - off, MSG_NOSIGNAL);
#else
        ssize_t n = write(fd, p + off, len - off);
#endif
        if (n < 0){ if (errno == EINTR) continue; return -1; }
        off += (size_t)n;
    }
    return 0;
}

static int read_all(int fd, void *buf, size_t len){
    uint8_t *p = (uint8_t *)buf;
    size_t off = 0;
    while (off < len){
        ssize_t n = read(fd, p + off, len - off);
        if (n <= 0){ if (n < 0 && errno == EINTR) continue; return -1; }
        off += (size_t)n;
    }
    return 0;
}

static int read_line_crlf(int fd, char *out, size_t cap){
    size_t n = 0;
    while (n + 1 < cap){
        char ch;
        ssize_t r = read(fd, &ch, 1);
        if (r <= 0){ if (r < 0 && errno == EINTR) continue; out[n] = '\0'; return -1; }
        out[n++] = ch;
        if (ch == '\n') break;
    }
    out[n] = '\0';
    return (int)n;
}

static size_t add_hdr_str(uint8_t *b, size_t pos, uint8_t code, char sig, const char *val){
    while (pos & 7u) b[pos++] = 0;
    b[pos++] = code; b[pos++] = 1; b[pos++] = (uint8_t)sig; b[pos++] = 0;
    uint32_t len = (uint32_t)strlen(val);
    wr_u32(b + pos, len); pos += 4;
    memcpy(b + pos, val, (size_t)len + 1); pos += (size_t)len + 1;
    return pos;
}
static size_t add_hdr_sig(uint8_t *b, size_t pos, const char *sig){
    while (pos & 7u) b[pos++] = 0;
    b[pos++] = 8; b[pos++] = 1; b[pos++] = 'g'; b[pos++] = 0;
    uint8_t len = (uint8_t)strlen(sig);
    b[pos++] = len;
    memcpy(b + pos, sig, (size_t)len + 1); pos += (size_t)len + 1;
    return pos;
}

void dbus_conn_init(DbusConn *c, SplimLog log){ c->fd = -1; c->serial = 0; c->log = log; }

void dbus_conn_close(DbusConn *c){
    if (c->fd >= 0){ close(c->fd); c->fd = -1; }
    c->serial = 0;
}

int dbus_send_call(DbusConn *c, const char *dest, const char *path, const char *iface,
                   const char *member, const char *sig,
                   const uint8_t *body, uint32_t blen, uint32_t *out_serial){
    uint8_t b[MAX_SEND_BUF];
    size_t need = 16 + strlen(path) + strlen(member) + strlen(dest) +
                  (iface ? strlen(iface) : 0) + (sig ? strlen(sig) : 0) + 128 + (size_t)blen;
    if (c->fd < 0 || need > sizeof b || strlen(sig ? sig : "") > 255) return -1;
    memset(b, 0, sizeof b);
    uint32_t ser = ++c->serial;
    b[0] = 'l'; b[1] = 1; b[2] = 0; b[3] = 1;
    wr_u32(b + 4, blen);
    wr_u32(b + 8, ser);
    size_t pos = 16;
    pos = add_hdr_str(b, pos, 1, 'o', path);
    if (iface) pos = add_hdr_str(b, pos, 2, 's', iface);
    pos = add_hdr_str(b, pos, 3, 's', member);
    pos = add_hdr_str(b, pos, 6, 's', dest);
    if (sig && *sig) pos = add_hdr_sig(b, pos, sig);
    wr_u32(b + 12, (uint32_t)(pos - 16));
    while (pos & 7u) b[pos++] = 0;
    if (pos + blen > sizeof b) return -1;
    if (blen) memcpy(b + pos, body, blen);
    pos += blen;
    if (write_all(c->fd, b, pos) < 0) return -1;
    if (out_serial) *out_serial = ser;
    return 0;
}

int dbus_read_reply(DbusConn *c, uint32_t want_ser, uint8_t *body, size_t body_cap,
                    uint32_t *out_len, char *err, size_t errcap){
    if (err && errcap) err[0] = 0;
    if (out_len) *out_len = 0;
    if (c->fd < 0) return -1;
    for (int iter = 0; iter < 64; iter++){
        uint8_t hdr[16];
        if (read_all(c->fd, hdr, 16) < 0) return -1;
        if (hdr[0] != 'l') return -1;
        uint8_t mtype = hdr[1];
        uint32_t blen = rd_u32(hdr + 4);
        uint32_t alen = rd_u32(hdr + 12);
        if (alen > MAX_MSG_HDR || blen > MAX_MSG_BODY) return -1;
        size_t apad = align_up(alen, 8);
        uint8_t *abuf = (uint8_t *)malloc(apad ? apad : 1);
        if (!abuf) return -1;
        if (apad && read_all(c->fd, abuf, apad) < 0){ free(abuf); return -1; }

        uint32_t reply_ser = 0;
        int have_reply_ser = 0;
        size_t p = 0;
        while (p < alen){
            p = align_up(p, 8);
            if (p + 4 > alen) break;
            uint8_t code = abuf[p++];
            uint8_t slen = abuf[p++];
            if (p + slen + 1 > alen) break;
            char vsig = (char)abuf[p];
            p += (size_t)slen + 1;
            if (vsig == 'u'){
                p = align_up(p, 4);
                if (p + 4 > alen) break;
                if (code == 5){ reply_ser = rd_u32(abuf + p); have_reply_ser = 1; }
                p += 4;
            } else if (vsig == 's' || vsig == 'o'){
                p = align_up(p, 4);
                if (p + 4 > alen) break;
                uint32_t l = rd_u32(abuf + p);
                if (l > alen) break;                 /* chống tràn cộng */
                p += 4 + (size_t)l + 1;
            } else if (vsig == 'g'){
                if (p >= alen) break;
                uint8_t l = abuf[p]; p += 1 + (size_t)l + 1;
            } else if (vsig == 'y'){
                p += 1;
            } else {
                break;
            }
        }
        free(abuf);

        uint8_t *bbuf = NULL;
        if (blen){
            bbuf = (uint8_t *)malloc(blen);
            if (!bbuf) return -1;
            if (read_all(c->fd, bbuf, blen) < 0){ free(bbuf); return -1; }
        }

        if (have_reply_ser && reply_ser == want_ser){
            if (mtype == 3){
                if (err && errcap && bbuf && blen >= 5){
                    uint32_t sl = rd_u32(bbuf);
                    if ((uint64_t)4 + sl <= blen) snprintf(err, errcap, "%.*s", (int)sl, (const char *)(bbuf + 4));
                }
                free(bbuf);
                return -2;
            }
            if (mtype == 2){
                size_t cp = (blen < body_cap) ? blen : body_cap;
                if (cp && bbuf && body) memcpy(body, bbuf, cp);
                if (out_len) *out_len = blen;
                free(bbuf);
                return 0;
            }
        }
        free(bbuf);
    }
    return -1;
}

int dbus_call_sync(DbusConn *c, const char *dest, const char *path, const char *iface,
                   const char *member, const char *sig,
                   const uint8_t *body, uint32_t blen,
                   uint8_t *rbody, size_t rcap, uint32_t *rlen, char *err, size_t errcap){
    uint32_t ser = 0;
    if (dbus_send_call(c, dest, path, iface, member, sig, body, blen, &ser) < 0){
        if (err && errcap) err[0] = 0;
        if (rlen) *rlen = 0;
        return -1;
    }
    return dbus_read_reply(c, ser, rbody, rcap, rlen, err, errcap);
}

int dbus_conn_open(DbusConn *c, const char *sock_path, int timeout_s){
    if (c->fd >= 0) return 0;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv; tv.tv_sec = timeout_s > 0 ? timeout_s : 2; tv.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    { int one = 1; setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); }
#endif

    struct sockaddr_un sa;
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof sa.sun_path, "%s", sock_path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0){
        int e = errno;
        splim_logf(&c->log, "W", "chua noi duoc %s (%s)", sock_path, strerror(e));
        close(fd); errno = e;
        return -1;
    }

    char uid_dec[32], uid_hex[64], auth[128], resp[256];
    snprintf(uid_dec, sizeof uid_dec, "%lu", (unsigned long)getuid());
    size_t ulen = strlen(uid_dec);
    for (size_t i = 0; i < ulen; i++) sprintf(uid_hex + i * 2, "%02x", (unsigned char)uid_dec[i]);
    uid_hex[ulen * 2] = '\0';

    resp[0] = '\0';
    int alen = snprintf(auth, sizeof auth, "%cAUTH EXTERNAL %s\r\n", '\0', uid_hex);
    if (write_all(fd, auth, (size_t)alen) < 0 || read_line_crlf(fd, resp, sizeof resp) < 0){
        close(fd); return -1;
    }
    if (strncmp(resp, "OK ", 3) != 0){
        const char *anon = "AUTH ANONYMOUS 636d75\r\n";
        if (write_all(fd, anon, strlen(anon)) < 0 || read_line_crlf(fd, resp, sizeof resp) < 0 ||
            strncmp(resp, "OK ", 3) != 0){
            resp[strcspn(resp, "\r\n")] = 0;
            splim_logf(&c->log, "W", "D-Bus auth that bai: %s", resp);
            close(fd); return -1;
        }
    }
    if (write_all(fd, "BEGIN\r\n", 7) < 0){ close(fd); return -1; }

    c->fd = fd;
    c->serial = 0;
    uint8_t hbody[128]; uint32_t hl = 0; char herr[96];
    if (dbus_call_sync(c, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                       "Hello", NULL, NULL, 0, hbody, sizeof hbody, &hl, herr, sizeof herr) < 0){
        splim_logf(&c->log, "W", "D-Bus Hello that bai");
        dbus_conn_close(c);
        return -1;
    }
    return 0;
}
