#include "posture_params.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE_MAX_LEN 255

#define DEF(field, lo, hi, unit, help) \
    { #field, offsetof(struct posture_params, field), (lo), (hi), (unit), (help) }

/* The settings hub knows. Ranges only catch typos (a 900 instead of 9.0);
 * choosing values is a team decision recorded in DESIGN.md. */
const struct posture_param_def posture_param_defs[] = {
    DEF(calib_hold_s, 1, 60, "s", "sitting upright this long sets the baseline"),
    DEF(slouch_on_deg, 0, 90, "deg", "pitch deviation that counts as bad"),
    DEF(slouch_off_deg, 0, 90, "deg", "pitch deviation that counts as good again"),
    DEF(cva_on_deg, 0, 90, "deg", "CVA deviation that counts as bad"),
    DEF(cva_off_deg, 0, 90, "deg", "CVA deviation that counts as good again"),
    DEF(min_cva_confidence, 0, 1, "", "CVA readings below this confidence are ignored"),
    DEF(slouch_dwell_s, 0, 120, "s", "bad for this long before SLOUCH"),
    DEF(good_dwell_s, 0, 120, "s", "good for this long before GOOD again"),
    DEF(imu_only_slouch_on_deg, 0, 90, "deg", "IMU-only: pitch deviation that counts as bad"),
    DEF(imu_only_slouch_off_deg, 0, 90, "deg", "IMU-only: pitch deviation good again"),
    DEF(imu_only_slouch_dwell_s, 0, 120, "s", "IMU-only: bad for this long before SLOUCH"),
    DEF(cam_only_cva_on_deg, 0, 90, "deg", "camera-only: CVA deviation that counts as bad"),
    DEF(cam_only_cva_off_deg, 0, 90, "deg", "camera-only: CVA deviation good again"),
    DEF(cam_only_slouch_dwell_s, 0, 120, "s", "camera-only: bad for this long before SLOUCH"),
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

static void value_text(double v, char *out, size_t cap)
{
    if (posture_param_set(v))
        snprintf(out, cap, "%g", v);
    else
        snprintf(out, cap, "unset");
}

/* Appends " piece" (no space first) if it fits; otherwise leaves buf as is. */
static int append(char *buf, size_t cap, size_t *len, const char *piece)
{
    size_t n = strlen(piece) + (*len ? 1 : 0);

    if (*len + n + 1 > cap)
        return -1;
    if (*len)
        buf[(*len)++] = ' ';
    memcpy(buf + *len, piece, strlen(piece) + 1);
    *len += strlen(piece);
    return 0;
}

size_t posture_params_format(const struct posture_params *p, size_t *next, char *buf, size_t cap)
{
    size_t len = 0, count = 0;

    if (cap > 0)
        buf[0] = '\0';
    while (*next < posture_param_count) {
        char v[24], piece[80];

        value_text(posture_param_get(p, *next), v, sizeof v);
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
        value_text(va, ta, sizeof ta);
        value_text(vb, tb, sizeof tb);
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

int posture_params_apply(struct posture_params *p, const char *assignment, char *err,
                         size_t err_cap)
{
    int seen[sizeof posture_param_defs / sizeof posture_param_defs[0]];
    struct posture_params tmp = *p;
    char line[LINE_MAX_LEN + 1];
    size_t n = strlen(assignment);

    memset(seen, 0, sizeof seen);
    if (n > LINE_MAX_LEN || !strchr(assignment, '=')) {
        snprintf(err, err_cap, "expected name=value, got '%.40s'", assignment);
        return -1;
    }
    memcpy(line, assignment, n + 1);
    if (parse_line(line, 1, &tmp, seen, err, err_cap) < 0 || check_pairs(&tmp, err, err_cap) < 0)
        return -1;
    *p = tmp;
    return 0;
}
