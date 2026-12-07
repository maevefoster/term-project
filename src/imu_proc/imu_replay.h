/* Replay of imu_proc recordings (--record) for filter development: the
 * offline side of the filter workbench. Parses a recording and hands each
 * sample to a callback with the same dt rule imu_proc uses live: dt is the
 * time since the previous sample's read finished, and 0 for the first
 * sample and the first after each "# open" or "# absent" line.
 *
 * Recording format (DESIGN.md, "Filter workbench"):
 *   # imu_proc recording: ...            header comment
 *   t_ns,ax,ay,az,temp,gx,gy,gz          column line
 *   1234567890,512,-30,16210,-1200,12,-40,8
 *   # open mono=...                      sensor (re)opened
 *   # absent mono=...                    sensor lost
 *   # label mono=... free text           typed while recording
 * t_ns is CLOCK_MONOTONIC when the read finished; the rest are raw
 * MPU-6050 counts, scaled here with mpu_scale().
 */
#ifndef POSTURE_IMU_REPLAY_H
#define POSTURE_IMU_REPLAY_H

#include <stdint.h>
#include <stdio.h>

#include "mpu6050.h"

#define IMU_REPLAY_LABEL_MAX 128

/* label is the latest "# label" text ("" before the first one). */
typedef void (*imu_replay_fn)(void *ctx, int64_t t_ns, double dt_s,
                              const struct mpu_reading *r, const char *label);

struct imu_replay_stats {
    uint64_t samples, opens, absents, labels;
    uint64_t bad_lines;      /* malformed or out-of-order data lines, skipped */
    long first_bad_line;     /* line number of the first one, 0 if none */
};

/* Reads the whole recording. Returns 0, or -1 on a read error. Bad lines
 * are counted and skipped, never guessed. */
int imu_replay_run(FILE *in, imu_replay_fn fn, void *ctx, struct imu_replay_stats *st);

#endif
