#include "vmhud_proto.h"
#include <string.h>

void vmhud_reset(vmhud_state *state) {
  memset(state, 0, sizeof *state);
  state->cam_dist = 100000;
  state->speed = -1;
  state->icon = 0xFE;
  state->nav_dist = UINT32_MAX;
}
