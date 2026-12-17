/* splim_pack.h - packed atomic limit value shared by every publisher/reader (header-only, C99/C++).
 * bits 0..7 = limit, bits 8..31 = time stamp in 100 ms units (24 bits, wraps ~19 d).
 * Reader rule: stale (> 8 s), raw 0 or outside 5..200 -> 0. */
#ifndef SPLIM_PACK_H
#define SPLIM_PACK_H

#include <stdint.h>

#define SPLIM_STALE_TENTHS 80   /* reader: published value older than this (100 ms units) = stale */

static inline uint32_t splim_ts10(long now_ms) { return (uint32_t)(now_ms / 100) & 0xFFFFFFu; }

static inline uint32_t splim_pack_value(int limit, long now_ms)
{
    return (splim_ts10(now_ms) << 8) | (uint32_t)(limit & 0xFF);
}

static inline unsigned splim_unpack_limit(int present, uint32_t v, long now_ms)
{
    uint32_t age;
    unsigned limit;
    if (!present || v == 0) return 0;
    age = (splim_ts10(now_ms) - (v >> 8)) & 0xFFFFFFu;   /* wrap-safe */
    if (age > (uint32_t)SPLIM_STALE_TENTHS) return 0;
    limit = v & 0xFFu;
    if (limit < 5 || limit > 200) return 0;
    return limit;
}

/* External (BLE) publish clamp: outside 0..255 -> 0. */
static inline int splim_clamp_external(int limit) { return (limit < 0 || limit > 255) ? 0 : limit; }

#endif
