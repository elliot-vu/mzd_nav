/* Host test for btle_core (native cc). Fake clock, synthetic H4 streams, fuzz. */
#include "btle_core.h"
#include "aes128.h"
#include "blelog.h"
#include "log_time.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_checks;
#define CHECK(c) do { g_checks++; if (!(c)) { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint32_t g_now;
static uint8_t g_ctrl[1 << 20], g_host[1 << 20];
static size_t g_ctrl_n, g_host_n, g_ctrl_rd, g_host_rd;
static int g_vm_calls, g_vm_link = -1, g_vm_limit = -1;
static int g_verbose;
static size_t g_obs_bytes[2], g_obs_pkts[2], g_ctrl_in;
static int g_obs_shim_cmd, g_obs_bad;
static unsigned g_captured[256];

/* H50 crypto constants */
static const uint8_t H50K[16] = {'W','a','l','k','i','z','5','2','8','3','2','i','L','o','c','k'};
static const uint8_t H50V[16] = {'1','2','3','4','5','6','7','8','9','0','A','B','C','D','E','F'};


static void io_ctrl(void *u, const uint8_t *p, size_t n) {
  (void)u;
  if (g_ctrl_n + n > sizeof g_ctrl) g_ctrl_n = g_ctrl_rd = 0;
  memcpy(g_ctrl + g_ctrl_n, p, n); g_ctrl_n += n;
}
static void io_host(void *u, const uint8_t *p, size_t n) {
  (void)u;
  if (g_host_n + n > sizeof g_host) g_host_n = g_host_rd = 0;
  memcpy(g_host + g_host_n, p, n); g_host_n += n;
}
static void io_log(void *u, const char *l) { (void)u; if (g_verbose) printf("  log: %s\n", l); }
static void io_vm(void *u, const vmhud_state *st) {
  (void)u; g_vm_calls++; g_vm_link = st->link; g_vm_limit = st->limit;
}
static void io_capture(void *u, uint8_t cmd, const uint8_t *p, size_t n) {
  (void)u; (void)p;
  if (g_vm_link == 1 && n <= LE_GATT_RX) g_captured[cmd]++;   /* every frame is delivered (no dedup) */
}
static void io_pkt(void *u, int dir, const uint8_t *p, size_t n) {
  (void)u;
  g_obs_pkts[dir]++; g_obs_bytes[dir] += n;
  if (n < 3 || p[0] < 1 || p[0] > 4) g_obs_bad++;
  if (dir == 0 && n >= 3 && p[0] == 1 && p[1] == 0x01 && p[2] == 0x10) g_obs_shim_cmd = 1; /* 0x1001 */
}
static uint32_t io_now(void *u) { (void)u; return g_now; }

static btle_core C;
static void setup(void) {
  btle_io io;
  memset(&io, 0, sizeof io);
  io.to_ctrl = io_ctrl; io.to_host = io_host; io.log = io_log; io.on_vmhud = io_vm;
  io.on_cap = io_capture;
  io.now_ms = io_now; io.on_pkt = io_pkt;
  g_now = 1000; g_ctrl_n = g_host_n = g_ctrl_rd = g_host_rd = 0;
  g_vm_calls = 0; g_vm_link = -1; g_vm_limit = -1;
  memset(g_captured, 0, sizeof g_captured);
  btle_core_init(&C, &io, NULL);
}

/* ---- helpers */
static size_t mk_cmd(uint8_t *o, uint16_t op, const uint8_t *p, size_t n) {
  o[0] = 1; o[1] = (uint8_t)op; o[2] = (uint8_t)(op >> 8); o[3] = (uint8_t)n;
  if (n) memcpy(o + 4, p, n);
  return 4 + n;
}
static size_t mk_cc(uint8_t *o, uint16_t op, uint8_t status, const uint8_t *d, size_t dn) {
  o[0] = 4; o[1] = 0x0E; o[2] = (uint8_t)(4 + dn); o[3] = 1; o[4] = (uint8_t)op; o[5] = (uint8_t)(op >> 8); o[6] = status;
  if (dn) memcpy(o + 7, d, dn);
  return 7 + dn;
}
static void host_send(const uint8_t *p, size_t n) { btle_core_from_host(&C, p, n); }
static void ctrl_send(const uint8_t *p, size_t n) { g_ctrl_in += n; btle_core_from_ctrl(&C, p, n); }

/* pop one H4 packet from ctrl-out (host-direction framing). returns length or 0 */
static size_t pop_ctrl(uint8_t *o) {
  size_t n = g_ctrl_n - g_ctrl_rd, t;
  const uint8_t *b = g_ctrl + g_ctrl_rd;
  if (!n) return 0;
  if (b[0] == 1 && n >= 4) t = 4 + b[3];
  else if (b[0] == 2 && n >= 5) t = 5 + (b[3] | (b[4] << 8));
  else return 0;
  if (t > n) return 0;
  memcpy(o, b, t); g_ctrl_rd += t;
  return t;
}
static size_t pop_host(uint8_t *o) {
  size_t n = g_host_n - g_host_rd, t;
  const uint8_t *b = g_host + g_host_rd;
  if (!n) return 0;
  if (b[0] == 4 && n >= 3) t = 3 + b[2];
  else if (b[0] == 2 && n >= 5) t = 5 + (b[3] | (b[4] << 8));
  else return 0;
  if (t > n) return 0;
  memcpy(o, b, t); g_host_rd += t;
  return t;
}
static int ctrl_empty(void) { return g_ctrl_rd == g_ctrl_n; }
static int host_empty(void) { return g_host_rd == g_host_n; }

/* answer a shim command read from ctrl-out with a plausible Command Complete */
static void answer_shim(const uint8_t *cmd) {
  uint8_t d[16], r[40];
  uint16_t op = (uint16_t)(cmd[1] | (cmd[2] << 8));
  size_t dn = 0, n;
  memset(d, 0, sizeof d);
  switch (op) {
  case 0x1001: d[0] = 6; d[1] = 0x34; d[2] = 0x12; d[3] = 6; d[4] = 0x0D; d[5] = 0; d[6] = 0x99; d[7] = 0x01; dn = 8; break;
  case 0x1009: d[0] = 0x11; d[1] = 0x22; d[2] = 0x33; d[3] = 0x44; d[4] = 0x55; d[5] = 0x66; dn = 6; break;
  case 0x1003: d[4] = 0x40; dn = 8; break;
  case 0x2002: d[0] = 27; d[1] = 0; d[2] = 4; dn = 3; break;
  case 0x2003: d[0] = 1; dn = 8; break;
  case 0xFD5B: break;
  default: break;
  }
  n = mk_cc(r, op, 0, d, dn);
  ctrl_send(r, n);
}

/* Drive a freshly set-up core through bds init and LE setup until READY. */
static void bring_ready(int check) {
  uint8_t b[64], pk[300], mask[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0, 0};
  uint8_t d[16];
  size_t n, k;
  int guard;
  n = mk_cmd(b, 0x0C03, NULL, 0); host_send(b, n);
  k = pop_ctrl(pk);
  if (check) { CHECK(k == n && !memcmp(pk, b, n)); }
  n = mk_cc(b, 0x0C03, 0, NULL, 0); ctrl_send(b, n);
  k = pop_host(pk);
  if (check) { CHECK(k == n && !memcmp(pk, b, n)); }
  n = mk_cmd(b, 0x0C01, mask, 8); host_send(b, n);
  k = pop_ctrl(pk);
  if (check) { CHECK(k == n && pk[11] == 0x20 && !memcmp(pk, b, 11)); } /* bit 61 OR'd in */
  n = mk_cc(b, 0x0C01, 0, NULL, 0); ctrl_send(b, n); pop_host(pk);
  memset(d, 0, sizeof d); d[1] = 0x00; d[2] = 0x04; d[4] = 8; d[5] = 0; /* acl_len=0x0400, sco 0, total=8 */
  n = mk_cmd(b, 0x1005, NULL, 0); host_send(b, n); pop_ctrl(pk);
  { uint8_t dd[7] = {0x00, 0x04, 0x40, 0x08, 0x00, 0x08, 0x00}; /* acl_len(2) sco total_acl(2) total_sco(2) */
    uint8_t cc[20]; size_t m = mk_cc(cc, 0x1005, 0, dd, 7); ctrl_send(cc, m);
    k = pop_host(pk);
    if (check) { CHECK(k == m && pk[10] == 7); } /* 8 -> 7 */
  }
  n = mk_cmd(b, 0x0C1A, (const uint8_t *)"\x03", 1); host_send(b, n); pop_ctrl(pk);
  n = mk_cc(b, 0x0C1A, 0, NULL, 0); ctrl_send(b, n); pop_host(pk);
  /* idle >3 s after scan enable -> shim starts */
  g_now += 3100; btle_core_tick(&C);
  for (guard = 0; guard < 40; guard++) {
    k = pop_ctrl(pk);
    if (!k) { g_now += 60; btle_core_tick(&C); k = pop_ctrl(pk); if (!k) break; }
    if (check) { CHECK(pk[0] == 1); }
    answer_shim(pk);
    if (check) { CHECK(host_empty()); } /* shim Command Complete swallowed */
  }
}

static size_t mk_acl(uint8_t *o, unsigned handle, unsigned pb, uint16_t cid, const uint8_t *p, size_t n) {
  o[0] = 2; o[1] = (uint8_t)handle; o[2] = (uint8_t)(((handle >> 8) & 0x0F) | (pb << 4));
  o[3] = (uint8_t)(n + 4); o[4] = (uint8_t)((n + 4) >> 8);
  o[5] = (uint8_t)n; o[6] = (uint8_t)(n >> 8); o[7] = (uint8_t)cid; o[8] = (uint8_t)(cid >> 8);
  if (n) memcpy(o + 9, p, n);
  return 9 + n;
}
static void connect_le(unsigned h) {
  uint8_t e[24] = {4, 0x3E, 19, 1, 0, 0, 0, 1, 1, 1, 2, 3, 4, 5, 6, 0x18, 0, 0, 0, 0x48, 0, 0};
  e[5] = (uint8_t)h; e[6] = (uint8_t)(h >> 8);
  ctrl_send(e, 22);
}
/* pop one reassembled L2CAP SDU (all ACL fragments) from ctrl-out, returning credits via NOCP; payload only */
static size_t pop_sdu(uint8_t *out, unsigned handle) {
  uint8_t pk[600], tmp[800];
  size_t k, have = 0, need = 0;
  while ((k = pop_ctrl(pk)) != 0) {
    uint8_t e[12] = {4, 0x13, 5, 1, 0, 0, 1, 0};
    if (pk[0] != 2) return 0;
    e[4] = (uint8_t)handle; e[5] = (uint8_t)(handle >> 8);
    if (have + k - 5 > sizeof tmp) return 0;
    memcpy(tmp + have, pk + 5, k - 5); have += k - 5;
    ctrl_send(e, 8);                                /* controller returns the credit */
    if (have >= 4 && !need) need = 4 + (size_t)(tmp[0] | (tmp[1] << 8));
    if (need && have >= need) { memcpy(out, tmp + 4, need - 4); return need - 4; }
  }
  return 0;
}
/* send ATT PDU from phone, return the ATT response (SDU payload), 0 if none */
static size_t att(unsigned h, const uint8_t *p, size_t n, uint8_t *resp) {
  uint8_t a[600];
  size_t m = mk_acl(a, h | 0, 2, 4, p, n);
  ctrl_send(a, m);
  return pop_sdu(resp, h);
}

/* H50 frame helpers */
static size_t mk_h50(uint8_t *o, uint8_t cmd, const uint8_t *d, size_t dn) {
  size_t content = 9 + dn + 2, padded = (content + 15) & ~(size_t)15;
  memset(o, 0, padded);
  o[0] = 0xA6; o[1] = 0x6A;
  o[6] = (uint8_t)(padded >> 8); o[7] = (uint8_t)padded;
  o[8] = cmd;
  if (dn) memcpy(o + 9, d, dn);
  o[9 + dn] = 0x0D; o[9 + dn + 1] = 0x0A;
  return padded;
}

static void write_h50(unsigned h, uint8_t cmd, const uint8_t *d, size_t dn) {
  uint8_t fr[128], enc[128], q[200], a[300];
  size_t flen = mk_h50(fr, cmd, d, dn), m;
  aes128_cbc_encrypt(H50K, H50V, fr, enc, flen);
  q[0] = 0x52; q[1] = 0x0F; q[2] = 0;
  memcpy(q + 3, enc, flen);
  m = mk_acl(a, h, 2, 4, q, 3 + flen);
  ctrl_send(a, m);
}

static size_t att_h50_write(unsigned h, uint8_t cmd, const uint8_t *d, size_t dn, uint8_t *resp) {
  uint8_t fr[128], enc[128], q[200];
  size_t flen = mk_h50(fr, cmd, d, dn);
  aes128_cbc_encrypt(H50K, H50V, fr, enc, flen);
  q[0] = 0x12; q[1] = 0x0F; q[2] = 0;
  memcpy(q + 3, enc, flen);
  return att(h, q, 3 + flen, resp);
}

static size_t pop_h50_resp(uint8_t *out, unsigned handle) {
  uint8_t raw[600];
  size_t k = pop_sdu(raw, handle), enclen;
  if (k < 3 || raw[0] != 0x1B) return 0;
  enclen = k - 3;
  if (enclen == 0 || enclen % 16 != 0) return 0;
  aes128_cbc_decrypt(H50K, H50V, raw + 3, out, enclen);
  return enclen;
}

/* ---------------------------------------------------------------- tests */
static void test_flow(void) {
  uint8_t pk[600], r[600], b[200];
  size_t k, n;
  printf("test_flow\n");
  setup();
  bring_ready(1);
  CHECK(!btle_core_passthrough(&C));
  CHECK(C.le_state == BTLE_LE_READY);
  CHECK(ctrl_empty());

  /* bds idle gating: a command from bds is queued while shim command pending is not possible now;
     verify normal pass-through of a later command + its response */
  n = mk_cmd(b, 0x0C14, NULL, 0); host_send(b, n);
  k = pop_ctrl(pk); CHECK(k == n && !memcmp(pk, b, n));
  n = mk_cc(b, 0x0C14, 0, (const uint8_t *)"abc", 3); ctrl_send(b, n);
  k = pop_host(pk); CHECK(k == n && !memcmp(pk, b, n));

  /* connection */
  connect_le(0x0040);
  CHECK(host_empty());
  CHECK(g_vm_link == 1);
  /* non-LE ACL passes through both ways */
  { uint8_t a[20] = {2, 0x05, 0x20, 4, 0, 1, 2, 3, 4}, a2[20] = {2, 0x05, 0x20, 4, 0, 5, 6, 7, 8};
    ctrl_send(a, 9); k = pop_host(pk); CHECK(k == 9 && !memcmp(pk, a, 9));
    host_send(a2, 9); k = pop_ctrl(pk); CHECK(k == 9 && !memcmp(pk, a2, 9));
  }
  /* MTU */
  { uint8_t q[3] = {0x02, 185, 0};
    n = att(0x40, q, 3, r); CHECK(n == 3 && r[0] == 3 && r[1] == 158 && r[2] == 0); }
  /* Read By Group Type: 3 services (0x1800, 0x1801, 0xFFFF) = 18 bytes */
  { uint8_t q[7] = {0x10, 1, 0, 0xFF, 0xFF, 0x00, 0x28};
    n = att(0x40, q, 7, r); if (getenv("BTLE_DBG")) { size_t z; printf("rbg n=%zu:", n); for (z = 0; z < n; z++) printf(" %02x", r[z]); printf("\n"); } CHECK(n > 2 && r[0] == 0x11 && r[1] == 6 && n == 2 + 18); }
  /* Find Information */
  { uint8_t q[5] = {0x04, 1, 0, 0xFF, 0xFF};
    n = att(0x40, q, 5, r); CHECK(n > 2 && r[0] == 0x05 && r[1] == 1); }
  /* Read By Type (characteristic decl) in FFFF service range */
  { uint8_t q[7] = {0x08, 0x0A, 0, 0x0F, 0, 0x03, 0x28};
    n = att(0x40, q, 7, r); CHECK(n > 2 && r[0] == 0x09 && r[1] == 7); }
  /* bad requests */
  { uint8_t q[2] = {0x0A, 0};
    n = att(0x40, q, 2, r); CHECK(n == 5 && r[0] == 1); }
  /* CCCD enable on 0x1234 notify (handle 0x0D) */
  { uint8_t q[5] = {0x12, 0x0D, 0, 1, 0};
    n = att(0x40, q, 5, r); CHECK(n == 1 && r[0] == 0x13); }

  /* H50 handshake: 3 steps (FB, FC, 24) with encrypted H50 frames */
  { uint8_t resp[128];
    /* Step 1: MACPROBE (0xFB) */
    n = att_h50_write(0x40, 0xFB, NULL, 0, r);
    CHECK(n == 1 && r[0] == 0x13);
    k = pop_h50_resp(resp, 0x40);
    CHECK(k >= 16 && resp[0] == 0xA6 && resp[1] == 0x6A && resp[8] == 0xFB);
    CHECK(C.gatt.h50_done == 1);
    /* Step 2: info query (0xFC) */
    n = att_h50_write(0x40, 0xFC, NULL, 0, r);
    CHECK(n == 1 && r[0] == 0x13);
    k = pop_h50_resp(resp, 0x40);
    CHECK(k >= 16 && resp[8] == 0xFC);
    { int found = 0; size_t j; for (j = 9; j + 15 <= k; j++) if (!memcmp(resp + j, "H50;H50Protocol", 15)) found = 1; CHECK(found); }
    CHECK(C.gatt.h50_done == 2);
    /* Step 3: status (0x24) */
    n = att_h50_write(0x40, 0x24, NULL, 0, r);
    CHECK(n == 1 && r[0] == 0x13);
    k = pop_h50_resp(resp, 0x40);
    CHECK(k >= 16 && resp[8] == 0x24);
    CHECK(C.gatt.h50_done == 3);
    CHECK(g_captured[0xFB] == 1 && g_captured[0xFC] == 1 && g_captured[0x24] == 1);
  }
  /* Unknown commands, including empty payloads, are delivered on every frame (no dedup). */
  write_h50(0x40, 0x23, NULL, 0);
  write_h50(0x40, 0x9B, (uint8_t[]){1, 2}, 2);
  write_h50(0x40, 0x23, NULL, 0);
  write_h50(0x40, 0x9B, (uint8_t[]){1, 2}, 2);
  CHECK(g_captured[0x23] == 2 && g_captured[0x9B] == 2);

  /* H50 CMD 0x02 speed limit */
  { int c0 = g_vm_calls;
    write_h50(0x40, 0x02, (uint8_t[]){50}, 1);
    CHECK(g_vm_calls == c0 + 1 && g_vm_limit == 50 && g_vm_link == 1);
    write_h50(0x40, 0x02, (uint8_t[]){70}, 1);
    CHECK(g_vm_calls == c0 + 2 && g_vm_limit == 70);
    write_h50(0x40, 0x02, (uint8_t[]){0}, 1);
    CHECK(g_vm_calls == c0 + 3 && g_vm_limit == 0);
  }
  /* A write to the H50 notify characteristic cannot update navigation. */
  { int c0 = g_vm_calls;
    uint8_t q[19] = {0x12, 0x0C, 0};
    uint8_t plain[16];
    mk_h50(plain, 0x02, (uint8_t[]){80}, 1);
    aes128_cbc_encrypt(H50K, H50V, plain, q + 3, sizeof plain);
    n = att(0x40, q, sizeof q, r);
    CHECK(n == 1 && r[0] == 0x13 && g_vm_calls == c0);
  }
  /* H50 CMD 0x02 street name */
  { uint8_t pl[64]; int c0 = g_vm_calls;
    static const uint8_t S1[] = {0x3C,0,0,1,0x0A,'X',0xC3,0xB4,'n',' ','T',0xE1,0xBA,0xA3,'o'};
    static const uint8_t S2[] = {0x32,0,0,1,0x04,'P','h','o','!'};
    write_h50(0x40, 0x02, S1, sizeof S1);
    CHECK(g_vm_calls == c0 + 1 && g_vm_limit == 60);
    CHECK(strcmp(C.gatt.vm.street, "X\xC3\xB4n T\xE1\xBA\xA3o") == 0);
    memset(pl, 0, 6);
    pl[0] = 0x20;
    pl[4] = 1;
    write_h50(0x40, 0x06, pl, 6);
    CHECK(strcmp(C.gatt.vm.street, "X\xC3\xB4n T\xE1\xBA\xA3o") == 0);
    pl[5] = 3; memcpy(pl + 6, "Nav", 3);
    write_h50(0x40, 0x06, pl, 9);
    CHECK(strcmp(C.gatt.vm.street, "Nav") == 0);
    write_h50(0x40, 0x02, S2, sizeof S2);
    CHECK(strcmp(C.gatt.vm.street, "Nav") == 0 && g_vm_limit == 50);
    { static const uint8_t B[] = {0x3C,0,0,1,0x14,'a','b','c','d'};
      write_h50(0x40, 0x02, B, sizeof B);
      CHECK(g_vm_limit == 60);
      pl[5] = 0;
      write_h50(0x40, 0x06, pl, 6);
      CHECK(strcmp(C.gatt.vm.street, "Pho!") == 0); }
    /* A route clear may precede later speed-limit updates on the same link. */
    write_h50(0x40, 0x06, (uint8_t[]){0, 0, 0, 0, 1, 0}, 6);
    CHECK(C.gatt.vm.icon == 0 && C.gatt.vm.nav_dist == UINT32_MAX);
    write_h50(0x40, 0x02, S1, sizeof S1);
    CHECK(C.gatt.vm.street[0] == 0);
    write_h50(0x40, 0x02, (uint8_t[]){60, 0, 0, 1, 0}, 5);
  }
  /* H50 CMD 0x06 NAV: direction + distance + unit + road name */
  {
    static const char STREET[] = "\xc4\x90\xc6\xb0\xe1\xbb\x9dng kh\xc3\xb4ng t\xc3\xaan"; /* "Đường không tên" */
    uint8_t pl[128];
    size_t l2 = sizeof STREET - 1, pn;
    int c0 = g_vm_calls;
    pl[0] = 0x05; /* direction -> icon */
    pl[1] = 0; pl[2] = 0; pl[3] = 100; /* distance 24-bit BE = 100 */
    pl[4] = 0x01; /* unit */
    pl[5] = (uint8_t)l2; memcpy(pl + 6, STREET, l2);
    pn = 6 + l2;
    write_h50(0x40, 0x06, pl, pn);
    CHECK(g_vm_calls == c0 + 1);
    CHECK(C.gatt.vm.icon == 5 && C.gatt.vm.nav_dist == 100);
    CHECK(strcmp(C.gatt.vm.street, STREET) == 0);
    write_h50(0x40, 0x06, pl, pn - 1);
    CHECK(g_vm_calls == c0 + 1);
    CHECK(C.gatt.vm.icon == 5 && C.gatt.vm.nav_dist == 100);
    CHECK(strcmp(C.gatt.vm.street, STREET) == 0);

    /* free-drive: icon=0xFE, dist=0xFFFFFF (24-bit max) */
    pl[0] = 0xFE; pl[1] = 0xFF; pl[2] = 0xFF; pl[3] = 0xFF;
    pl[4] = 0; pl[5] = 0;
    pn = 6;
    write_h50(0x40, 0x06, pl, pn);
    CHECK(g_vm_calls == c0 + 2);
    CHECK(C.gatt.vm.icon == 0xFE && C.gatt.vm.nav_dist == 0x00FFFFFFu);
    CHECK(C.gatt.vm.street[0] == 0);
  }
  /* H50 lane packet from capture: byte 1 is the nine-slot width, not four active lanes. */
  {
    const uint8_t lanes[] = {1, 9, 0, 0, 6, 6, 5, 10, 0, 0, 0};
    const uint8_t clear[] = {0, 9, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    int c0 = g_vm_calls;
    write_h50(0x40, 0x05, lanes, sizeof lanes);
    CHECK(g_vm_calls == c0 + 1 && memcmp(C.gatt.vm.lanes, lanes + 2, 9) == 0);
    write_h50(0x40, 0x05, lanes, sizeof lanes);
    CHECK(g_captured[0x05] == 2 && g_vm_calls == c0 + 1);
    write_h50(0x40, 0x05, clear, sizeof clear - 1);
    CHECK(g_vm_calls == c0 + 1 && memcmp(C.gatt.vm.lanes, lanes + 2, 9) == 0);
    write_h50(0x40, 0x05, clear, sizeof clear);
    CHECK(g_vm_calls == c0 + 2 && memcmp(C.gatt.vm.lanes, clear + 2, 9) == 0);
    write_h50(0x40, 0x05, lanes, sizeof lanes);
    CHECK(g_captured[0x05] == 5);
    write_h50(0x40, 0x06, (uint8_t[]){0, 0, 0, 0, 1, 0}, 6);
    CHECK(memcmp(C.gatt.vm.lanes, clear + 2, 9) == 0);
  }
  {
    unsigned n06 = g_captured[0x06];
    uint8_t nav[] = {0x18, 0, 1, 0xF4, 1, 0};
    write_h50(0x40, 0x06, nav, sizeof nav);
    write_h50(0x40, 0x06, nav, sizeof nav);
    nav[3]--;
    write_h50(0x40, 0x06, nav, sizeof nav);
    CHECK(g_captured[0x06] == n06 + 3);
  }
  /* SMP -> pairing failed, signaling -> reject */
  { uint8_t a[40], q[8] = {0x01, 3, 0, 0, 0, 0, 0, 0}; size_t m = mk_acl(a, 0x40, 2, 6, q, 7); ctrl_send(a, m);
    k = pop_sdu(pk, 0x40); CHECK(k == 2 && pk[0] == 5 && pk[1] == 5);
    q[0] = 0x12; q[1] = 7; q[2] = 8; q[3] = 0;
    m = mk_acl(a, 0x40, 2, 5, q, 8); ctrl_send(a, m);
    k = pop_sdu(pk, 0x40); CHECK(k == 6 && pk[0] == 1);
  }
  /* NOCP with LE + other handle: LE entry stripped */
  { uint8_t e[20] = {4, 0x13, 9, 2, 0x40, 0, 0x01, 0, 1, 0, 3, 0}; /* handles 0x40,0x01 ; counts 1,3 */
    ctrl_send(e, 12);
    k = pop_host(pk);
    CHECK(k == 4 + 4 && pk[2] == 5 && pk[3] == 1 && pk[4] == 1 && pk[5] == 0 && pk[6] == 3 && pk[7] == 0);
    /* only LE entry: event fully dropped */
    { uint8_t e2[20] = {4, 0x13, 5, 1, 0x40, 0, 1, 0}; ctrl_send(e2, 8); CHECK(host_empty()); }
    /* only other handle: unchanged */
    { uint8_t e3[20] = {4, 0x13, 5, 1, 0x01, 0, 2, 0}; ctrl_send(e3, 8); k = pop_host(pk); CHECK(k == 8 && !memcmp(pk, e3, 8)); }
  }
  /* disconnect of another handle passes; of LE handle filtered */
  { uint8_t e[8] = {4, 0x05, 4, 0, 0x01, 0, 0x13};
    ctrl_send(e, 7); k = pop_host(pk); CHECK(k == 7 && !memcmp(pk, e, 7));
    e[4] = 0x40; ctrl_send(e, 7); CHECK(host_empty());
    CHECK(g_vm_link == 0 && g_vm_limit == 0 || g_vm_link == 0);
  }
  /* re-advertise */
  CHECK(ctrl_empty());
  g_now += 150; btle_core_tick(&C);
  k = pop_ctrl(pk);
  CHECK(k == 5 && pk[0] == 1 && pk[1] == 0x0A && pk[2] == 0x20 && pk[3] == 1 && pk[4] == 1);
  n = mk_cc(b, 0x200A, 0, NULL, 0); ctrl_send(b, n); CHECK(host_empty());
  CHECK(!btle_core_passthrough(&C));
  /* bds command arriving while shim pending is queued then released */
  g_now += 10; btle_core_tick(&C);
  connect_le(0x41); pop_ctrl(pk);
  n = mk_cmd(b, 0x0C14, NULL, 0); host_send(b, n);
  k = pop_ctrl(pk); CHECK(k == n);
}

static void test_observer(void) {
  printf("test_observer\n");
  setup();
  g_obs_bytes[0] = g_obs_bytes[1] = g_obs_pkts[0] = g_obs_pkts[1] = 0;
  g_ctrl_in = 0; g_obs_shim_cmd = 0; g_obs_bad = 0;
  bring_ready(1);
  CHECK(g_obs_pkts[0] > 3 && g_obs_pkts[1] > 3);
  CHECK(g_obs_bytes[0] == g_ctrl_n);        /* every byte written to the controller, as whole packets */
  CHECK(g_obs_bytes[1] == g_ctrl_in);       /* every byte read from the controller */
  CHECK(g_obs_bytes[1] > g_host_n);         /* includes events swallowed from bds */
  CHECK(g_obs_shim_cmd);                    /* injected shim command observed */
  CHECK(g_obs_bad == 0);
}

static void test_queue(void) {
  uint8_t b[64], pk[300];
  size_t n, k;
  printf("test_queue\n");
  setup();
  n = mk_cmd(b, 0x0C03, NULL, 0); host_send(b, n); pop_ctrl(pk);
  n = mk_cc(b, 0x0C03, 0, NULL, 0); ctrl_send(b, n); pop_host(pk);
  g_now += 21000; n = mk_cmd(b, 0x0C14, NULL, 0); host_send(b, n); pop_ctrl(pk);
  n = mk_cc(b, 0x0C14, 0, NULL, 0); ctrl_send(b, n); pop_host(pk);
  /* completed>=1 && >=20 s after reset: shim starts */
  g_now += 100; btle_core_tick(&C);
  k = pop_ctrl(pk);
  CHECK(k == 4 && pk[1] == 0x01 && pk[2] == 0x10); /* Read_Local_Version */
  n = mk_cmd(b, 0x0C23, NULL, 0); host_send(b, n);
  CHECK(ctrl_empty());                          /* queued */
  CHECK(btle_core_host_tx_pending(&C) == (int)n);
  answer_shim(pk);
  CHECK(host_empty());
  k = pop_ctrl(pk); CHECK(k == n && !memcmp(pk, b, n)); /* released */
  CHECK(btle_core_host_tx_pending(&C) == 0);
  /* shim timeout -> passthrough */
  n = mk_cc(b, 0x0C23, 0, NULL, 0); ctrl_send(b, n); pop_host(pk);
  g_now += 100; btle_core_tick(&C);
  k = pop_ctrl(pk);
  if (k) { /* shim command pending: let it time out */
    n = mk_cmd(b, 0x0C14, NULL, 0); host_send(b, n);
    g_now += 2500; btle_core_tick(&C);
    CHECK(btle_core_passthrough(&C));
    k = pop_ctrl(pk); CHECK(k == n); /* queued command flushed */
  }
}

static void test_garbage(void) {
  uint8_t junk[8] = {0x7F, 1, 2, 3, 4, 5, 6, 7}, pk[64];
  uint8_t cmd[4] = {1, 3, 0x0C, 0};
  size_t i;
  printf("test_garbage\n");
  setup();
  btle_core_from_host(&C, junk, 8);
  CHECK(btle_core_passthrough(&C));
  CHECK(g_ctrl_n == 8 && !memcmp(g_ctrl, junk, 8));
  btle_core_from_host(&C, cmd, 4); CHECK(g_ctrl_n == 12);
  btle_core_from_ctrl(&C, junk, 8); CHECK(g_host_n == 8 && !memcmp(g_host, junk, 8));
  /* ctrl sending type 1 */
  setup();
  { uint8_t t1[4] = {1, 0, 0, 0}; btle_core_from_ctrl(&C, t1, 4); CHECK(btle_core_passthrough(&C) && g_host_n == 4); }
  /* oversize ACL length */
  setup();
  { uint8_t a[5] = {2, 1, 0, 0xFF, 0xFF}; btle_core_from_ctrl(&C, a, 5); CHECK(btle_core_passthrough(&C) && g_host_n == 5); }
  /* malformed NOCP */
  setup();
  { uint8_t e[10] = {4, 0x13, 3, 2, 0, 0}; btle_core_from_ctrl(&C, e, 6); CHECK(btle_core_passthrough(&C) && g_host_n == 6); }
  /* truncated packet then silence: nothing forwarded, no crash */
  setup();
  { uint8_t a[3] = {2, 1, 0}; btle_core_from_ctrl(&C, a, 3); CHECK(g_host_n == 0 && !btle_core_passthrough(&C)); }
  /* reset_parsers drops partial */
  btle_core_reset_parsers(&C);
  { uint8_t e[3] = {4, 0x0E, 0}; btle_core_from_ctrl(&C, e, 3); CHECK(g_host_n == 3); }
  /* short events with odd lengths are forwarded unmodified */
  setup();
  for (i = 0; i < 6; i++) {
    uint8_t e[8] = {4, 0x0E, (uint8_t)i, 1, 2, 3, 4, 5};
    size_t before = g_host_n;
    btle_core_from_ctrl(&C, e, 3 + i);
    CHECK(g_host_n == before + 3 + i);
  }
  (void)pk;
}

/* ---------------------------------------------------------------- fuzz */
static uint32_t rs = 12345;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 8; }

static void fuzz_random(int iters) {
  int it;
  uint8_t buf[600];
  setup();
  for (it = 0; it < iters; it++) {
    size_t n = 1 + rnd() % 64, i;
    int mode = (int)(rnd() % 4);
    for (i = 0; i < n; i++) buf[i] = (uint8_t)rnd();
    if (mode == 0 && n >= 4) { buf[0] = (uint8_t)(rnd() % 2 ? 4 : 2); if (buf[0] == 4) { buf[1] = (uint8_t)(rnd() % 2 ? 0x3E : 0x0E); buf[2] = (uint8_t)(n - 3); } }
    if (mode == 1 && n >= 4) { buf[0] = 1; buf[3] = (uint8_t)(n - 4); }
    g_now += rnd() % 30;
    if (rnd() & 1) btle_core_from_ctrl(&C, buf, n); else btle_core_from_host(&C, buf, n);
    if (!(it & 7)) btle_core_tick(&C);
    if (rnd() % 5000 == 0) { btle_core_reset_parsers(&C); }
    if (g_ctrl_n > (1u << 19)) g_ctrl_n = g_ctrl_rd = 0;
    if (g_host_n > (1u << 19)) g_host_n = g_host_rd = 0;
    if (btle_core_passthrough(&C) && rnd() % 200 == 0) setup();
  }
}

/* structured fuzz: valid H4 framing, random contents, with connected LE link */
static void fuzz_structured(int iters) {
  int it;
  uint8_t pk[600], buf[700], inner[520];
  setup();
  bring_ready(0);
  connect_le(0x40);
  for (it = 0; it < iters; it++) {
    size_t n = rnd() % 200, i, m;
    int mode = (int)(rnd() % 6);
    for (i = 0; i < n; i++) inner[i] = (uint8_t)rnd();
    if (rnd() % 3 == 0 && n) inner[0] = (uint8_t)(rnd() % 0x20 | (rnd() % 4 == 0 ? 0x50 : 0));
    g_now += rnd() % 70;
    switch (mode) {
    case 0: case 1: case 2: { /* ACL on LE handle with random L2CAP cid */
      static const uint16_t cids[] = {4, 4, 4, 5, 6, 7};
      m = mk_acl(buf, 0x40, rnd() % 4, cids[rnd() % 6], inner, n);
      if (rnd() % 8 == 0) { buf[3] = (uint8_t)rnd(); } /* inconsistent lengths */
      if (rnd() % 8 == 0 && m > 5) m = 5 + rnd() % (m - 5); /* truncated */
      btle_core_from_ctrl(&C, buf, m); break;
    }
    case 3: { /* vmhud frames through GATT write to 0x0F */
      uint8_t fr[260], q[300]; size_t pn = n > 40 ? 40 : n, fn;
      if (rnd() & 1) {
        static const uint8_t commands[] = {0xFB, 0xFC, 0x24, 0x02, 0x06};
        uint8_t plain[64];
        fn = mk_h50(plain, commands[rnd() % sizeof commands], inner, pn);
        aes128_cbc_encrypt(H50K, H50V, plain, fr, fn);
      }
      else { memcpy(fr, inner, pn); fn = pn; }
      q[0] = (uint8_t)(rnd() & 1 ? 0x12 : 0x52); q[1] = 0x0F; q[2] = 0; memcpy(q + 3, fr, fn);
      m = mk_acl(buf, 0x40, 2, 4, q, 3 + fn); btle_core_from_ctrl(&C, buf, m); break;
    }
    case 4: { /* random events */
      buf[0] = 4; buf[1] = (uint8_t)(rnd() % 3 == 0 ? 0x13 : rnd() % 2 ? 0x3E : 0x05); buf[2] = (uint8_t)(n > 60 ? 60 : n);
      memcpy(buf + 3, inner, buf[2]); btle_core_from_ctrl(&C, buf, 3 + buf[2]); break;
    }
    default: { /* host commands */
      uint16_t op = (uint16_t)(rnd() % 4 ? (rnd() % 2 ? 0x0C01 : 0x0C14) : rnd());
      m = mk_cmd(buf, op, inner, n > 20 ? 8 : n); btle_core_from_host(&C, buf, m); break;
    }
    }
    if (!(it & 3)) btle_core_tick(&C);
    /* drain ctrl-out, answering shim commands to keep things moving */
    while ((i = pop_ctrl(pk)) != 0) if (pk[0] == 1 && (rnd() & 1)) answer_shim(pk);
    g_host_n = g_host_rd = 0;
    if (btle_core_passthrough(&C)) { setup(); bring_ready(0); connect_le(0x40); }
    else if (rnd() % 400 == 0) connect_le(0x40);
  }
}

typedef struct {
  uint16_t op;
  uint8_t p0, p1, plen;
} shim_rec;

static size_t run_setup_probe(uint16_t manuf, uint8_t vs11_st, uint8_t host10_st, shim_rec *rec, size_t rec_max) {
  uint8_t b[64], pk[300];
  size_t n, k, cnt = 0;
  int guard;
  setup();
  n = mk_cmd(b, 0x0C03, NULL, 0); host_send(b, n); pop_ctrl(pk);
  n = mk_cc(b, 0x0C03, 0, NULL, 0); ctrl_send(b, n); pop_host(pk);
  n = mk_cmd(b, 0x0C1A, (const uint8_t *)"\x03", 1); host_send(b, n); pop_ctrl(pk);
  n = mk_cc(b, 0x0C1A, 0, NULL, 0); ctrl_send(b, n); pop_host(pk);
  g_now += 3100; btle_core_tick(&C);
  for (guard = 0; guard < 40; guard++) {
    uint16_t op;
    k = pop_ctrl(pk);
    if (!k) { g_now += 60; btle_core_tick(&C); k = pop_ctrl(pk); if (!k) break; }
    CHECK(pk[0] == 1);
    op = (uint16_t)(pk[1] | (pk[2] << 8));
    if (cnt < rec_max) {
      rec[cnt].op = op;
      rec[cnt].plen = pk[3];
      rec[cnt].p0 = pk[3] > 0 ? pk[4] : 0;
      rec[cnt].p1 = pk[3] > 1 ? pk[5] : 0;
      cnt++;
    }
    if (op == 0x1001) {
      uint8_t d[8] = {6, 0x34, 0x12, 6, (uint8_t)manuf, (uint8_t)(manuf >> 8), 0x99, 0x01};
      n = mk_cc(b, op, 0, d, 8); ctrl_send(b, n);
    } else if (op == 0xFD5B && pk[3] == 2 && pk[4] == 1 && pk[5] == 1 && vs11_st != 0) {
      n = mk_cc(b, op, vs11_st, NULL, 0); ctrl_send(b, n);
    } else if (op == 0x0C6D && pk[3] == 2 && pk[4] == 1 && pk[5] == 0 && host10_st != 0) {
      n = mk_cc(b, op, host10_st, NULL, 0); ctrl_send(b, n);
    } else {
      answer_shim(pk);
    }
    CHECK(host_empty());
  }
  return cnt;
}

static int find_rec(const shim_rec *rec, size_t n, uint16_t op, int p0, int p1) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (rec[i].op != op) continue;
    if (p0 >= 0 && (rec[i].plen < 1 || rec[i].p0 != (uint8_t)p0)) continue;
    if (p1 >= 0 && (rec[i].plen < 2 || rec[i].p1 != (uint8_t)p1)) continue;
    return (int)i;
  }
  return -1;
}

static void test_le_probes(void) {
  shim_rec r[32];
  size_t n;
  int idx_load, idx_en, idx_buf, idx_h10, idx_h11;
  printf("test_le_probes\n");

  /* (a) TI chip, 0xFD5B(1,1) succeeds -> skips (1,0), reaches READY */
  n = run_setup_probe(0x000D, 0, 0, r, 32);
  CHECK(C.le_state == BTLE_LE_READY && C.manuf == 0x000D && C.vs_le_ok == 1 && C.host_le_ok == 1);
  idx_load = find_rec(r, n, 0xFD5B, 1, 1);
  idx_en = find_rec(r, n, 0xFD5B, 1, 0);
  idx_buf = find_rec(r, n, 0x2002, -1, -1);
  idx_h10 = find_rec(r, n, 0x0C6D, 1, 0);
  idx_h11 = find_rec(r, n, 0x0C6D, 1, 1);
  CHECK(idx_load >= 0 && idx_buf > idx_load && idx_en < 0);
  CHECK(idx_h10 >= 0 && idx_h11 < 0);

  /* (b) TI chip, 0xFD5B(1,1) fails and 0x0C6D(1,0) fails -> fallbacks run, reaches READY */
  n = run_setup_probe(0x000D, 0x01, 0x11, r, 32);
  CHECK(C.le_state == BTLE_LE_READY && C.vs_le_ok == 1 && C.host_le_ok == 1);
  idx_load = find_rec(r, n, 0xFD5B, 1, 1);
  idx_en = find_rec(r, n, 0xFD5B, 1, 0);
  idx_buf = find_rec(r, n, 0x2002, -1, -1);
  idx_h10 = find_rec(r, n, 0x0C6D, 1, 0);
  idx_h11 = find_rec(r, n, 0x0C6D, 1, 1);
  CHECK(idx_load >= 0 && idx_en == idx_load + 1 && idx_buf > idx_en);
  CHECK(idx_h10 >= 0 && idx_h11 == idx_h10 + 1);

  /* (c) Non-TI chip -> skips 0xFD5B completely, reaches READY */
  n = run_setup_probe(0x000F, 0, 0, r, 32);
  CHECK(C.le_state == BTLE_LE_READY && C.manuf == 0x000F && C.vs_le_ok == 0 && C.host_le_ok == 1);
  CHECK(find_rec(r, n, 0xFD5B, -1, -1) < 0);
  CHECK(find_rec(r, n, 0x2002, -1, -1) >= 0);
}


/* ---- ping predicate + core/log_time.h (naming/caps/rollover are covered by tools/hudlog_test.c) */
static void test_blelog(void) {
  char ts[LOG_TIME_LEN + 1];
  /* ping predicate: cmd 0x23 with any payload length */
  CHECK(blelog_is_ping(0x23, 0) && blelog_is_ping(0x23, 5));
  CHECK(!blelog_is_ping(0x02, 0) && !blelog_is_ping(0x24, 0) && !blelog_is_ping(0x06, 0));
  /* timestamp format */
  log_time_fmt_at(ts, 1797588303LL, 123); CHECK(!strcmp(ts, "2026-12-18 17:05:03.123+07"));
  log_time_fmt_at(ts, 1797613200LL, 5); CHECK(!strcmp(ts, "2026-12-19 00:00:00.005+07"));
  log_time_fmt_at(ts, 0, 0); CHECK(!strcmp(ts, "\?\?\?\?-\?\?-\?\? \?\?:\?\?:\?\?.\?\?\?+07"));
  CHECK(log_time_now(ts) == LOG_TIME_LEN && strlen(ts) == LOG_TIME_LEN);
}

static void test_healthy_rule(void) {
  CHECK(btle_healthy_rule(0, 0, 5000) == 0);
  CHECK(btle_healthy_rule(1, 0, 5000) == 0);
  CHECK(btle_healthy_rule(1, BTLE_READY_GRACE_MS - 1, 5000) == 0);
  CHECK(btle_healthy_rule(1, BTLE_READY_GRACE_MS, 5000) == 1);
  CHECK(btle_healthy_rule(0, 0, BTLE_HEALTHY_MS - 1) == 0);
  CHECK(btle_healthy_rule(0, 0, BTLE_HEALTHY_MS) == 2);
  CHECK(btle_healthy_rule(1, 100, BTLE_HEALTHY_MS) == 2);
  CHECK(btle_healthy_rule(1, BTLE_READY_GRACE_MS, BTLE_HEALTHY_MS) == 1);
}

int main(int argc, char **argv) {
  int iters = 300000;
  if (argc > 1 && !strcmp(argv[1], "-v")) g_verbose = 1;
  test_blelog();
  test_healthy_rule();
  test_flow();
  test_le_probes();
  test_observer();
  test_queue();
  test_garbage();
  printf("fuzz random...\n");
  fuzz_random(iters);
  printf("fuzz structured...\n");
  fuzz_structured(iters);
  printf("%d checks, %d failed\n", g_checks, g_fail);
  return g_fail ? 1 : 0;
}
