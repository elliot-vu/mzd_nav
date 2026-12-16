/* Vietmap HUD frame reassembly / decoding / reply build. Pure C99, no OS calls. */
#ifndef VMHUD_PROTO_H
#define VMHUD_PROTO_H
#include <stddef.h>
#include <stdint.h>

#define VMHUD_BUF 8192

typedef struct {
  int limit;          /* km/h, 0 = no sign */
  unsigned cam_dist;  /* metres, 100000 = none */
  int speed;          /* km/h from heartbeat, -1 = none */
  int icon;           /* NAV icon, 0xFE = none */
  unsigned nav_dist;  /* 0xFFFFFFFF = none */
  char turn[64];
  char street[96];
  int link;           /* BLE link up (managed by btle_core) */
} vmhud_state;

typedef struct {
  void (*reply)(void *u, const uint8_t *p, size_t n);        /* frame to notify */
  void (*state)(void *u, const vmhud_state *st);             /* on each CMD 01 / 00 */
  void (*log)(void *u, const char *line);
  void (*cap)(void *u, uint8_t cmd, const uint8_t *pl, size_t pn); /* raw capture ung vien lan (unknown/large); may be NULL */
  uint32_t (*unix_time)(void *u);                            /* may be NULL */
  void *u;
} vmhud_sink;

typedef struct {
  uint8_t buf[VMHUD_BUF];
  size_t n;
  vmhud_state st;
  /* diagnostics log state (change detection / rate limit) */
  int lg_c01, lg_nav, lg_spd;
  int lg_limit, lg_icon, lg_spd_v;
  unsigned lg_cam;
  uint32_t lg_ndist;
  char lg_turn[64];
  char lg_street[96];
  uint32_t lg_spd_t;
  uint8_t lg_seen[32]; /* bitmap cmd type da log 1 lan */
} vmhud_proto;

void vmhud_reset(vmhud_proto *vp);
void vmhud_feed(vmhud_proto *vp, const vmhud_sink *sk, const uint8_t *p, size_t n);
uint16_t vmhud_crc16(const uint8_t *p, size_t n); /* CRC16/MODBUS */
/* C3 frame: returns total size or 0 if cap too small */
size_t vmhud_build_c3(uint8_t *out, size_t cap, uint32_t time, uint8_t cmd,
                      const uint8_t *pl, size_t pn);

#endif
