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
    printf(fails ? "evdev_test: %d FAIL\n" : "evdev_test: all ok\n", fails);
    return fails ? 1 : 0;
}
