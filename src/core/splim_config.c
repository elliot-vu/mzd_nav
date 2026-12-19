/* splim_config.c — xem splim_config.h. Logic lấy nguyên từ ctl/splimctl.c cũ. */
#define _GNU_SOURCE
#include "splim_config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *SOURCES[SPLIM_NSOURCES] = { "waze", "vietmap", "hkt" };

const char *splim_source_name(int idx){
    if (idx < 0 || idx >= SPLIM_NSOURCES) idx = 0;
    return SOURCES[idx];
}

/* lanes: 0 off, 1 on; giá trị lạ (kể cả 2 = demo cũ đã bỏ) -> 1 */
static int lanes_val(int v){ return (v == 0) ? 0 : 1; }
/* autostreet: 0 off, 1 Settings (registry), 2 HUD direct (VBS); file cũ giữ 1 = Settings; giá trị lạ dương -> 1, âm -> 0 */
static int autostreet_val(int v){ return (v >= 0 && v <= 2) ? v : (v > 0 ? 1 : 0); }

int splim_config_read(const char *path, SplimConfig *cfg){
    cfg->enabled = 1; cfg->source = 0; cfg->lanes = 1; cfg->autostreet = 0;            /* mặc định: bật, nguồn waze */
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "enabled=", 8)) cfg->enabled = atoi(line + 8) ? 1 : 0;
        else if (!strncmp(line, "lanes=", 6)) cfg->lanes = lanes_val(atoi(line + 6));
        else if (!strncmp(line, "autostreet=", 11)) cfg->autostreet = autostreet_val(atoi(line + 11));
        else if (!strncmp(line, "source=", 7)) {
            char *v = line + 7; v[strcspn(v, "\r\n")] = 0;
            for (int i = 0; i < SPLIM_NSOURCES; i++)
                if (!strcmp(v, SOURCES[i])) { cfg->source = i; break; }
        }
    }
    fclose(f);
    return 1;
}

int splim_config_write(const char *path, const SplimConfig *cfg){
    char tmp[1100];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    int ok = fprintf(f, "enabled=%d\nsource=%s\nlanes=%d\nautostreet=%d\n", cfg->enabled ? 1 : 0,
                     splim_source_name(cfg->source), cfg->lanes, autostreet_val(cfg->autostreet)) > 0;
    if (fflush(f) != 0) ok = 0;
    if (ok && fsync(fileno(f)) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    if (!ok || rename(tmp, path) != 0){ unlink(tmp); return -1; }
    return 0;
}

/* lấy giá trị tham số key trong query; trả 1 nếu có */
static int get_param(const char *qs, const char *key, char *out, int outsz) {
    size_t klen = strlen(key);
    const char *p = qs;
    while (p && *p) {
        if (!strncmp(p, key, klen) && p[klen] == '=') {
            const char *v = p + klen + 1;
            int i = 0;
            while (*v && *v != '&' && *v != ' ' && i < outsz - 1) out[i++] = *v++;
            out[i] = 0;
            return 1;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return 0;
}

int splim_config_apply_query(const char *reqline, SplimConfig *cfg){
    const char *q = strchr(reqline, '?');
    if (!q) return 0;
    q++;
    char v[64];
    if (get_param(q, "enabled", v, sizeof v))  cfg->enabled = atoi(v) ? 1 : 0;
    if (get_param(q, "toggle", v, sizeof v))   cfg->enabled = !cfg->enabled;
    if (get_param(q, "lanes", v, sizeof v))    cfg->lanes = lanes_val(atoi(v));
    if (get_param(q, "lanes_toggle", v, sizeof v)) cfg->lanes = (cfg->lanes + 1) % 2;
    if (get_param(q, "autostreet", v, sizeof v)) cfg->autostreet = autostreet_val(atoi(v));
    if (get_param(q, "autostreet_toggle", v, sizeof v)) cfg->autostreet = (autostreet_val(cfg->autostreet) + 1) % 3;
    if (get_param(q, "source", v, sizeof v)) {
        if (!strcmp(v, "cycle")) cfg->source = (cfg->source + 1) % SPLIM_NSOURCES;
        else for (int i = 0; i < SPLIM_NSOURCES; i++)
                 if (!strcmp(v, SOURCES[i])) { cfg->source = i; break; }
    }
    return 1;
}
