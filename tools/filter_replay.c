/* filter_replay: runs the complementary filter (src/imu_proc/imu_filter.c,
 * the same file imu_proc uses live) over an imu_proc recording, offline.
 * Part of the posture workbench.
 *
 * Usage: filter_replay [--config FILE] [--set name=value ...] RECORDING.csv [OUT.csv]
 *
 * --config gives the filter settings (imu_up_axis, imu_forward_axis,
 * filter_tau_s, ...); without it every setting is unset (axes unset: no
 * pitch). --set overrides one setting, e.g. --set filter_tau_s=0.5.
 *
 * Output: one row per sample, a REPLAY header comment first:
 *   t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,
 *   accel_tilt_deg,motion_dps,state,label
 * t_s is relative to the first sample; pitch_deg is empty while the filter
 * reports it invalid, and state says why ("ok", "measuring_bias",
 * "axes_unset"). accel_tilt_deg is the accelerometer-only tilt, for
 * comparison with the filtered pitch.
 */
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "imu_filter.h"
#include "imu_replay.h"
#include "posture_params.h"
#include "timeutil.h"

#define MAX_SETS 32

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
    const struct imu_filter *f = &c->filter;

    if (!c->have_t0) {
        c->t0 = t_ns;
        c->have_t0 = 1;
    }
    imu_filter_update(&c->filter, r, dt_s);
    fprintf(c->out, "%.6f,%.6f,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f,%d,", (double)(t_ns - c->t0) / NS_PER_S,
            dt_s, r->ax_g, r->ay_g, r->az_g, r->gx_dps, r->gy_dps, r->gz_dps, f->valid);
    if (f->valid)
        fprintf(c->out, "%.3f", (double)f->pitch_deg);
    fputc(',', c->out);
    if (!isnan(f->accel_tilt_deg))
        fprintf(c->out, "%.3f", f->accel_tilt_deg);
    fprintf(c->out, ",%.3f,%s,%s\n", f->motion_dps, f->why, label);
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [--config FILE] [--set name=value ...] RECORDING.csv [OUT.csv]\n",
            argv0);
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "config", required_argument, NULL, 'c' },
        { "set", required_argument, NULL, 's' },
        { "help", no_argument, NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    const char *config = NULL, *sets[MAX_SETS];
    struct posture_params params;
    struct imu_filter_cfg cfg;
    struct replay_ctx c;
    struct imu_replay_stats st;
    char err[POSTURE_ERR_MAX];
    int nsets = 0, opt, rc;
    FILE *in;

    while ((opt = getopt_long(argc, argv, "c:s:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'c':
            config = optarg;
            break;
        case 's':
            if (nsets == MAX_SETS) {
                fprintf(stderr, "filter_replay: at most %d --set\n", MAX_SETS);
                return 2;
            }
            sets[nsets++] = optarg;
            break;
        case 'h':
            usage(argv[0]);
            return 0;
        default:
            usage(argv[0]);
            return 2;
        }
    }
    if (argc - optind < 1 || argc - optind > 2) {
        usage(argv[0]);
        return 2;
    }
    posture_params_clear(&params);
    if (config && posture_params_load(config, &params, err, sizeof err) < 0) {
        fprintf(stderr, "filter_replay: %s: %s\n", config, err);
        return 1;
    }
    for (int i = 0; i < nsets; i++) {
        if (posture_params_apply(&params, sets[i], err, sizeof err) < 0) {
            fprintf(stderr, "filter_replay: --set %s: %s\n", sets[i], err);
            return 1;
        }
    }
    imu_filter_cfg_from_params(&cfg, &params);
    if (!cfg.axes_set)
        fprintf(stderr, "filter_replay: imu_up_axis / imu_forward_axis unset: no pitch "
                        "(give --config or --set imu_up_axis=... --set imu_forward_axis=...)\n");

    in = fopen(argv[optind], "r");
    if (!in) {
        fprintf(stderr, "filter_replay: %s: %s\n", argv[optind], strerror(errno));
        return 1;
    }
    memset(&c, 0, sizeof c);
    c.out = stdout;
    if (argc - optind == 2 && !(c.out = fopen(argv[optind + 1], "w"))) {
        fprintf(stderr, "filter_replay: %s: %s\n", argv[optind + 1], strerror(errno));
        fclose(in);
        return 1;
    }
    imu_filter_init(&c.filter, &cfg);

    fprintf(c.out, "# REPLAY of %s through src/imu_proc/imu_filter.c, config %s", argv[optind],
            config ? config : "none");
    for (int i = 0; i < nsets; i++)
        fprintf(c.out, " --set %s", sets[i]);
    fprintf(c.out, " (not a live run)\n");
    {
        size_t next = 0;
        char buf[400];

        while (next < posture_param_count && posture_params_format(&params, &next, buf, sizeof buf))
            fprintf(c.out, "# settings %s\n", buf);
    }
    fprintf(c.out, "t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,"
                   "accel_tilt_deg,motion_dps,state,label\n");
    rc = imu_replay_run(in, on_sample, &c, &st);
    fclose(in);
    if (c.out != stdout && fclose(c.out) != 0) {
        fprintf(stderr, "filter_replay: writing %s: %s\n", argv[optind + 1], strerror(errno));
        rc = -1;
    }

    fprintf(stderr, "filter_replay: %llu samples, %llu opens, %llu absents, %llu labels",
            (unsigned long long)st.samples, (unsigned long long)st.opens,
            (unsigned long long)st.absents, (unsigned long long)st.labels);
    if (c.filter.bias_ready)
        fprintf(stderr, "; gyro bias %.2f %.2f %.2f deg/s (%u refreshes)", c.filter.bias[0],
                c.filter.bias[1], c.filter.bias[2], c.filter.bias_updates);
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
