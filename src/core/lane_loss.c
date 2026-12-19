/* lane_loss: xem lane_loss.h. */
#include "lane_loss.h"
#include "lane_log.h"
#include <stdio.h>
#include <string.h>

void lane_loss_init(LaneLoss *l, const char *path)
{
    if (!l) return;
    memset(l, 0, sizeof *l);
    snprintf(l->path, sizeof l->path, "%s", path ? path : LANE_LOSS_PATH_DEFAULT);
}

int lane_loss_format(char *out, size_t cap, const LaneLossRec *r)
{
    static const char *const rn[] = { "none", "ok", "hold" };
    if (!out || cap == 0) return 0;
    out[0] = 0;
    if (!r) return 0;
    int res = (r->res >= 0 && r->res <= 2) ? r->res : 0;
    int n = snprintf(out, cap,
        "F ms=%ld raw=%.7f,%.7f spd=%.2f crs=%.1f flt=%.7f,%.7f fcrs=%.1f fl=%02x trust=%d mway=%u res=%s node=%d dist=%d\n",
        r->t_ms, r->lat, r->lon, r->spd, r->crs, r->flat, r->flon, r->fcrs, r->fflags,
        r->trust ? 1 : 0, r->mway, rn[res], r->node, r->dist);
    if (n < 0) { out[0] = 0; return 0; }
    if ((size_t)n >= cap) n = (int)cap - 1;
    return n;
}

void lane_loss_push(LaneLoss *l, long epoch, const LaneLossRec *r)
{
    if (!l || !r) return;
    l->ring[l->head] = *r;
    l->head = (l->head + 1) % LANE_LOSS_RING;
    if (l->n < LANE_LOSS_RING) l->n++;
    if (!l->active) return;
    char b[320];
    lane_loss_format(b, sizeof b, r);
    lane_log_append_ts(l->path, b, LANE_LOSS_ROTATE);
    if (r->res == LL_RES_OK && r->t_ms > l->t_start) {
        snprintf(b, sizeof b, "REACQ t=%ld ms=%ld node=%d\n", epoch, r->t_ms, r->node);
        lane_log_append_ts(l->path, b, LANE_LOSS_ROTATE);
        l->active = 0;
    } else if (r->t_ms - l->t_start > LANE_LOSS_TAIL_MS) {
        snprintf(b, sizeof b, "END t=%ld ms=%ld\n", epoch, r->t_ms);
        lane_log_append_ts(l->path, b, LANE_LOSS_ROTATE);
        l->active = 0;
    }
}

void lane_loss_event(LaneLoss *l, long epoch, const char *reason, int node, unsigned way)
{
    if (!l || l->active || l->n == 0) return;
    char buf[LANE_LOSS_RING * 320 + 256];
    size_t o = 0;
    int last = (l->head + LANE_LOSS_RING - 1) % LANE_LOSS_RING;
    int k = snprintf(buf, sizeof buf, "EVENT t=%ld ms=%ld reason=%s node=%d way=%u\n",
                     epoch, l->ring[last].t_ms, reason ? reason : "?", node, way);
    if (k < 0) return;
    o = (size_t)k;
    for (int i = 0; i < l->n; i++) {
        int idx = (l->head + LANE_LOSS_RING - l->n + i) % LANE_LOSS_RING;
        if (o + 330 > sizeof buf) break;
        o += (size_t)lane_loss_format(buf + o, sizeof buf - o, &l->ring[idx]);
    }
    lane_log_append_ts(l->path, buf, LANE_LOSS_ROTATE);
    l->active = 1;
    l->t_start = l->ring[last].t_ms;
}
