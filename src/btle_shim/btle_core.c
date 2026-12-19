#include "btle_core.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

enum {
  ST_VER = 0, ST_ADDR, ST_FEAT, ST_TI_LE_LOAD, ST_TI_LE_EN, ST_LE_BUF, ST_LE_FEAT,
  ST_HOST_LE, ST_HOST_LE_SIM, ST_EVT_MASK, ST_LE_MASK, ST_RND_ADDR, ST_ADV_PAR,
  ST_ADV_DATA, ST_SCAN_RSP, ST_ADV_EN, NSTEPS
};
static const char *const STEP_NAME[NSTEPS] = {
  "Read_Local_Version", "Read_BD_ADDR", "Read_Local_Supported_Features",
  "TI_VS_LE_Enable(1,1)", "TI_VS_LE_Enable(1,0)", "LE_Read_Buffer_Size",
  "LE_Read_Local_Supported_Features", "Write_LE_Host_Supported", "Write_LE_Host_Supported(1,1)",
  "Set_Event_Mask", "LE_Set_Event_Mask", "LE_Set_Random_Address",
  "LE_Set_Advertising_Parameters", "LE_Set_Advertising_Data",
  "LE_Set_Scan_Response_Data", "LE_Set_Advertise_Enable"};
static const char ADV_NAME[] = "VIETMAP_HUD_H50";

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static int due(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }
static uint32_t nowms(const btle_core *c) { return c->io.now_ms ? c->io.now_ms(c->u) : 0; }

static void lg(const btle_core *c, const char *fmt, ...) {
  char l[200];
  va_list ap;
  if (!c->io.log) return;
  va_start(ap, fmt);
  vsnprintf(l, sizeof l, fmt, ap);
  va_end(ap);
  c->io.log(c->u, l);
}

static long h4_need(const uint8_t *b, size_t n, int host);
/* observer: independent H4 reassembly of the exact byte streams on the UART */
static void obs_feed(btle_core *c, int dir, const uint8_t *p, size_t n) {
  btle_obuf *o = &c->ob[dir];
  size_t i;
  if (!c->io.on_pkt) return;
  for (i = 0; i < n; i++) {
    long r;
    o->b[o->n++] = p[i];
    r = h4_need(o->b, o->n, dir == 0);
    if (r < 0) { o->n = 0; continue; }
    if (r > 0 && o->n == (size_t)r) { c->io.on_pkt(c->u, dir, o->b, o->n); o->n = 0; }
    else if (o->n >= BTLE_PKT_MAX) o->n = 0;
  }
}
static void to_ctrl(btle_core *c, const uint8_t *p, size_t n) {
  if (!n) return;
  obs_feed(c, 0, p, n);
  if (c->io.to_ctrl) c->io.to_ctrl(c->u, p, n);
}
static void to_host(btle_core *c, const uint8_t *p, size_t n) { if (n && c->io.to_host) c->io.to_host(c->u, p, n); }

static void notify_vm(btle_core *c) { if (c->io.on_vmhud) c->io.on_vmhud(c->u, &c->gatt.vm); }

static void link_down(btle_core *c, int readv) {
  if (c->le_handle < 0) return;
  c->le_handle = -1;
  c->tqn = 0; c->tq_off = 0;
  vmhud_reset(&c->gatt.vm);
  notify_vm(c);
  if (readv && c->le_state == BTLE_LE_READY) {
    c->adv_pending = 1; c->adv_fail = 0; c->adv_next_ms = nowms(c) + 100;
  }
}

static void flush_queue(btle_core *c) {
  to_ctrl(c, c->q, c->qn);
  c->qn = 0;
}

void btle_core_set_passthrough(btle_core *c, const char *why) {
  if (c->pt) return;
  lg(c, "PASSTHROUGH: %s", why ? why : "?");
  c->pt = 1;
  flush_queue(c);
  to_ctrl(c, c->hb.b, c->hb.n); c->hb.n = 0;
  to_host(c, c->cb.b, c->cb.n); c->cb.n = 0;
  c->shim_pend = 0;
  c->tqn = 0;
  link_down(c, 0);
}

int btle_core_passthrough(const btle_core *c) { return c->pt; }
int btle_core_le_ready(const btle_core *c) { return !c->pt && c->le_state == BTLE_LE_READY; }
int btle_healthy_rule(int le_ready, uint32_t ready_ms, uint32_t up_ms) {
  if (le_ready && ready_ms >= BTLE_READY_GRACE_MS) return 1;
  if (up_ms >= BTLE_HEALTHY_MS) return 2;
  return 0;
}
int btle_core_host_tx_pending(const btle_core *c) { return (int)(c->hb.n + c->qn); }
void btle_core_reset_parsers(btle_core *c) { c->hb.n = 0; c->cb.n = 0; }

/* ---------------------------------------------------------------- shim ACL TX */
static void pump_tx(btle_core *c) {
  while (!c->pt && c->le_handle >= 0 && c->credits > 0 && c->tqn >= 4) {
    uint8_t pkt[5 + 512];
    size_t total = 4 + (size_t)rd16(c->tq), frag, maxf = c->le_len;
    if (maxf < 27) maxf = 27;
    if (maxf > 512) maxf = 512;
    if (total > c->tqn || c->tq_off >= total) { c->tqn = 0; c->tq_off = 0; break; }
    frag = total - c->tq_off;
    if (frag > maxf) frag = maxf;
    pkt[0] = 0x02;
    wr16(pkt + 1, (uint16_t)((c->le_handle & 0x0FFF) | ((c->tq_off ? 1 : 0) << 12)));
    wr16(pkt + 3, (uint16_t)frag);
    memcpy(pkt + 5, c->tq + c->tq_off, frag);
    to_ctrl(c, pkt, 5 + frag);
    c->credits--;
    c->tq_off += frag;
    if (c->tq_off >= total) {
      memmove(c->tq, c->tq + total, c->tqn - total);
      c->tqn -= total; c->tq_off = 0;
    }
  }
}

static void gatt_tx(void *u, uint16_t cid, const uint8_t *p, size_t n) {
  btle_core *c = (btle_core *)u;
  if (c->pt || c->le_handle < 0 || n > 400) return;
  if (c->tqn + 4 + n > BTLE_TQ_MAX) { lg(c, "shim ACL queue full, drop"); return; }
  wr16(c->tq + c->tqn, (uint16_t)n);
  wr16(c->tq + c->tqn + 2, cid);
  memcpy(c->tq + c->tqn + 4, p, n);
  c->tqn += 4 + n;
  pump_tx(c);
}
static void gatt_log(void *u, const char *s) { btle_core *c = (btle_core *)u; lg(c, "%s", s); }
static void gatt_vm(void *u, const vmhud_state *st) { btle_core *c = (btle_core *)u; (void)st; notify_vm(c); }
static void gatt_cap(void *u, uint8_t cmd, const uint8_t *pl, size_t pn) {
  btle_core *c = (btle_core *)u; if (c->io.on_cap) c->io.on_cap(c->u, cmd, pl, pn);
}

/* ---------------------------------------------------------------- shim commands */
static void shim_send(btle_core *c, uint16_t op, const uint8_t *par, size_t n) {
  uint8_t p[4 + 40];
  p[0] = 0x01; wr16(p + 1, op); p[3] = (uint8_t)n;
  if (n) memcpy(p + 4, par, n);
  c->shim_pend = 1; c->shim_op = op; c->shim_sent_ms = nowms(c);
  to_ctrl(c, p, 4 + n);
}

static void make_random_addr(btle_core *c, uint8_t a[6]) {
  static const uint8_t fixed[6] = { 0x31, 0x4E, 0x27, 0xB8, 0x59, 0xD6 }; /* D6:59:B8:27:4E:31 */
  (void)c;
  memcpy(a, fixed, sizeof fixed);
}

void btle_core_set_addr(btle_core *c, const uint8_t a[6]) {
  memcpy(c->addr_ovr, a, 6);
  c->have_addr_ovr = 1;
}

static void send_step(btle_core *c) {
  uint8_t p[40];
  size_t n = 0;
  uint16_t op = 0;
  while (c->step < NSTEPS) {
    if (c->step == ST_TI_LE_LOAD && c->manuf != 0x000D) { c->step++; continue; }
    if (c->step == ST_TI_LE_EN && (c->manuf != 0x000D || c->vs_le_ok)) { c->step++; continue; }
    if (c->step == ST_HOST_LE_SIM && c->host_le_ok) { c->step++; continue; }
    break;
  }
  memset(p, 0, sizeof p);
  switch (c->step) {
  case ST_VER: op = 0x1001; break;
  case ST_ADDR: op = 0x1009; break;
  case ST_FEAT: op = 0x1003; break;
  case ST_TI_LE_LOAD: op = 0xFD5B; p[0] = 1; p[1] = 1; n = 2; break;
  case ST_TI_LE_EN: op = 0xFD5B; p[0] = 1; p[1] = 0; n = 2; break;
  case ST_LE_BUF: op = 0x2002; break;
  case ST_LE_FEAT: op = 0x2003; break;
  case ST_HOST_LE: op = 0x0C6D; p[0] = 1; p[1] = 0; n = 2; break;
  case ST_HOST_LE_SIM: op = 0x0C6D; p[0] = 1; p[1] = 1; n = 2; break;
  case ST_EVT_MASK: {
    static const uint8_t def[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x1F, 0x00, 0x00};
    op = 0x0C01; memcpy(p, c->have_mask ? c->mask : def, 8); p[7] |= 0x20; n = 8; break;
  }
  case ST_LE_MASK: op = 0x2001; p[0] = 0x1F; n = 8; break;
  case ST_RND_ADDR: op = 0x2005;
    if (c->have_addr_ovr) memcpy(p, c->addr_ovr, 6); else make_random_addr(c, p);
    n = 6; break;
  case ST_ADV_PAR: op = 0x2006; wr16(p, 0x00A0); wr16(p + 2, 0x00A0); p[4] = 0; p[5] = 1; p[6] = 0;
    p[13] = 7; p[14] = 0; n = 15; break;
  case ST_ADV_DATA: {
    size_t nl = sizeof ADV_NAME - 1;
    op = 0x2008;
    p[1] = 2; p[2] = 1; p[3] = 6; p[4] = 3; p[5] = 3; p[6] = 0xFF; p[7] = 0xFF;
    p[8] = (uint8_t)(nl + 1); p[9] = 9; memcpy(p + 10, ADV_NAME, nl);
    p[0] = (uint8_t)(9 + nl); n = 32; break;
  }
  case ST_SCAN_RSP: {
    size_t nl = sizeof ADV_NAME - 1;
    op = 0x2009;
    p[1] = (uint8_t)(nl + 1); p[2] = 9; memcpy(p + 3, ADV_NAME, nl);
    p[0] = (uint8_t)(2 + nl); n = 32; break;
  }
  case ST_ADV_EN: op = 0x200A; p[0] = 1; n = 1; break;
  default: return;
  }
  shim_send(c, op, p, n);
}

static void le_fail(btle_core *c, const char *what, unsigned status) {
  c->tries++;
  lg(c, "LE setup FAILED at %s status=0x%02X (try %d/3)%s", what, status, c->tries,
     c->tries >= 3 ? " - giving up" : ", retry in 60s");
  c->le_state = c->tries >= 3 ? BTLE_LE_GIVEUP : BTLE_LE_FAILED;
  c->retry_ms = nowms(c) + 60000;
}

static void step_done(btle_core *c, unsigned status, const uint8_t *d, size_t dn) {
  int s = c->step;
  const char *nm = STEP_NAME[s];
  int fatal = !(s == ST_VER || s == ST_ADDR || s == ST_FEAT || s == ST_TI_LE_LOAD || s == ST_TI_LE_EN ||
                s == ST_HOST_LE || s == ST_HOST_LE_SIM);
  if (status != 0) {
    if (fatal) { le_fail(c, nm, status); return; }
    if (s == ST_TI_LE_LOAD || s == ST_TI_LE_EN || s == ST_HOST_LE_SIM)
      lg(c, "LE probe: %s status=0x%02X", nm, status);
    else
      lg(c, "LE probe %s status=0x%02X (ignored)", nm, status);
  } else {
    switch (s) {
    case ST_VER:
      if (dn >= 8) {
        c->manuf = rd16(d + 4);
        lg(c, "LE probe: Local_Version hci_ver=%u hci_rev=0x%04X lmp_ver=%u manuf=0x%04X lmp_sub=0x%04X",
           d[0], rd16(d + 1), d[3], c->manuf, rd16(d + 6));
      }
      break;
    case ST_ADDR:
      if (dn >= 6) {
        memcpy(c->bdaddr, d, 6);
        lg(c, "LE probe: BD_ADDR %02X:%02X:%02X:%02X:%02X:%02X", d[5], d[4], d[3], d[2], d[1], d[0]);
      }
      break;
    case ST_FEAT:
      if (dn >= 8) {
        lg(c, "LE probe: LMP features %02X %02X %02X %02X %02X %02X %02X %02X", d[0], d[1], d[2], d[3], d[4],
           d[5], d[6], d[7]);
        if (!(d[4] & 0x40)) lg(c, "LE probe: no LE bit in controller features (still trying)");
      }
      break;
    case ST_TI_LE_LOAD:
    case ST_TI_LE_EN:
      c->vs_le_ok = 1;
      lg(c, "LE setup: %s ok", nm);
      break;
    case ST_LE_BUF:
      if (dn < 3) { le_fail(c, nm, 0x100); return; }
      c->le_len = rd16(d);
      if (d[2] == 0 || c->le_len == 0) {
        c->credits_max = 1;
        c->le_len = c->have_acl_len && c->acl_len ? c->acl_len : 27;
        c->le_ok = 0;
        lg(c, "LE probe: LE_Read_Buffer_Size len=%u num=%u -> shared ACL buffers, credits=1 len=%u", rd16(d), d[2],
           c->le_len);
      } else {
        c->credits_max = d[2];
        c->le_ok = 1;
        lg(c, "LE probe: LE_Read_Buffer_Size len=%u num=%u (dedicated)", c->le_len, d[2]);
      }
      c->credits = c->credits_max;
      break;
    case ST_LE_FEAT:
      if (dn >= 8) lg(c, "LE probe: LE features %02X %02X %02X %02X %02X %02X %02X %02X", d[0], d[1], d[2], d[3],
                      d[4], d[5], d[6], d[7]);
      break;
    case ST_HOST_LE:
    case ST_HOST_LE_SIM:
      c->host_le_ok = 1;
      lg(c, "LE setup: %s ok", nm);
      break;
    default:
      lg(c, "LE setup: %s ok", nm);
      break;
    }
  }
  c->step++;
  if (c->step >= NSTEPS) {
    c->le_state = BTLE_LE_READY;
    c->tries = 0;
    c->adv_pending = 0;
    lg(c, "LE setup done: advertising as %s", ADV_NAME);
  }
}

static void le_reset_state(btle_core *c) {
  link_down(c, 0);
  c->le_state = BTLE_LE_WAIT;
  c->step = 0; c->tries = 0;
  c->manuf = 0; c->vs_le_ok = 0; c->host_le_ok = 0;
  c->scan_seen = 0; c->have_mask = 0;
  c->adv_pending = 0; c->adv_fail = 0; c->oneshot = 0;
  c->completed = 0; c->bds_out = 0;
  c->credits = 0;
  c->tqn = 0; c->tq_off = 0;
  c->reset_ms = c->last_bds_ms = nowms(c);
}

/* ---------------------------------------------------------------- host side */
static void host_cmd_go(btle_core *c, uint8_t *b, size_t n) {
  uint16_t op = rd16(b + 1);
  if (op == 0x0C03) {
    le_reset_state(c);
    lg(c, "bds HCI_Reset: LE state cleared");
  } else if (op == 0x0C01 && b[3] == 8) {
    memcpy(c->mask, b + 4, 8);
    c->have_mask = 1;
    b[4 + 7] |= 0x20; /* bit 61 LE Meta */
  } else if (op == 0x0C1A) {
    c->scan_seen = 1;
  }
  c->bds_out++;
  if (c->bds_out > 64) c->bds_out = 64;
  c->last_bds_ms = nowms(c);
  to_ctrl(c, b, n);
}

static void release_queue(btle_core *c) {
  while (!c->pt && c->qn && !c->shim_pend) {
    uint8_t tmp[264];
    size_t len;
    if (c->qn < 4 || (len = 4 + (size_t)c->q[3]) > c->qn) { btle_core_set_passthrough(c, "queue corrupt"); return; }
    memcpy(tmp, c->q, len);
    memmove(c->q, c->q + len, c->qn - len);
    c->qn -= len;
    host_cmd_go(c, tmp, len);
  }
}

static void host_packet(btle_core *c, uint8_t *b, size_t n) {
  if (b[0] != 0x01) { to_ctrl(c, b, n); return; } /* ACL/SCO never delayed */
  if (c->shim_pend || c->qn) {
    if (c->qn + n > BTLE_HQ_MAX) {
      flush_queue(c);
      to_ctrl(c, b, n);
      btle_core_set_passthrough(c, "host command queue overflow");
      return;
    }
    memcpy(c->q + c->qn, b, n);
    c->qn += n;
    return;
  }
  host_cmd_go(c, b, n);
}

/* ---------------------------------------------------------------- controller side */
static void bds_resp(btle_core *c) {
  if (c->bds_out > 0) c->bds_out--;
  c->completed++;
  c->last_bds_ms = nowms(c);
}

static void pump(btle_core *c);

static void shim_done(btle_core *c, unsigned status, const uint8_t *d, size_t dn) {
  c->shim_pend = 0;
  c->last_bds_ms = nowms(c);
  if (c->oneshot) {
    c->oneshot = 0;
    if (status == 0 || status == 0x0C) {
      c->adv_pending = 0; c->adv_fail = 0;
      lg(c, "advertising re-enabled (status 0x%02X)", status);
    } else {
      lg(c, "advertise re-enable failed status=0x%02X", status);
      if (++c->adv_fail >= 5) c->adv_pending = 0;
      c->adv_next_ms = nowms(c) + 2000;
    }
  } else if (c->le_state == BTLE_LE_RUN) {
    step_done(c, status, d, dn);
  }
  release_queue(c);
  pump(c);
}

static void le_meta(btle_core *c, const uint8_t *b) {
  uint8_t plen = b[2];
  uint8_t sub;
  if (plen < 1) return;
  sub = b[3];
  if ((sub == 0x01 || sub == 0x0A) && plen >= 5) {
    unsigned st = b[4], h = rd16(b + 5) & 0x0FFF;
    if (plen >= 8 && st == 0 && b[7] == 1) {
      le_gatt_io gio;
      c->le_handle = (int)h;
      c->credits = c->credits_max;
      c->tqn = 0; c->tq_off = 0;
      gio.tx = gatt_tx; gio.log = gatt_log; gio.vm_state = gatt_vm; gio.cap = gatt_cap; gio.u = c;
      le_gatt_reset(&c->gatt, &gio);
      c->gatt.vm.link = 1;
      lg(c, "LE connected handle=0x%03X", h);
      notify_vm(c);
    } else {
      lg(c, "LE connection event ignored (sub=0x%02X status=0x%02X)", sub, st);
      if (c->le_state == BTLE_LE_READY && c->le_handle < 0) {
        c->adv_pending = 1; c->adv_fail = 0; c->adv_next_ms = nowms(c) + 100;
      }
    }
  }
}

static void ctrl_event(btle_core *c, uint8_t *b, size_t n) {
  uint8_t code = b[1], plen = b[2];
  switch (code) {
  case 0x0E:
    if (plen >= 3) {
      uint16_t op = rd16(b + 4);
      if (op) {
        if (c->shim_pend && op == c->shim_op) {
          shim_done(c, plen >= 4 ? b[6] : 0x01, b + 7, plen >= 4 ? (size_t)plen - 4 : 0);
          return;
        }
        bds_resp(c);
        if (op == 0x1005 && plen >= 11 && b[6] == 0) {
          unsigned tot = rd16(b + 10);
          c->acl_len = rd16(b + 7); c->have_acl_len = 1;
          lg(c, "bds Read_Buffer_Size: acl_len=%u acl_pkts=%u", c->acl_len, tot);
          if (tot > 2) wr16(b + 10, (uint16_t)(tot - 1));
        }
      }
    }
    break;
  case 0x0F:
    if (plen == 4) {
      uint16_t op = rd16(b + 5);
      if (op) {
        if (c->shim_pend && op == c->shim_op) { shim_done(c, b[3], NULL, 0); return; }
        bds_resp(c);
      }
    }
    break;
  case 0x3E:
    le_meta(c, b);
    return;
  case 0x05:
    if (plen == 4 && c->le_handle >= 0 && (rd16(b + 4) & 0x0FFF) == c->le_handle) {
      if (b[3] == 0) {
        lg(c, "LE disconnected reason=0x%02X", b[6]);
        link_down(c, 1);
      }
      return;
    }
    break;
  case 0x13: {
    size_t nh = plen ? b[3] : 0, i, kept = 0, removed = 0;
    uint8_t t[260];
    if (plen < 1 || (size_t)plen != 1 + 4 * nh) {
      to_host(c, b, n);
      btle_core_set_passthrough(c, "malformed NOCP");
      return;
    }
    if (c->le_handle < 0) break;
    for (i = 0; i < nh; i++) {
      unsigned h = rd16(b + 4 + 2 * i) & 0x0FFF, cnt = rd16(b + 4 + 2 * nh + 2 * i);
      if ((int)h == c->le_handle) {
        removed++;
        c->credits += (int)cnt;
        if (c->credits > c->credits_max) c->credits = c->credits_max;
      } else {
        memcpy(t + 2 * kept, b + 4 + 2 * i, 2);
        memcpy(t + 2 * nh + 2 * kept, b + 4 + 2 * nh + 2 * i, 2); /* temp: counts placed after max-size handle area */
        kept++;
      }
    }
    if (!removed) break;
    pump_tx(c);
    if (!kept) return;
    {
      uint8_t o[4 + 4 * 63 + 4];
      o[0] = 0x04; o[1] = 0x13; o[2] = (uint8_t)(1 + 4 * kept); o[3] = (uint8_t)kept;
      memcpy(o + 4, t, 2 * kept);
      for (i = 0; i < kept; i++) memcpy(o + 4 + 2 * kept + 2 * i, t + 2 * nh + 2 * i, 2);
      to_host(c, o, 4 + 4 * kept);
    }
    return;
  }
  default:
    break;
  }
  to_host(c, b, n);
}

static void ctrl_packet(btle_core *c, uint8_t *b, size_t n) {
  if (b[0] == 0x04) { ctrl_event(c, b, n); return; }
  if (b[0] == 0x02) {
    unsigned hf = rd16(b + 1);
    if (c->le_handle >= 0 && (int)(hf & 0x0FFF) == c->le_handle) {
      le_gatt_acl(&c->gatt, (hf >> 12) & 3, b + 5, n - 5);
      return;
    }
  }
  to_host(c, b, n);
}

/* ---------------------------------------------------------------- framing */
/* >0 total length, 0 need more, -1 invalid */
static long h4_need(const uint8_t *b, size_t n, int host) {
  size_t total;
  switch (b[0]) {
  case 1: if (!host) return -1; if (n < 4) return 0; total = 4 + (size_t)b[3]; break;
  case 2: if (n < 5) return 0; total = 5 + (size_t)rd16(b + 3); break;
  case 3: if (n < 4) return 0; total = 4 + (size_t)b[3]; break;
  case 4: if (host) return -1; if (n < 3) return 0; total = 3 + (size_t)b[2]; break;
  default: return -1;
  }
  return total > BTLE_PKT_MAX ? -1 : (long)total;
}

static void feed(btle_core *c, btle_h4buf *hb, int host, const uint8_t *p, size_t n) {
  size_t i = 0;
  while (i < n) {
    long r;
    if (c->pt) { if (host) to_ctrl(c, p + i, n - i); else to_host(c, p + i, n - i); return; }
    hb->b[hb->n++] = p[i++];
    r = h4_need(hb->b, hb->n, host);
    if (r < 0) {
      char w[64];
      snprintf(w, sizeof w, "bad H4 %s type/len 0x%02X", host ? "host" : "ctrl", hb->b[0]);
      btle_core_set_passthrough(c, w);
      continue;
    }
    if (r > 0) {
      size_t take = (size_t)r - hb->n;
      if (take > n - i) take = n - i;
      memcpy(hb->b + hb->n, p + i, take);
      hb->n += take; i += take;
      if (hb->n == (size_t)r) {
        size_t len = hb->n;
        hb->n = 0;
        if (host) host_packet(c, hb->b, len); else ctrl_packet(c, hb->b, len);
      }
    }
  }
}

void btle_core_from_host(btle_core *c, const uint8_t *p, size_t n) { feed(c, &c->hb, 1, p, n); }

void btle_core_from_ctrl(btle_core *c, const uint8_t *p, size_t n) {
  obs_feed(c, 1, p, n);
  feed(c, &c->cb, 0, p, n);
}

/* ---------------------------------------------------------------- pump / tick */
static void pump(btle_core *c) {
  uint32_t now;
  if (c->pt) return;
  now = nowms(c);
  switch (c->le_state) {
  case BTLE_LE_WAIT:
    if (!c->shim_pend && c->bds_out == 0 && c->qn == 0 &&
        ((c->scan_seen && now - c->last_bds_ms >= 3000) ||
         (c->completed >= 1 && now - c->reset_ms >= 20000))) {
      lg(c, "init detected, starting LE probe/setup");
      c->le_state = BTLE_LE_RUN; c->step = 0;
    }
    break;
  case BTLE_LE_FAILED:
    if (due(now, c->retry_ms)) {
      lg(c, "retrying LE setup");
      c->le_state = BTLE_LE_RUN; c->step = 0;
      c->manuf = 0; c->vs_le_ok = 0; c->host_le_ok = 0;
    }
    break;
  default:
    break;
  }
  if (c->le_state == BTLE_LE_RUN && !c->shim_pend && c->bds_out == 0 && c->qn == 0) send_step(c);
  else if (c->le_state == BTLE_LE_READY && c->adv_pending && c->le_handle < 0 && !c->shim_pend &&
           c->bds_out == 0 && c->qn == 0 && due(now, c->adv_next_ms)) {
    uint8_t one = 1;
    c->oneshot = 1;
    shim_send(c, 0x200A, &one, 1);
  }
  pump_tx(c);
}

void btle_core_tick(btle_core *c) {
  if (c->pt) return;
  if (c->shim_pend && nowms(c) - c->shim_sent_ms > 2000) {
    btle_core_set_passthrough(c, "shim command timeout");
    return;
  }
  pump(c);
}

void btle_core_init(btle_core *c, const btle_io *io, void *u) {
  memset(c, 0, sizeof *c);
  c->io = *io;
  c->u = u;
  c->le_handle = -1;
  c->reset_ms = c->last_bds_ms = nowms(c);
}
