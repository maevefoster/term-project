/* fusion_replay: runs the student-written fusion state machine
 * (src/hub/fusion.c, the same file hub uses live) over a recorded session,
 * offline, with any settings file. Part of the posture workbench.
 *
 * Usage:
 *   fusion_replay --config posture.conf [--set name=value ...] FILTERED.csv [OUT.csv]
 *
 * FILTERED.csv is filter_replay's output (an imu_proc --record recording
 * run through imu_filter.c). Hub's 1 Hz tick is simulated: every second the
 * latest sample is handed to fusion_step() the way hub hands it the latest
 * IMU_DATA, and the IMU counts as unusable when its latest sample is more
 * than 2 s old (a gap in the recording). Recordings hold no camera data, so
 * the camera is always unusable: these are DEGRADED(imu-only) replays.
 *
 * --set overrides one setting (repeatable), so values can be compared on
 * the same recording without editing the file, e.g.
 *   for v in 8 10 12; do fusion_replay --config c.conf --set slouch_on_deg=$v in.csv out_$v.csv; done
 *
 * Output: one row per tick, a REPLAY header comment first:
 *   t_s,mode,imu_usable,pitch_valid,pitch_deg,state,label,note
 * Score it against the labels with tools/posture_eval.py score.
 */
#include <errno.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fusion.h"
#include "hub_state.h"
#include "posture_params.h"
#include "timeutil.h"

#define LINE_MAX_LEN 1024
#define MAX_SETS     32

struct sample {
    double t_s;
    int valid;
    double pitch_deg;
    char label[256];
};

/* Parses one filter_replay data row:
 * t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,label */
static int parse_row(char *line, struct sample *s)
{
    char *field[11];
    char *p = line, *end;
    size_t len = strlen(line);
    int n = 0;

    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        line[--len] = '\0';
    field[n++] = p;
    while (n < 11 && (p = strchr(p, ',')) != NULL) {
        *p++ = '\0';
        field[n++] = p;
    }
    if (n != 11)
        return -1;
    s->t_s = strtod(field[0], &end);
    if (end == field[0])
        return -1;
    s->valid = field[8][0] == '1';
    s->pitch_deg = 0.0;
    if (s->valid) {
        s->pitch_deg = strtod(field[9], &end);
        if (end == field[9])
            return -1;
    }
    len = strlen(field[10]); /* long labels are cut to fit */
    if (len > sizeof s->label - 1)
        len = sizeof s->label - 1;
    memcpy(s->label, field[10], len);
    s->label[len] = 0;
    return 0;
}

static void run_tick(FILE *out, struct fusion_state *fs, const struct posture_params *params,
                     double tick_s, const struct sample *last, int have_last, double *state_s)
{
    struct fusion_input in;
    struct fusion_output o;
    int imu_usable = have_last && tick_s - last->t_s <= (double)HUB_STALE_NS / NS_PER_S;
    enum posture_state st;

    memset(&in, 0, sizeof in);
    in.now_ns = (int64_t)(tick_s * NS_PER_S);
    in.mode = hub_mode_eval(imu_usable, 0);
    in.imu_usable = imu_usable;
    if (imu_usable) {
        in.pitch_valid = last->valid;
        in.pitch_deg = (float)last->pitch_deg;
    }
    in.params = params;
    in.params_version = 1;
    memset(&o, 0, sizeof o);
    fusion_step(fs, &in, &o);
    o.note[sizeof o.note - 1] = '\0';
    st = o.state;
    if (st != POSTURE_GOOD && st != POSTURE_SLOUCH && st != POSTURE_AWAY)
        st = POSTURE_UNKNOWN;
    state_s[st] += 1.0;
    for (char *c = o.note; *c; c++)
        if (*c == ',' || *c == '\n')
            *c = ';';
    fprintf(out, "%.3f,%s,%d,%d,", tick_s, hub_mode_name(in.mode), imu_usable, in.pitch_valid);
    if (imu_usable && in.pitch_valid)
        fprintf(out, "%.3f", (double)in.pitch_deg);
    fprintf(out, ",%s,%s,%s\n", posture_state_name(st), have_last ? last->label : "", o.note);
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s --config FILE [--set name=value ...] FILTERED.csv [OUT.csv]\n",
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
    struct fusion_state fs;
    struct sample cur, last = { 0 };
    char line[LINE_MAX_LEN], err[POSTURE_ERR_MAX];
    double next_tick = 0.0, state_s[4] = { 0 };
    int nsets = 0, have_last = 0, have_t0 = 0, opt;
    long bad = 0;
    FILE *in, *out = stdout;

    while ((opt = getopt_long(argc, argv, "c:s:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'c':
            config = optarg;
            break;
        case 's':
            if (nsets == MAX_SETS) {
                fprintf(stderr, "fusion_replay: at most %d --set\n", MAX_SETS);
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
    if (!config || argc - optind < 1 || argc - optind > 2) {
        usage(argv[0]);
        return 2;
    }
    if (posture_params_load(config, &params, err, sizeof err) < 0) {
        fprintf(stderr, "fusion_replay: %s: %s\n", config, err);
        return 1;
    }
    for (int i = 0; i < nsets; i++) {
        if (posture_params_apply(&params, sets[i], err, sizeof err) < 0) {
            fprintf(stderr, "fusion_replay: --set %s: %s\n", sets[i], err);
            return 1;
        }
    }
    in = fopen(argv[optind], "r");
    if (!in) {
        fprintf(stderr, "fusion_replay: %s: %s\n", argv[optind], strerror(errno));
        return 1;
    }
    if (argc - optind == 2 && !(out = fopen(argv[optind + 1], "w"))) {
        fprintf(stderr, "fusion_replay: %s: %s\n", argv[optind + 1], strerror(errno));
        fclose(in);
        return 1;
    }

    fusion_init(&fs);
    fprintf(out, "# REPLAY of %s through src/hub/fusion.c, config %s", argv[optind], config);
    for (int i = 0; i < nsets; i++)
        fprintf(out, " --set %s", sets[i]);
    fprintf(out, " (DEGRADED(imu-only), not a live run)\n");
    {
        size_t next = 0;
        char buf[400];

        while (next < posture_param_count && posture_params_format(&params, &next, buf, sizeof buf))
            fprintf(out, "# settings %s\n", buf);
    }
    fprintf(out, "t_s,mode,imu_usable,pitch_valid,pitch_deg,state,label,note\n");

    while (fgets(line, sizeof line, in)) {
        if (line[0] == '#' || strncmp(line, "t_s,", 4) == 0)
            continue;
        if (parse_row(line, &cur) < 0) {
            bad++;
            continue;
        }
        if (!have_t0) {
            next_tick = cur.t_s + 1.0; /* hub's first tick comes 1 s after start */
            have_t0 = 1;
        }
        /* Ticks that fall before this sample see the previous one. */
        while (cur.t_s > next_tick) {
            run_tick(out, &fs, &params, next_tick, &last, have_last, state_s);
            next_tick += 1.0;
        }
        last = cur;
        have_last = 1;
    }
    if (have_last && last.t_s >= next_tick - 1e-9)
        run_tick(out, &fs, &params, next_tick, &last, have_last, state_s);
    fclose(in);
    if (out != stdout && fclose(out) != 0) {
        fprintf(stderr, "fusion_replay: writing %s: %s\n", argv[optind + 1], strerror(errno));
        return 1;
    }
    fprintf(stderr, "fusion_replay: %.0f ticks: GOOD %.0f s, SLOUCH %.0f s, AWAY %.0f s, "
                    "UNKNOWN %.0f s", state_s[0] + state_s[1] + state_s[2] + state_s[3],
            state_s[POSTURE_GOOD], state_s[POSTURE_SLOUCH], state_s[POSTURE_AWAY],
            state_s[POSTURE_UNKNOWN]);
    if (bad)
        fprintf(stderr, "; %ld bad lines skipped", bad);
    fprintf(stderr, "\n");
    return 0;
}
