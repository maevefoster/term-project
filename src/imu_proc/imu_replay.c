#include "imu_replay.h"

#include <errno.h>
#include <inttypes.h>
#include <string.h>

#include "timeutil.h"

#define LINE_MAX_LEN 512

static int starts_with(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* "# label mono=<t> text..." -> text, without newline, commas made safe
 * for CSV output. */
static void take_label(const char *line, char *label)
{
    const char *p = line + strlen("# label");
    size_t n;

    while (*p == ' ')
        p++;
    if (starts_with(p, "mono=")) {
        p = strchr(p, ' ');
        p = p ? p + 1 : "";
    }
    /* Long labels are cut to fit (explicit copy: GCC flags the intended
     * truncation of snprintf under -Werror=format-truncation). */
    n = strlen(p);
    if (n > IMU_REPLAY_LABEL_MAX - 1)
        n = IMU_REPLAY_LABEL_MAX - 1;
    memcpy(label, p, n);
    label[n] = '\0';
    while (n > 0 && (label[n - 1] == '\n' || label[n - 1] == '\r'))
        label[--n] = '\0';
    for (size_t i = 0; i < n; i++)
        if (label[i] == ',')
            label[i] = ';';
}

static int in_int16(long v)
{
    return v >= INT16_MIN && v <= INT16_MAX;
}

static int parse_sample(const char *line, int64_t *t_ns, struct mpu_raw *raw)
{
    long long t;
    long v[7];
    int used = 0;

    if (sscanf(line, "%lld,%ld,%ld,%ld,%ld,%ld,%ld,%ld%n", &t, &v[0], &v[1], &v[2], &v[3],
               &v[4], &v[5], &v[6], &used) != 8)
        return -1;
    if (line[used] != '\0' && line[used] != '\n' && line[used] != '\r')
        return -1;
    for (int i = 0; i < 7; i++)
        if (!in_int16(v[i]))
            return -1;
    *t_ns = t;
    raw->ax = (int16_t)v[0];
    raw->ay = (int16_t)v[1];
    raw->az = (int16_t)v[2];
    raw->temp = (int16_t)v[3];
    raw->gx = (int16_t)v[4];
    raw->gy = (int16_t)v[5];
    raw->gz = (int16_t)v[6];
    return 0;
}

int imu_replay_run(FILE *in, imu_replay_fn fn, void *ctx, struct imu_replay_stats *st)
{
    char line[LINE_MAX_LEN];
    char label[IMU_REPLAY_LABEL_MAX] = "";
    int64_t prev_t = 0;
    int have_prev = 0;
    long lineno = 0;

    memset(st, 0, sizeof *st);
    while (fgets(line, sizeof line, in)) {
        int64_t t;
        struct mpu_raw raw;
        struct mpu_reading r;

        lineno++;
        if (line[0] == '\n' || line[0] == '\r' || line[0] == '\0')
            continue;
        if (line[0] == '#') {
            if (starts_with(line, "# open")) {
                st->opens++;
                have_prev = 0;
            } else if (starts_with(line, "# absent")) {
                st->absents++;
                have_prev = 0;
            } else if (starts_with(line, "# label")) {
                st->labels++;
                take_label(line, label);
            }
            continue; /* other comments: header / metadata */
        }
        if (starts_with(line, "t_ns,"))
            continue;
        if (parse_sample(line, &t, &raw) < 0 || (have_prev && t <= prev_t)) {
            if (st->bad_lines++ == 0)
                st->first_bad_line = lineno;
            continue;
        }
        mpu_scale(&raw, &r);
        fn(ctx, t, have_prev ? (double)(t - prev_t) / (double)NS_PER_S : 0.0, &r, label);
        st->samples++;
        prev_t = t;
        have_prev = 1;
    }
    if (ferror(in)) {
        errno = EIO;
        return -1;
    }
    return 0;
}
