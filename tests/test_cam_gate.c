/* Host unit tests for src/hub/cam_gate.c (when the camera counts). */
#include <math.h>
#include <stdio.h>

#include "cam_gate.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define S(x) ((int64_t)(x) * 1000000000LL)

/* Settings agreed 2026-12-07: acquire 3 s, lost 10 s. */
static void test_acquire_and_lose(void)
{
    struct cam_gate g;
    int64_t t = 0;

    cam_gate_init(&g);
    /* Two valid ticks: not yet; the third: counts (one change). */
    CHECK(cam_gate_step(&g, S(t++), 1, 1, 3, 10) == 0 && !g.counting);
    CHECK(cam_gate_step(&g, S(t++), 1, 1, 3, 10) == 0 && !g.counting);
    CHECK(cam_gate_step(&g, S(t++), 1, 1, 3, 10) == 1 && g.counting);
    /* Markers gone: still counts for 9 s after the last valid tick ... */
    for (int i = 0; i < 9; i++)
        CHECK(cam_gate_step(&g, S(t++), 1, 0, 3, 10) == 0 && g.counting);
    /* ... and stops at 10 s. */
    CHECK(cam_gate_step(&g, S(t++), 1, 0, 3, 10) == 1 && !g.counting);
}

/* Stray detections (a valid tick now and then) never reach 3 in a row, and
 * a short gap while counting doesn't drop the camera. */
static void test_stray_and_gaps(void)
{
    struct cam_gate g;
    int changes = 0;

    cam_gate_init(&g);
    for (int t = 0; t < 600; t++) /* 10 min: a valid tick every 4 s, or two in a row */
        changes += cam_gate_step(&g, S(t), 1, t % 4 == 0 || t % 7 == 0, 3, 10);
    CHECK(changes == 0 && !g.counting);

    cam_gate_init(&g);
    for (int t = 0; t < 3; t++)
        cam_gate_step(&g, S(t), 1, 1, 3, 10);
    CHECK(g.counting);
    changes = 0;
    for (int t = 3; t < 600; t++) /* markers lost for 5 s in every 8 */
        changes += cam_gate_step(&g, S(t), 1, t % 8 >= 5, 3, 10);
    CHECK(changes == 0 && g.counting);
}

/* An unplug (not present) drops the camera at once, without the 10 s. */
static void test_unplug_drops_at_once(void)
{
    struct cam_gate g;

    cam_gate_init(&g);
    for (int t = 0; t < 5; t++)
        cam_gate_step(&g, S(t), 1, 1, 3, 10);
    CHECK(g.counting);
    CHECK(cam_gate_step(&g, S(5), 0, 0, 3, 10) == 1 && !g.counting);
    /* Back: acquiring starts over. */
    CHECK(cam_gate_step(&g, S(6), 1, 1, 3, 10) == 0 && !g.counting);
    CHECK(cam_gate_step(&g, S(7), 1, 1, 3, 10) == 0);
    CHECK(cam_gate_step(&g, S(8), 1, 1, 3, 10) == 1 && g.counting);
}

/* Unset settings: no gate, the behavior before it existed. */
static void test_unset_is_no_gate(void)
{
    struct cam_gate g;

    cam_gate_init(&g);
    CHECK(cam_gate_step(&g, S(0), 1, 1, NAN, NAN) == 1 && g.counting);
    CHECK(cam_gate_step(&g, S(1), 1, 0, NAN, NAN) == 1 && !g.counting);
    CHECK(cam_gate_step(&g, S(2), 1, 1, 0, 0) == 1 && g.counting);
    CHECK(cam_gate_step(&g, S(3), 1, 0, 0, 0) == 1 && !g.counting);
}

/* cam_hold_s (2 s, after F1): short gaps use the last valid CVA; longer
 * ones are gaps; nothing is held once the gate stops counting. */
static void test_hold(void)
{
    struct cam_gate g;
    struct cam_reading r;
    int64_t t = 0;

    cam_gate_init(&g);
    for (int i = 0; i < 3; i++) { /* acquire with readings 70, 71, 72 */
        cam_gate_step(&g, S(t), 1, 1, 3, 10);
        r = cam_gate_reading(&g, S(t), 1, 70.0f + (float)i, 0.5f, 2);
        t++;
    }
    CHECK(g.counting && r.usable && !r.held && !r.gap && r.cva == 72.0f && r.conf == 0.5f);

    /* Gap of 1 and 2 ticks: the last reading (72), held 1 and 2 s. */
    cam_gate_step(&g, S(t), 1, 0, 3, 10);
    r = cam_gate_reading(&g, S(t), 0, 99.0f, 0.9f, 2); /* invalid values ignored */
    t++;
    CHECK(r.usable && r.held && !r.gap && r.cva == 72.0f && r.conf == 0.5f && r.held_s == 1.0);
    cam_gate_step(&g, S(t), 1, 0, 3, 10);
    r = cam_gate_reading(&g, S(t), 0, 0.0f, 0.0f, 2);
    t++;
    CHECK(r.usable && r.held && r.held_s == 2.0);
    /* Third tick: older than 2 s, a gap (the gate still counts). */
    cam_gate_step(&g, S(t), 1, 0, 3, 10);
    r = cam_gate_reading(&g, S(t), 0, 0.0f, 0.0f, 2);
    t++;
    CHECK(g.counting && !r.usable && r.gap);
    /* A new valid reading replaces the held one. */
    cam_gate_step(&g, S(t), 1, 1, 3, 10);
    r = cam_gate_reading(&g, S(t), 1, 65.0f, 0.6f, 2);
    t++;
    CHECK(r.usable && !r.held && r.cva == 65.0f);
    cam_gate_step(&g, S(t), 1, 0, 3, 10);
    r = cam_gate_reading(&g, S(t), 0, 0.0f, 0.0f, 2);
    t++;
    CHECK(r.held && r.cva == 65.0f && r.conf == 0.6f);

    /* Unplug: the gate stops counting at once; nothing held, no gap. */
    cam_gate_step(&g, S(t), 0, 0, 3, 10);
    r = cam_gate_reading(&g, S(t), 0, 0.0f, 0.0f, 2);
    CHECK(!g.counting && !r.usable && !r.gap);
}

/* Unset hold: no hold and no gap (the behavior before the hold). */
static void test_hold_unset(void)
{
    struct cam_gate g;
    struct cam_reading r;

    cam_gate_init(&g);
    cam_gate_step(&g, S(0), 1, 1, NAN, NAN);
    r = cam_gate_reading(&g, S(0), 1, 80.0f, 0.5f, NAN);
    CHECK(r.usable && r.cva == 80.0f);
    cam_gate_step(&g, S(1), 1, 0, 3, 10); /* a gate with times, to keep counting */
    r = cam_gate_reading(&g, S(1), 0, 0.0f, 0.0f, NAN);
    CHECK(g.counting && !r.usable && !r.held && !r.gap);
}

int main(void)
{
    test_hold();
    test_hold_unset();
    test_acquire_and_lose();
    test_stray_and_gaps();
    test_unplug_drops_at_once();
    test_unset_is_no_gate();
    if (failures) {
        fprintf(stderr, "test_cam_gate: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_cam_gate: all checks passed\n");
    return 0;
}
