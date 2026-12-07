/* fusion_replay: runs the fusion state machine (src/hub/fusion.c, the same
 * file hub uses live) over a recorded session, offline, with any settings
 * file. Part of the posture workbench.
 *
 * Usage:
 *   fusion_replay --config posture.conf [--set name=value ...] FILTERED.csv [OUT.csv]
 *
 * FILTERED.csv is filter_replay's output (an imu_proc --record recording
 * run through imu_filter.c). Hub's 1 Hz tick is simulated: every second the
 * latest sample is handed to fusion_step() the way hub hands it the latest
 * IMU_DATA (motion = the peak motion since the previous tick), and the IMU
 * counts as unusable when its latest sample is more than 2 s old (a gap in
 * the recording). Recordings hold no camera data, so the camera is always
 * unusable: these are DEGRADED(imu-only) replays, and AWAY can't occur.
 * Calibration runs at the start of the recording, as it would live, so
 * sessions should begin sitting upright.
 *
 * --calib-label TEXT holds calibration off until a sample's label starts
 * with TEXT (case ignored), e.g. --calib-label "GOOD upright": the replay
 * then calibrates during the first such hold, the way a person presses c
 * while sitting upright, and never on a slouch at the start (C3, 2026-12-07:
 * the pitch only became valid during the second hold, a phone hold, and the
 * replay took that as the baseline). Until then the state is UNKNOWN.
 *
 * --set overrides one setting (repeatable), so values can be compared on
 * the same recording without editing the file, e.g.
 *   for v in 8 10 12; do fusion_replay --config c.conf --set imu_only_slouch_on_deg=$v in.csv out_$v.csv; done
 *
 * Output: one row per tick, a REPLAY header comment first:
 *   t_s,mode,rule,imu_usable,pitch_valid,pitch_deg,pitch_dev,state,label,event,note
 * Score it against the labels with tools/posture_eval.py score.
 */
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "fusion.h"
#include "hub_state.h"
#include "posture_params.h"
#include "timeutil.h"

#define LINE_MAX_LEN 1024
#define MAX_SETS     32
#define NFIELDS      14

struct sample {
    double t_s;
    int valid;
    double pitch_deg;
    double motion_dps;
    char label[256];
};

/* Parses one filter_replay data row:
 * t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,
 * accel_tilt_deg,motion_dps,state,label */
static int parse_row(char *line, struct sample *s)
{
    char *field[NFIELDS];
    char *p = line, *end;
    size_t len = strlen(line);
    int n = 0;

    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        line[--len] = '\0';
    field[n++] = p;
    while (n < NFIELDS && (p = strchr(p, ',')) != NULL) {
        *p++ = '\0';
        field[n++] = p;
    }
    if (n != NFIELDS)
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
    s->motion_dps = strtod(field[11], &end);
    if (end == field[11])
        s->motion_dps = 0.0;
    len = strlen(field[13]); /* long labels are cut to fit */
    if (len > sizeof s->label - 1)
        len = sizeof s->label - 1;
    memcpy(s->label, field[13], len);
    s->label[len] = 0;
    return 0;
}

static void clean(char *s)
{
    for (; *s; s++)
        if (*s == ',' || *s == '\n')
            *s = ';';
}

/* --calib-label: may this tick's sample be used for calibration? */
static int calib_allowed(const char *calib_label, const struct sample *last, int have_last)
{
    if (!calib_label)
        return 1;
    return have_last && strncasecmp(last->label, calib_label, strlen(calib_label)) == 0;
}

static void run_tick(FILE *out, struct fusion_state *fs, const struct posture_params *params,
                     double tick_s, const struct sample *last, int have_last, double motion,
                     double *state_s, const char *calib_label)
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
        in.motion_dps = (float)motion;
    }
    /* Not calibrated yet and not in the calibration hold: no pitch for the
     * calibration step, which then waits (and its hold restarts). */
    if (!fs->calibrated && !calib_allowed(calib_label, last, have_last))
        in.pitch_valid = 0;
    in.params = params;
    in.params_version = 1;
    fusion_step(fs, &in, &o);
    o.note[sizeof o.note - 1] = '\0';
    o.event[sizeof o.event - 1] = '\0';
    o.event_name[sizeof o.event_name - 1] = '\0';
    st = o.state;
    if (st != POSTURE_GOOD && st != POSTURE_SLOUCH && st != POSTURE_AWAY)
        st = POSTURE_UNKNOWN;
    state_s[st] += 1.0;
    clean(o.note);
    clean(o.event);
    fprintf(out, "%.3f,%s,%s,%d,%d,", tick_s, hub_mode_name(in.mode), o.rule, imu_usable,
            in.pitch_valid);
    if (imu_usable && in.pitch_valid)
        fprintf(out, "%.3f", (double)in.pitch_deg);
    fputc(',', out);
    if (!isnan(o.pitch_dev))
        fprintf(out, "%.3f", o.pitch_dev);
    fprintf(out, ",%s,%s,%s%s%s,%s\n", posture_state_name(st), have_last ? last->label : "",
            o.event_name, o.event_name[0] ? " " : "", o.event, o.note);
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s --config FILE [--set name=value ...] [--calib-label TEXT] "
                    "FILTERED.csv [OUT.csv]\n",
            argv0);
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "config", required_argument, NULL, 'c' },
        { "set", required_argument, NULL, 's' },
        { "calib-label", required_argument, NULL, 'l' },
        { "help", no_argument, NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    const char *config = NULL, *sets[MAX_SETS], *calib_label = NULL;
    struct posture_params params;
    struct fusion_state fs;
    struct sample cur, last = { 0 };
    char line[LINE_MAX_LEN], err[POSTURE_ERR_MAX];
    double next_tick = 0.0, state_s[4] = { 0 }, motion = 0.0;
    int nsets = 0, have_last = 0, have_t0 = 0, opt;
    long bad = 0;
    FILE *in, *out = stdout;

    while ((opt = getopt_long(argc, argv, "c:s:l:h", opts, NULL)) != -1) {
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
        case 'l':
            calib_label = optarg;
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
    if (posture_params_apply_all(&params, sets, nsets, err, sizeof err) < 0) {
        fprintf(stderr, "fusion_replay: --set %s\n", err);
        return 1;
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
    if (calib_label)
        fprintf(out, " --calib-label \"%s\"", calib_label);
    fprintf(out, " (DEGRADED(imu-only), not a live run)\n");
    {
        size_t next = 0;
        char buf[400];

        while (next < posture_param_count && posture_params_format(&params, &next, buf, sizeof buf))
            fprintf(out, "# settings %s\n", buf);
    }
    fprintf(out, "t_s,mode,rule,imu_usable,pitch_valid,pitch_deg,pitch_dev,state,label,event,note\n");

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
            run_tick(out, &fs, &params, next_tick, &last, have_last, motion, state_s, calib_label);
            motion = 0.0;
            next_tick += 1.0;
        }
        last = cur;
        have_last = 1;
        if (cur.motion_dps > motion)
            motion = cur.motion_dps;
    }
    if (have_last && last.t_s >= next_tick - 1e-9)
        run_tick(out, &fs, &params, next_tick, &last, have_last, motion, state_s, calib_label);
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
