/* Seam for the student-written complementary filter (owner: Maeve).
 * Per CLAUDE.md section 1 the filter is written by the team, not generated;
 * this file only fixes where it plugs in.
 *
 * imu_proc's main thread calls imu_filter_update() once for every sample,
 * in order, with the measured time since the previous sample (dt_s, from
 * the CLOCK_MONOTONIC sample times). dt_s is 0 for the first sample after
 * start-up or a reconnect, when there is no previous sample. The filter
 * runs in the main thread, not the SCHED_FIFO sampler.
 *
 * When `valid` is set, pitch_deg is sent to hub in IMU_DATA (pitch_valid=1).
 */
#ifndef POSTURE_IMU_FILTER_H
#define POSTURE_IMU_FILTER_H

#include "mpu6050.h"

struct imu_filter {
    int valid;       /* pitch_deg can be used */
    float pitch_deg;
    /* Filter state goes here. */
};

void imu_filter_init(struct imu_filter *f);
void imu_filter_update(struct imu_filter *f, const struct mpu_reading *r, double dt_s);

#endif
