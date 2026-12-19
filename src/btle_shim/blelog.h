/* blelog.h - BLE capture log policy. The writer is core/hudlog (prefix "vmcap"); only the ping predicate lives here. */
#ifndef BLELOG_H
#define BLELOG_H

#include <stddef.h>
#include <stdint.h>

/* Keepalive ping from the app: H50 cmd 0x23 (any payload length) - not logged, only counted.
 * Change here if the definition of "ping" changes. */
#define BLELOG_PING_CMD 0x23
static inline int blelog_is_ping(uint8_t cmd, size_t payload_len) {
  (void)payload_len;
  return cmd == BLELOG_PING_CMD;
}

#endif
