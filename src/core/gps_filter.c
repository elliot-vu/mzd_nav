/* gps_filter: xem gps_filter.h. */
#include "gps_filter.h"
#include <math.h>
#include <string.h>

#define D2R 0.017453292519943295
#define MLAT 111320.0

static double wrap180(double d)
{
    while (d > 180.0) d -= 360.0;
    while (d < -180.0) d += 360.0;
    return d;
}
static double wrap360(double d)
{
    while (d >= 360.0) d -= 360.0;
    while (d < 0.0) d += 360.0;
    return d;
}

void gps_filter_init(GpsFilter *f) { if (f) memset(f, 0, sizeof *f); }

static void pass(GpsFilter *f, long now, const GpsFix *raw, GpsFix *out)
{
    *out = *raw;
    f->have = 1; f->t_ms = now;
    f->lat = raw->lat; f->lon = raw->lon; f->spd = raw->spd;
    if (raw->have_crs && isfinite(raw->crs)) { f->hdg = wrap360(raw->crs); f->hdg_ok = 1; }
    f->lat_t0 = f->along_t0 = f->dis_t0 = f->hdg_t0 = 0; f->lat_sign = 0;
    if (f->hdg_ok) out->crs = f->hdg;
}

unsigned gps_filter_step(GpsFilter *f, long now, const GpsFix *raw, GpsFix *out)
{
    unsigned fl = 0;
    if (!f || !raw || !out) return 0;
    if (!isfinite(raw->lat) || !isfinite(raw->lon) || !isfinite(raw->spd)) { *out = *raw; return GPSF_RESET; }
    long dt = now - f->t_ms;
    if (!f->have || dt <= 0 || dt > GPSF_GAP_MS) { pass(f, now, raw, out); return GPSF_RESET; }
    if (raw->spd < GPSF_STILL_MPS) { pass(f, now, raw, out); return 0; }

    double dts = dt / 1000.0;
    double coslat = cos(f->lat * D2R); if (coslat < 0.05) coslat = 0.05;
    double mlon = MLAT * coslat;
    double hdg = f->hdg_ok ? f->hdg : (raw->have_crs && isfinite(raw->crs) ? wrap360(raw->crs) : 0.0);
    double sh = sin(hdg * D2R), ch = cos(hdg * D2R);
    double v = 0.5 * (f->spd + raw->spd);
    double px = v * dts * sh, py = v * dts * ch;                 /* dự đoán (m, E/N) so với đầu ra trước */
    double rx = (raw->lon - f->lon) * mlon, ry = (raw->lat - f->lat) * MLAT;
    double dx = rx - px, dy = ry - py;
    double s = dx * sh + dy * ch;                                /* dọc */
    double c = dx * ch - dy * sh;                                /* ngang (phải dương) */
    int moving = raw->spd >= GPSF_MOVING_MPS;

    if (sqrt(dx * dx + dy * dy) > GPSF_DISAGREE_M) {
        if (!f->dis_t0) f->dis_t0 = now;
        if (now - f->dis_t0 >= GPSF_PERSIST_MS) { pass(f, now, raw, out); return GPSF_RESET; }
        s = 0.0; c = 0.0;                                         /* bỏ qua: giữ dự đoán */
        fl |= GPSF_REJ_FWD;
    } else {
        f->dis_t0 = 0;
        /* dọc */
        double bthr = 0.5 * raw->spd * dts; if (bthr < GPSF_BACK_MIN_M) bthr = GPSF_BACK_MIN_M;
        int bad = 0;
        if (moving && s < -bthr) { bad = 1; fl |= GPSF_REJ_BACK; }
        else if (s > GPSF_FWD_MAX_M) { bad = 1; fl |= GPSF_REJ_FWD; }
        if (bad) {
            if (!f->along_t0) f->along_t0 = now;
            if (now - f->along_t0 >= GPSF_PERSIST_MS) { fl |= GPSF_SNAP; fl &= ~(GPSF_REJ_BACK | GPSF_REJ_FWD); f->along_t0 = 0; }
            else s = 0.0;
        } else { f->along_t0 = 0; s *= GPSF_ALPHA; }
        /* ngang */
        if (fabs(c) > GPSF_LAT_JUMP_M) {
            int sg = c > 0 ? 1 : -1;
            int first = 0;
            if (!f->lat_t0 || f->lat_sign != sg) { f->lat_t0 = now; f->lat_sign = sg; first = 1; }
            if (now - f->lat_t0 >= GPSF_PERSIST_MS) { fl |= GPSF_SNAP; f->lat_t0 = 0; f->lat_sign = 0; }
            else {
                double lim = GPSF_LAT_RATE_MPS * dts;
                fl |= GPSF_LAT_LIMIT;
                if (first) c = 0.0;                              /* 1 fix đơn lẻ: không xê dịch */
                else if (fabs(c) > lim) c = c > 0 ? lim : -lim;
            }
        } else { f->lat_t0 = 0; f->lat_sign = 0; c *= GPSF_ALPHA; }
    }

    double ox = px + s * sh + c * ch;
    double oy = py + s * ch - c * sh;
    double nlat = f->lat + oy / MLAT, nlon = f->lon + ox / mlon;

    /* heading */
    double nh = hdg; int nh_ok = f->hdg_ok;
    if (raw->have_crs && isfinite(raw->crs)) {
        double rc = wrap360(raw->crs);
        if (!f->hdg_ok) { nh = rc; nh_ok = 1; }
        else {
            double diff = wrap180(rc - f->hdg);
            if (fabs(diff) > GPSF_HDG_JUMP_DEG && moving) {
                double moved = sqrt(ox * ox + oy * oy);
                int confirm = 0;
                if (moved >= 3.0) {
                    double tb = wrap360(atan2(ox, oy) / D2R);
                    confirm = fabs(wrap180(rc - tb)) <= GPSF_HDG_JUMP_DEG;
                }
                if (!f->hdg_t0) f->hdg_t0 = now;
                if (confirm || now - f->hdg_t0 >= GPSF_PERSIST_MS) { nh = rc; f->hdg_t0 = 0; }
                else { nh = f->hdg; fl |= GPSF_HDG_HOLD; }
            } else {
                f->hdg_t0 = 0;
                nh = wrap360(f->hdg + GPSF_HDG_ALPHA * diff);
            }
        }
    }

    f->lat = nlat; f->lon = nlon; f->hdg = nh; f->hdg_ok = nh_ok; f->spd = raw->spd; f->t_ms = now; f->have = 1;
    *out = *raw;
    out->lat = nlat; out->lon = nlon;
    if (nh_ok) out->crs = nh;
    return fl;
}
