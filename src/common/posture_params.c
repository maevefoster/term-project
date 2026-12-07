#include "posture_params.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define LINE_MAX_LEN 255

#define NUM(field, lo, hi, unit, help) \
    { #field, offsetof(struct posture_params, field), POSTURE_PARAM_NUMBER, (lo), (hi), (unit), (help), NULL }
#define AXIS(field, help) \
    { #field, offsetof(struct posture_params, field), POSTURE_PARAM_AXIS, -3, 3, "", (help), NULL }
#define CHOICE(field, words, help) \
    { #field, offsetof(struct posture_params, field), POSTURE_PARAM_CHOICE, 1, 9, "", (help), (words) }

/* The settings both processes know. Ranges only catch typos (a 900 instead
 * of 9.0); choosing values is a team decision recorded in DESIGN.md. */
const struct posture_param_def posture_param_defs[] = {
    AXIS(imu_up_axis, "board axis pointing up when sitting upright"),
    AXIS(imu_forward_axis, "board axis pointing forward, out of the chest"),
    NUM(filter_tau_s, 0.05, 30, "s", "filter time constant: gyro trusted this long"),
    NUM(accel_reject_g, 0.01, 1, "g", "skip accel correction when |a| is off 1 g by more"),
    NUM(gyro_bias_s, 0.5, 60, "s", "still this long to measure the gyro bias"),
    NUM(calib_hold_s, 1, 60, "s", "sitting upright this long sets the baseline"),
    NUM(calib_still_deg, 0.5, 30, "deg", "pitch range allowed during the calibration hold"),
    NUM(slouch_on_deg, 0, 90, "deg", "pitch deviation that counts as bad"),
    NUM(slouch_off_deg, 0, 90, "deg", "pitch deviation that counts as good again"),
    NUM(cva_on_deg, 0, 90, "deg", "CVA deviation that counts as bad"),
    NUM(cva_off_deg, 0, 90, "deg", "CVA deviation that counts as good again"),
    NUM(min_cva_confidence, 0, 1, "", "CVA readings below this confidence are ignored"),
    NUM(slouch_dwell_s, 0, 120, "s", "bad for this long before SLOUCH"),
    NUM(good_dwell_s, 0, 120, "s", "good for this long before GOOD again"),
    CHOICE(fusion_rule, "and|or", "both sensors: bad needs pitch AND CVA (M2), or either (or)"),
    NUM(cam_acquire_s, 0, 60, "s", "valid CVA this long in a row before the camera counts"),
    NUM(cam_lost_s, 0, 120, "s", "no valid CVA this long before the camera stops counting"),
    NUM(cam_hold_s, 0, 10, "s", "while it counts, use the last valid CVA up to this old (unset: no hold)"),
    NUM(imu_only_slouch_on_deg, 0, 90, "deg", "IMU-only: pitch deviation that counts as bad"),
    NUM(imu_only_slouch_off_deg, 0, 90, "deg", "IMU-only: pitch deviation good again"),
    NUM(imu_only_slouch_dwell_s, 0, 120, "s", "IMU-only: bad for this long before SLOUCH"),
    NUM(cam_only_cva_on_deg, 0, 90, "deg", "camera-only: CVA deviation that counts as bad"),
    NUM(cam_only_cva_off_deg, 0, 90, "deg", "camera-only: CVA deviation good again"),
    NUM(cam_only_slouch_dwell_s, 0, 120, "s", "camera-only: bad for this long before SLOUCH"),
    NUM(away_motion_dps, 0, 2000, "deg/s", "IMU motion that counts as large (AWAY)"),
    NUM(away_s, 1, 600, "s", "no markers and large motion this long gives AWAY"),
    NUM(rezero_after_s, 1, 3600, "s", "camera good, IMU off baseline this long: re-zero"),
};
const size_t posture_param_count = sizeof posture_param_defs / sizeof posture_param_defs[0];

/* Pairs where the "good again" value must not be above the "bad" value,
 * otherwise there is no band between them and the state would flicker. */
static const struct {
    const char *on, *off;
} pairs[] = {
    { "slouch_on_deg", "slouch_off_deg" },
    { "cva_on_deg", "cva_off_deg" },
    { "imu_only_slouch_on_deg", "imu_only_slouch_off_deg" },
    { "cam_only_cva_on_deg", "cam_only_cva_off_deg" },
};

static double *field(struct posture_params *p, size_t i)
{
    return (double *)(void *)((char *)p + posture_param_defs[i].offset);
}

double posture_param_get(const struct posture_params *p, size_t i)
{
    const double *v = (const double *)(const void *)((const char *)p + posture_param_defs[i].offset);

    return *v;
}

static long find_def(const char *name)
{
    for (size_t i = 0; i < posture_param_count; i++)
        if (strcmp(posture_param_defs[i].name, name) == 0)
            return (long)i;
    return -1;
}

void posture_params_clear(struct posture_params *p)
{
    for (size_t i = 0; i < posture_param_count; i++)
        *field(p, i) = NAN;
}

/* Word number n (1-based) of "a|b|c" into out; "?" if there is none. */
static void choice_word(const char *choices, int n, char *out, size_t cap)
{
    const char *s = choices;

    for (int k = 1; s && k < n; k++) {
        s = strchr(s, '|');
        if (s)
            s++;
    }
    if (!s || n < 1) {
        snprintf(out, cap, "?");
        return;
    }
    snprintf(out, cap, "%.*s", (int)strcspn(s, "|"), s);
}

/* The 1-based number of `word` in "a|b|c" (any case), or 0. */
static int parse_choice(const char *choices, const char *word)
{
    const char *s = choices;
    size_t wl = strlen(word);

    for (int k = 1; s && *s; k++) {
        size_t n = strcspn(s, "|");

        if (n == wl && strncasecmp(s, word, n) == 0)
            return k;
        s += n;
        if (*s == '|')
            s++;
    }
    return 0;
}

void posture_param_text(size_t i, double v, char *out, size_t cap)
{
    if (!posture_param_set(v))
        snprintf(out, cap, "unset");
    else if (posture_param_defs[i].kind == POSTURE_PARAM_AXIS)
        snprintf(out, cap, "%c%c", v < 0 ? '-' : '+', "xyz"[posture_axis_index(v)]);
    else if (posture_param_defs[i].kind == POSTURE_PARAM_CHOICE)
        choice_word(posture_param_defs[i].choices, (int)v, out, cap);
    else
        snprintf(out, cap, "%g", v);
}

static char *trim(char *s)
{
    char *end;

    while (*s == ' ' || *s == '\t')
        s++;
    end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
        *--end = '\0';
    return s;
}

/* "+x", "-y", "z" (= "+z"), any case -> +-1, +-2, +-3; 0 if not an axis. */
static int parse_axis(const char *s)
{
    int sign = 1;

    if (*s == '+' || *s == '-')
        sign = *s++ == '-' ? -1 : 1;
    if (s[0] == '\0' || s[1] != '\0')
        return 0;
    switch (tolower((unsigned char)s[0])) {
    case 'x': return sign * 1;
    case 'y': return sign * 2;
    case 'z': return sign * 3;
    default:  return 0;
    }
}

/* Parses one line (already without its '\n'). */
static int parse_line(char *line, long lineno, struct posture_params *p, int *seen, char *err,
                      size_t err_cap)
{
    char *hash = strchr(line, '#');
    char *eq, *name, *val, *end;
    long i;
    double v;

    if (hash)
        *hash = '\0';
    line = trim(line);
    if (line[0] == '\0')
        return 0;
    eq = strchr(line, '=');
    if (!eq) {
        snprintf(err, err_cap, "line %ld: expected 'name = value'", lineno);
        return -1;
    }
    *eq = '\0';
    name = trim(line);
    val = trim(eq + 1);
    i = find_def(name);
    if (i < 0) {
        snprintf(err, err_cap, "line %ld: unknown setting '%.40s'", lineno, name);
        return -1;
    }
    if (seen[i]) {
        snprintf(err, err_cap, "line %ld: '%s' is set twice", lineno, posture_param_defs[i].name);
        return -1;
    }
    seen[i] = 1;
    if (val[0] == '\0' || strcmp(val, "unset") == 0) {
        *field(p, (size_t)i) = NAN;
        return 0;
    }
    if (posture_param_defs[i].kind == POSTURE_PARAM_AXIS) {
        int code = parse_axis(val);

        if (code == 0) {
            snprintf(err, err_cap, "line %ld: '%s' value '%.20s' is not an axis (+x -x +y -y +z -z)",
                     lineno, posture_param_defs[i].name, val);
            return -1;
        }
        *field(p, (size_t)i) = code;
        return 0;
    }
    if (posture_param_defs[i].kind == POSTURE_PARAM_CHOICE) {
        int k = parse_choice(posture_param_defs[i].choices, val);

        if (k == 0) {
            snprintf(err, err_cap, "line %ld: '%s' value '%.20s' is not one of %s", lineno,
                     posture_param_defs[i].name, val, posture_param_defs[i].choices);
            return -1;
        }
        *field(p, (size_t)i) = k;
        return 0;
    }
    errno = 0;
    v = strtod(val, &end);
    if (end == val || *end != '\0' || errno == ERANGE || !isfinite(v)) {
        snprintf(err, err_cap, "line %ld: '%s' value '%.20s' is not a number", lineno,
                 posture_param_defs[i].name, val);
        return -1;
    }
    if (v < posture_param_defs[i].min || v > posture_param_defs[i].max) {
        snprintf(err, err_cap, "line %ld: '%s' = %g is outside %g..%g", lineno,
                 posture_param_defs[i].name, v, posture_param_defs[i].min,
                 posture_param_defs[i].max);
        return -1;
    }
    *field(p, (size_t)i) = v;
    return 0;
}

static int check_pairs(const struct posture_params *p, char *err, size_t err_cap)
{
    for (size_t k = 0; k < sizeof pairs / sizeof pairs[0]; k++) {
        double on = posture_param_get(p, (size_t)find_def(pairs[k].on));
        double off = posture_param_get(p, (size_t)find_def(pairs[k].off));

        if (posture_param_set(on) && posture_param_set(off) && off > on) {
            snprintf(err, err_cap, "%s (%g) must not be above %s (%g)", pairs[k].off, off,
                     pairs[k].on, on);
            return -1;
        }
    }
    /* Up and forward must be two different board axes. */
    if (posture_param_set(p->imu_up_axis) && posture_param_set(p->imu_forward_axis) &&
        posture_axis_index(p->imu_up_axis) == posture_axis_index(p->imu_forward_axis)) {
        snprintf(err, err_cap, "imu_up_axis and imu_forward_axis must be different axes");
        return -1;
    }
    return 0;
}

int posture_params_parse(const char *text, size_t len, struct posture_params *out, char *err,
                         size_t err_cap)
{
    int seen[sizeof posture_param_defs / sizeof posture_param_defs[0]];
    char line[LINE_MAX_LEN + 1];
    size_t pos = 0;
    long lineno = 0;

    memset(seen, 0, sizeof seen);
    posture_params_clear(out);
    if (err_cap > 0)
        err[0] = '\0';
    if (memchr(text, '\0', len)) {
        snprintf(err, err_cap, "file contains a NUL byte (not a text file?)");
        return -1;
    }
    while (pos < len) {
        const char *nl = memchr(text + pos, '\n', len - pos);
        size_t n = nl ? (size_t)(nl - (text + pos)) : len - pos;

        lineno++;
        if (n > LINE_MAX_LEN) {
            snprintf(err, err_cap, "line %ld: longer than %d characters", lineno, LINE_MAX_LEN);
            return -1;
        }
        memcpy(line, text + pos, n);
        line[n] = '\0';
        if (parse_line(line, lineno, out, seen, err, err_cap) < 0)
            return -1;
        pos += n + 1;
    }
    return check_pairs(out, err, err_cap);
}

int posture_params_load(const char *path, struct posture_params *out, char *err, size_t err_cap)
{
    static char buf[POSTURE_CONFIG_MAX + 1];
    struct posture_params tmp;
    FILE *f = fopen(path, "r");
    size_t n;
    int saved;

    if (!f) {
        saved = errno;
        snprintf(err, err_cap, "cannot open: %s", strerror(saved));
        errno = saved;
        return -1;
    }
    n = fread(buf, 1, sizeof buf, f);
    if (ferror(f)) {
        saved = errno ? errno : EIO;
        fclose(f);
        snprintf(err, err_cap, "read error: %s", strerror(saved));
        errno = saved;
        return -1;
    }
    fclose(f);
    if (n > POSTURE_CONFIG_MAX) {
        snprintf(err, err_cap, "file larger than %d bytes", POSTURE_CONFIG_MAX);
        return -2;
    }
    if (posture_params_parse(buf, n, &tmp, err, err_cap) < 0)
        return -2;
    *out = tmp;
    return 0;
}

/* One "name=value" onto *p: name and value checked, the on/off pairs and
 * axes not (the caller checks those once all assignments are in). */
static int apply_one(struct posture_params *p, const char *assignment, char *err, size_t err_cap)
{
    int seen[sizeof posture_param_defs / sizeof posture_param_defs[0]];
    char line[LINE_MAX_LEN + 1];
    size_t n = strlen(assignment);

    memset(seen, 0, sizeof seen);
    if (n > LINE_MAX_LEN || !strchr(assignment, '=')) {
        snprintf(err, err_cap, "expected name=value, got '%.40s'", assignment);
        return -1;
    }
    memcpy(line, assignment, n + 1);
    return parse_line(line, 1, p, seen, err, err_cap) < 0 ? -1 : 0;
}

int posture_params_apply(struct posture_params *p, const char *assignment, char *err,
                         size_t err_cap)
{
    return posture_params_apply_all(p, &assignment, 1, err, err_cap);
}

int posture_params_apply_all(struct posture_params *p, const char *const *assignments, int n,
                             char *err, size_t err_cap)
{
    struct posture_params tmp = *p;
    char why[POSTURE_ERR_MAX];

    for (int i = 0; i < n; i++) {
        if (apply_one(&tmp, assignments[i], why, sizeof why) < 0) {
            snprintf(err, err_cap, "%.60s: %s", assignments[i], why);
            return -1;
        }
    }
    /* Pairs are checked on the result, so "--set on=5 --set off=2" works
     * in either order even when the file had off=6. */
    if (check_pairs(&tmp, err, err_cap) < 0)
        return -1;
    *p = tmp;
    return 0;
}

/* Appends " piece" (no space first) if it fits; otherwise leaves buf as is. */
static int append(char *buf, size_t cap, size_t *len, const char *piece)
{
    size_t plen = strlen(piece);
    size_t n = plen + (*len ? 1 : 0);

    if (*len + n + 1 > cap)
        return -1;
    if (*len)
        buf[(*len)++] = ' ';
    memcpy(buf + *len, piece, plen + 1);
    *len += plen;
    return 0;
}

size_t posture_params_format(const struct posture_params *p, size_t *next, char *buf, size_t cap)
{
    size_t len = 0, count = 0;

    if (cap > 0)
        buf[0] = '\0';
    while (*next < posture_param_count) {
        char v[24], piece[80];

        posture_param_text(*next, posture_param_get(p, *next), v, sizeof v);
        snprintf(piece, sizeof piece, "%s=%s", posture_param_defs[*next].name, v);
        if (append(buf, cap, &len, piece) < 0)
            break;
        (*next)++;
        count++;
    }
    return count;
}

static int same(double a, double b)
{
    return (!posture_param_set(a) && !posture_param_set(b)) || a == b;
}

size_t posture_params_diff(const struct posture_params *a, const struct posture_params *b,
                           char *buf, size_t cap)
{
    size_t len = 0, count = 0;
    int full = 0;

    if (cap > 0)
        buf[0] = '\0';
    for (size_t i = 0; i < posture_param_count; i++) {
        double va = posture_param_get(a, i), vb = posture_param_get(b, i);
        char ta[24], tb[24], piece[96];

        if (same(va, vb))
            continue;
        count++;
        if (full)
            continue;
        posture_param_text(i, va, ta, sizeof ta);
        posture_param_text(i, vb, tb, sizeof tb);
        snprintf(piece, sizeof piece, "%s=%s->%s", posture_param_defs[i].name, ta, tb);
        if (append(buf, cap, &len, piece) < 0)
            full = 1;
    }
    return count;
}

size_t posture_params_count_set(const struct posture_params *p)
{
    size_t n = 0;

    for (size_t i = 0; i < posture_param_count; i++)
        n += posture_param_set(posture_param_get(p, i));
    return n;
}

void posture_file_id_read(const char *path, struct posture_file_id *id)
{
    struct stat st;

    memset(id, 0, sizeof *id);
    if (stat(path, &st) < 0)
        return;
    id->exists = 1;
    id->dev = (unsigned long long)st.st_dev;
    id->ino = (unsigned long long)st.st_ino;
    id->size = (long long)st.st_size;
    id->mtime_s = (long long)st.st_mtim.tv_sec;
    id->mtime_ns = (long)st.st_mtim.tv_nsec;
}

int posture_file_id_same(const struct posture_file_id *a, const struct posture_file_id *b)
{
    return a->exists == b->exists && a->dev == b->dev && a->ino == b->ino &&
           a->size == b->size && a->mtime_s == b->mtime_s && a->mtime_ns == b->mtime_ns;
}
