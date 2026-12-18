/* Vietmap H50 receiver state. Pure C99, no OS calls. */
#ifndef VMHUD_PROTO_H
#define VMHUD_PROTO_H
#include <stddef.h>
#include <stdint.h>

typedef struct {
  int limit;          /* km/h, 0 = no sign */
  unsigned cam_dist;  /* metres, 100000 = none */
  int speed;          /* km/h from heartbeat, -1 = none */
  int icon;           /* NAV icon, 0xFE = none */
  unsigned nav_dist;  /* 0xFFFFFFFF = none */
  uint8_t lanes[9];    /* H50 direction codes in wire order, zero = empty/unknown */
  char street[96];
  int link;           /* BLE link up (managed by btle_core) */
} vmhud_state;

void vmhud_reset(vmhud_state *state);

#endif
