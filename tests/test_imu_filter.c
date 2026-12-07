/* Host unit tests for src/imu_proc/imu_filter.c (the complementary filter).
 *
 * Axes for these tests: board upright with +z up and +x forward, so a
 * forward lean of t degrees reads a = (-sin t, 0, cos t) g and the pitch
 * rate is the gyro about +y (z x x = y). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "imu_filter.h"
#include "imu_replay.h"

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
#define DEG (3.14159265358979323846 / 180.0)
#define DT 0.01

static struct imu_filter_cfg cfg_with(const char *extra)
{
    struct posture_params p;
    struct imu_filter_cfg c;
    char text[256], err[POSTURE_ERR_MAX];

    snprintf(text, sizeof text, "imu_up_axis = +z\nimu_forward_axis = +x\n%s", extra);
    if (posture_params_parse(text, strlen(text), &p, err, sizeof err) < 0) {
        fprintf(stderr, "bad test settings: %s\n", err);
        failures++;
    }
    imu_filter_cfg_from_params(&c, &p);
    return c;
}

/* A reading at forward tilt t (degrees), |a| scaled by g_scale, gyro (gx, gy, gz). */
static struct mpu_reading at(double t, double g_scale, double gx, double gy, double gz)
{
    struct mpu_reading r;

    memset(&r, 0, sizeof r);
    r.ax_g = -sin(t * DEG) * g_scale;
    r.az_g = cos(t * DEG) * g_scale;
    r.gx_dps = gx;
    r.gy_dps = gy;
    r.gz_dps = gz;
    r.temp_c = 30.0;
    return r;
}

/* Feeds n identical samples dt apart; the first gets dt = first_dt. */
static void feed(struct imu_filter *f, struct mpu_reading r, int n, double dt, double first_dt)
{
    for (int i = 0; i < n; i++)
        imu_filter_update(f, &r, i == 0 ? first_dt : dt);
}

/* A filter that has measured the given bias while upright and still. */
static void ready_filter(struct imu_filter *f, const struct imu_filter_cfg *c, double bx,
                         double by, double bz)
{
    imu_filter_init(f, c);
    feed(f, at(0, 1, bx, by, bz), 300, DT, 0.0);
}

static void test_bias_and_still(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;

    imu_filter_init(&f, &c);
    feed(&f, at(0, 1, 1.0, -2.0, 0.5), 100, DT, 0.0); /* 1 s: not yet */
    CHECK(!f.valid && strcmp(f.why, "measuring_bias") == 0);
    feed(&f, at(0, 1, 1.0, -2.0, 0.5), 200, DT, DT);  /* 3 s in total */
    CHECK(f.valid && strcmp(f.why, "ok") == 0);
    CHECK(f.bias_ready);
    CHECK(NEAR(f.bias[0], 1.0, 1e-9) && NEAR(f.bias[1], -2.0, 1e-9) && NEAR(f.bias[2], 0.5, 1e-9));
    /* With the bias removed a still sensor doesn't drift. */
    feed(&f, at(0, 1, 1.0, -2.0, 0.5), 6000, DT, DT); /* 60 s */
    CHECK(NEAR(f.pitch_deg, 0.0, 0.01));
    CHECK(NEAR(f.motion_dps, 0.0, 1e-9));
}

static void test_movement_delays_bias(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;

    imu_filter_init(&f, &c);
    for (int i = 0; i < 300; i++) { /* 3 s of shaking: never still for 2 s */
        struct mpu_reading r = at(0, 1, i % 2 ? 10.0 : -10.0, 0, 0);

        imu_filter_update(&f, &r, i ? DT : 0.0);
    }
    CHECK(!f.bias_ready && !f.valid);
    feed(&f, at(0, 1, 0, 0, 0), 210, DT, DT);
    CHECK(f.bias_ready && f.valid);
}

/* A person sitting "still" sways by a few deg/s (B1, C3). The start-up bias
 * accepts that (within 6 deg/s), so the pitch appears in about 2 s; the
 * later refresh keeps the strict 3 deg/s and does not take sway as still. */
static void test_seated_sway_start(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;

    imu_filter_init(&f, &c);
    for (int i = 0; i < 250; i++) { /* 2.5 s, gyro y swinging -2 +- 2.5 deg/s */
        struct mpu_reading r = at(0, 1, 1.0, i % 2 ? -4.5 : 0.5, 0.5);

        imu_filter_update(&f, &r, i ? DT : 0.0);
    }
    CHECK(f.bias_ready && f.valid);
    CHECK(NEAR(f.bias[1], -2.0, 0.05)); /* the mean of the sway */
    for (int i = 0; i < 2500; i++) {    /* 25 s more of the same sway */
        struct mpu_reading r = at(0, 1, 1.0, i % 2 ? -4.5 : 0.5, 0.5);

        imu_filter_update(&f, &r, DT);
    }
    CHECK(f.bias_updates == 0);         /* 5 deg/s apart: not still enough to refresh */
}

static void test_axes_unset(void)
{
    struct posture_params p;
    struct imu_filter_cfg c;
    struct imu_filter f;

    posture_params_clear(&p);
    imu_filter_cfg_from_params(&c, &p);
    CHECK(!c.axes_set);
    CHECK(NEAR(c.tau_s, FILTER_DEFAULT_TAU_S, 1e-12)); /* unset numbers: defaults */
    imu_filter_init(&f, &c);
    feed(&f, at(0, 1, 0, 0, 0), 300, DT, 0.0);
    CHECK(f.bias_ready && !f.valid && strcmp(f.why, "axes_unset") == 0);
    CHECK(isnan(f.accel_tilt_deg));
}

static void test_static_tilt(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;

    ready_filter(&f, &c, 0, 0, 0);
    feed(&f, at(20, 1, 0, 0, 0), 1000, DT, DT); /* 10 s at 20 degrees */
    CHECK(NEAR(f.pitch_deg, 20.0, 0.01));
    CHECK(NEAR(f.accel_tilt_deg, 20.0, 1e-9));
    /* Sign: the same tilt with the forward axis reversed reads backward. */
    {
        struct imu_filter_cfg back = c;
        struct posture_params p;
        char err[POSTURE_ERR_MAX];
        const char *t = "imu_up_axis = +z\nimu_forward_axis = -x\n";

        CHECK(posture_params_parse(t, strlen(t), &p, err, sizeof err) == 0);
        imu_filter_cfg_from_params(&back, &p);
        imu_filter_configure(&f, &back);
        feed(&f, at(20, 1, 0, 0, 0), 1, DT, DT); /* restarts from the accelerometer */
        CHECK(NEAR(f.pitch_deg, -20.0, 0.01));
    }
}

static void test_follows_rotation(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;
    double t = 0.0;

    ready_filter(&f, &c, 0.5, 0.5, 0.5);
    for (int i = 0; i < 100; i++) { /* lean forward at 30 deg/s for 1 s */
        struct mpu_reading r;

        t += 30.0 * DT;
        r = at(t, 1, 0.5, 0.5 + 30.0, 0.5);
        imu_filter_update(&f, &r, DT);
    }
    CHECK(NEAR(f.pitch_deg, 30.0, 0.5));
}

/* Gyro says +10 deg/s, accelerometer says 0: the filter settles at
 * rate * tau, whatever the sample interval, if it uses the measured dt. */
static void test_tau_and_measured_dt(void)
{
    struct imu_filter_cfg c = cfg_with("filter_tau_s = 1\n");
    struct imu_filter f;

    ready_filter(&f, &c, 0, 0, 0);
    feed(&f, at(0, 1, 0, 10.0, 0), 1500, DT, DT); /* 15 s at 10 ms */
    CHECK(NEAR(f.pitch_deg, 10.0, 0.05));

    ready_filter(&f, &c, 0, 0, 0);
    feed(&f, at(0, 1, 0, 10.0, 0), 750, 0.02, 0.02); /* 15 s at 20 ms */
    CHECK(NEAR(f.pitch_deg, 10.0, 0.05));

    c = cfg_with("filter_tau_s = 0.5\n");
    ready_filter(&f, &c, 0, 0, 0);
    feed(&f, at(0, 1, 0, 10.0, 0), 1500, DT, DT);
    CHECK(NEAR(f.pitch_deg, 5.0, 0.05));
}

static void test_gap_restarts(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;

    ready_filter(&f, &c, 0, 0, 0);
    feed(&f, at(0, 1, 0, 10.0, 0), 1500, DT, DT);
    CHECK(NEAR(f.pitch_deg, 10.0, 0.05));
    feed(&f, at(0, 1, 0, 10.0, 0), 1, DT, 0.5);   /* a 500 ms gap */
    CHECK(NEAR(f.pitch_deg, 0.0, 1e-6));
    feed(&f, at(0, 1, 0, 10.0, 0), 1, DT, 0.0);   /* a reconnect (dt = 0) */
    CHECK(NEAR(f.pitch_deg, 0.0, 1e-6));
    CHECK(f.bias_ready); /* the bias survives a reconnect */
}

static void test_accel_rejected_while_accelerating(void)
{
    struct imu_filter_cfg c = cfg_with("accel_reject_g = 0.15\n");
    struct imu_filter f;

    ready_filter(&f, &c, 0, 0, 0);
    /* |a| = 1.5 g: the accelerometer is ignored, the gyro alone integrates. */
    feed(&f, at(0, 1.5, 0, 10.0, 0), 50, DT, DT);
    CHECK(!f.accel_used);
    CHECK(NEAR(f.pitch_deg, 5.0, 0.01));
    /* |a| = 1.1 g is within the limit: corrected again. */
    feed(&f, at(0, 1.1, 0, 0, 0), 1, DT, DT);
    CHECK(f.accel_used);
}

static void test_bias_refresh(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;

    ready_filter(&f, &c, 1.0, 1.0, 1.0);
    /* The bias drifts by +0.4 deg/s; 21 s still with no tilt refreshes it
     * halfway (1.2), once. A movement first, so the still window starts
     * with the drifted bias. */
    feed(&f, at(0, 1, 1.4, 20.0, 1.4), 1, DT, DT);
    feed(&f, at(0, 1, 1.4, 1.4, 1.4), 2100, DT, DT);
    CHECK(f.bias_updates == 1);
    CHECK(NEAR(f.bias[1], 1.2, 1e-6));
    /* Motion resets the window: no refresh during movement. */
    for (int i = 0; i < 2500; i++) {
        struct mpu_reading r = at(0, 1, 1.4, i % 50 < 25 ? 8.0 : -5.0, 1.4);

        imu_filter_update(&f, &r, DT);
    }
    CHECK(f.bias_updates == 1);
}

static void test_motion(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct imu_filter f;

    ready_filter(&f, &c, 1.0, 1.0, 1.0);
    feed(&f, at(0, 1, 4.0, 5.0, 1.0), 1, DT, DT); /* corrected (3, 4, 0) */
    CHECK(NEAR(f.motion_dps, 5.0, 1e-9));
}

struct fixture_run {
    struct imu_filter f;
    int samples, valid_samples;
    double max_abs_pitch;
};

static void on_sample(void *arg, int64_t t_ns, double dt_s, const struct mpu_reading *r,
                      const char *label)
{
    struct fixture_run *run = arg;

    (void)t_ns;
    (void)label;
    imu_filter_update(&run->f, r, dt_s);
    run->samples++;
    if (run->f.valid) {
        run->valid_samples++;
        if (fabs(run->f.pitch_deg) > run->max_abs_pitch)
            run->max_abs_pitch = fabs(run->f.pitch_deg);
    }
}

/* The SYNTHETIC flat fixture (+z up, still) through the replay parser. */
static void test_fixture(void)
{
    struct imu_filter_cfg c = cfg_with("");
    struct fixture_run run;
    struct imu_replay_stats st;
    FILE *in = fopen("tests/fixtures/imu_flat_still.csv", "r");

    CHECK(in != NULL);
    if (!in)
        return;
    memset(&run, 0, sizeof run);
    imu_filter_init(&run.f, &c);
    CHECK(imu_replay_run(in, on_sample, &run, &st) == 0);
    fclose(in);
    CHECK(run.samples > 1000);
    CHECK(run.valid_samples > 0);
    CHECK(run.max_abs_pitch < 0.5);
}

int main(void)
{
    test_bias_and_still();
    test_movement_delays_bias();
    test_seated_sway_start();
    test_axes_unset();
    test_static_tilt();
    test_follows_rotation();
    test_tau_and_measured_dt();
    test_gap_restarts();
    test_accel_rejected_while_accelerating();
    test_bias_refresh();
    test_motion();
    test_fixture();
    if (failures) {
        fprintf(stderr, "test_imu_filter: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_imu_filter: all checks passed\n");
    return 0;
}
