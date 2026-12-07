#include "hub_trace.h"

#include <errno.h>
#include <string.h>

void hub_trace_init(struct hub_trace *t)
{
    memset(t, 0, sizeof *t);
}

/* Adds one fprintf's result to the byte count; a negative result is a
 * failed write. */
static void count(struct hub_trace *t, int n)
{
    if (n < 0)
        t->failed = 1;
    else
        t->bytes += n;
}

int hub_trace_start(struct hub_trace *t, const char *dir, const char *utc_stamp,
                    const char *start_utc)
{
    int n;

    if (t->f) {
        errno = EBUSY;
        return -1;
    }
    n = snprintf(t->path, sizeof t->path, "%s/trace-%s.csv", dir, utc_stamp);
    if (n < 0 || (size_t)n >= sizeof t->path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    t->f = fopen(t->path, "we"); /* O_CLOEXEC: never inherited */
    if (!t->f)
        return -1;
    t->rows = 0;
    t->bytes = 0;
    t->failed = 0;
    count(t, fprintf(t->f, "# hub trace: start_utc=%s (numbers only, no camera frames)\n",
                     start_utc));
    count(t, fprintf(t->f, "# t_ns: CLOCK_MONOTONIC when hub received the message\n"));
    count(t, fprintf(t->f, "t_ns,src,status,valid,value,motion_dps,confidence\n"));
    if (t->failed || fflush(t->f) != 0) {
        int saved = errno ? errno : EIO;

        fclose(t->f);
        t->f = NULL;
        errno = saved;
        return -1;
    }
    return 0;
}

void hub_trace_imu(struct hub_trace *t, int64_t rx_ns, const struct msg_imu_data *m)
{
    if (!t->f || t->failed)
        return;
    if (m->pitch_valid)
        count(t, fprintf(t->f, "%lld,imu,%s,1,%.3f,%.2f,\n", (long long)rx_ns,
                         sensor_status_name((enum sensor_status)m->h.status),
                         (double)m->pitch_deg, (double)m->motion_dps));
    else
        count(t, fprintf(t->f, "%lld,imu,%s,0,,%.2f,\n", (long long)rx_ns,
                         sensor_status_name((enum sensor_status)m->h.status),
                         (double)m->motion_dps));
    t->rows++;
}

void hub_trace_cam(struct hub_trace *t, int64_t rx_ns, const struct msg_cam_data *m)
{
    if (!t->f || t->failed)
        return;
    if (m->cva_valid)
        count(t, fprintf(t->f, "%lld,cam,%s,1,%.3f,,%.3f\n", (long long)rx_ns,
                         sensor_status_name((enum sensor_status)m->h.status),
                         (double)m->cva_deg, (double)m->confidence));
    else
        count(t, fprintf(t->f, "%lld,cam,%s,0,,,\n", (long long)rx_ns,
                         sensor_status_name((enum sensor_status)m->h.status)));
    t->rows++;
}

int hub_trace_tick(struct hub_trace *t)
{
    if (!t->f)
        return 0;
    if (t->failed || fflush(t->f) != 0)
        return -1;
    return t->bytes >= HUB_TRACE_CAP ? 1 : 0;
}

int hub_trace_stop(struct hub_trace *t)
{
    int rc = 0;

    if (!t->f)
        return 0;
    if (fclose(t->f) != 0)
        rc = -1;
    t->f = NULL;
    return rc;
}
