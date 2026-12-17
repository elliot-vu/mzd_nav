/* L2CAP / ATT / GATT / SMP / LE signaling minimal server. Pure C99. */
#ifndef LE_GATT_H
#define LE_GATT_H
#include <stddef.h>
#include <stdint.h>
#include "vmhud_proto.h"

#define LE_GATT_SERVER_MTU 158
#define LE_GATT_RX 512

typedef struct {
  void (*tx)(void *u, uint16_t cid, const uint8_t *p, size_t n); /* one L2CAP SDU */
  void (*log)(void *u, const char *line);
  void (*cap)(void *u, uint8_t cmd, const uint8_t *pl, size_t pn); /* optional */
  void (*vm_state)(void *u, const vmhud_state *st);
  uint32_t (*unix_time)(void *u);
  void *u;
} le_gatt_io;

typedef struct {
  le_gatt_io io;
  unsigned mtu;                 /* effective ATT MTU */
  uint8_t rx[LE_GATT_RX];
  size_t rx_n, rx_need;
  int rx_active;
  uint16_t cccd[0x18];          /* indexed by handle */
  int h50_done;                  /* H50 AES handshake completed */
  char h50_spd_street[96];       /* street from CMD 0x02 */
  int h50_nav_street;            /* last CMD 0x06 carried a street */
  vmhud_proto vm;
} le_gatt;

void le_gatt_reset(le_gatt *g, const le_gatt_io *io);       /* new connection */
void le_gatt_acl(le_gatt *g, unsigned pb, const uint8_t *p, size_t n); /* ACL payload from controller */
int  le_gatt_notify(le_gatt *g, const uint8_t *p, size_t n); /* chunked into (mtu-3); 0 = nobody subscribed */

#endif
