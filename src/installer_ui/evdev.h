/* evdev -> installer page keys (prev/next/select/back). Header-only, pure (no I/O): unit-tested by test/evdev_test.c.
 * The kernel layout of struct input_event is { timeval (2 x native long), u16 type, u16 code, s32 value }. Read-only:
 * the device is NEVER grabbed (EVIOCGRAB), so the Mazda system keeps getting every event.
 * CONFIRMED on the car (input-probe.log, CMU150 74.00.324A): the commander arrives as EV_KEY 50 (M) = turn right/next,
 * 49 (N) = turn left/prev, 28 (ENTER) = press/select, 14 (BACKSPACE) = back; every notch is value 1 then 0. The other
 * codes in the tables are untested spares (USB keyboard, other firmware). The same physical event is reported by TWO
 * event nodes (the virtual device and its "filtered-*" mirror, in varying order): see iu_own_t below. */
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
    { 49, "prev" }, { 50, "next" }, { 28, "select" }, { 14, "back" },                           /* confirmed: N, M, ENTER, BACKSPACE */
    { 105, "prev" }, { 103, "prev" }, { 0x2c4, "prev" }, { 0x2c2, "prev" },                     /* spares: LEFT, UP, ... */
    { 106, "next" }, { 108, "next" }, { 0x2c3, "next" }, { 0x2c1, "next" },                     /* spares: RIGHT, DOWN, ... */
    { 96, "select" }, { 352, "select" }, { 353, "select" }, { 0x110, "select" }, { 0x100, "select" }, /* spares: KPENTER, OK, SELECT, BTN_LEFT, BTN_0 */
    { 1, "back" }, { 158, "back" }, { 0x16a, "back" },                                          /* spares: ESC, BACK, ... */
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

/* Duplicate suppression between event nodes that mirror each other. Exactly one device "owns" the input at a time:
 * the first device that produces a mapped action. Actions of any other device are dropped while the owner is alive
 * (it produced an action less than IU_OWN_MS ago); once the owner has been quiet that long, the next device to
 * produce an action takes over (so the mirror arriving FIRST for a notch wins it, and its twin is dropped; a
 * different real device also works after a short pause). A vanished owner releases the lock at once.
 * dev = any stable id of the device (not reused while it is open), now_ms = monotonic milliseconds. */
#define IU_OWN_MS 500
typedef struct { int has; int dev; unsigned long at; } iu_own_t;
/* Call once per event that translated to >= 1 action; returns 1 when its actions must be queued, 0 to drop them. */
static inline int iu_own_accept(iu_own_t *o, int dev, unsigned long now_ms)
{
    if (o->has && o->dev != dev) {
        unsigned long d = now_ms >= o->at ? now_ms - o->at : o->at - now_ms;
        if (d < IU_OWN_MS) return 0;
    }
    o->has = 1; o->dev = dev; o->at = now_ms;
    return 1;
}
static inline void iu_own_gone(iu_own_t *o, int dev) { if (o->has && o->dev == dev) o->has = 0; }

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
