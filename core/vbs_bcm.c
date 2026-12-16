/* vbs_bcm.c — xem vbs_bcm.h. */
#define _GNU_SOURCE
#include "vbs_bcm.h"
#include <string.h>

int vbs_bcm_get_speed_kmh(DbusConn *c){
    if (!c || c->fd < 0) return -1;
    uint8_t  req[4] = {0, 0, 0, 0};            /* uint32 speedUnit = 0 (little-endian) */
    uint8_t  body[32]; uint32_t blen = 0; char err[96];
    int r = dbus_call_sync(c, "com.jci.vbs.bcm", "/com/jci/vbs/bcm", "com.jci.vbs.bcm",
                           "GetCarSpeed", "u", req, sizeof req, body, sizeof body, &blen, err, sizeof err);
    if (r != 0 || blen < 4) return -1;
    uint32_t v; memcpy(&v, body, 4);
    if (v > 1000u) return -1;
    return (int)v;
}
