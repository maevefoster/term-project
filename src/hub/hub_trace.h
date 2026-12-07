/* Hub trace: while switched on, hub writes every IMU_DATA and CAM_DATA
 * message it accepts to a CSV file, so a session with both sensors can be
 * replayed offline through the camera gate and fusion with other settings
 * (build/fusion_replay --trace). Evaluation support, approved by Maeve and
 * Tiffany 2026-12-07.
 *
 * Numbers only (pitch, motion, CVA, confidence, status): never pixel data.
 * Written by hub, the only process that persists data, next to its log
 * (/var/lib/posture/trace-<UTC>.csv), capped at HUB_TRACE_CAP bytes; hub
 * stops the trace at the cap. Switched on and off with SIGUSR2
 * (tools/posture_cue.py --trace does that).
 *
 * Format, one row per message, after two '#' comment lines and a header:
 *   t_ns,src,status,valid,value,motion_dps,confidence
 *   t_ns        CLOCK_MONOTONIC when hub received it (the log's clock)
 *   src         imu | cam
 *   status      OK | ABSENT | NO_MARKERS | ...
 *   valid       pitch_valid (imu) or cva_valid (cam)
 *   value       pitch_deg (imu) or cva_deg (cam), empty when not valid
 *   motion_dps  imu only
 *   confidence  cam only, empty when not valid
 * Rows start with the integer t_ns, so tools/sync_labels.py can insert
 * "# label" lines into a trace as it does into an imu_proc recording.
 */
#ifndef POSTURE_HUB_TRACE_H
#define POSTURE_HUB_TRACE_H

#include <stdint.h>
#include <stdio.h>

#include "msg.h"

#define HUB_TRACE_CAP  (32LL * 1024 * 1024) /* about 15 h at 15 rows/s */
#define HUB_TRACE_PATH 320

struct hub_trace {
    FILE *f;                     /* NULL: off */
    char path[HUB_TRACE_PATH];
    unsigned long long rows;
    long long bytes;
    int failed;                  /* a write failed; the caller stops the trace */
};

void hub_trace_init(struct hub_trace *t);

/* Opens dir/trace-<utc_stamp>.csv (utc_stamp like 20261207-031500) and
 * writes the header. Returns 0, or -1 with errno set. */
int hub_trace_start(struct hub_trace *t, const char *dir, const char *utc_stamp,
                    const char *start_utc);

/* One accepted message (no-ops while off). */
void hub_trace_imu(struct hub_trace *t, int64_t rx_ns, const struct msg_imu_data *m);
void hub_trace_cam(struct hub_trace *t, int64_t rx_ns, const struct msg_cam_data *m);

/* Once per tick: flushes. Returns 0; 1 when the cap is reached; -1 when a
 * write failed. The caller then calls hub_trace_stop() and logs why. */
int hub_trace_tick(struct hub_trace *t);

/* Closes the file (no-op while off). Returns 0, or -1 if closing failed. */
int hub_trace_stop(struct hub_trace *t);

#endif
