#include "vmhud_proto.h"
#include <stdio.h>
#include <string.h>

static const char HUDINFO[] = "0.0.0;0.0.0;H50;H50Protocol;";

uint16_t vmhud_crc16(const uint8_t *p, size_t n) {
  uint16_t crc = 0xFFFF;
  size_t i;
  int b;
  for (i = 0; i < n; i++) {
    crc ^= p[i];
    for (b = 0; b < 8; b++) crc = (crc & 1) ? (uint16_t)((crc >> 1) ^ 0xA001) : (uint16_t)(crc >> 1);
  }
  return crc;
}

static uint32_t be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

void vmhud_reset(vmhud_proto *vp) {
  memset(vp, 0, sizeof *vp);
  vp->st.limit = 0;
  vp->st.cam_dist = 100000;
  vp->st.speed = -1;
  vp->st.icon = 0xFE;
  vp->st.nav_dist = 0xFFFFFFFFu;
  vp->st.turn[0] = 0;
  vp->lg_ndist = 0xFFFFFFFFu;
}

size_t vmhud_build_c3(uint8_t *out, size_t cap, uint32_t time, uint8_t cmd,
                      const uint8_t *pl, size_t pn) {
  size_t total = pn + 21;
  if (pn > 900 || cap < total) return 0;
  out[0] = 0xA5; out[1] = 0x5A; out[2] = 0x37; out[3] = 0xC3;
  put32(out + 4, (uint32_t)(pn + 13));
  put32(out + 8, time);
  out[12] = cmd;
  if (pn) memcpy(out + 13, pl, pn);
  memset(out + 13 + pn, 0, 8);
  return total;
}

static void vlog(const vmhud_sink *sk, const char *s) {
  if (sk && sk->log) sk->log(sk->u, s);
}

static void copy_utf8(char *dst, size_t cap, const uint8_t *src, size_t len) {
  size_t k = len;
  if (k > cap - 1) {
    k = cap - 1;
    while (k > 0 && (src[k] & 0xC0) == 0x80) k--;
  }
  if (k) memcpy(dst, src, k);
  dst[k] = 0;
}

static void on_cmd(vmhud_proto *vp, const vmhud_sink *sk, uint8_t cmd, const uint8_t *p, size_t pn) {
  char l[96];
  {
    int known = (cmd == 0x00 || cmd == 0x01 || cmd == 0x02 || cmd == 0x0E);
    if (sk && sk->cap && (!known || pn > 48)) sk->cap(sk->u, cmd, p, pn);
  }
  switch (cmd) {
  case 0x0E: {
    uint8_t out[96];
    size_t n = vmhud_build_c3(out, sizeof out, (sk && sk->unix_time) ? sk->unix_time(sk->u) : 0, 0x0E,
                              (const uint8_t *)HUDINFO, sizeof HUDINFO - 1);
    vlog(sk, "vmhud: GET_HUD_INFO -> reply");
    if (n && sk && sk->reply) sk->reply(sk->u, out, n);
    break;
  }
  case 0x01:
    if (pn < 8) { vlog(sk, "vmhud: CMD01 short"); break; }
    vp->st.cam_dist = ((unsigned)p[0] << 16) | ((unsigned)p[1] << 8) | p[2];
    vp->st.limit = p[7];
    if (!vp->lg_c01 || vp->lg_limit != vp->st.limit || vp->lg_cam != vp->st.cam_dist) {
      vp->lg_c01 = 1; vp->lg_limit = vp->st.limit; vp->lg_cam = vp->st.cam_dist;
      snprintf(l, sizeof l, "vmhud: CMD01 limit=%d cam=%u p6=%u", vp->st.limit, vp->st.cam_dist, (unsigned)p[6]);
      vlog(sk, l);
    }
    if (sk && sk->state) sk->state(sk->u, &vp->st);
    break;
  case 0x00:
    if (pn < 6) { vlog(sk, "vmhud: NAV short"); break; }
    {
      size_t l1 = p[5];
      vp->st.icon = p[0];
      vp->st.nav_dist = be32(p + 1);
      vp->st.turn[0] = 0;
      vp->st.street[0] = 0;
      if (6 + l1 <= pn) {
        copy_utf8(vp->st.turn, sizeof vp->st.turn, p + 6, l1);
        if (7 + l1 <= pn) {
          size_t l2 = p[6 + l1];
          if (7 + l1 + l2 <= pn)
            copy_utf8(vp->st.street, sizeof vp->st.street, p + 7 + l1, l2);
        }
      }
      if (!vp->lg_nav || vp->lg_icon != vp->st.icon ||
          (vp->lg_ndist == 0xFFFFFFFFu) != (vp->st.nav_dist == 0xFFFFFFFFu) ||
          strcmp(vp->lg_turn, vp->st.turn) != 0 || strcmp(vp->lg_street, vp->st.street) != 0) {
        char log_line[240];
        vp->lg_nav = 1; vp->lg_icon = vp->st.icon; vp->lg_ndist = vp->st.nav_dist;
        memcpy(vp->lg_turn, vp->st.turn, sizeof vp->lg_turn);
        memcpy(vp->lg_street, vp->st.street, sizeof vp->lg_street);
        snprintf(log_line, sizeof log_line, "vmhud: NAV icon=%d dist=%u turn=%s street=%s",
                 vp->st.icon, vp->st.nav_dist, vp->st.turn, vp->st.street);
        vlog(sk, log_line);
      }
      if (sk && sk->state) sk->state(sk->u, &vp->st);
    }
    break;
  case 0x02:
    if (pn >= 2) {
      unsigned s = ((unsigned)p[0] << 8) | p[1];
      vp->st.speed = (s == 0xFFFF) ? -1 : (int)s;
      {
        uint32_t t = (sk && sk->unix_time) ? sk->unix_time(sk->u) : 0;
        int d = vp->st.speed - vp->lg_spd_v;
        if (!vp->lg_spd || ((d >= 5 || d <= -5) && (uint32_t)(t - vp->lg_spd_t) >= 10)) {
          vp->lg_spd = 1; vp->lg_spd_v = vp->st.speed; vp->lg_spd_t = t;
          snprintf(l, sizeof l, "vmhud: CMD02 speed=%d", vp->st.speed);
          vlog(sk, l);
        }
      }
    }
    break;
  default:
    if (!(vp->lg_seen[cmd >> 3] & (1 << (cmd & 7)))) {
      char dl[160]; int off; size_t j, m = pn < 24 ? pn : 24;
      vp->lg_seen[cmd >> 3] |= (uint8_t)(1 << (cmd & 7));
      off = snprintf(dl, sizeof dl, "vmhud: cmd 0x%02X (%u bytes) hex=", cmd, (unsigned)pn);
      for (j = 0; j < m && off < (int)sizeof dl - 3; j++)
        off += snprintf(dl + off, sizeof dl - off, "%02X", p[j]);
      vlog(sk, dl);
    }
    break;
  }
}

static void drop(vmhud_proto *vp, size_t k) {
  if (k >= vp->n) { vp->n = 0; return; }
  memmove(vp->buf, vp->buf + k, vp->n - k);
  vp->n -= k;
}

static void scan(vmhud_proto *vp, const vmhud_sink *sk) {
  static const uint8_t mg[3] = {0xA5, 0x5A, 0x37};
  for (;;) {
    size_t i, avail;
    int partial = 0, found = 0;
    uint32_t len;
    size_t total;
    uint8_t var;
    for (i = 0; i < vp->n; i++) {
      size_t k;
      if (vp->buf[i] != 0xA5) continue;
      avail = vp->n - i;
      if (avail >= 4) {
        if (!memcmp(vp->buf + i, mg, 3) && (vp->buf[i + 3] == 0xC3 || vp->buf[i + 3] == 0xC5)) { found = 1; break; }
      } else {
        for (k = 1; k < avail && k < 3; k++) if (vp->buf[i + k] != mg[k]) break;
        if (k >= avail || k >= 3) { partial = 1; break; }
      }
    }
    if (!found && !partial) { vp->n = 0; return; }
    if (i) drop(vp, i);
    if (partial) return;
    if (vp->n < 8) return;
    var = vp->buf[3];
    len = be32(vp->buf + 4);
    if (len < 5 || len > 4096 || (var == 0xC3 && len < 13)) { drop(vp, 1); continue; }
    total = (size_t)len + (var == 0xC3 ? 8 : 6);
    if (vp->n < total) return;
    if (var == 0xC5) {
      uint16_t c = vmhud_crc16(vp->buf + 4, len);
      uint16_t hi = (uint16_t)((vp->buf[total - 2] << 8) | vp->buf[total - 1]);
      if (hi != c && hi != (uint16_t)((c >> 8) | (c << 8))) {
        vlog(sk, "vmhud: C5 bad CRC, resync");
        drop(vp, 1);
        continue;
      }
      on_cmd(vp, sk, vp->buf[8], vp->buf + 9, total - 2 - 9);
    } else {
      on_cmd(vp, sk, vp->buf[12], vp->buf + 13, total - 8 - 13);
    }
    drop(vp, total);
  }
}

void vmhud_feed(vmhud_proto *vp, const vmhud_sink *sk, const uint8_t *p, size_t n) {
  while (n) {
    size_t room = VMHUD_BUF - vp->n, k = n < room ? n : room;
    if (!k) { vp->n = 0; continue; } /* cannot happen (frames <= 4104), safety */
    memcpy(vp->buf + vp->n, p, k);
    vp->n += k; p += k; n -= k;
    scan(vp, sk);
  }
}
