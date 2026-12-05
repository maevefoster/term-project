/* Host unit tests for src/imu_proc/rt_stats.c (same definitions as
 * tools/jitter_stats.py). */
#include <stdio.h>

#include "rt_stats.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static struct rt_stats g_s; /* large; keep off the stack */

#define P RT_PERIOD_NS

static void test_perfect(void)
{
    struct rt_summary t;

    rt_stats_new_stream(&g_s);
    rt_stats_window(&g_s);
    for (int64_t i = 0; i < 1000; i++)
        rt_stats_add(&g_s, i * P, i * P + 50000, 0); /* 50 us wake latency */
    rt_stats_summary(&g_s, &t);
    CHECK(t.wakes == 1000 && t.n_intervals == 999);
    CHECK(t.iv_p50_ns == P && t.iv_p99_ns == P && t.iv_max_ns == P);
    CHECK(t.jit_p99_ns == 0);
    CHECK(t.late == 0 && t.missed == 0 && t.miss_pct == 0.0);
    CHECK(t.lat_max_ns == 50000);
}

static void test_skipped_slots(void)
{
    struct rt_summary t;

    rt_stats_new_stream(&g_s);
    rt_stats_window(&g_s);
    for (int64_t i = 0; i < 1000; i++) {
        if (i == 500 || i == 501)
            continue;                                         /* slots lost */
        rt_stats_add(&g_s, i * P, i * P, i == 502 ? 2 : 0);   /* reported here */
    }
    rt_stats_summary(&g_s, &t);
    CHECK(t.wakes == 998 && t.missed == 2);
    CHECK(t.miss_pct > 0.1999 && t.miss_pct < 0.2001);       /* 2 / 1000 */
    CHECK(t.iv_max_ns == 3 * P);
    CHECK(t.jit_p99_ns == 0); /* 1 outlier in 997 intervals: inside the 1 % tail */
}

static void test_late_and_jitter(void)
{
    struct rt_summary t;

    rt_stats_new_stream(&g_s);
    rt_stats_window(&g_s);
    /* 100 wake-ups; every 10th is 2 ms late: 10 late, 20 % of intervals off by 2 ms. */
    for (int64_t i = 0; i < 100; i++)
        rt_stats_add(&g_s, i * P, i * P + (i % 10 == 5 ? 2000000 : 0), 0);
    rt_stats_summary(&g_s, &t);
    CHECK(t.late == 10);
    CHECK(t.lat_max_ns == 2000000);
    CHECK(t.jit_p99_ns == 2000000);
    CHECK(t.iv_max_ns == P + 2000000);
}

static void test_windows_and_streams(void)
{
    struct rt_summary t;

    rt_stats_new_stream(&g_s);
    rt_stats_window(&g_s);
    rt_stats_add(&g_s, 0, 0, 0);
    rt_stats_window(&g_s);            /* boundary: interval still counted */
    rt_stats_add(&g_s, P, P, 0);
    rt_stats_summary(&g_s, &t);
    CHECK(t.wakes == 1 && t.n_intervals == 1 && t.iv_max_ns == P);

    rt_stats_new_stream(&g_s);        /* reconnect: no interval across it */
    rt_stats_add(&g_s, 50 * P, 50 * P, 0);
    rt_stats_summary(&g_s, &t);
    CHECK(t.wakes == 2 && t.n_intervals == 1);

    rt_stats_window(&g_s);
    rt_stats_summary(&g_s, &t);
    CHECK(t.wakes == 0 && t.n_intervals == 0);
    CHECK(t.iv_p50_ns == -1 && t.jit_p99_ns == -1 && t.lat_max_ns == -1);
}

int main(void)
{
    test_perfect();
    test_skipped_slots();
    test_late_and_jitter();
    test_windows_and_streams();

    if (failures) {
        fprintf(stderr, "test_rt_stats: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_rt_stats: all checks passed\n");
    return 0;
}
