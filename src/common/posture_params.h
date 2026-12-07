/* Posture settings: every number the filter (imu_proc) and the fusion
 * state machine (hub) use that is a team decision rather than a fact,
 * read from a text file so it can be changed on a running system without
 * rebuilding. Both processes read the same file and reload it when saved.
 *
 * File format (/etc/posture/posture.conf by default), one setting per line:
 *
 *     # comment
 *     slouch_on_deg  = 12      # trailing comments are allowed
 *     slouch_off_deg = unset   # "unset" or nothing after '=' leaves it unset
 *     imu_up_axis    = -y      # axis settings take +x -x +y -y +z -z
 *     fusion_rule    = and     # choice settings take one of their words
 *
 * Every name must be one of posture_param_defs[] (a misspelled name is an
 * error, not silently ignored), each at most once, each value valid for
 * its kind and within its range. A file with any error is rejected as a
 * whole and the previous settings stay in force; the error names the line.
 *
 * Unset settings are NAN: posture_param_set(x) says whether one was given.
 * Axis settings are stored as +-1 (x), +-2 (y), +-3 (z); choice settings
 * (fusion_rule = and | or) as 1, 2, ... in the order of their choices.
 *
 * Adding a setting: add a field to struct posture_params, then one row to
 * posture_param_defs[] in posture_params.c (name, field, kind, range, unit,
 * help). Parsing, range checks, logging and reloads then cover it.
 */
#ifndef POSTURE_PARAMS_H
#define POSTURE_PARAMS_H

#include <math.h>
#include <stddef.h>

#define POSTURE_CONFIG_DEFAULT "/etc/posture/posture.conf"
#define POSTURE_CONFIG_MAX     16384 /* bytes; a larger file is rejected */
#define POSTURE_ERR_MAX        160

/* Angles are deviations from the calibrated baseline in the "bad" (forward)
 * direction, in degrees; times in seconds. DESIGN.md, "Posture settings",
 * explains each one. */
struct posture_params {
    /* Complementary filter (imu_proc). */
    double imu_up_axis;           /* board axis pointing up when sitting upright */
    double imu_forward_axis;      /* board axis pointing forward (out of the chest) */
    double filter_tau_s;          /* how long the gyro is trusted over the accelerometer */
    double accel_reject_g;        /* | |a| - 1 g | above this: moving, skip accel correction */
    double gyro_bias_s;           /* still for this long at start-up measures the gyro bias */

    /* Calibration (hub). */
    double calib_hold_s;          /* sitting upright this long sets the baseline */
    double calib_still_deg;       /* pitch must stay within this range during the hold */

    /* Both sensors usable. */
    double slouch_on_deg;         /* IMU pitch deviation that counts as bad */
    double slouch_off_deg;        /* ... and that counts as good again (<= on) */
    double cva_on_deg;            /* camera CVA deviation that counts as bad */
    double cva_off_deg;           /* ... and good again (<= on) */
    double min_cva_confidence;    /* ignore CVA readings below this confidence */
    double slouch_dwell_s;        /* bad for this long before SLOUCH (design: 5 s) */
    double good_dwell_s;          /* good for this long before GOOD again */
    double fusion_rule;           /* POSTURE_RULE_AND (M2) or _OR; unset: AND */

    /* Camera gate (hub): when the camera counts for fusion and for the mode.
     * Unset: no gate (the latest camera message decides, as before). */
    double cam_acquire_s;         /* valid CVA this long in a row before the camera counts */
    double cam_lost_s;            /* no valid CVA this long before it stops counting (M2: 10 s) */
    double cam_hold_s;            /* last valid CVA used up to this old; unset: no hold */

    /* DEGRADED(imu-only): stricter values, camera unavailable. */
    double imu_only_slouch_on_deg;
    double imu_only_slouch_off_deg;
    double imu_only_slouch_dwell_s;

    /* DEGRADED(cam-only): stricter values, IMU unavailable. */
    double cam_only_cva_on_deg;
    double cam_only_cva_off_deg;
    double cam_only_slouch_dwell_s;

    /* AWAY: no markers and large IMU motion (design). Unset: AWAY is off. */
    double away_motion_dps;       /* IMU motion at or above this counts as "large" */
    double away_s;                /* ... for this long, with no markers, gives AWAY */

    /* IMU re-zero from the camera (design: 60 s). */
    double rezero_after_s;
};

enum posture_param_kind {
    POSTURE_PARAM_NUMBER,
    POSTURE_PARAM_AXIS,   /* +x -x +y -y +z -z */
    POSTURE_PARAM_CHOICE, /* one word of `choices`, stored as 1, 2, ... */
};

/* fusion_rule values (POSTURE_PARAM_CHOICE "and|or"). */
#define POSTURE_RULE_AND 1
#define POSTURE_RULE_OR  2

struct posture_param_def {
    const char *name;
    size_t offset;    /* of the double in struct posture_params */
    enum posture_param_kind kind;
    double min, max;  /* allowed range, inclusive (numbers only) */
    const char *unit;
    const char *help;
    const char *choices; /* "and|or" for a choice setting, else NULL */
};

extern const struct posture_param_def posture_param_defs[];
extern const size_t posture_param_count;

static inline int posture_param_set(double v)
{
    return !isnan(v);
}

/* Axis settings: index 0..2 (x, y, z) and sign +-1 of a stored axis code. */
static inline int posture_axis_index(double code)
{
    return (int)fabs(code) - 1;
}

static inline int posture_axis_sign(double code)
{
    return code < 0 ? -1 : 1;
}

/* Value of setting i (index into posture_param_defs). */
double posture_param_get(const struct posture_params *p, size_t i);

/* All settings unset. */
void posture_params_clear(struct posture_params *p);

/* Parses `len` bytes of file text into *out (cleared first). Returns 0, or
 * -1 with a message such as "line 4: unknown setting 'slouch_on'" in err. */
int posture_params_parse(const char *text, size_t len, struct posture_params *out, char *err,
                         size_t err_cap);

/* Reads and parses `path`. Returns 0; -1 if the file can't be read (errno
 * set, ENOENT if missing; err describes it); -2 if its contents are invalid
 * (err says why). *out is only written on success. */
int posture_params_load(const char *path, struct posture_params *out, char *err, size_t err_cap);

/* Applies one "name=value" (or "name=unset") on top of *p, for trying a
 * value offline (--set). Same checks as the file; on error *p is unchanged
 * and err says why. */
int posture_params_apply(struct posture_params *p, const char *assignment, char *err,
                         size_t err_cap);

/* Applies n assignments in order (a later one wins over an earlier one for
 * the same name), then checks the on/off pairs and axes once on the result,
 * so the order of several --set options doesn't matter. On error *p is
 * unchanged and err names the assignment or the pair at fault. */
int posture_params_apply_all(struct posture_params *p, const char *const *assignments, int n,
                             char *err, size_t err_cap);

/* Writes "name=value" pairs (unset ones as "name=unset") for settings
 * from index *next on, as many as fit in cap, and advances *next. Returns
 * the number written, so a caller can split them over several log records. */
size_t posture_params_format(const struct posture_params *p, size_t *next, char *buf, size_t cap);

/* Writes the settings that differ as "name=old->new" pairs, as many as fit,
 * and returns how many differ in total (0: identical). */
size_t posture_params_diff(const struct posture_params *a, const struct posture_params *b,
                           char *buf, size_t cap);

/* Number of settings that are set. */
size_t posture_params_count_set(const struct posture_params *p);

/* The value of one setting as text: "12", "-y" or "unset". */
void posture_param_text(size_t i, double v, char *out, size_t cap);

/* What identifies one version of the settings file: a save (in place or by
 * rename, as most editors do) changes at least one of these. Checked once
 * a second by hub and imu_proc to reload after an edit. */
struct posture_file_id {
    int exists;
    unsigned long long dev, ino;
    long long size, mtime_s;
    long mtime_ns;
};

void posture_file_id_read(const char *path, struct posture_file_id *id);
int posture_file_id_same(const struct posture_file_id *a, const struct posture_file_id *b);

#endif
