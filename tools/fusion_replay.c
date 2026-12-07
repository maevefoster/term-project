/* fusion_replay: runs the camera gate and the fusion state machine
 * (src/hub/cam_gate.c and src/hub/fusion.c, the same files hub uses live)
 * over a recorded session, offline, with any settings file. Part of the
 * posture workbench.
 *
 * Usage:
 *   fusion_replay --config posture.conf [--set name=value ...] [--calib-label TEXT]
 *                 [--trace] [--sensors both|imu|cam] INPUT.csv [OUT.csv]
 *
 * Two kinds of input:
 *  - default: filter_replay's output (an imu_proc --record recording run
 *    through imu_filter.c). IMU only: these are DEGRADED(imu-only) replays,
 *    and AWAY can't occur.
 *  - --trace: a hub trace (src/hub/hub_trace.h; tools/posture_cue.py
 *    --trace records one with labels): every IMU_DATA and CAM_DATA message
 *    hub received, so both sensors, the camera gate and AWAY are replayed.
 *
 * Hub's 1 Hz tick is simulated: every second the latest message of each
 * sensor is handed over the way hub hands it to fusion_step() (IMU motion
 * = the peak since the previous tick). A sensor whose latest message is
 * more than 2 s old is stale, as in hub. The camera counts only through the
 * gate (cam_acquire_s, cam_lost_s), and only a fresh valid CVA is passed.
 *
 * --sensors (traces only) hides a sensor, to score each one alone on the
 * same session: imu = the camera is treated as unplugged throughout;
 * cam = the IMU is hidden once calibration is done (calibration needs the
 * IMU pitch, so the person calibrates with both, as they would live).
 *
 * --calib-label TEXT holds calibration off until the current label starts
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
 *   t_s,mode,rule,imu_usable,pitch_valid,pitch_deg,pitch_dev,cam_counts,cva_deg,cva_dev,
 *   state,label,event,note
 * Score it against the labels with tools/posture_eval.py score.
 */
#include <errno.h>
#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cam_gate.h"
#include "fusion.h"
#include "hub_state.h"
#include "msg.h"
#include "posture_params.h"
#include "timeutil.h"

#define LINE_MAX_LEN 1024
#define MAX_SETS     32
#define NFIELDS      14  /* filter_replay output */
#define TFIELDS      7   /* hub trace */
#define LABEL_MAX    256
#define STALE_S      ((double)HUB_STALE_NS / NS_PER_S)

enum sensors { SENSORS_BOTH, SENSORS_IMU, SENSORS_CAM };

/* The latest message of one sensor. */
struct src {
    int have;
    double t_s;          /* when it arrived */
    int status;          /* enum sensor_status, -1 for a name we don't know */
    int valid;           /* pitch_valid / cva_valid */
    double value;        /* pitch_deg / cva_deg */
    double confidence;   /* camera */
    double motion_peak;  /* IMU: peak since the previous tick */
};

struct replay {
    FILE *out;
    const struct posture_params *params;
    const char *calib_label;
    enum sensors sensors;
    struct fusion_state fs;
    struct cam_gate gate;
    struct src imu, cam;
    char label[LABEL_MAX];
    double next_tick;
    int started;
    double state_s[4];
};

static void clean(char *s)
{
    for (; *s; s++)
        if (*s == ',' || *s == '\n')
            *s = ';';
}

static void set_label(struct replay *r, const char *text)
{
    size_t len = strlen(text); /* long labels are cut to fit */

    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r'))
        len--;
    if (len > sizeof r->label - 1)
        len = sizeof r->label - 1;
    memcpy(r->label, text, len);
    r->label[len] = '\0';
}

/* --calib-label: may this tick be used for calibration? */
static int calib_allowed(const struct replay *r)
{
    return !r->calib_label ||
           strncasecmp(r->label, r->calib_label, strlen(r->calib_label)) == 0;
}

static int fresh(const struct src *s, double tick_s)
{
    return s->have && tick_s - s->t_s <= STALE_S;
}

static void run_tick(struct replay *r, double tick_s)
{
    struct fusion_input in;
    struct fusion_output o;
    int imu_usable = fresh(&r->imu, tick_s) && r->imu.status == SENSOR_OK;
    int cam_fresh = fresh(&r->cam, tick_s);
    int cam_present = cam_fresh && r->cam.status != SENSOR_ABSENT;
    int cam_valid = cam_present && r->cam.status == SENSOR_OK && r->cam.valid;
    int cam_no_markers = cam_fresh && r->cam.status == SENSOR_NO_MARKERS;
    enum posture_state st;

    if (r->sensors == SENSORS_IMU)
        cam_present = cam_valid = cam_no_markers = 0;
    if (r->sensors == SENSORS_CAM && r->fs.calibrated)
        imu_usable = 0;
    (void)cam_gate_step(&r->gate, (int64_t)(tick_s * NS_PER_S), cam_present, cam_valid,
                        r->params->cam_acquire_s, r->params->cam_lost_s);

    memset(&in, 0, sizeof in);
    in.now_ns = (int64_t)(tick_s * NS_PER_S);
    in.mode = hub_mode_eval(imu_usable, r->gate.counting);
    in.imu_usable = imu_usable;
    if (imu_usable) {
        in.pitch_valid = r->imu.valid;
        in.pitch_deg = (float)r->imu.value;
        in.motion_dps = (float)r->imu.motion_peak;
    }
    {
        /* As hub's run_fusion(): this tick's CVA, or the held one (cam_hold_s). */
        struct cam_reading cr = cam_gate_reading(&r->gate, in.now_ns, cam_valid,
                                                 (float)r->cam.value, (float)r->cam.confidence,
                                                 r->params->cam_hold_s);

        in.cam_usable = cr.usable;
        in.cam_gap = cr.gap;
        if (cr.usable) {
            in.cva_deg = cr.cva;
            in.cva_confidence = cr.conf;
        }
    }
    in.cam_no_markers = cam_no_markers;
    /* Not calibrated yet and not in the calibration hold: no pitch for the
     * calibration step, which then waits (and its hold restarts). */
    if (!r->fs.calibrated && !calib_allowed(r))
        in.pitch_valid = 0;
    in.params = r->params;
    in.params_version = 1;
    fusion_step(&r->fs, &in, &o);
    r->imu.motion_peak = 0.0;

    o.note[sizeof o.note - 1] = '\0';
    o.event[sizeof o.event - 1] = '\0';
    o.event_name[sizeof o.event_name - 1] = '\0';
    st = o.state;
    if (st != POSTURE_GOOD && st != POSTURE_SLOUCH && st != POSTURE_AWAY)
        st = POSTURE_UNKNOWN;
    r->state_s[st] += 1.0;
    clean(o.note);
    clean(o.event);
    fprintf(r->out, "%.3f,%s,%s,%d,%d,", tick_s, hub_mode_name(in.mode), o.rule, imu_usable,
            in.pitch_valid);
    if (imu_usable && in.pitch_valid)
        fprintf(r->out, "%.3f", (double)in.pitch_deg);
    fputc(',', r->out);
    if (!isnan(o.pitch_dev))
        fprintf(r->out, "%.3f", o.pitch_dev);
    fprintf(r->out, ",%d,", r->gate.counting);
    if (in.cam_usable)
        fprintf(r->out, "%.3f", (double)in.cva_deg);
    fputc(',', r->out);
    if (!isnan(o.cva_dev))
        fprintf(r->out, "%.3f", o.cva_dev);
    fprintf(r->out, ",%s,%s,%s%s%s,%s\n", posture_state_name(st), r->label, o.event_name,
            o.event_name[0] ? " " : "", o.event, o.note);
}

/* Runs every tick due before time t (they see the messages so far). The
 * first tick comes 1 s after the first message, as hub's does. */
static void advance(struct replay *r, double t)
{
    if (!r->started) {
        r->next_tick = t + 1.0;
        r->started = 1;
    }
    while (t > r->next_tick) {
        run_tick(r, r->next_tick);
        r->next_tick += 1.0;
    }
}

/* Splits a CSV line into at most n fields (no quoting in these files). */
static int split(char *line, char **field, int n)
{
    int k = 0;
    char *p = line;
    size_t len = strlen(line);

    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        line[--len] = '\0';
    field[k++] = p;
    while (k < n && (p = strchr(p, ',')) != NULL) {
        *p++ = '\0';
        field[k++] = p;
    }
    return k;
}

/* One filter_replay data row:
 * t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,
 * accel_tilt_deg,motion_dps,state,label */
static int filtered_row(struct replay *r, char *line)
{
    char *f[NFIELDS], *end;
    double t, pitch = 0.0, motion;
    int valid;

    if (split(line, f, NFIELDS) != NFIELDS)
        return -1;
    t = strtod(f[0], &end);
    if (end == f[0])
        return -1;
    valid = f[8][0] == '1';
    if (valid) {
        pitch = strtod(f[9], &end);
        if (end == f[9])
            return -1;
    }
    motion = strtod(f[11], &end);
    if (end == f[11])
        motion = 0.0;
    advance(r, t);
    set_label(r, f[13]);
    r->imu.have = 1;
    r->imu.t_s = t;
    r->imu.status = SENSOR_OK;
    r->imu.valid = valid;
    r->imu.value = pitch;
    if (motion > r->imu.motion_peak)
        r->imu.motion_peak = motion;
    return 0;
}

static int status_code(const char *name)
{
    static const enum sensor_status all[] = { SENSOR_OK, SENSOR_ABSENT, SENSOR_NO_MARKERS };

    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++)
        if (strcmp(name, sensor_status_name(all[i])) == 0)
            return (int)all[i];
    return -1;
}

/* One hub trace row: t_ns,src,status,valid,value,motion_dps,confidence */
static int trace_row(struct replay *r, char *line)
{
    char *f[TFIELDS], *end;
    struct src *s;
    double t;
    long long t_ns;

    if (split(line, f, TFIELDS) != TFIELDS)
        return -1;
    t_ns = strtoll(f[0], &end, 10);
    if (end == f[0] || *end != '\0')
        return -1;
    if (strcmp(f[1], "imu") == 0)
        s = &r->imu;
    else if (strcmp(f[1], "cam") == 0)
        s = &r->cam;
    else
        return -1;
    t = (double)t_ns / NS_PER_S;
    advance(r, t);
    s->have = 1;
    s->t_s = t;
    s->status = status_code(f[2]);
    s->valid = f[3][0] == '1';
    s->value = s->valid ? strtod(f[4], NULL) : 0.0;
    if (s == &r->imu) {
        double motion = strtod(f[5], &end);

        if (end != f[5] && motion > s->motion_peak)
            s->motion_peak = motion;
    } else {
        s->confidence = s->valid ? strtod(f[6], NULL) : 0.0;
    }
    return 0;
}

/* "# label mono=SECONDS NAME" (tools/sync_labels.py, imu_proc --record):
 * the ticks before it keep the old label. Returns 1 if it was one. */
static int label_line(struct replay *r, const char *line)
{
    const char *p = line + strlen("# label mono=");
    char *end;
    double t;

    if (strncmp(line, "# label mono=", strlen("# label mono=")) != 0)
        return 0;
    t = strtod(p, &end);
    if (end == p || *end != ' ')
        return 1; /* malformed: ignored */
    advance(r, t);
    set_label(r, end + 1);
    return 1;
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s --config FILE [--set name=value ...] [--calib-label TEXT] "
                    "[--trace] [--sensors both|imu|cam] INPUT.csv [OUT.csv]\n",
            argv0);
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "config", required_argument, NULL, 'c' },
        { "set", required_argument, NULL, 's' },
        { "calib-label", required_argument, NULL, 'l' },
        { "trace", no_argument, NULL, 't' },
        { "sensors", required_argument, NULL, 'S' },
        { "help", no_argument, NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    static const char *sensor_names[] = { "both", "imu", "cam" };
    const char *config = NULL, *sets[MAX_SETS];
    struct posture_params params;
    struct replay r;
    char line[LINE_MAX_LEN], err[POSTURE_ERR_MAX];
    int nsets = 0, trace = 0, opt;
    long bad = 0;
    FILE *in, *out = stdout;

    memset(&r, 0, sizeof r);
    r.sensors = SENSORS_BOTH;
    while ((opt = getopt_long(argc, argv, "c:s:l:tS:h", opts, NULL)) != -1) {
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
            r.calib_label = optarg;
            break;
        case 't':
            trace = 1;
            break;
        case 'S':
            if (strcmp(optarg, "both") == 0)
                r.sensors = SENSORS_BOTH;
            else if (strcmp(optarg, "imu") == 0)
                r.sensors = SENSORS_IMU;
            else if (strcmp(optarg, "cam") == 0)
                r.sensors = SENSORS_CAM;
            else {
                fprintf(stderr, "fusion_replay: --sensors takes both, imu or cam\n");
                return 2;
            }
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
    if (!trace && r.sensors != SENSORS_BOTH) {
        fprintf(stderr, "fusion_replay: --sensors needs --trace (a filter_replay file is IMU only)\n");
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
    r.out = out;
    r.params = &params;
    fusion_init(&r.fs);
    cam_gate_init(&r.gate);

    fprintf(out, "# REPLAY of %s through src/hub/cam_gate.c and src/hub/fusion.c, config %s",
            argv[optind], config);
    for (int i = 0; i < nsets; i++)
        fprintf(out, " --set %s", sets[i]);
    if (r.calib_label)
        fprintf(out, " --calib-label \"%s\"", r.calib_label);
    if (trace)
        fprintf(out, " --trace --sensors %s (hub trace, not a live run)\n",
                sensor_names[r.sensors]);
    else
        fprintf(out, " (DEGRADED(imu-only), not a live run)\n");
    {
        size_t next = 0;
        char buf[400];

        while (next < posture_param_count && posture_params_format(&params, &next, buf, sizeof buf))
            fprintf(out, "# settings %s\n", buf);
    }
    fprintf(out, "t_s,mode,rule,imu_usable,pitch_valid,pitch_deg,pitch_dev,cam_counts,cva_deg,"
                 "cva_dev,state,label,event,note\n");

    while (fgets(line, sizeof line, in)) {
        if (line[0] == '#') {
            if (trace)
                (void)label_line(&r, line);
            continue;
        }
        if (strncmp(line, "t_s,", 4) == 0 || strncmp(line, "t_ns,", 5) == 0)
            continue;
        if ((trace ? trace_row(&r, line) : filtered_row(&r, line)) < 0)
            bad++;
    }
    /* A last tick if the data reaches it (as before for filter_replay files). */
    if (r.started && ((r.imu.have && r.imu.t_s >= r.next_tick - 1e-9) ||
                      (r.cam.have && r.cam.t_s >= r.next_tick - 1e-9)))
        run_tick(&r, r.next_tick);
    fclose(in);
    if (out != stdout && fclose(out) != 0) {
        fprintf(stderr, "fusion_replay: writing %s: %s\n", argv[optind + 1], strerror(errno));
        return 1;
    }
    fprintf(stderr, "fusion_replay: %.0f ticks: GOOD %.0f s, SLOUCH %.0f s, AWAY %.0f s, "
                    "UNKNOWN %.0f s",
            r.state_s[0] + r.state_s[1] + r.state_s[2] + r.state_s[3], r.state_s[POSTURE_GOOD],
            r.state_s[POSTURE_SLOUCH], r.state_s[POSTURE_AWAY], r.state_s[POSTURE_UNKNOWN]);
    if (bad)
        fprintf(stderr, "; %ld bad lines skipped", bad);
    fprintf(stderr, "\n");
    return 0;
}
