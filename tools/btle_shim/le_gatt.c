#include "le_gatt.h"
#include "aes128.h"
#include <stdio.h>
#include <string.h>

enum { K_CONST = 0, K_VAL = 1, K_CCCD = 2 };
typedef struct { uint8_t h; uint16_t type; uint8_t kind, vlen; uint8_t v[16]; } attr_t;

#define NATTR 15
#define LAST_H 0x0F
#define NSVC 3
#define NNPREF 1
#define H50_WRITE_H 0x0F
#define H50_NOTIFY_H 0x0C

static const attr_t T[NATTR] = {
  {0x01, 0x2800, K_CONST, 2, {0x00, 0x18}},
  {0x02, 0x2803, K_CONST, 5, {0x02, 0x03, 0x00, 0x00, 0x2A}},
  {0x03, 0x2A00, K_CONST, 15, {'V','I','E','T','M','A','P','_','H','U','D','_','H','5','0'}},
  {0x04, 0x2803, K_CONST, 5, {0x02, 0x05, 0x00, 0x01, 0x2A}},
  {0x05, 0x2A01, K_CONST, 2, {0x00, 0x00}},
  {0x06, 0x2800, K_CONST, 2, {0x01, 0x18}},
  {0x07, 0x2803, K_CONST, 5, {0x20, 0x08, 0x00, 0x05, 0x2A}},
  {0x08, 0x2A05, K_CONST, 4, {0x00, 0x01, 0xFF, 0xFF}},
  {0x09, 0x2902, K_CCCD, 2, {0}},
  {0x0A, 0x2800, K_CONST, 2, {0xFF, 0xFF}},
  {0x0B, 0x2803, K_CONST, 5, {0x10, 0x0C, 0x00, 0x34, 0x12}},
  {0x0C, 0x1234, K_VAL, 0, {0}},
  {0x0D, 0x2902, K_CCCD, 2, {0}},
  {0x0E, 0x2803, K_CONST, 5, {0x0C, 0x0F, 0x00, 0xBC, 0x9A}},
  {0x0F, 0x9ABC, K_VAL, 0, {0}},
};
typedef struct { uint8_t s, e; uint16_t uuid; } svc_t;
static const svc_t SV[NSVC] = {{0x01, 0x05, 0x1800}, {0x06, 0x09, 0x1801}, {0x0A, 0x0F, 0xFFFF}};
static const uint8_t NPREF[NNPREF][2] = {{0x0C, 0x0D}};

static const uint8_t H50_KEY[16] = {'W','a','l','k','i','z','5','2','8','3','2','i','L','o','c','k'};
static const uint8_t H50_IV[16]  = {'1','2','3','4','5','6','7','8','9','0','A','B','C','D','E','F'};

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void glog(le_gatt *g, const char *s) { if (g->io.log) g->io.log(g->io.u, s); }
static void gtx(le_gatt *g, uint16_t cid, const uint8_t *p, size_t n) { if (g->io.tx) g->io.tx(g->io.u, cid, p, n); }

void le_gatt_reset(le_gatt *g, const le_gatt_io *io) {
  memset(g->cccd, 0, sizeof g->cccd);
  g->io = *io;
  g->mtu = 23;
  g->rx_n = g->rx_need = 0;
  g->rx_active = 0;
  g->h50_done = 0;
  g->h50_spd_street[0] = 0;
  g->h50_nav_street = 0;
  vmhud_reset(&g->vm);
}

static void att_err(le_gatt *g, uint8_t op, uint16_t h, uint8_t code) {
  uint8_t o[5] = {0x01, op, 0, 0, code};
  wr16(o + 2, h);
  gtx(g, 4, o, 5);
}

static const attr_t *find_attr(unsigned h) { return (h >= 1 && h <= LAST_H) ? &T[h - 1] : NULL; }

static const uint8_t *attr_val(const le_gatt *g, const attr_t *a, uint8_t tmp[2], size_t *len) {
  if (a->kind == K_CCCD) { wr16(tmp, g->cccd[a->h]); *len = 2; return tmp; }
  *len = a->vlen;
  return a->v;
}

static unsigned svc_end(unsigned h) {
  unsigned i;
  for (i = 0; i < NSVC; i++) if (SV[i].s == h) return SV[i].e;
  return h;
}

static uint8_t do_write(le_gatt *g, unsigned h, const uint8_t *v, size_t n) {
  const attr_t *a = find_attr(h);
  char l[64];
  if (!a) return 0x01;
  if (a->kind == K_CCCD) {
    if (n != 2) return 0x0D;
    g->cccd[h] = rd16(v);
    snprintf(l, sizeof l, "gatt: CCCD 0x%02X = 0x%04X", h, g->cccd[h]);
    glog(g, l);
    return 0;
  }
  if (a->kind == K_VAL) return 0;
  return 0x03;
}

static void feed_vm_raw(le_gatt *g, const uint8_t *v, size_t n);
static void feed_vm(le_gatt *g, uint16_t handle, const uint8_t *v, size_t n);

static void att_handle(le_gatt *g, const uint8_t *p, size_t n) {
  uint8_t o[LE_GATT_SERVER_MTU + 8];
  unsigned lim = g->mtu, s, e, i, pos;
  uint8_t op;
  if (n < 1) return;
  op = p[0];
  if (lim > LE_GATT_SERVER_MTU) lim = LE_GATT_SERVER_MTU;
  if (lim < 23) lim = 23;
  switch (op) {
  case 0x02: {
    unsigned m;
    if (n != 3) { att_err(g, op, 0, 0x04); return; }
    m = rd16(p + 1);
    if (m < 23) m = 23;
    g->mtu = m < LE_GATT_SERVER_MTU ? m : LE_GATT_SERVER_MTU;
    o[0] = 0x03; wr16(o + 1, LE_GATT_SERVER_MTU);
    gtx(g, 4, o, 3);
    { char l[48]; snprintf(l, sizeof l, "gatt: MTU client=%u eff=%u", m, g->mtu); glog(g, l); }
    return;
  }
  case 0x04:
    if (n != 5) { att_err(g, op, 0, 0x04); return; }
    s = rd16(p + 1); e = rd16(p + 3);
    if (s == 0 || s > e) { att_err(g, op, (uint16_t)s, 0x01); return; }
    o[0] = 0x05; o[1] = 0x01; pos = 2;
    for (i = s; i <= e && i <= LAST_H && pos + 4 <= lim; i++) {
      wr16(o + pos, (uint16_t)i); wr16(o + pos + 2, T[i - 1].type); pos += 4;
    }
    if (pos == 2) att_err(g, op, (uint16_t)s, 0x0A); else gtx(g, 4, o, pos);
    return;
  case 0x06: {
    unsigned t;
    size_t vl;
    if (n < 7) { att_err(g, op, 0, 0x04); return; }
    s = rd16(p + 1); e = rd16(p + 3); t = rd16(p + 5); vl = n - 7;
    if (s == 0 || s > e) { att_err(g, op, (uint16_t)s, 0x01); return; }
    o[0] = 0x07; pos = 1;
    for (i = s; i <= e && i <= LAST_H && pos + 4 <= lim; i++) {
      const attr_t *a = &T[i - 1];
      uint8_t tmp[2]; size_t al; const uint8_t *av;
      if (a->type != t) continue;
      av = attr_val(g, a, tmp, &al);
      if (al != vl || (vl && memcmp(av, p + 7, vl))) continue;
      wr16(o + pos, (uint16_t)i);
      wr16(o + pos + 2, (uint16_t)(t == 0x2800 ? svc_end(i) : i));
      pos += 4;
    }
    if (pos == 1) att_err(g, op, (uint16_t)s, 0x0A); else gtx(g, 4, o, pos);
    return;
  }
  case 0x08: {
    unsigned t = 0, elen = 0;
    if (n != 7 && n != 21) { att_err(g, op, 0, 0x04); return; }
    s = rd16(p + 1); e = rd16(p + 3);
    if (s == 0 || s > e) { att_err(g, op, (uint16_t)s, 0x01); return; }
    if (n == 7) t = rd16(p + 5); else t = 0x10000u;
    o[0] = 0x09; o[1] = 0; pos = 2;
    for (i = s; i <= e && i <= LAST_H; i++) {
      const attr_t *a = &T[i - 1];
      uint8_t tmp[2]; size_t al; const uint8_t *av;
      if (a->type != t) continue;
      av = attr_val(g, a, tmp, &al);
      if (elen == 0) {
        if (al > lim - 4) al = lim - 4;
        elen = (unsigned)al + 2;
      } else if (al + 2 != elen) break;
      if (pos + elen > lim) break;
      wr16(o + pos, (uint16_t)i); memcpy(o + pos + 2, av, al); pos += elen;
    }
    if (pos == 2) { att_err(g, op, (uint16_t)s, 0x0A); return; }
    o[1] = (uint8_t)elen;
    gtx(g, 4, o, pos);
    return;
  }
  case 0x0A: case 0x0C: {
    const attr_t *a; uint8_t tmp[2]; size_t al, off = 0, k; const uint8_t *av;
    if ((op == 0x0A && n != 3) || (op == 0x0C && n != 5)) { att_err(g, op, 0, 0x04); return; }
    s = rd16(p + 1);
    a = find_attr(s);
    if (!a) { att_err(g, op, (uint16_t)s, 0x01); return; }
    av = attr_val(g, a, tmp, &al);
    if (op == 0x0C) {
      off = rd16(p + 3);
      if (off > al) { att_err(g, op, (uint16_t)s, 0x07); return; }
    }
    k = al - off;
    if (k > lim - 1) k = lim - 1;
    o[0] = (uint8_t)(op + 1);
    if (k) memcpy(o + 1, av + off, k);
    gtx(g, 4, o, 1 + k);
    return;
  }
  case 0x10: {
    if (n != 7 && n != 21) { att_err(g, op, 0, 0x04); return; }
    s = rd16(p + 1); e = rd16(p + 3);
    if (s == 0 || s > e) { att_err(g, op, (uint16_t)s, 0x01); return; }
    if (n != 7 || rd16(p + 5) != 0x2800) { att_err(g, op, (uint16_t)s, 0x10); return; }
    o[0] = 0x11; o[1] = 6; pos = 2;
    for (i = 0; i < NSVC; i++) {
      if (SV[i].s < s || SV[i].s > e) continue;
      if (pos + 6 > lim) break;
      wr16(o + pos, SV[i].s); wr16(o + pos + 2, SV[i].e); wr16(o + pos + 4, SV[i].uuid); pos += 6;
    }
    if (pos == 2) att_err(g, op, (uint16_t)s, 0x0A); else gtx(g, 4, o, pos);
    return;
  }
  case 0x12: {
    uint8_t r;
    if (n < 3) { att_err(g, op, 0, 0x04); return; }
    s = rd16(p + 1);
    r = do_write(g, s, p + 3, n - 3);
    if (r) { att_err(g, op, (uint16_t)s, r); return; }
    o[0] = 0x13; gtx(g, 4, o, 1);
    if (find_attr(s)->kind == K_VAL) feed_vm(g, (uint16_t)s, p + 3, n - 3);
    return;
  }
  case 0x52: {
    if (n < 3) return;
    s = rd16(p + 1);
    if (do_write(g, s, p + 3, n - 3) == 0 && find_attr(s)->kind == K_VAL)
      feed_vm(g, (uint16_t)s, p + 3, n - 3);
    return;
  }
  case 0x1E: return;
  default:
    break;
  }
  if ((op & 0x40) || op == 0x01 || op == 0x03 || op == 0x05 || op == 0x07 || op == 0x09 || op == 0x0B ||
      op == 0x0D || op == 0x0F || op == 0x11 || op == 0x13 || op == 0x19 || op == 0x1B || op == 0x1D)
    return;
  att_err(g, op, n >= 3 ? rd16(p + 1) : 0, 0x06);
}

static void vm_reply_cb(void *u, const uint8_t *p, size_t n) { le_gatt_notify((le_gatt *)u, p, n); }
static void vm_state_cb(void *u, const vmhud_state *st) {
  le_gatt *g = (le_gatt *)u;
  if (g->io.vm_state) g->io.vm_state(g->io.u, st);
}
static void vm_log_cb(void *u, const char *s) { glog((le_gatt *)u, s); }
static void vm_cap_cb(void *u, uint8_t cmd, const uint8_t *pl, size_t pn) {
  le_gatt *g = (le_gatt *)u;
  if (g->io.cap) g->io.cap(g->io.u, cmd, pl, pn);
}
static uint32_t vm_time_cb(void *u) {
  le_gatt *g = (le_gatt *)u;
  return g->io.unix_time ? g->io.unix_time(g->io.u) : 0;
}

static void feed_vm_raw(le_gatt *g, const uint8_t *v, size_t n) {
  vmhud_sink sk;
  sk.reply = vm_reply_cb; sk.state = vm_state_cb; sk.log = vm_log_cb; sk.unix_time = vm_time_cb; sk.cap = vm_cap_cb; sk.u = g;
  vmhud_feed(&g->vm, &sk, v, n);
}

static void h50_respond(le_gatt *g, const uint8_t *req, uint8_t cmd, const char *str) {
  uint8_t frame[64], enc[64];
  size_t slen = strlen(str);
  size_t padded = (9 + slen + 2 + 15) & ~(size_t)15;
  if (padded > sizeof frame) return;
  memset(frame, 0, padded);
  memcpy(frame, req, 6);
  frame[6] = 0;
  frame[7] = (uint8_t)(slen + 9);
  frame[8] = cmd;
  if (slen) memcpy(frame + 9, str, slen);
  frame[9 + slen] = 0x0D;
  frame[9 + slen + 1] = 0x0A;
  aes128_cbc_encrypt(H50_KEY, H50_IV, frame, enc, padded);
  le_gatt_notify(g, enc, padded);
}

static void h50_copy_utf8(char *dst, size_t cap, const uint8_t *src, size_t len) {
  size_t k = len;
  if (k > cap - 1) {
    k = cap - 1;
    while (k > 0 && (src[k] & 0xC0) == 0x80) k--;
  }
  if (k) memcpy(dst, src, k);
  dst[k] = 0;
}

static void h50_on_speed(le_gatt *g, const uint8_t *payload, size_t plen) {
  char l[160];
  int lim;
  char ns[sizeof g->h50_spd_street] = {0};
  if (plen < 1) return;
  lim = payload[0];
  if (lim != g->vm.st.limit) {
    snprintf(l, sizeof l, "h50: speed limit=%d", lim);
    glog(g, l);
  }
  g->vm.st.limit = lim;
  if (plen >= 5 && 5 + (size_t)payload[4] == plen) {
    h50_copy_utf8(ns, sizeof ns, payload + 5, payload[4]);
    if (strcmp(ns, g->h50_spd_street) != 0) {
      memcpy(g->h50_spd_street, ns, sizeof ns);
      snprintf(l, sizeof l, "h50: speed street=%s", ns);
      glog(g, l);
      if (!g->h50_nav_street && g->vm.st.icon != 0)
        h50_copy_utf8(g->vm.st.street, sizeof g->vm.st.street, (const uint8_t *)ns, strlen(ns));
    }
  }
  if (g->io.vm_state) g->io.vm_state(g->io.u, &g->vm.st);
}

static void h50_on_nav(le_gatt *g, const uint8_t *p, size_t plen) {
  char l[320], hx[130];
  size_t nlen, hi, hn = plen < 48 ? plen : 48;
  /* iOS _sendDirectionInfo: icon, BE24 metres, literal 1, UTF-8 byte count, text. */
  if (plen < 6 || 6 + (size_t)p[5] != plen) return;
  g->vm.st.icon = p[0];
  unsigned distance = ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3];
  g->vm.st.nav_dist = p[0] == 0 ? UINT32_MAX : distance;
  nlen = p[5];
  g->vm.st.turn[0] = 0;
  g->vm.st.street[0] = 0;
  g->h50_nav_street = 0;
  if (p[0] != 0 && nlen > 0) {
    h50_copy_utf8(g->vm.st.street, sizeof g->vm.st.street, p + 6, nlen);
    g->h50_nav_street = g->vm.st.street[0] != 0;
  }
  if (p[0] != 0 && !g->h50_nav_street)
    h50_copy_utf8(g->vm.st.street, sizeof g->vm.st.street, (const uint8_t *)g->h50_spd_street, strlen(g->h50_spd_street));
  /* Log the original payload so the transmitted text and icon can be compared. */
  for (hi = 0; hi < hn; hi++) snprintf(hx + hi * 2, 3, "%02X", p[hi]);
  hx[hn * 2] = 0;
  snprintf(l, sizeof l, "h50: nav icon=%d dist=%u street=%s plen=%u raw=%s", g->vm.st.icon, g->vm.st.nav_dist, g->vm.st.street, (unsigned)plen, hx);
  glog(g, l);
  if (g->io.vm_state) g->io.vm_state(g->io.u, &g->vm.st);
}

static void feed_vm(le_gatt *g, uint16_t handle, const uint8_t *v, size_t n) {
  if (handle == H50_WRITE_H) {
    uint8_t dec[LE_GATT_RX];
    size_t end;
    uint8_t cmd;
    const char *resp;
    if (n == 0 || n % 16 != 0 || n > sizeof dec) return;
    aes128_cbc_decrypt(H50_KEY, H50_IV, v, dec, n);
    if (dec[0] != 0xA6 || dec[1] != 0x6A) return;
    {
      uint16_t flen = (uint16_t)((dec[6] << 8) | dec[7]);
      if (flen != n) return;
    }
    end = n;
    while (end > 9 && dec[end - 1] == 0) end--;
    if (end < 11 || dec[end - 2] != 0x0D || dec[end - 1] != 0x0A) return;
    cmd = dec[8];
    if (cmd == 0xFB || cmd == 0xFC || cmd == 0x24) {
      if (cmd == 0xFC) resp = "0.0.0;0.0.0;H50;H50Protocol;";
      else if (cmd == 0x24) resp = "0.0.0;NONE";
      else resp = "";
      h50_respond(g, dec, cmd, resp);
      g->h50_done++;
      {
        char l[48];
        snprintf(l, sizeof l, "h50: handshake step %d cmd=0x%02X", g->h50_done, cmd);
        glog(g, l);
      }
      return;
    }
    if (g->h50_done < 3) return;
    if (g->io.cap) g->io.cap(g->io.u, cmd, dec + 9, (size_t)(end - 11));
    if (cmd == 0x02) {
      h50_on_speed(g, dec + 9, end - 2 - 9);
      return;
    }
    if (cmd == 0x06) {
      h50_on_nav(g, dec + 9, end - 2 - 9);
      return;
    }
    return;
  }
  feed_vm_raw(g, v, n);
}

int le_gatt_notify(le_gatt *g, const uint8_t *p, size_t n) {
  unsigned i, vh = 0, chunk;
  uint8_t o[LE_GATT_SERVER_MTU + 8];
  for (i = 0; i < NNPREF; i++) if (g->cccd[NPREF[i][1]] & 1) { vh = NPREF[i][0]; break; }
  if (!vh) return 0;
  chunk = g->mtu - 3;
  if (chunk > LE_GATT_SERVER_MTU - 3) chunk = LE_GATT_SERVER_MTU - 3;
  while (n) {
    size_t k = n < chunk ? n : chunk;
    o[0] = 0x1B; wr16(o + 1, (uint16_t)vh); memcpy(o + 3, p, k);
    gtx(g, 4, o, 3 + k);
    p += k; n -= k;
  }
  return 1;
}

static void sdu(le_gatt *g, uint16_t cid, const uint8_t *p, size_t n) {
  uint8_t o[8];
  if (cid == 4) { att_handle(g, p, n); return; }
  if (cid == 5) {
    uint8_t code;
    if (n < 4) return;
    code = p[0];
    if (code == 0x01 || code == 0x13 || code == 0x15) return;
    o[0] = 0x01; o[1] = p[1]; o[2] = 2; o[3] = 0; o[4] = 0; o[5] = 0;
    gtx(g, 5, o, 6);
    return;
  }
  if (cid == 6) {
    if (n >= 1 && (p[0] == 0x01 || p[0] == 0x0B)) {
      o[0] = 0x05; o[1] = 0x05;
      gtx(g, 6, o, 2);
    }
  }
}

void le_gatt_acl(le_gatt *g, unsigned pb, const uint8_t *p, size_t n) {
  if (pb == 0 || pb == 2) {
    size_t len;
    g->rx_n = 0; g->rx_active = 0;
    if (n < 4) return;
    len = rd16(p);
    if (len + 4 > LE_GATT_RX) return;
    g->rx_need = len + 4;
    g->rx_active = 1;
  } else if (pb == 1) {
    if (!g->rx_active) return;
  } else return;
  if (g->rx_n + n > g->rx_need) { g->rx_active = 0; g->rx_n = 0; return; }
  memcpy(g->rx + g->rx_n, p, n);
  g->rx_n += n;
  if (g->rx_n == g->rx_need) {
    uint16_t cid = rd16(g->rx + 2);
    uint8_t buf[LE_GATT_RX];
    size_t l = g->rx_need - 4;
    memcpy(buf, g->rx + 4, l);
    g->rx_active = 0; g->rx_n = 0;
    sdu(g, cid, buf, l);
  }
}
