/* evdev -> installer page keys (prev/next/select/back). Header-only, pure (no I/O): unit-tested by test/evdev_test.c.
 * The kernel layout of struct input_event is { timeval (2 x native long), u16 type, u16 code, s32 value }. Read-only:
 * the device is NEVER grabbed (EVIOCGRAB), so the Mazda system keeps getting every event.
 * THE CODES BELOW ARE A GUESS until a real car run of input-probe.log confirms them (see CLAUDE.md): edit the tables only. */
#ifndef IU_EVDEV_H
#define IU_EVDEV_H
#include <stddef.h>
#include <stdio.h>

typedef struct { long sec, usec; unsigned short type, code; int value; } iu_ev_t;
#define IU_EV_SIZE ((int)(2 * sizeof(long) + 8))   /* 16 on ARMv7, 24 on 64-bit hosts */

#define IU_EV_KEY 1
#define IU_EV_REL 2

typedef struct { unsigned short code; const char *act; } iu_keymap_t;
/* KEY codes (value 1 = press; auto-repeat value 2 is used only for the two rotate actions) */
static const iu_keymap_t IU_KEYS[] = {
    { 105, "prev" }, { 103, "prev" }, { 49, "prev" }, { 0x2c4, "prev" }, { 0x2c2, "prev" },     /* LEFT, UP, N, KEY_SCROLLUP? , dial ccw */
    { 106, "next" }, { 108, "next" }, { 50, "next" }, { 0x2c3, "next" }, { 0x2c1, "next" },     /* RIGHT, DOWN, M, ..., dial cw */
    { 28, "select" }, { 96, "select" }, { 352, "select" }, { 353, "select" }, { 0x110, "select" }, { 0x100, "select" }, /* ENTER, KPENTER, OK, SELECT, BTN_LEFT, BTN_0 */
    { 1, "back" }, { 158, "back" }, { 14, "back" }, { 0x16a, "back" },                          /* ESC, BACK, BACKSPACE, BTN_BACK-ish */
};
/* REL axes: positive = next, negative = prev (REL_HWHEEL 6, REL_DIAL 7, REL_WHEEL 8) */
static const unsigned short IU_RELS[] = { 6, 7, 8 };

/* Translate one event; returns the number of actions (0..3) written to out[] (static strings). */
static inline int iu_ev_translate(const iu_ev_t *e, const char **out)
{
    size_t i;
    int n = 0, v;
    if (e->type == IU_EV_KEY) {
        for (i = 0; i < sizeof IU_KEYS / sizeof IU_KEYS[0]; i++) {
            if (IU_KEYS[i].code != e->code) continue;
            {
                int rot = IU_KEYS[i].act[0] == 'p' || IU_KEYS[i].act[0] == 'n';
                if (e->value == 1 || (rot && e->value == 2)) out[n++] = IU_KEYS[i].act;
            }
            break;
        }
    } else if (e->type == IU_EV_REL) {
        for (i = 0; i < sizeof IU_RELS / sizeof IU_RELS[0]; i++) {
            if (IU_RELS[i] != e->code) continue;
            v = e->value;
            while (v != 0 && n < 3) { out[n++] = v > 0 ? "next" : "prev"; v += v > 0 ? -1 : 1; }
            break;
        }
    }
    return n;
}

/* Ring of translated actions with increasing sequence numbers (page applies each exactly once). */
#define IU_RING 32
typedef struct { unsigned long seq; const char *ring[IU_RING]; } iu_q_t;
static inline void iu_q_push(iu_q_t *q, const char *a) { q->ring[q->seq % IU_RING] = a; q->seq++; }
/* Actions with sequence > since, oldest first, as a JSON body {"seq":N,"ev":[...]}; returns length (never > cap-1). */
static inline int iu_q_json(const iu_q_t *q, unsigned long since, char *buf, size_t cap)
{
    unsigned long s, from = since;
    int n;
    if (from > q->seq) from = q->seq;                       /* helper restarted: the page resyncs */
    if (q->seq - from > IU_RING) from = q->seq - IU_RING;   /* older ones were overwritten */
    n = snprintf(buf, cap, "{\"seq\":%lu,\"ev\":[", q->seq);
    for (s = from; s < q->seq && n > 0 && (size_t)n + 16 < cap; s++)
        n += snprintf(buf + n, cap - (size_t)n, "%s\"%s\"", s == from ? "" : ",", q->ring[s % IU_RING]);
    if (n > 0 && (size_t)n + 3 < cap) n += snprintf(buf + n, cap - (size_t)n, "]}");
    return n;
}
#endif
