/* Fusion state machine. See fusion.h for the steps and DESIGN.md "Fusion
 * state machine" for the reasoning and settings. Every number that is a
 * team decision comes from posture.conf (in->params). */
#include "fusion.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define SET(x) posture_param_set(x)

/* Settings in seconds, used as whole ticks (hub ticks once a second). */
static int ticks(double secs)
{
    return (int)ceil(secs);
}

static void reset_timers(struct fusion_state *s)
{
    s->imu_bad = s->cva_bad = 0;
    s->bad_s = s->good_s = 0;
    s->away_ticks = 0;
    s->rezero_s = 0;
}

void fusion_init(struct fusion_state *s)
{
    memset(s, 0, sizeof *s);
    s->state = POSTURE_UNKNOWN;
    s->base_cva = NAN;
}

void fusion_restore(struct fusion_state *s, double pitch_base, double cva_base)
{
    s->calibrated = 1;
    s->calibrating = 0;
    s->base_pitch = pitch_base;
    s->base_cva = cva_base;
    reset_timers(s);
}

static void start_calibration(struct fusion_state *s)
{
    s->calibrating = 1;
    s->calib_ticks = 0;
    s->calib_n_cva = 0;
    s->calib_sum_pitch = s->calib_sum_cva = 0.0;
}

static void calib_add_first(struct fusion_state *s, double pitch)
{
    s->calib_ticks = 1;
    s->calib_sum_pitch = pitch;
    s->calib_min = s->calib_max = pitch;
    s->calib_n_cva = 0;
    s->calib_sum_cva = 0.0;
}

/* Step 1. Returns 1 while calibrating (the tick's output is then final). */
static int calibrate(struct fusion_state *s, const struct fusion_input *in, int imu_ok,
                     int cam_conf_ok, struct fusion_output *out)
{
    const struct posture_params *p = in->params;
    int need;

    if (in->calibrate_request)
        start_calibration(s);
    else if (!s->calibrated && !s->calibrating)
        start_calibration(s);
    if (!s->calibrating)
        return 0;

    s->state = POSTURE_UNKNOWN;
    out->calibrating = 1;
    if (!SET(p->calib_hold_s) || !SET(p->calib_still_deg)) {
        snprintf(out->note, sizeof out->note, "set calib_hold_s and calib_still_deg");
        return 1;
    }
    need = ticks(p->calib_hold_s);
    out->calib_total_s = need;
    if (!imu_ok) {
        s->calib_ticks = 0; /* the hold must be continuous */
        snprintf(out->note, sizeof out->note, "calibrating: waiting for IMU pitch");
        return 1;
    }

    if (s->calib_ticks == 0) {
        calib_add_first(s, in->pitch_deg);
    } else {
        double lo = fmin(s->calib_min, in->pitch_deg), hi = fmax(s->calib_max, in->pitch_deg);

        if (hi - lo > p->calib_still_deg) {
            /* Moved too much: start the hold again from this tick. */
            calib_add_first(s, in->pitch_deg);
            out->calib_done_s = 1;
            snprintf(out->note, sizeof out->note, "calibrating: moved %.1f deg, hold still",
                     hi - lo);
            return 1;
        }
        s->calib_min = lo;
        s->calib_max = hi;
        s->calib_sum_pitch += in->pitch_deg;
        s->calib_ticks++;
    }
    if (cam_conf_ok) {
        s->calib_sum_cva += in->cva_deg;
        s->calib_n_cva++;
    }
    out->calib_done_s = s->calib_ticks;
    if (s->calib_ticks < need) {
        snprintf(out->note, sizeof out->note, "calibrating %d/%d s: sit upright and still",
                 s->calib_ticks, need);
        return 1;
    }

    /* Hold complete. A camera baseline needs markers for at least half of it. */
    s->base_pitch = s->calib_sum_pitch / s->calib_ticks;
    s->base_cva = 2 * s->calib_n_cva >= s->calib_ticks ? s->calib_sum_cva / s->calib_n_cva : NAN;
    s->calibrated = 1;
    s->calibrating = 0;
    reset_timers(s);
    out->calib_changed = 1;
    snprintf(out->event_name, sizeof out->event_name, "CALIBRATED");
    if (isnan(s->base_cva))
        snprintf(out->event, sizeof out->event,
                 "pitch_base_deg=%.2f pitch_range_deg=%.2f cva_base_deg=none hold_s=%d",
                 s->base_pitch, s->calib_max - s->calib_min, s->calib_ticks);
    else
        snprintf(out->event, sizeof out->event,
                 "pitch_base_deg=%.2f pitch_range_deg=%.2f cva_base_deg=%.2f cva_samples=%d "
                 "hold_s=%d", s->base_pitch, s->calib_max - s->calib_min, s->base_cva,
                 s->calib_n_cva, s->calib_ticks);
    snprintf(out->note, sizeof out->note, "calibrated");
    return 1;
}

/* Step 3. Returns 1 if the state is AWAY this tick. */
static int check_away(struct fusion_state *s, const struct fusion_input *in,
                      struct fusion_output *out)
{
    const struct posture_params *p = in->params;

    if (!SET(p->away_motion_dps) || !SET(p->away_s) || !in->cam_no_markers) {
        /* AWAY off, or markers back / camera gone: leave AWAY. */
        s->away_ticks = 0;
        if (s->state == POSTURE_AWAY) {
            s->state = POSTURE_UNKNOWN;
            s->bad_s = s->good_s = 0;
        }
        return 0;
    }
    if (s->state == POSTURE_AWAY) {
        snprintf(out->note, sizeof out->note, "away: no markers");
        return 1;
    }
    if (in->imu_usable && in->motion_dps >= p->away_motion_dps)
        s->away_ticks++;
    if (s->away_ticks >= ticks(p->away_s)) {
        s->state = POSTURE_AWAY;
        s->bad_s = s->good_s = 0;
        snprintf(out->note, sizeof out->note, "no markers and moving (%d s >= %.0f deg/s)",
                 s->away_ticks, p->away_motion_dps);
        return 1;
    }
    return 0;
}

/* Step 5: dead band. */
static void update_flag(int *flag, double dev, double on, double off)
{
    if (dev >= on)
        *flag = 1;
    else if (dev <= off)
        *flag = 0;
}

static int missing(struct fusion_output *out, const char *name)
{
    snprintf(out->note, sizeof out->note, "set %s", name);
    return 1;
}

void fusion_step(struct fusion_state *s, const struct fusion_input *in, struct fusion_output *out)
{
    const struct posture_params *p = in->params;
    double on = NAN, off = NAN, con = NAN, coff = NAN, dwell = NAN;
    int imu_ok = in->imu_usable && in->pitch_valid;
    int cam_conf_ok = in->cam_usable &&
                      (!SET(p->min_cva_confidence) || in->cva_confidence >= p->min_cva_confidence);
    int use_or = SET(p->fusion_rule) && (int)p->fusion_rule == POSTURE_RULE_OR;
    int cam_ok, bad;

    memset(out, 0, sizeof *out);
    out->rule = "none";
    out->pitch_dev = out->cva_dev = NAN;
    out->pitch_on = out->pitch_off = out->cva_on = out->cva_off = NAN;

    if (calibrate(s, in, imu_ok, cam_conf_ok, out)) {
        out->state = s->state;
        return;
    }

    /* Step 2: deviations from the baseline. */
    cam_ok = cam_conf_ok && !isnan(s->base_cva);
    if (imu_ok)
        out->pitch_dev = in->pitch_deg - s->base_pitch;
    if (cam_ok)
        out->cva_dev = s->base_cva - in->cva_deg;

    if (check_away(s, in, out)) {
        out->state = s->state;
        return;
    }

    /* Step 4: which rule, with which settings. */
    if (imu_ok && cam_ok) {
        out->rule = "both";
        on = p->slouch_on_deg, off = p->slouch_off_deg;
        con = p->cva_on_deg, coff = p->cva_off_deg;
        dwell = p->slouch_dwell_s;
        if (!SET(on) && missing(out, "slouch_on_deg")) goto unknown;
        if (!SET(off) && missing(out, "slouch_off_deg")) goto unknown;
        if (!SET(con) && missing(out, "cva_on_deg")) goto unknown;
        if (!SET(coff) && missing(out, "cva_off_deg")) goto unknown;
        if (!SET(dwell) && missing(out, "slouch_dwell_s")) goto unknown;
    } else if (imu_ok) {
        out->rule = "imu-only";
        on = p->imu_only_slouch_on_deg, off = p->imu_only_slouch_off_deg;
        dwell = p->imu_only_slouch_dwell_s;
        if (!SET(on) && missing(out, "imu_only_slouch_on_deg")) goto unknown;
        if (!SET(off) && missing(out, "imu_only_slouch_off_deg")) goto unknown;
        if (!SET(dwell) && missing(out, "imu_only_slouch_dwell_s")) goto unknown;
    } else if (cam_ok) {
        out->rule = "cam-only";
        con = p->cam_only_cva_on_deg, coff = p->cam_only_cva_off_deg;
        dwell = p->cam_only_slouch_dwell_s;
        if (!SET(con) && missing(out, "cam_only_cva_on_deg")) goto unknown;
        if (!SET(coff) && missing(out, "cam_only_cva_off_deg")) goto unknown;
        if (!SET(dwell) && missing(out, "cam_only_slouch_dwell_s")) goto unknown;
    } else if (in->cam_gap && !isnan(s->base_cva)) {
        /* Camera-only, and the camera still counts but has no CVA this tick
         * (a gap longer than cam_hold_s, shorter than cam_lost_s). F1 showed
         * that resetting here keeps camera-only from ever reaching the 5 s
         * dwell; pausing keeps the state and both timers as they are, so a
         * slouch on both sides of the gap still adds up. */
        out->rule = "cam-only";
        snprintf(out->note, sizeof out->note, "cam-only: camera gap, timers paused (%s %d s)",
                 s->bad_s ? "bad" : "good", s->bad_s ? s->bad_s : s->good_s);
        out->state = s->state;
        return;
    } else {
        snprintf(out->note, sizeof out->note, "no usable sensor");
        goto unknown;
    }
    if (!SET(p->good_dwell_s) && missing(out, "good_dwell_s"))
        goto unknown;
    out->pitch_on = on, out->pitch_off = off, out->cva_on = con, out->cva_off = coff;

    /* Step 5: per-sensor flags; step 4's AND / single-sensor rule. */
    if (imu_ok)
        update_flag(&s->imu_bad, out->pitch_dev, on, off);
    if (cam_ok)
        update_flag(&s->cva_bad, out->cva_dev, con, coff);
    if (imu_ok && cam_ok)
        /* fusion_rule: AND (M2, also when unset) needs both sensors bad;
         * OR needs either (team decision 2026-12-07: a setting, so both can
         * be scored on the same fused session before one is chosen). */
        bad = use_or ? s->imu_bad || s->cva_bad : s->imu_bad && s->cva_bad;
    else if (imu_ok)
        bad = s->imu_bad;
    else
        bad = s->cva_bad;

    /* Step 6: dwell. */
    if (bad) {
        s->bad_s++;
        s->good_s = 0;
        if (s->state != POSTURE_SLOUCH && s->bad_s >= ticks(dwell))
            s->state = POSTURE_SLOUCH;
    } else {
        s->good_s++;
        s->bad_s = 0;
        if (s->state != POSTURE_GOOD && s->good_s >= ticks(p->good_dwell_s))
            s->state = POSTURE_GOOD;
    }

    /* Step 7: re-zero the IMU when the camera keeps saying good. */
    if (imu_ok && cam_ok && SET(p->rezero_after_s)) {
        if (out->cva_dev <= coff && out->pitch_dev >= off)
            s->rezero_s++;
        else
            s->rezero_s = 0;
        if (s->rezero_s >= ticks(p->rezero_after_s)) {
            double delta = out->pitch_dev;

            s->base_pitch += delta;
            s->rezero_s = 0;
            s->imu_bad = 0;
            out->pitch_dev = 0.0;
            out->calib_changed = 1;
            snprintf(out->event_name, sizeof out->event_name, "IMU_REZERO");
            snprintf(out->event, sizeof out->event,
                     "delta_deg=%.2f pitch_base_deg=%.2f after_s=%d cva_dev_deg=%.2f", delta,
                     s->base_pitch, ticks(p->rezero_after_s), out->cva_dev);
        }
    }

    if (s->state == POSTURE_UNKNOWN)
        snprintf(out->note, sizeof out->note, "%s: deciding (%s %d s)", out->rule,
                 bad ? "bad" : "good", bad ? s->bad_s : s->good_s);
    else if (imu_ok && cam_ok)
        snprintf(out->note, sizeof out->note, "both/%s pitch_dev=%+.1f cva_dev=%+.1f %s=%d s",
                 use_or ? "or" : "and", out->pitch_dev, out->cva_dev, bad ? "bad" : "good",
                 bad ? s->bad_s : s->good_s);
    else if (imu_ok)
        snprintf(out->note, sizeof out->note, "%s pitch_dev=%+.1f on=%g off=%g %s=%d s",
                 out->rule, out->pitch_dev, on, off, bad ? "bad" : "good",
                 bad ? s->bad_s : s->good_s);
    else
        snprintf(out->note, sizeof out->note, "%s cva_dev=%+.1f on=%g off=%g %s=%d s", out->rule,
                 out->cva_dev, con, coff, bad ? "bad" : "good", bad ? s->bad_s : s->good_s);
    out->state = s->state;
    return;

unknown:
    /* No decision this tick: forget partial timers so a later decision
     * starts fresh. */
    s->state = POSTURE_UNKNOWN;
    s->bad_s = s->good_s = 0;
    out->state = s->state;
}
