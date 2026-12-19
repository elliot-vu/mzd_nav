/* Host test of the evdev translator: fake input_event structs fed through a pipe, exactly as read() would deliver them. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../evdev.h"

static int fails;
#define CK(c, m) do { if (!(c)) { fails++; printf("FAIL: %s\n", m); } } while (0)

static void feed(int wfd, unsigned type, unsigned code, int value)
{
    iu_ev_t e; memset(&e, 0, sizeof e); e.sec = 1; e.type = (unsigned short)type; e.code = (unsigned short)code; e.value = value;
    (void)!write(wfd, &e, sizeof e);
}

int main(void)
{
    int p[2], i, n;
    iu_q_t q; char js[256];
    iu_ev_t e;
    const char *o[4];
    memset(&q, 0, sizeof q);
    CK(sizeof(iu_ev_t) == (size_t)IU_EV_SIZE || sizeof(long) == 8, "event size matches kernel layout");
    if (pipe(p)) return 2;
    feed(p[1], 0, 0, 0);             /* SYN: ignored */
    feed(p[1], 2, 8, 1);             /* wheel right */
    feed(p[1], 2, 8, -1);            /* wheel left */
    feed(p[1], 1, 28, 1);            /* enter press */
    feed(p[1], 1, 28, 0);            /* enter release: ignored */
    feed(p[1], 1, 28, 2);            /* enter autorepeat: ignored */
    feed(p[1], 1, 1, 1);             /* back */
    feed(p[1], 2, 7, 2);             /* dial +2 -> next next */
    feed(p[1], 1, 106, 1); feed(p[1], 1, 106, 2); feed(p[1], 1, 106, 0);   /* key right: press + repeat (rotate) */
    feed(p[1], 1, 999, 1);           /* unknown key */
    close(p[1]);
    while (read(p[0], &e, sizeof e) == (ssize_t)sizeof e) {
        n = iu_ev_translate(&e, o);
        for (i = 0; i < n; i++) iu_q_push(&q, o[i]);
    }
    iu_q_json(&q, 0, js, sizeof js);
    CK(!strcmp(js, "{\"seq\":8,\"ev\":[\"next\",\"prev\",\"select\",\"back\",\"next\",\"next\",\"next\",\"next\"]}"), js);
    iu_q_json(&q, 6, js, sizeof js);
    CK(!strcmp(js, "{\"seq\":8,\"ev\":[\"next\",\"next\"]}"), js);          /* only newer than since, no repeats */
    iu_q_json(&q, 8, js, sizeof js);
    CK(!strcmp(js, "{\"seq\":8,\"ev\":[]}"), js);
    for (i = 0; i < 50; i++) iu_q_push(&q, "next");
    iu_q_json(&q, 8, js, sizeof js);
    CK(strstr(js, "\"seq\":58") && strlen(js) > 100, "ring keeps the last 32 when the page lags");
    iu_q_json(&q, 9999, js, sizeof js);
    CK(strstr(js, "\"ev\":[]"), "since from the future (helper restart) -> empty, seq resyncs");
    {
        /* The car reports every commander notch on TWO event nodes (ids 2 and 4 in the real input-probe.log), press then
           release on each, in varying order. Exactly one action per notch must come out, whatever the interleaving. */
        static const struct { int dev; unsigned code; int value; unsigned long at; } S[] = {
            { 2, 50, 1, 1000 }, { 4, 50, 1, 1001 }, { 2, 50, 0, 1002 }, { 4, 50, 0, 1003 },   /* notch 1: dev 2 first */
            { 4, 50, 1, 1300 }, { 2, 50, 1, 1300 }, { 4, 50, 0, 1301 }, { 2, 50, 0, 1302 },   /* notch 2: mirror first (same ms) */
            { 2, 50, 1, 1340 }, { 2, 50, 0, 1341 }, { 4, 50, 1, 1342 }, { 4, 50, 0, 1343 },   /* fast turn, 40 ms apart */
            { 4, 50, 1, 1380 }, { 2, 50, 1, 1381 }, { 2, 50, 0, 1382 }, { 4, 50, 0, 1383 },
            { 2, 50, 1, 1420 }, { 4, 50, 1, 1421 }, { 2, 50, 0, 1421 }, { 4, 50, 0, 1422 },
            { 4, 49, 1, 3000 }, { 2, 49, 1, 3001 }, { 4, 49, 0, 3002 }, { 2, 49, 0, 3003 },   /* after a pause the mirror leads: prev */
            { 4, 330, 1, 3004 }, { 4, 330, 0, 3005 },                                         /* BTN_TOUCH: unmapped, never an owner */
            { 2, 28, 1, 3200 }, { 4, 28, 1, 3201 }, { 2, 28, 0, 3300 }, { 4, 28, 0, 3301 },   /* press: select */
            { 4, 14, 1, 5000 }, { 2, 14, 1, 5002 }, { 4, 14, 0, 5100 }, { 2, 14, 0, 5101 }    /* back */
        };
        iu_own_t own; iu_q_t q2; unsigned k;
        memset(&own, 0, sizeof own); memset(&q2, 0, sizeof q2);
        for (k = 0; k < sizeof S / sizeof S[0]; k++) {
            memset(&e, 0, sizeof e); e.type = 1; e.code = (unsigned short)S[k].code; e.value = S[k].value;
            n = iu_ev_translate(&e, o);
            if (n > 0 && !iu_own_accept(&own, S[k].dev, S[k].at)) continue;
            for (i = 0; i < n; i++) iu_q_push(&q2, o[i]);
        }
        iu_q_json(&q2, 0, js, sizeof js);
        CK(!strcmp(js, "{\"seq\":8,\"ev\":[\"next\",\"next\",\"next\",\"next\",\"next\",\"prev\",\"select\",\"back\"]}"), js);

        /* owner rules */
        memset(&own, 0, sizeof own);
        CK(iu_own_accept(&own, 7, 100) == 1, "first device becomes the owner");
        CK(iu_own_accept(&own, 9, 150) == 0, "another device is dropped while the owner is active");
        CK(iu_own_accept(&own, 7, 400) == 1, "the owner keeps being accepted");
        CK(iu_own_accept(&own, 9, 899) == 0, "still dropped 499 ms after the owner's last action");
        CK(iu_own_accept(&own, 9, 900) == 1, "taken over once the owner was quiet for IU_OWN_MS");
        CK(iu_own_accept(&own, 7, 950) == 0, "and the old owner is now the duplicate");
        iu_own_gone(&own, 7);
        CK(iu_own_accept(&own, 7, 960) == 0, "a non-owner vanishing changes nothing");
        iu_own_gone(&own, 9);
        CK(iu_own_accept(&own, 7, 961) == 1, "owner vanished -> lock released at once");
        /* 20 notches 30 ms apart on both nodes: none lost, none doubled */
        memset(&own, 0, sizeof own); n = 0;
        for (k = 0; k < 20; k++) {
            n += iu_own_accept(&own, (k & 1) ? 2 : 4, 10000 + k * 30);
            n += iu_own_accept(&own, (k & 1) ? 4 : 2, 10000 + k * 30 + 1);
        }
        CK(n == 20, "fast turn: exactly one action per notch");
    }
    {   /* grab policy: key device yes, touchscreen / non-key / unmapped no */
        unsigned char ev[8], key[96];
        memset(ev, 0, sizeof ev); memset(key, 0, sizeof key);
        ev[0] |= 1 << 1;                                   /* EV_KEY */
        key[50 / 8] |= 1 << (50 % 8);                      /* KEY 50 = next */
        CK(iu_grab_wanted(ev, sizeof ev, key, sizeof key) == 1, "commander key device is grabbed");
        CK(iu_grab_skip(ev, sizeof ev, key, sizeof key) == NULL, "no skip reason when grabbed");
        ev[0] |= 1 << 3;                                   /* + EV_ABS */
        CK(iu_grab_wanted(ev, sizeof ev, key, sizeof key) == 0, "device with EV_ABS (touchscreen) is never grabbed");
        CK(!strcmp(iu_grab_skip(ev, sizeof ev, key, sizeof key), "has-ev-abs"), "abs reason");
        ev[0] &= (unsigned char)~(1 << 3);
        memset(key, 0, sizeof key); key[30 / 8] |= 1 << (30 % 8);   /* KEY_A only: not a mapped code */
        CK(iu_grab_wanted(ev, sizeof ev, key, sizeof key) == 0, "key device without any mapped code is not grabbed");
        CK(!strcmp(iu_grab_skip(ev, sizeof ev, key, sizeof key), "no-mapped-key"), "unmapped reason");
        ev[0] = 0;
        CK(iu_grab_wanted(ev, sizeof ev, key, sizeof key) == 0, "no EV_KEY: not grabbed");
        CK(iu_grab_wanted(NULL, 0, NULL, 0) == 0, "empty bitmaps: not grabbed");
        memset(key, 0, sizeof key); key[0x110 / 8] |= 1 << (0x110 % 8); ev[0] = 1 << 1;
        CK(iu_grab_wanted(ev, sizeof ev, key, 0x110 / 8) == 0, "bitmap too short for the code: not grabbed");
        CK(iu_grab_wanted(ev, sizeof ev, key, sizeof key) == 1, "spare mapped code (BTN_LEFT) counts");
        CK(iu_key_mapped(28) == 1 && iu_key_mapped(30) == 0, "iu_key_mapped");
    }
    printf(fails ? "evdev_test: %d FAIL\n" : "evdev_test: all ok\n", fails);
    return fails ? 1 : 0;
}
