#include "rt_stats.h"

#include <stdlib.h>
#include <string.h>

void rt_stats_window(struct rt_stats *s)
{
    s->wakes = 0;
    s->missed = 0;
    s->late = 0;
    s->lat_max_ns = -1;
    s->n_iv = 0;
    s->iv_overflow = 0;
}

void rt_stats_new_stream(struct rt_stats *s)
{
    s->have_prev = 0;
}

void rt_stats_add(struct rt_stats *s, int64_t deadline_ns, int64_t wake_ns, uint32_t missed)
{
    int64_t lat = wake_ns - deadline_ns;

    s->wakes++;
    s->missed += missed;
    if (lat > RT_LATE_NS)
        s->late++;
    if (lat > s->lat_max_ns)
        s->lat_max_ns = lat;

    if (s->have_prev) {
        int64_t iv = wake_ns - s->prev_wake_ns;

        if (s->n_iv < RT_STATS_MAX)
            s->iv_ns[s->n_iv++] = iv;
        else
            s->iv_overflow++;
    }
    s->have_prev = 1;
    s->prev_wake_ns = wake_ns;
}

static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;

    return (x > y) - (x < y);
}

/* Nearest-rank percentile of a sorted array of n > 0 values. */
static int64_t pct(const int64_t *sorted, size_t n, unsigned p)
{
    size_t rank = (n * p + 99) / 100; /* ceil(n * p / 100), at least 1 */

    return sorted[(rank ? rank : 1) - 1];
}

void rt_stats_summary(const struct rt_stats *s, struct rt_summary *out)
{
    int64_t sorted[RT_STATS_MAX];
    size_t n = s->n_iv;

    memset(out, 0, sizeof *out);
    out->wakes = s->wakes;
    out->missed = s->missed;
    out->late = s->late;
    out->miss_pct = (s->wakes + s->missed) > 0
                        ? 100.0 * (double)s->missed / (double)(s->wakes + s->missed)
                        : 0.0;
    out->lat_max_ns = s->wakes > 0 ? s->lat_max_ns : -1;
    out->n_intervals = n;
    out->iv_p50_ns = out->iv_p99_ns = out->iv_max_ns = out->jit_p99_ns = -1;
    if (n == 0)
        return;

    memcpy(sorted, s->iv_ns, n * sizeof sorted[0]);
    qsort(sorted, n, sizeof sorted[0], cmp_i64);
    out->iv_p50_ns = pct(sorted, n, 50);
    out->iv_p99_ns = pct(sorted, n, 99);
    out->iv_max_ns = sorted[n - 1];

    for (size_t i = 0; i < n; i++) {
        int64_t d = s->iv_ns[i] - RT_PERIOD_NS;

        sorted[i] = d < 0 ? -d : d;
    }
    qsort(sorted, n, sizeof sorted[0], cmp_i64);
    out->jit_p99_ns = pct(sorted, n, 99);
}
