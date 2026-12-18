/* Last successfully logged payload for one H50 command in the current BLE session. */
#ifndef H50_CAPTURE_H
#define H50_CAPTURE_H

#include <string.h>
#include "le_gatt.h"

#define H50_PAYLOAD_MAX (LE_GATT_RX - 11)

typedef struct {
  size_t size_plus_one;  /* zero means no packet logged, one means empty payload */
  uint8_t payload[H50_PAYLOAD_MAX];
} h50_capture_last;

static inline int h50_capture_repeated(const h50_capture_last *last, const uint8_t *payload, size_t n) {
  return last->size_plus_one == n + 1 && memcmp(last->payload, payload, n) == 0;
}

static inline void h50_capture_remember(h50_capture_last *last, const uint8_t *payload, size_t n) {
  memcpy(last->payload, payload, n);
  last->size_plus_one = n + 1;
}

#endif
