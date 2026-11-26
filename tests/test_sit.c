#include <assert.h>
#include <stddef.h>
#include <stdio.h>

#include "dash_sit.h"

static int feed(dash_ld2402_t *rx, const char *bytes, uint64_t now_ms)
{
    int cm = -1;
    for (; *bytes; ++bytes) {
        int report = dash_ld2402_feed(rx, (uint8_t)*bytes, now_ms);
        if (report >= 0) cm = report;
    }
    return cm;
}

static void test_receiver(void)
{
    dash_ld2402_t rx;
    dash_ld2402_start(&rx, 0);
    assert(dash_ld2402_baud(&rx) == 115200);
    assert(feed(&rx, "\xff\xfe\nOFF\r\nOFF\r\n", 400) == -1);
    assert(feed(&rx, "distance:", 500) == -1);
    assert(feed(&rx, "120\r", 600) == -1);
    assert(feed(&rx, "\n", 601) == 120);
    assert(feed(&rx, "distance:0\r\ndistance:1001\nOFFx\r\n", 750) == -1);
    assert(feed(&rx, "0000000000000000000000000000000000000000OFF\n", 800) == -1);
    assert(feed(&rx, "OFF\r\n", 950) == 0);
    assert(!dash_ld2402_poll(&rx, 3949));
    assert(dash_ld2402_poll(&rx, 3950));
    assert(dash_ld2402_baud(&rx) == 115200 && !rx.locked);

    assert(feed(&rx, "OF", 4000) == -1);
    assert(!dash_ld2402_poll(&rx, 5949));
    assert(dash_ld2402_poll(&rx, 5950));
    assert(dash_ld2402_baud(&rx) == 921600);
    assert(feed(&rx, "F\r\nOFF\r\nOFF\r\n", 6000) == -1); /* a partial line cannot cross rates */
    assert(feed(&rx, "wrong\r\nOFF\r\nOFF\r\n", 6400) == -1);
    assert(feed(&rx, "distance: 1000\r\n", 6565) == 1000);
    assert(feed(&rx, "distance:-1\n\x80\n", 9000) == -1);
    assert(dash_ld2402_poll(&rx, 9565)); /* malformed data does not refresh the link */
    assert(dash_ld2402_baud(&rx) == 115200 && !rx.locked);
    assert(dash_ld2402_poll(&rx, 11565) && dash_ld2402_baud(&rx) == 921600);
    assert(dash_ld2402_poll(&rx, 13565) && dash_ld2402_baud(&rx) == 115200);
    assert(feed(&rx, "OFF\r\nOFF\r\nOFF\r\n", 13730) == 0);
}

/* Advance with regular reports and also sample exactly at the requested boundary. */
static void report_until(dash_sit_t *seat, uint64_t ms, unsigned cm)
{
    for (uint64_t t = seat->last_ms + 1000; t < ms; t += 1000) {
        dash_sit_report(seat, t, cm, DASH_SIT_RANGE_CM);
    }
    dash_sit_report(seat, ms, cm, DASH_SIT_RANGE_CM);
}

static void test_arrival(void)
{
    dash_sit_t seat = {0};
    assert(dash_sit_hold_cm(DASH_SIT_RANGE_CM) == 160);
    report_until(&seat, 0, 150);
    assert(seat.phase == DASH_SIT_IDLE); /* a stay starts inside the range itself */
    report_until(&seat, 1000, 120);
    assert(seat.phase == DASH_SIT_ENTERING && dash_sit_elapsed(&seat) == 0);
    report_until(&seat, 3000, 150); /* drifting within the hold distance keeps the arrival */
    assert(seat.phase == DASH_SIT_ENTERING);
    report_until(&seat, 3500, 161);
    assert(seat.phase == DASH_SIT_IDLE); /* passer-by */

    report_until(&seat, 4000, 80);
    report_until(&seat, 4000 + DASH_SIT_ENTER_MS - 1, 80);
    assert(seat.phase == DASH_SIT_ENTERING);
    report_until(&seat, 4000 + DASH_SIT_ENTER_MS, 140);
    assert(seat.phase == DASH_SIT_PRESENT && dash_sit_elapsed(&seat) == DASH_SIT_ENTER_MS);

    dash_sit_t silent = {0};
    report_until(&silent, 0, 80);
    dash_sit_poll(&silent, DASH_SIT_STALE_MS - 1);
    assert(silent.phase == DASH_SIT_ENTERING);
    dash_sit_poll(&silent, DASH_SIT_STALE_MS); /* an arrival needs unbroken readings */
    assert(silent.phase == DASH_SIT_IDLE);
}

static void test_short_absence_and_break(void)
{
    dash_sit_t seat = {0};
    report_until(&seat, 0, 80);
    report_until(&seat, 600000, 80);
    assert(seat.phase == DASH_SIT_PRESENT && dash_sit_elapsed(&seat) == 600000);

    report_until(&seat, 600000 + DASH_SIT_MISS_GRACE_MS - 1000, 200);
    assert(seat.phase == DASH_SIT_PRESENT && dash_sit_elapsed(&seat) == 600000);
    report_until(&seat, 600000 + DASH_SIT_MISS_GRACE_MS, 0);
    assert(seat.phase == DASH_SIT_AWAY && dash_sit_elapsed(&seat) == 600000);
    report_until(&seat, 625000, 200);
    assert(seat.phase == DASH_SIT_AWAY && dash_sit_elapsed(&seat) == 600000);
    assert(!dash_sit_take(&seat, 625000));
    report_until(&seat, 626000, 100); /* back within a minute: the gap counts as sitting */
    assert(seat.phase == DASH_SIT_PRESENT && dash_sit_elapsed(&seat) == 626000);

    report_until(&seat, 626000 + DASH_SIT_LEAVE_MS - 1, 0);
    assert(seat.phase == DASH_SIT_AWAY && dash_sit_elapsed(&seat) == 626000);
    report_until(&seat, 626000 + DASH_SIT_LEAVE_MS, 0); /* a real break */
    assert(seat.phase == DASH_SIT_IDLE && dash_sit_elapsed(&seat) == 0);
    report_until(&seat, 626000 + DASH_SIT_LEAVE_MS + 1000, 100);
    assert(seat.phase == DASH_SIT_ENTERING && dash_sit_elapsed(&seat) == 0);
}

static void test_link_loss(void)
{
    dash_sit_t seat = {0};
    report_until(&seat, 0, 80);
    report_until(&seat, 300000, 80);
    assert(dash_sit_fresh(&seat, 300000 + DASH_SIT_STALE_MS - 1));
    assert(!dash_sit_fresh(&seat, 300000 + DASH_SIT_STALE_MS));
    dash_sit_poll(&seat, 320000); /* hotspot stall or extension restart */
    assert(seat.phase == DASH_SIT_AWAY && dash_sit_elapsed(&seat) == 300000);
    dash_sit_report(&seat, 320000, 80, DASH_SIT_RANGE_CM);
    assert(seat.phase == DASH_SIT_PRESENT && dash_sit_elapsed(&seat) == 320000);

    dash_sit_poll(&seat, 320000 + DASH_SIT_LEAVE_MS - 1);
    assert(seat.phase == DASH_SIT_AWAY);
    dash_sit_poll(&seat, 320000 + DASH_SIT_LEAVE_MS);
    assert(seat.phase == DASH_SIT_IDLE && dash_sit_elapsed(&seat) == 0);
}

static void test_reminder(void)
{
    dash_sit_t seat = {0};
    const uint64_t due = DASH_SIT_REMIND_MS;
    report_until(&seat, 0, 70);
    report_until(&seat, due - 1, 70);
    assert(!dash_sit_take(&seat, due - 1));
    report_until(&seat, due, 140);
    assert(dash_sit_elapsed(&seat) == due);
    report_until(&seat, due + 200, 0);
    assert(seat.phase == DASH_SIT_PRESENT);
    assert(!dash_sit_take(&seat, due + 200)); /* only a fresh seated report can prove the hour */
    report_until(&seat, due + 1000, 70);
    assert(dash_sit_take(&seat, due + 1000));
    assert(!dash_sit_take(&seat, due + 1000));

    report_until(&seat, due + 31000, 0); /* standing up briefly is not a break */
    report_until(&seat, due + 32000, 70);
    assert(seat.phase == DASH_SIT_PRESENT && seat.reminded && dash_sit_elapsed(&seat) == due + 32000);
    report_until(&seat, due + 32000 + DASH_SIT_LEAVE_MS, 0);
    assert(seat.phase == DASH_SIT_IDLE && !seat.reminded);

    dash_sit_t quiet = {0};
    report_until(&quiet, 0, 70);
    report_until(&quiet, due, 70);
    assert(!dash_sit_take(&quiet, due + DASH_SIT_STALE_MS)); /* a silent link cannot prove it */
    assert(quiet.phase == DASH_SIT_PRESENT && !quiet.reminded);
    dash_sit_report(&quiet, due + DASH_SIT_STALE_MS, 70, 0);
    assert(quiet.phase == DASH_SIT_IDLE && dash_sit_fresh(&quiet, due + DASH_SIT_STALE_MS) &&
           quiet.distance_cm == 70);
}

/* Distances reported twice a second for a person sitting still on 2026-11-26.
 * They wander from 63 to 222 cm; beyond 120 cm for up to 21 s, beyond 160 cm for 9 s. */
static const uint8_t still_cm[] = {
    90, 91, 78, 89, 91, 108, 109, 109, 108, 115, 115, 102, 102, 102, 103, 101, 98, 92,
    89, 97, 101, 99, 95, 91, 83, 78, 72, 85, 101, 106, 106, 74, 84, 100, 103, 103,
    88, 85, 82, 84, 84, 88, 93, 83, 75, 76, 81, 84, 80, 77, 73, 75, 75, 75,
    80, 79, 84, 88, 89, 83, 82, 82, 82, 91, 89, 82, 82, 82, 71, 71, 71, 69,
    69, 69, 81, 81, 84, 94, 91, 91, 92, 92, 87, 88, 87, 73, 63, 65, 72, 80,
    83, 80, 77, 72, 71, 78, 80, 78, 78, 69, 69, 68, 69, 68, 74, 77, 81, 90,
    86, 71, 76, 92, 105, 101, 88, 83, 77, 78, 77, 77, 77, 103, 100, 97, 97, 72,
    82, 97, 101, 101, 74, 74, 74, 91, 70, 72, 69, 71, 78, 80, 77, 78, 78, 77,
    78, 86, 93, 84, 74, 76, 78, 75, 79, 83, 96, 93, 91, 79, 79, 92, 103, 114,
    105, 115, 115, 115, 139, 134, 152, 173, 153, 156, 180, 167, 134, 123, 141, 178, 179, 179,
    180, 200, 222, 198, 184, 176, 176, 178, 178, 167, 177, 177, 177, 207, 207, 156, 156, 156,
    199, 172, 190, 193, 184, 187, 210, 195, 193, 137, 110, 100, 97, 84, 75, 79, 82, 84,
    82, 92, 92, 113, 103, 80, 69, 71, 75, 77, 71, 79, 80, 74, 69, 68, 80, 101,
    100, 91, 81, 90, 96, 86, 86, 73, 73, 99, 99, 101, 91, 91, 91, 78, 77, 77,
    97, 97, 97, 79, 87, 100, 102, 102, 106, 88, 84, 84, 84, 134, 171, 162, 141, 108,
    73, 81, 83, 85, 94, 96, 94, 90, 97, 105, 105, 84, 74, 73, 82, 82, 92, 99,
    129, 138, 130, 95, 89, 81, 71, 69, 68, 69, 69, 77, 89, 94, 101, 88, 106, 101,
    109, 109, 110, 95, 95, 79, 113, 113, 132, 132, 144, 144, 144, 95, 90, 95, 100, 110,
    128, 109, 100, 91, 95, 99, 89, 79, 94, 97, 96, 96, 89, 101, 90, 73, 82, 80,
    76, 72, 76, 79, 81, 75, 73, 81, 86, 84, 79, 72,
};

static void test_recorded_trace(void)
{
    dash_sit_t seat = {0};
    uint64_t t = 0;
    for (size_t i = 0; i < sizeof(still_cm); ++i, t += 500) {
        dash_sit_report(&seat, t, still_cm[i], DASH_SIT_RANGE_CM);
        assert(seat.phase != DASH_SIT_IDLE);
        if (t >= DASH_SIT_ENTER_MS) assert(seat.phase == DASH_SIT_PRESENT);
    }
    assert(dash_sit_elapsed(&seat) == t - 500);
}

int main(void)
{
    test_receiver();
    test_arrival();
    test_short_absence_and_break();
    test_link_loss();
    test_reminder();
    test_recorded_trace();
    puts("LD2402 decoding, baud recovery and desk-reminder session timing passed");
    return 0;
}
