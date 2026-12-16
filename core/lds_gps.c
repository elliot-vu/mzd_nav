/* lds_gps.c — xem lds_gps.h. Tách từ splimd.c cũ. */
#define _GNU_SOURCE
#include "lds_gps.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

static inline int32_t  rd_i32(const uint8_t *p){ int32_t v; memcpy(&v,p,4); return v; }
static inline uint64_t rd_u64(const uint8_t *p){ uint64_t v; memcpy(&v,p,8); return v; }
static inline double   rd_f64(const uint8_t *p){ double v; memcpy(&v,p,8); return v; }

void lds_gps_init(LdsGps *g, const char *sock_path, SplimLog log){
    memset(g, 0, sizeof *g);
    snprintf(g->sock_path, sizeof g->sock_path, "%s", sock_path);
    g->log = log;
    dbus_conn_init(&g->bus, log);
}
void lds_gps_close(LdsGps *g){ dbus_conn_close(&g->bus); }
int  lds_gps_connected(const LdsGps *g){ return g->bus.fd >= 0; }

int lds_gps_decode(const uint8_t *body, uint32_t blen, GpsFix *out){
    if (blen < 72) return 0;
    int32_t  acc     = rd_i32(body + 0);
    uint64_t utc     = rd_u64(body + 8);
    double   la      = rd_f64(body + 16);
    double   lo      = rd_f64(body + 24);
    double   hdg     = rd_f64(body + 40);
    double   vel_kmh = rd_f64(body + 48);

    if (acc <= 0 || utc == 0 || isnan(la) || isnan(lo)) return 0;
    if (fabs(la) > 90.0 || fabs(lo) > 180.0) return 0;
    if (fabs(la) < 0.001 && fabs(lo) < 0.001) return 0;

    out->lat = la; out->lon = lo;
    out->spd = (!isnan(vel_kmh) && vel_kmh >= 0.0) ? (vel_kmh / 3.6) : 0.0;
    if (!isnan(hdg) && hdg >= 0.0 && hdg <= 360.0){ out->crs = hdg; out->have_crs = 1; }
    else { out->crs = 0.0; out->have_crs = 0; }
    return 1;
}

int lds_gps_get(LdsGps *g, long now_ms, GpsFix *out){
    if (g->bus.fd < 0){
        if (g->last_try_ms != 0 && (now_ms - g->last_try_ms) < LDS_RETRY_MS) return -1;
        g->last_try_ms = now_ms ? now_ms : 1;
        if (dbus_conn_open(&g->bus, g->sock_path, 2) < 0) return -1;
        splim_logf(&g->log, "I", "da ket noi LDS GPS (%s)", g->sock_path);
    }
    uint8_t body[128]; uint32_t blen = 0; char err[96];
    int r = dbus_call_sync(&g->bus, "com.jci.lds.data", "/com/jci/lds/data", "com.jci.lds.data",
                           "GetPosition", NULL, NULL, 0, body, sizeof body, &blen, err, sizeof err);
    if (r == -1){ dbus_conn_close(&g->bus); return -1; }
    if (r == -2){
        if (!g->err_logged){ g->err_logged = 1; splim_logf(&g->log, "W", "LDS D-Bus error: %s", err); }
        return 0;
    }
    g->err_logged = 0;
    return lds_gps_decode(body, blen, out);
}
