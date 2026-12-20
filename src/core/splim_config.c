/* splim_config.c — xem splim_config.h. Logic lấy nguyên từ ctl/splimctl.c cũ. */
#define _GNU_SOURCE
#include "splim_config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *SOURCES[SPLIM_NSOURCES] = { "waze", "hkt" };

const char *splim_source_name(int idx){
    if (idx < 0 || idx >= SPLIM_NSOURCES) idx = SPLIM_SRC_HKT;   /* lạ -> mặc định hkt */
    return SOURCES[idx];
}

/* autostreet: 0 off, 1 Settings (registry), 2 HUD direct (VBS); file cũ giữ 1 = Settings; giá trị lạ dương -> 1, âm -> 0 */
static int autostreet_val(int v){ return (v >= 0 && v <= 2) ? v : (v > 0 ? 1 : 0); }

int splim_config_read(const char *path, SplimConfig *cfg){
    cfg->source = SPLIM_SRC_HKT; cfg->fallback = 1; cfg->autostreet = 0;   /* mặc định: nguồn hkt, fallback bật */
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    int has_fb = 0, legacy_off = 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "enabled=", 8)) legacy_off = atoi(line + 8) ? 0 : 1;   /* khoá cũ: chỉ để di cư */
        else if (!strncmp(line, "fallback=", 9)) { cfg->fallback = atoi(line + 9) ? 1 : 0; has_fb = 1; }
        else if (!strncmp(line, "autostreet=", 11)) cfg->autostreet = autostreet_val(atoi(line + 11));
        else if (!strncmp(line, "source=", 7)) {
            char *v = line + 7; v[strcspn(v, "\r\n")] = 0;
            if (!strcmp(v, "vietmap")) cfg->source = SPLIM_SRC_HKT;   /* legacy source=vietmap -> hkt */
            else for (int i = 0; i < SPLIM_NSOURCES; i++)
                if (!strcmp(v, SOURCES[i])) { cfg->source = i; break; }
        }
    }
    fclose(f);
    if (legacy_off && !has_fb) cfg->fallback = 0;   /* di cư: enabled=0 cũ (tắt tốc độ bản đồ) -> fallback=0; khoá fallback tường minh luôn thắng */
    return 1;
}

int splim_config_write(const char *path, const SplimConfig *cfg){
    char tmp[1100];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    FILE *f = fopen(tmp, "w");
    if (!f) return -1;
    int ok = fprintf(f, "source=%s\nfallback=%d\nautostreet=%d\n",
                     splim_source_name(cfg->source), cfg->fallback ? 1 : 0, autostreet_val(cfg->autostreet)) > 0;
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
    if (get_param(q, "fallback", v, sizeof v)) cfg->fallback = atoi(v) ? 1 : 0;
    if (get_param(q, "fallback_toggle", v, sizeof v)) cfg->fallback = !cfg->fallback;
    if (get_param(q, "autostreet", v, sizeof v)) cfg->autostreet = autostreet_val(atoi(v));
    if (get_param(q, "autostreet_toggle", v, sizeof v)) cfg->autostreet = (autostreet_val(cfg->autostreet) + 1) % 3;
    if (get_param(q, "source", v, sizeof v)) {
        if (!strcmp(v, "cycle")) cfg->source = (cfg->source + 1) % SPLIM_NSOURCES;
        else for (int i = 0; i < SPLIM_NSOURCES; i++)
                 if (!strcmp(v, SOURCES[i])) { cfg->source = i; break; }
    }
    return 1;
}
