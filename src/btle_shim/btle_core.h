/* HCI H4 proxy + injected BLE peripheral (core). Pure C99, no OS calls, no malloc. */
#ifndef BTLE_CORE_H
#define BTLE_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "le_gatt.h"
#include "vmhud_proto.h"

#define BTLE_PKT_MAX 4200
#define BTLE_HQ_MAX 4096
#define BTLE_TQ_MAX 2048

typedef struct {
  void (*to_ctrl)(void *u, const uint8_t *p, size_t n); /* bytes to UART (complete H4 packets, or raw in passthrough) */
  void (*to_host)(void *u, const uint8_t *p, size_t n); /* bytes to bds */
  void (*log)(void *u, const char *line);
  void (*on_cap)(void *u, uint8_t cmd, const uint8_t *pl, size_t pn); /* decoded H50 command and payload; may be NULL */
  void (*on_vmhud)(void *u, const vmhud_state *st);     /* each CMD01 and on link change */
  uint32_t (*now_ms)(void *u);
  /* optional observer: one call per complete H4 packet actually written to (dir 0) / read from (dir 1)
     the controller, incl. injected/swallowed packets; p is only valid during the call */
  void (*on_pkt)(void *u, int dir, const uint8_t *p, size_t n);
} btle_io;

typedef struct { uint8_t b[BTLE_PKT_MAX]; size_t n; } btle_h4buf;
typedef struct { uint8_t b[BTLE_PKT_MAX]; size_t n; } btle_obuf;

enum { BTLE_LE_WAIT = 0, BTLE_LE_RUN, BTLE_LE_READY, BTLE_LE_FAILED, BTLE_LE_GIVEUP };

typedef struct btle_core {
  btle_io io;
  void *u;
  int pt;                         /* permanent passthrough */
  btle_h4buf hb, cb;              /* partial packets host->ctrl, ctrl->host */
  uint8_t q[BTLE_HQ_MAX];         /* bds commands queued while shim command pending */
  size_t qn;
  /* command gating */
  int shim_pend;
  uint16_t shim_op;
  uint32_t shim_sent_ms;
  int bds_out;
  unsigned completed;
  uint32_t last_bds_ms, reset_ms;
  int scan_seen;
  uint8_t mask[8];
  int have_mask;
  /* LE setup */
  int le_state, step, tries;
  uint32_t retry_ms;
  uint16_t manuf;
  uint8_t vs_le_ok, host_le_ok;
  int adv_pending, adv_fail, oneshot;
  uint32_t adv_next_ms;
  uint8_t bdaddr[6];
  uint8_t addr_ovr[6];
  int have_addr_ovr;
  int have_acl_len;
  uint16_t acl_len;
  uint16_t le_len;
  int credits, credits_max;
  int le_handle;                  /* -1 = no link */
  int le_ok;                      /* controller exposes shim buffers */
  /* shim ACL TX */
  uint8_t tq[BTLE_TQ_MAX];
  size_t tqn, tq_off;
  le_gatt gatt;
  btle_obuf ob[2];                /* observer H4 reassembly: [0] to ctrl, [1] from ctrl */
} btle_core;

void btle_core_init(btle_core *c, const btle_io *io, void *u);
void btle_core_set_addr(btle_core *c, const uint8_t a[6]);
void btle_core_from_host(btle_core *c, const uint8_t *p, size_t n); /* raw bytes bds wrote */
void btle_core_from_ctrl(btle_core *c, const uint8_t *p, size_t n); /* raw bytes read from UART */
void btle_core_tick(btle_core *c);            /* called every ~50 ms */
int  btle_core_passthrough(const btle_core *c);
void btle_core_set_passthrough(btle_core *c, const char *why);
int  btle_core_host_tx_pending(const btle_core *c); /* bytes queued from host not yet sent to ctrl */
void btle_core_reset_parsers(btle_core *c);   /* glue calls on tcflush */
int btle_core_le_ready(const btle_core *c);    /* 1 once "LE setup done" (advertising armed) */
/* Crash-counter "healthy" decision (pure). ready_ms = how long le_ready has held (0 if not), up_ms = proxy age.
 * Returns 0 = not yet, 1 = early (LE setup done and >= BTLE_READY_GRACE_MS), 2 = fallback (up_ms >= BTLE_HEALTHY_MS). */
#define BTLE_READY_GRACE_MS 2000u
#define BTLE_HEALTHY_MS 120000u
int btle_healthy_rule(int le_ready, uint32_t ready_ms, uint32_t up_ms);

#endif
