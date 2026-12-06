#include "hub_checks.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

enum hub_disk_action hub_disk_decide(double free_pct, int suspended, double warn_pct,
                                     double resume_pct)
{
    if (free_pct < warn_pct)
        return HUB_DISK_WARN;
    if (suspended && free_pct >= resume_pct)
        return HUB_DISK_RESUME;
    return HUB_DISK_NONE;
}

int hub_disk_free(const char *dir, double *free_pct, uint64_t *free_mb)
{
    struct statvfs sv;

    if (statvfs(dir, &sv) < 0)
        return -1;
    if (sv.f_blocks == 0) {
        errno = EINVAL;
        return -1;
    }
    *free_pct = 100.0 * (double)sv.f_bavail / (double)sv.f_blocks;
    *free_mb = (uint64_t)sv.f_bavail * sv.f_frsize / (1024u * 1024u);
    return 0;
}

static int read_line(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "re");

    if (!f)
        return -1;
    if (!fgets(buf, (int)cap, f)) {
        fclose(f);
        errno = EIO;
        return -1;
    }
    fclose(f);
    return 0;
}

int hub_read_temp_c(const char *path, double *temp_c)
{
    char buf[32], *end;
    long milli;

    if (read_line(path, buf, sizeof buf) < 0)
        return -1;
    errno = 0;
    milli = strtol(buf, &end, 10);
    if (errno != 0 || end == buf) {
        errno = EINVAL;
        return -1;
    }
    *temp_c = (double)milli / 1000.0;
    return 0;
}

int hub_read_throttled(const char *path, unsigned long *flags)
{
    char buf[32], *end;

    if (read_line(path, buf, sizeof buf) < 0)
        return -1;
    errno = 0;
    *flags = strtoul(buf, &end, 16);
    if (errno != 0 || end == buf) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}

int hub_thermal_warn(double temp_c, double warn_c)
{
    return temp_c > warn_c;
}

int hub_is_optional_summary(const char *event)
{
    return strcmp(event, "HUB_SUMMARY") == 0 || strcmp(event, "IMU_SUMMARY") == 0 ||
           strcmp(event, "CAM_SUMMARY") == 0;
}

enum hub_event_class hub_classify_event(const char *event)
{
    size_t n = strlen(event);

    if (strcmp(event, "SUP_RESTART") == 0)
        return HUB_EV_RESTART;
    if (strcmp(event, "SUP_WATCHDOG") == 0)
        return HUB_EV_WATCHDOG;
    if (n >= 7 && strcmp(event + n - 7, "_ABSENT") == 0)
        return HUB_EV_ABSENT;
    return HUB_EV_OTHER;
}
