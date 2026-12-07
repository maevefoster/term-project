/* Complementary filter. See imu_filter.h for how it works and DESIGN.md
 * "Complementary filter" for the reasoning and settings. */
#include "imu_filter.h"

#include <math.h>
#include <string.h>

#define RAD_TO_DEG (180.0 / 3.14159265358979323846)

/* Unit vector for an axis setting: +-1 x, +-2 y, +-3 z. */
static void axis_vec(double code, double v[3])
{
    v[0] = v[1] = v[2] = 0.0;
    v[posture_axis_index(code)] = posture_axis_sign(code);
}

static void cross(const double a[3], const double b[3], double out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static double dot(const double a[3], const double b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static int same_setting(double a, double b)
{
    return (isnan(a) && isnan(b)) || a == b;
}

void imu_filter_cfg_from_params(struct imu_filter_cfg *cfg, const struct posture_params *p)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->tau_s = posture_param_set(p->filter_tau_s) ? p->filter_tau_s : FILTER_DEFAULT_TAU_S;
    cfg->reject_g =
        posture_param_set(p->accel_reject_g) ? p->accel_reject_g : FILTER_DEFAULT_REJECT_G;
    cfg->bias_s = posture_param_set(p->gyro_bias_s) ? p->gyro_bias_s : FILTER_DEFAULT_BIAS_S;
    cfg->up_code = p->imu_up_axis;
    cfg->fwd_code = p->imu_forward_axis;
    /* The parser already rejects up == forward; check again for safety. */
    if (posture_param_set(p->imu_up_axis) && posture_param_set(p->imu_forward_axis) &&
        posture_axis_index(p->imu_up_axis) != posture_axis_index(p->imu_forward_axis)) {
        axis_vec(p->imu_up_axis, cfg->up);
        axis_vec(p->imu_forward_axis, cfg->fwd);
        /* Rotating "up" toward "forward" (leaning forward) is a positive
         * rotation about up x forward, so the gyro about this axis is the
         * pitch rate with forward positive. */
        cross(cfg->up, cfg->fwd, cfg->side);
        cfg->axes_set = 1;
    }
}

void imu_filter_init(struct imu_filter *f, const struct imu_filter_cfg *cfg)
{
    memset(f, 0, sizeof *f);
    f->cfg = *cfg;
    f->why = "measuring_bias";
    f->accel_tilt_deg = NAN;
}

void imu_filter_configure(struct imu_filter *f, const struct imu_filter_cfg *cfg)
{
    if (!same_setting(cfg->up_code, f->cfg.up_code) ||
        !same_setting(cfg->fwd_code, f->cfg.fwd_code)) {
        f->have_pitch = 0;       /* a different axis means a different angle */
        if (f->bias_ready)
            f->win.active = 0;   /* a refresh window's tilt check used the old axes */
    }
    f->cfg = *cfg;
}

static void win_start(struct still_window *w, const double g[3], double norm, double tilt)
{
    w->active = 1;
    memcpy(w->ref_g, g, sizeof w->ref_g);
    memcpy(w->sum_g, g, sizeof w->sum_g);
    w->ref_norm = norm;
    w->n = 1.0;
    w->secs = 0.0;
    w->tilt_start = tilt;
}

/* Still = no gyro axis (by more than gyro_dps) and not |a| moved noticeably
 * since the window began. Compared with the first sample, not with zero, so
 * it works before the bias is known. */
static int win_still(const struct still_window *w, const double g[3], double norm,
                     double gyro_dps)
{
    for (int i = 0; i < 3; i++)
        if (fabs(g[i] - w->ref_g[i]) > gyro_dps)
            return 0;
    return fabs(norm - w->ref_norm) <= FILTER_STILL_ACCEL_G;
}

static void win_add(struct still_window *w, const double g[3], double dt_s)
{
    for (int i = 0; i < 3; i++)
        w->sum_g[i] += g[i];
    w->n += 1.0;
    w->secs += dt_s;
}

/* Step 1: measure the bias at start-up, then refresh it on long still
 * stretches with no net tilt. */
static void track_bias(struct imu_filter *f, const double g[3], double norm, double tilt,
                       double dt_s, int restart)
{
    struct still_window *w = &f->win;
    /* Start-up: loose, so a seated person gets a pitch within seconds.
     * Refresh: strict, since it replaces a bias that already works. */
    double gyro_dps = f->bias_ready ? FILTER_STILL_GYRO_DPS : FILTER_START_STILL_GYRO_DPS;

    if (restart || !w->active || !win_still(w, g, norm, gyro_dps)) {
        win_start(w, g, norm, tilt);
        return;
    }
    win_add(w, g, dt_s);
    if (!f->bias_ready) {
        if (w->secs >= f->cfg.bias_s) {
            for (int i = 0; i < 3; i++)
                f->bias[i] = w->sum_g[i] / w->n;
            f->bias_ready = 1;
            f->have_pitch = 0; /* start pitch fresh with the bias known */
            w->active = 0;
        }
        return;
    }
    if (w->secs >= FILTER_REBIAS_S) {
        /* Without axes the tilt can't be checked; stillness alone is used. */
        int no_tilt = isnan(tilt) || isnan(w->tilt_start) ||
                      fabs(tilt - w->tilt_start) <= FILTER_REBIAS_MAX_TILT;

        if (no_tilt) {
            /* Halfway toward the new estimate: smooths a refresh that
             * caught a little real movement. */
            for (int i = 0; i < 3; i++)
                f->bias[i] = 0.5 * f->bias[i] + 0.5 * (w->sum_g[i] / w->n);
            f->bias_updates++;
        }
        win_start(w, g, norm, tilt);
    }
}

void imu_filter_update(struct imu_filter *f, const struct mpu_reading *r, double dt_s)
{
    const struct imu_filter_cfg *c = &f->cfg;
    double g[3] = { r->gx_dps, r->gy_dps, r->gz_dps };
    double a[3] = { r->ax_g, r->ay_g, r->az_g };
    double gc[3];
    double norm = sqrt(dot(a, a));
    double tilt = NAN;
    int restart = dt_s <= 0.0 || dt_s > FILTER_GAP_S;

    /* Step 2: accelerometer tilt, forward positive. */
    if (c->axes_set)
        tilt = atan2(-dot(a, c->fwd), dot(a, c->up)) * RAD_TO_DEG;
    f->accel_tilt_deg = tilt;

    track_bias(f, g, norm, tilt, dt_s, restart);
    for (int i = 0; i < 3; i++)
        gc[i] = g[i] - (f->bias_ready ? f->bias[i] : 0.0);
    f->motion_dps = sqrt(dot(gc, gc));

    if (!f->bias_ready) {
        f->valid = 0;
        f->why = "measuring_bias";
        return;
    }
    if (!c->axes_set) {
        f->valid = 0;
        f->have_pitch = 0;
        f->why = "axes_unset";
        return;
    }

    if (!f->have_pitch || restart) {
        /* Step 6: (re)start from the accelerometer. */
        f->pitch = tilt;
        f->have_pitch = 1;
        f->accel_used = 1;
    } else {
        /* Step 3: integrate the gyro over the measured dt. */
        f->pitch += dot(gc, c->side) * dt_s;
        /* Steps 4-5: pull toward the accelerometer unless accelerating. */
        f->accel_used = fabs(norm - 1.0) <= c->reject_g;
        if (f->accel_used) {
            double k = c->tau_s / (c->tau_s + dt_s);

            f->pitch = k * f->pitch + (1.0 - k) * tilt;
        }
    }
    f->pitch_deg = (float)f->pitch;
    f->valid = 1;
    f->why = "ok";
}
