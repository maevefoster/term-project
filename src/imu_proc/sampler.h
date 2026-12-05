/* The IMU sampler thread (mechanism C).
 *
 * A single SCHED_FIFO thread, priority 80, that owns the MPU-6050: every
 * 10 ms on a fixed CLOCK_MONOTONIC grid it wakes (clock_nanosleep ABSTIME),
 * does one I2C burst read and pushes the result with its timestamps into a
 * lock-free ring. It also does the device's open / 5-errors-then-ABSENT /
 * retry handling, reported as ring records. It never logs, prints,
 * allocates or touches a socket; imu_proc's main thread turns the records
 * into events, IMU_DATA and statistics.
 *
 * Without permission for SCHED_FIFO (EPERM) it runs under the default
 * scheduler instead; policy and rt_errno say which happened.
 */
#ifndef POSTURE_SAMPLER_H
#define POSTURE_SAMPLER_H

#include <pthread.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "imu_ring.h"
#include "mpu6050.h"

#define SAMPLER_RT_PRIORITY 80 /* M2 architecture diagram; team-confirmed */
#define SAMPLER_ERR_LIMIT   5  /* consecutive failed reads before ABSENT */

struct sampler {
    /* Set before sampler_start, then read-only. */
    const char *dev_path;
    int want_fifo;

    /* Shared with the main thread. */
    struct imu_ring ring;
    _Atomic uint64_t loops; /* +1 per wake-up: progress for the heartbeat */
    _Atomic int stop;
    _Atomic int exited;     /* thread has left its loop (FATAL or stop) */

    /* Result of sampler_start. */
    int policy;             /* SCHED_FIFO or SCHED_OTHER */
    int rt_errno;           /* why SCHED_FIFO wasn't used; 0 if it was or wasn't asked for */
    int started;
    pthread_t thr;

    /* Sampler thread only. */
    struct mpu_dev mpu;
    int64_t absent_since_ns; /* -1 while not absent */
    int64_t next_retry_ns;
    size_t retry_step;
    unsigned err_streak;
    uint32_t pending_missed;
};

void sampler_init(struct sampler *s, const char *dev_path, int want_fifo);

/* Starts the thread with all signals blocked (they go to the main thread).
 * Returns 0, or -1 with errno if no thread could be created at all. */
int sampler_start(struct sampler *s);

/* Asks the thread to stop (it notices within one 10 ms tick, or after an
 * open attempt), joins it and closes the device. */
void sampler_stop(struct sampler *s);

#endif
