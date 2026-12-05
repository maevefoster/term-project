/* Sampler timing statistics (mechanism C), per summary window. Pure
 * bookkeeping, so it can be unit-tested on any host; tools/jitter_stats.py
 * uses the same definitions on a benchmark recording.
 *
 * Definitions (DESIGN.md, Step 3):
 * - interval: time between consecutive wake-ups of the sampler.
 * - jitter: |interval - 10 ms|.
 * - wake latency: wake time minus the slot's scheduled deadline.
 * - late: a wake-up more than 1 ms after its deadline.
 * - missed: a 10 ms slot skipped because the sampler was already 10 ms or
 *   more past its deadline; miss % = missed / (wake-ups + missed).
 */
#ifndef POSTURE_RT_STATS_H
#define POSTURE_RT_STATS_H

#include <stddef.h>
#include <stdint.h>

#include "timeutil.h"

#define RT_PERIOD_NS  (10 * NS_PER_MS)
#define RT_LATE_NS    NS_PER_MS
#define RT_STATS_MAX  1024 /* intervals kept per window; 10 s at 100 Hz is 1000 */

struct rt_stats {
    uint64_t wakes, missed, late;
    int64_t lat_max_ns;
    int have_prev;
    int64_t prev_wake_ns;
    size_t n_iv;
    uint64_t iv_overflow;
    int64_t iv_ns[RT_STATS_MAX];
};

struct rt_summary {
    uint64_t wakes, missed, late;
    double miss_pct;
    size_t n_intervals;
    /* -1 when the window had no interval */
    int64_t iv_p50_ns, iv_p99_ns, iv_max_ns, jit_p99_ns;
    int64_t lat_max_ns; /* -1 when the window had no wake-up */
};

/* New summary window; the previous wake-up is kept so the interval across
 * the boundary still counts. */
void rt_stats_window(struct rt_stats *s);

/* Device (re)opened or lost: forget the previous wake-up. */
void rt_stats_new_stream(struct rt_stats *s);

void rt_stats_add(struct rt_stats *s, int64_t deadline_ns, int64_t wake_ns, uint32_t missed);

/* Percentiles are nearest-rank over the window's intervals. */
void rt_stats_summary(const struct rt_stats *s, struct rt_summary *out);

#endif
