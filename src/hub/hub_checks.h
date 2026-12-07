/* Hub's periodic checks (Step 5): free disk space, SoC temperature, and the
 * event classes counted in the hourly HEALTH record. Decisions are pure
 * functions; the readers take paths so tests can use their own files.
 *
 * Disk (M2 failure table): below HUB_DISK_WARN_PCT free at a check, hub
 * deletes its rotated log, warns and suspends the optional summaries;
 * they resume once free space is back at HUB_DISK_RESUME_PCT (team
 * decision; the gap stops it flipping between the two states).
 * Temperature: above HUB_THERMAL_WARN_C is logged only (no throttling).
 */
#ifndef POSTURE_HUB_CHECKS_H
#define POSTURE_HUB_CHECKS_H

#include <stdint.h>

#define HUB_DISK_WARN_PCT    10.0
#define HUB_DISK_RESUME_PCT  15.0
#define HUB_THERMAL_WARN_C   80.0
#define HUB_THERMAL_PATH     "/sys/class/thermal/thermal_zone0/temp"
#define HUB_THROTTLED_PATH   "/sys/devices/platform/soc/soc:firmware/get_throttled"

enum hub_disk_action {
    HUB_DISK_NONE,
    HUB_DISK_WARN,   /* below the warning level: (re)warn, suspend summaries */
    HUB_DISK_RESUME, /* recovered: resume summaries */
};

enum hub_disk_action hub_disk_decide(double free_pct, int suspended, double warn_pct,
                                     double resume_pct);

/* Free space of the filesystem holding `dir`, as available to unprivileged
 * users. Returns 0, or -1 with errno. */
int hub_disk_free(const char *dir, double *free_pct, uint64_t *free_mb);

/* Millidegrees in a sysfs file -> degrees C. Returns 0, or -1. */
int hub_read_temp_c(const char *path, double *temp_c);

/* The Pi firmware's throttle flags (hex text). Returns 0, or -1 if the file
 * is missing or unreadable (not a Pi, or no permission). */
int hub_read_throttled(const char *path, unsigned long *flags);

int hub_thermal_warn(double temp_c, double warn_c);

/* Summaries hub stops writing while disk space is low. */
int hub_is_optional_summary(const char *event);

enum hub_event_class {
    HUB_EV_OTHER,
    HUB_EV_ABSENT,   /* IMU_ABSENT, CAM_ABSENT, ... */
    HUB_EV_RESTART,  /* SUP_RESTART */
    HUB_EV_WATCHDOG, /* SUP_WATCHDOG */
};

enum hub_event_class hub_classify_event(const char *event);

#endif
