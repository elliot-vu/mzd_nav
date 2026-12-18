// SPDX-License-Identifier: AGPL-3.0-or-later
#ifndef H50_LANES_H
#define H50_LANES_H

#include "lane_index.h"

// Decode CMD 05 slots into LANE_D_* masks, preserving unknown slots between lanes.
inline size_t h50_lane_directions(const uint8_t *slots, size_t count, uint8_t *dirs)
{
    static const uint8_t directions[] = {
        0, LANE_D_LEFT, LANE_D_LEFT | LANE_D_RIGHT, LANE_D_LEFT | LANE_D_UTURN,
        LANE_D_RIGHT, LANE_D_STRAIGHT, LANE_D_STRAIGHT | LANE_D_LEFT,
        LANE_D_STRAIGHT | LANE_D_LEFT | LANE_D_RIGHT,
        LANE_D_STRAIGHT | LANE_D_LEFT | LANE_D_RIGHT | LANE_D_UTURN,
        LANE_D_STRAIGHT | LANE_D_LEFT | LANE_D_UTURN,
        LANE_D_STRAIGHT | LANE_D_RIGHT, LANE_D_STRAIGHT | LANE_D_RIGHT | LANE_D_UTURN,
        LANE_D_STRAIGHT | LANE_D_UTURN, LANE_D_STRAIGHT | LANE_D_UTURN, LANE_D_UTURN
    };
    size_t first = 0;
    while (first < count && slots[first] == 0) first++;
    while (count > first && slots[count - 1] == 0) count--;
    for (size_t i = first; i < count; i++) {
        if (slots[i] >= sizeof directions) return 0;
        dirs[i - first] = directions[slots[i]];
    }
    return count - first;
}

#endif
