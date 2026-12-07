/* Host unit tests for src/hub/fusion.c (the fusion state machine), driven
 * tick by tick with scripted sensor values. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fusion.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define NEAR(a, b, tol) (fabs((double)(a) - (double)(b)) <= (tol))

static const char BASE[] = "calib_hold_s = 5\ncalib_still_deg = 3\n"
                           "slouch_dwell_s = 5\ngood_dwell_s = 3\n"
                           "imu_only_slouch_on_deg = 10\nimu_only_slouch_off_deg = 6\n"
                           "imu_only_slouch_dwell_s = 5\n";
static const char BOTH[] = "slouch_on_deg = 10\nslouch_off_deg = 6\n"
                           "cva_on_deg = 8\ncva_off_deg = 4\n";
static const char CAM[] = "cam_only_cva_on_deg = 8\ncam_only_cva_off_deg = 4\n"
                          "cam_only_slouch_dwell_s = 5\n";

static struct posture_params params(const char *a, const char *b)
{
    struct posture_params p;
    char text[1024], err[POSTURE_ERR_MAX];

    snprintf(text, sizeof text, "%s%s", a, b);
    if (posture_params_parse(text, strlen(text), &p, err, sizeof err) < 0) {
        fprintf(stderr, "bad test settings: %s\n", err);
        failures++;
    }
    return p;
}

struct tick {
    int imu;          /* IMU usable with a valid pitch */
    double pitch;
    int cam;          /* camera usable (markers, valid CVA) */
    double cva;
    double conf;      /* 0 means 1.0 */
    int no_markers;
    int gap;          /* camera gap: gate counts, no CVA even held */
    double motion;
    int recal;
};

static struct fusion_output run(struct fusion_state *s, const struct posture_params *p,
                                struct tick t)
{
    struct fusion_input in;
    struct fusion_output out;

    memset(&in, 0, sizeof in);
    in.imu_usable = t.imu;
    in.pitch_valid = t.imu;
    in.pitch_deg = (float)t.pitch;
    in.motion_dps = (float)t.motion;
    in.cam_usable = t.cam;
    in.cam_no_markers = t.no_markers;
    in.cam_gap = t.gap;
    in.cva_deg = (float)t.cva;
    in.cva_confidence = (float)(t.conf > 0 ? t.conf : 1.0);
    in.calibrate_request = t.recal;
    in.mode = hub_mode_eval(t.imu, t.cam);
    in.params = p;
    in.params_version = 1;
    fusion_step(s, &in, &out);
    return out;
}

/* n ticks of the same values; returns the last output. */
static struct fusion_output repeat(struct fusion_state *s, const struct posture_params *p,
                                   struct tick t, int n)
{
    struct fusion_output out;

    memset(&out, 0, sizeof out);
    for (int i = 0; i < n; i++)
        out = run(s, p, t);
    return out;
}

static void calibrated(struct fusion_state *s, const struct posture_params *p, struct tick t)
{
    struct fusion_output out;

    fusion_init(s);
    out = repeat(s, p, t, 5);
    CHECK(strcmp(out.event_name, "CALIBRATED") == 0);
    CHECK(s->calibrated);
}

static void test_calibration(void)
{
    struct posture_params none = params("", "");
    struct posture_params p = params(BASE, "");
    struct fusion_state s;
    struct fusion_output out;

    fusion_init(&s);
    out = run(&s, &none, (struct tick){ .imu = 1 });
    CHECK(out.state == POSTURE_UNKNOWN && strstr(out.note, "calib_hold_s") != NULL);

    fusion_init(&s);
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 10 }, 4);
    CHECK(out.state == POSTURE_UNKNOWN && out.calibrating && out.calib_done_s == 4);
    CHECK(strstr(out.note, "calibrating 4/5") != NULL);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 11 });
    CHECK(strcmp(out.event_name, "CALIBRATED") == 0 && out.calib_changed);
    CHECK(NEAR(s.base_pitch, 10.2, 1e-9));
    CHECK(isnan(s.base_cva)); /* no camera during the hold */

    /* Moving more than calib_still_deg restarts the hold. */
    fusion_init(&s);
    repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 10 }, 3);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 14 });
    CHECK(strstr(out.note, "hold still") != NULL && out.calib_done_s == 1);
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 14 }, 3);
    CHECK(!s.calibrated);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 14 });
    CHECK(s.calibrated && NEAR(s.base_pitch, 14.0, 1e-9));

    /* No IMU: wait, and the hold must be continuous. */
    fusion_init(&s);
    repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 10 }, 3);
    out = run(&s, &p, (struct tick){ .imu = 0 });
    CHECK(strstr(out.note, "waiting for IMU") != NULL);
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 10 }, 4);
    CHECK(!s.calibrated);
    run(&s, &p, (struct tick){ .imu = 1, .pitch = 10 });
    CHECK(s.calibrated);

    /* Camera present for the hold: a CVA baseline too. */
    fusion_init(&s);
    repeat(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 }, 5);
    CHECK(s.calibrated && NEAR(s.base_cva, 50.0, 1e-4));

    /* A recalibration request starts over. */
    out = run(&s, &p, (struct tick){ .imu = 1, .recal = 1 });
    CHECK(out.calibrating && out.state == POSTURE_UNKNOWN);

    /* A restored baseline needs no calibration. */
    fusion_init(&s);
    fusion_restore(&s, 3.0, NAN);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 3 });
    CHECK(!out.calibrating && strcmp(out.rule, "imu-only") == 0 && NEAR(out.pitch_dev, 0, 1e-6));
}

static void test_imu_only_dwell_and_band(void)
{
    struct posture_params p = params(BASE, "");
    struct fusion_state s;
    struct fusion_output out;

    calibrated(&s, &p, (struct tick){ .imu = 1, .pitch = 0 });
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 0 }, 2);
    CHECK(out.state == POSTURE_UNKNOWN);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 0 });
    CHECK(out.state == POSTURE_GOOD && strcmp(out.rule, "imu-only") == 0);

    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 12 }, 4);
    CHECK(out.state == POSTURE_GOOD);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 12 });
    CHECK(out.state == POSTURE_SLOUCH && NEAR(out.pitch_dev, 12, 1e-6));
    CHECK(NEAR(out.pitch_on, 10, 1e-9) && NEAR(out.pitch_off, 6, 1e-9));

    /* Inside the band (6..10) the state holds. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 8 }, 10);
    CHECK(out.state == POSTURE_SLOUCH);
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 5 }, 2);
    CHECK(out.state == POSTURE_SLOUCH);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 5 });
    CHECK(out.state == POSTURE_GOOD);

    /* Crossing both thresholds every tick never lasts long enough. */
    for (int i = 0; i < 20; i++) {
        out = run(&s, &p, (struct tick){ .imu = 1, .pitch = i % 2 ? 10.1 : 5.9 });
        CHECK(out.state == POSTURE_GOOD);
    }

    /* No IMU: no decision. */
    out = run(&s, &p, (struct tick){ .imu = 0 });
    CHECK(out.state == POSTURE_UNKNOWN && strstr(out.note, "no usable sensor") != NULL);
}

static void test_missing_setting(void)
{
    struct posture_params p = params("calib_hold_s = 5\ncalib_still_deg = 3\ngood_dwell_s = 3\n", "");
    struct fusion_state s;
    struct fusion_output out;

    calibrated(&s, &p, (struct tick){ .imu = 1 });
    out = run(&s, &p, (struct tick){ .imu = 1 });
    CHECK(out.state == POSTURE_UNKNOWN && strstr(out.note, "set imu_only_slouch_on_deg") != NULL);
}

static void test_both_and_rule(void)
{
    struct posture_params p = params(BASE, BOTH);
    struct fusion_state s;
    struct fusion_output out;

    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    out = repeat(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 }, 3);
    CHECK(out.state == POSTURE_GOOD && strcmp(out.rule, "both") == 0);

    /* Pitch bad, camera good: not a slouch (pitch AND CVA). */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 12, .cam = 1, .cva = 49 }, 10);
    CHECK(out.state == POSTURE_GOOD && NEAR(out.cva_dev, 1, 1e-4));
    /* Both bad for slouch_dwell_s: SLOUCH. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 12, .cam = 1, .cva = 40 }, 4);
    CHECK(out.state == POSTURE_GOOD);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 12, .cam = 1, .cva = 40 });
    CHECK(out.state == POSTURE_SLOUCH);

    /* A low-confidence CVA is ignored: the IMU-only rule applies. */
    p = params(BASE, "slouch_on_deg = 10\nslouch_off_deg = 6\ncva_on_deg = 8\ncva_off_deg = 4\n"
                     "min_cva_confidence = 0.5\n");
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 12, .cam = 1, .cva = 40, .conf = 0.2 });
    CHECK(strcmp(out.rule, "imu-only") == 0);

    /* No CVA baseline (camera absent during calibration): IMU-only rule. */
    p = params(BASE, BOTH);
    calibrated(&s, &p, (struct tick){ .imu = 1 });
    out = run(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    CHECK(strcmp(out.rule, "imu-only") == 0);

    /* Both usable but CVA thresholds unset: no decision, named. */
    p = params(BASE, "slouch_on_deg = 10\nslouch_off_deg = 6\n");
    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    out = run(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    CHECK(out.state == POSTURE_UNKNOWN && strstr(out.note, "set cva_on_deg") != NULL);
}

static void test_cam_only(void)
{
    struct posture_params p = params(BASE, CAM);
    struct fusion_state s;
    struct fusion_output out;

    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    out = repeat(&s, &p, (struct tick){ .cam = 1, .cva = 50 }, 3);
    CHECK(out.state == POSTURE_GOOD && strcmp(out.rule, "cam-only") == 0);
    out = repeat(&s, &p, (struct tick){ .cam = 1, .cva = 40 }, 5);
    CHECK(out.state == POSTURE_SLOUCH && NEAR(out.cva_dev, 10, 1e-4));
}

/* Camera gap in camera-only mode (after F1): the timers pause instead of
 * resetting, so 3 bad + 2 gap + 2 bad ticks reach the 5 s dwell. Without the
 * gap flag (cam_hold_s unset) the same gap resets to UNKNOWN as before. */
static void test_cam_only_gap_pauses(void)
{
    struct posture_params p = params(BASE, CAM);
    struct fusion_state s;
    struct fusion_output out;

    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    out = repeat(&s, &p, (struct tick){ .cam = 1, .cva = 50 }, 3);
    CHECK(out.state == POSTURE_GOOD);
    out = repeat(&s, &p, (struct tick){ .cam = 1, .cva = 40 }, 3);
    CHECK(out.state == POSTURE_GOOD && s.bad_s == 3);
    out = repeat(&s, &p, (struct tick){ .gap = 1 }, 2);
    CHECK(out.state == POSTURE_GOOD && s.bad_s == 3 && strcmp(out.rule, "cam-only") == 0);
    CHECK(strstr(out.note, "timers paused") != NULL);
    out = repeat(&s, &p, (struct tick){ .cam = 1, .cva = 40 }, 2);
    CHECK(out.state == POSTURE_SLOUCH);

    /* No gap flag: the old reset (no usable sensor, UNKNOWN). */
    out = run(&s, &p, (struct tick){ 0 });
    CHECK(out.state == POSTURE_UNKNOWN && s.bad_s == 0);
}

static void test_away(void)
{
    struct posture_params p = params(BASE, "away_motion_dps = 60\naway_s = 3\n");
    struct posture_params off = params(BASE, "");
    struct fusion_state s;
    struct fusion_output out;

    calibrated(&s, &p, (struct tick){ .imu = 1 });
    repeat(&s, &p, (struct tick){ .imu = 1 }, 3);
    out = repeat(&s, &p, (struct tick){ .imu = 1, .no_markers = 1, .motion = 100 }, 2);
    CHECK(out.state == POSTURE_GOOD);
    out = run(&s, &p, (struct tick){ .imu = 1, .no_markers = 1, .motion = 100 });
    CHECK(out.state == POSTURE_AWAY);
    /* Still no markers, sitting still now: stays AWAY until markers return. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .no_markers = 1 }, 5);
    CHECK(out.state == POSTURE_AWAY);
    out = run(&s, &p, (struct tick){ .imu = 1 });
    CHECK(out.state != POSTURE_AWAY);

    /* No markers but little motion: not AWAY. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .no_markers = 1, .motion = 10 }, 10);
    CHECK(out.state == POSTURE_GOOD);

    /* AWAY settings unset: never AWAY. */
    calibrated(&s, &off, (struct tick){ .imu = 1 });
    out = repeat(&s, &off, (struct tick){ .imu = 1, .no_markers = 1, .motion = 500 }, 20);
    CHECK(out.state == POSTURE_GOOD);
}

static void test_rezero(void)
{
    struct posture_params p = params(BASE, "slouch_on_deg = 10\nslouch_off_deg = 6\n"
                                           "cva_on_deg = 8\ncva_off_deg = 4\nrezero_after_s = 5\n");
    struct fusion_state s;
    struct fusion_output out;

    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    /* The IMU reads 7 deg off baseline while the camera says upright. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 7, .cam = 1, .cva = 50 }, 4);
    CHECK(out.event_name[0] == '\0');
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 7, .cam = 1, .cva = 50 });
    CHECK(strcmp(out.event_name, "IMU_REZERO") == 0 && out.calib_changed);
    CHECK(NEAR(s.base_pitch, 7, 1e-5));
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 7, .cam = 1, .cva = 50 });
    CHECK(NEAR(out.pitch_dev, 0, 1e-5));

    /* The camera disagreeing (head forward too) prevents a re-zero. */
    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 7, .cam = 1, .cva = 44 }, 10);
    CHECK(out.event_name[0] == '\0' && NEAR(s.base_pitch, 0, 1e-9));
}

/* fusion_rule = or: either sensor bad is enough (DESIGN.md item 8 is open;
 * the setting lets both rules be scored on one session). = and behaves like
 * unset (M2). */
static void test_both_or_rule(void)
{
    char extra[256];
    struct posture_params p;
    struct fusion_state s;
    struct fusion_output out;

    snprintf(extra, sizeof extra, "%sfusion_rule = or\n", BOTH);
    p = params(BASE, extra);
    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    out = repeat(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 }, 3);
    CHECK(out.state == POSTURE_GOOD && strcmp(out.rule, "both") == 0);
    CHECK(strstr(out.note, "both/or") != NULL);

    /* Pitch bad, camera good: with OR that is a slouch after the dwell. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 12, .cam = 1, .cva = 49 }, 4);
    CHECK(out.state == POSTURE_GOOD);
    out = run(&s, &p, (struct tick){ .imu = 1, .pitch = 12, .cam = 1, .cva = 49 });
    CHECK(out.state == POSTURE_SLOUCH);
    /* Pitch good again but the CVA bad: still bad, stays SLOUCH. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 0, .cam = 1, .cva = 40 }, 6);
    CHECK(out.state == POSTURE_SLOUCH);
    /* Both good for good_dwell_s: GOOD. */
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 0, .cam = 1, .cva = 50 }, 3);
    CHECK(out.state == POSTURE_GOOD);

    /* fusion_rule = and is the M2 rule: pitch bad alone is not a slouch. */
    snprintf(extra, sizeof extra, "%sfusion_rule = and\n", BOTH);
    p = params(BASE, extra);
    calibrated(&s, &p, (struct tick){ .imu = 1, .cam = 1, .cva = 50 });
    out = repeat(&s, &p, (struct tick){ .imu = 1, .pitch = 12, .cam = 1, .cva = 49 }, 10);
    CHECK(out.state == POSTURE_GOOD && strstr(out.note, "both/and") != NULL);
}

int main(void)
{
    test_calibration();
    test_imu_only_dwell_and_band();
    test_missing_setting();
    test_both_and_rule();
    test_both_or_rule();
    test_cam_only();
    test_cam_only_gap_pauses();
    test_away();
    test_rezero();
    if (failures) {
        fprintf(stderr, "test_fusion: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_fusion: all checks passed\n");
    return 0;
}
