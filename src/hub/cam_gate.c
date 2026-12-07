#include "cam_gate.h"

#include <math.h>

#define NS_PER_S_D 1e9

void cam_gate_init(struct cam_gate *g)
{
    g->counting = 0;
    g->valid_ticks = 0;
    g->have_valid = 0;
    g->last_valid_ns = 0;
}

int cam_gate_step(struct cam_gate *g, int64_t now_ns, int present, int valid, double acquire_s,
                  double lost_s)
{
    int was = g->counting;
    /* Ticks are 1 s apart: acquiring after 3 s means 3 valid ticks in a row
     * (at least 1, so "0" or unset means the first valid tick). */
    int need = isnan(acquire_s) ? 1 : (int)lround(acquire_s);

    if (need < 1)
        need = 1;
    if (!present) {
        /* Unplugged, stale or ABSENT: no waiting. */
        g->counting = 0;
        g->valid_ticks = 0;
        g->have_valid = 0;
    } else if (valid) {
        g->valid_ticks++;
        g->have_valid = 1;
        g->last_valid_ns = now_ns;
        if (!g->counting && g->valid_ticks >= need)
            g->counting = 1;
    } else {
        g->valid_ticks = 0;
        if (g->counting) {
            /* Unset or 0: drop at once. Otherwise only after lost_s seconds
             * since the last valid CVA (M2: 10 s without markers). */
            double since_s = g->have_valid ? (double)(now_ns - g->last_valid_ns) / NS_PER_S_D
                                           : INFINITY;

            if (isnan(lost_s) || since_s >= lost_s)
                g->counting = 0;
        }
    }
    return g->counting != was;
}
