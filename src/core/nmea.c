/* nmea.c — xem nmea.h. Tách từ splimd.c cũ. */
#include "nmea.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ddmm.mmmm -> độ thập phân */
static double nmea_deg(const char *f){
    if (!*f) return NAN;
    double v = atof(f);
    int d = (int)(v / 100.0);
    double m = v - d*100.0;
    return d + m/60.0;
}

int nmea_parse_rmc(char *line, GpsFix *out){
    if (strncmp(line,"$GPRMC",6) && strncmp(line,"$GNRMC",6)) return 0;
    char *f[16]; int nf=0;
    for (char *p=line; nf<16; ){
        f[nf++]=p;
        char *c=strchr(p,','); if(!c){ break; } *c=0; p=c+1;
    }
    if (nf < 9) return 0;
    if (f[2][0] != 'A') return 0;                 /* status */
    double la=nmea_deg(f[3]), lo=nmea_deg(f[5]);
    if (isnan(la)||isnan(lo)) return 0;
    if (f[4][0]=='S') la=-la;
    if (f[6][0]=='W') lo=-lo;
    out->lat=la; out->lon=lo;
    out->spd = (*f[7]) ? atof(f[7])*0.514444 : 0.0;   /* knots -> m/s */
    if (*f[8]){ out->crs=atof(f[8]); out->have_crs=1; } else { out->crs=0; out->have_crs=0; }
    return 1;
}
