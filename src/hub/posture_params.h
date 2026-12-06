/* Posture tolerance settings: the numbers the fusion code (fusion.c,
 * student-written) uses to decide GOOD vs SLOUCH, read from a text file so
 * they can be changed on a running system without rebuilding.
 *
 * File format (/etc/posture/posture.conf by default), one setting per line:
 *
 *     # comment
 *     slouch_on_deg  = 12      # trailing comments are allowed
 *     slouch_off_deg = unset   # "unset" or nothing after '=' leaves it unset
 *
 * Every name must be one of posture_param_defs[] (a misspelled name is an
 * error, not silently ignored), each at most once, each value a number
 * within that setting's range. A file with any error is rejected as a whole
 * and the previous settings stay in force; the error names the line.
 *
 * Unset settings are NAN: posture_param_set(x) says whether one was given.
 * The M2 design gives no numeric thresholds (CLAUDE.md section 8), so all
 * start unset until the team chooses them from measurements.
 *
 * Adding a setting: add a field to struct posture_params, then one row to
 * posture_param_defs[] in posture_params.c (name, field, range, unit, help).
 * Nothing else needs to change; hub logs and reloads it automatically.
 */
#ifndef POSTURE_PARAMS_H
#define POSTURE_PARAMS_H

#include <math.h>
#include <stddef.h>

#define POSTURE_CONFIG_DEFAULT "/etc/posture/posture.conf"
#define POSTURE_CONFIG_MAX     16384 /* bytes; a larger file is rejected */
#define POSTURE_ERR_MAX        160

/* Angles are deviations from the calibrated baseline in the "bad" direction,
 * in degrees; times in seconds. What exactly each one means is decided by
 * the fusion code that reads it (see DESIGN.md, "Posture tolerance
 * settings"). */
struct posture_params {
    double calib_hold_s;          /* sitting upright this long sets the baseline */

    /* Both sensors usable. */
    double slouch_on_deg;         /* IMU pitch deviation that counts as bad */
    double slouch_off_deg;        /* ... and that counts as good again (<= on) */
    double cva_on_deg;            /* camera CVA deviation that counts as bad */
    double cva_off_deg;           /* ... and good again (<= on) */
    double min_cva_confidence;    /* ignore CVA readings below this confidence */
    double slouch_dwell_s;        /* bad for this long before SLOUCH (design: 5 s) */
    double good_dwell_s;          /* good for this long before GOOD again */

    /* DEGRADED(imu-only): stricter values, camera unavailable. */
    double imu_only_slouch_on_deg;
    double imu_only_slouch_off_deg;
    double imu_only_slouch_dwell_s;

    /* DEGRADED(cam-only): stricter values, IMU unavailable. */
    double cam_only_cva_on_deg;
    double cam_only_cva_off_deg;
    double cam_only_slouch_dwell_s;
};

struct posture_param_def {
    const char *name;
    size_t offset;    /* of the double in struct posture_params */
    double min, max;  /* allowed range, inclusive */
    const char *unit;
    const char *help;
};

extern const struct posture_param_def posture_param_defs[];
extern const size_t posture_param_count;

static inline int posture_param_set(double v)
{
    return !isnan(v);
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

/* Writes "name=value" pairs (unset ones as "name=unset") for settings
 * from index *next on, as many as fit in cap, and advances *next. Returns
 * the number written, so a caller can split them over several log records. */
size_t posture_params_format(const struct posture_params *p, size_t *next, char *buf, size_t cap);

/* Writes the settings that differ as "name=old->new" pairs, as many as fit,
 * and returns how many differ in total (0: identical). */
size_t posture_params_diff(const struct posture_params *a, const struct posture_params *b,
                           char *buf, size_t cap);

/* Applies one "name=value" (or "name=unset") on top of *p, for trying a
 * value offline (fusion_replay --set). Same checks as the file; on error *p
 * is unchanged and err says why. */
int posture_params_apply(struct posture_params *p, const char *assignment, char *err,
                         size_t err_cap);

/* Number of settings that are set. */
size_t posture_params_count_set(const struct posture_params *p);

#endif
