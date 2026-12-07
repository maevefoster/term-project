/* filter_replay: runs the student-written complementary filter
 * (src/imu_proc/imu_filter.c, the same file imu_proc uses live) over an
 * imu_proc recording, offline. Part of the filter workbench.
 *
 * Usage: filter_replay RECORDING.csv [OUT.csv]     (default: stdout)
 *
 * Output: one row per sample, a REPLAY header comment first:
 *   t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,label
 * t_s is relative to the first sample; pitch_deg is empty while the filter
 * reports it invalid. This tool computes no angle of its own.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "imu_filter.h"
#include "imu_replay.h"
#include "timeutil.h"

struct replay_ctx {
    FILE *out;
    struct imu_filter filter;
    int64_t t0;
    int have_t0;
};

static void on_sample(void *arg, int64_t t_ns, double dt_s, const struct mpu_reading *r,
                      const char *label)
{
    struct replay_ctx *c = arg;

    if (!c->have_t0) {
        c->t0 = t_ns;
        c->have_t0 = 1;
    }
    imu_filter_update(&c->filter, r, dt_s);
    fprintf(c->out, "%.6f,%.6f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f,%d,", (double)(t_ns - c->t0) / NS_PER_S,
            dt_s, r->ax_g, r->ay_g, r->az_g, r->gx_dps, r->gy_dps, r->gz_dps, c->filter.valid);
    if (c->filter.valid)
        fprintf(c->out, "%.3f", (double)c->filter.pitch_deg);
    fprintf(c->out, ",%s\n", label);
}

int main(int argc, char **argv)
{
    struct replay_ctx c;
    struct imu_replay_stats st;
    FILE *in;
    int rc;

    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: %s RECORDING.csv [OUT.csv]\n", argv[0]);
        return 2;
    }
    in = fopen(argv[1], "r");
    if (!in) {
        fprintf(stderr, "filter_replay: %s: %s\n", argv[1], strerror(errno));
        return 1;
    }
    memset(&c, 0, sizeof c);
    c.out = stdout;
    if (argc == 3 && !(c.out = fopen(argv[2], "w"))) {
        fprintf(stderr, "filter_replay: %s: %s\n", argv[2], strerror(errno));
        fclose(in);
        return 1;
    }
    imu_filter_init(&c.filter);

    fprintf(c.out, "# REPLAY of %s through src/imu_proc/imu_filter.c (not a live run)\n", argv[1]);
    fprintf(c.out, "t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,label\n");
    rc = imu_replay_run(in, on_sample, &c, &st);
    fclose(in);
    if (c.out != stdout && fclose(c.out) != 0) {
        fprintf(stderr, "filter_replay: writing %s: %s\n", argv[2], strerror(errno));
        rc = -1;
    }

    fprintf(stderr, "filter_replay: %llu samples, %llu opens, %llu absents, %llu labels",
            (unsigned long long)st.samples, (unsigned long long)st.opens,
            (unsigned long long)st.absents, (unsigned long long)st.labels);
    if (st.bad_lines)
        fprintf(stderr, ", %llu bad lines skipped (first: line %ld)",
                (unsigned long long)st.bad_lines, st.first_bad_line);
    fprintf(stderr, "\n");
    if (rc < 0) {
        fprintf(stderr, "filter_replay: read error\n");
        return 1;
    }
    return 0;
}
