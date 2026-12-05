/* Lock-free ring from the SCHED_FIFO sampler thread to imu_proc's main
 * thread: exactly one producer and one consumer, fixed size, no locks and
 * no allocation, so the real-time side never blocks on the main thread.
 * A full ring drops the new record and counts it.
 */
#ifndef POSTURE_IMU_RING_H
#define POSTURE_IMU_RING_H

#include <stdatomic.h>
#include <stdint.h>

#include "mpu6050.h"

#define IMU_RING_CAP 512 /* power of two; about 5 s of samples at 100 Hz */

enum imu_rec_kind {
    IMU_REC_SAMPLE = 1, /* a successful read */
    IMU_REC_READ_ERR,   /* a failed read (bus error or all-zero data) */
    IMU_REC_ABSENT,     /* sensor declared absent (once per outage) */
    IMU_REC_OPEN_FAIL,  /* a retry that didn't bring it back */
    IMU_REC_OPEN,       /* opened, set up and verified */
    IMU_REC_FATAL,      /* unusable setup; the sampler has stopped */
};

struct imu_rec {
    uint8_t kind;
    uint8_t who_am_i;     /* ABSENT, OPEN */
    uint32_t missed;      /* SAMPLE, READ_ERR: 10 ms slots skipped just before this one */
    int err;              /* READ_ERR, ABSENT, OPEN_FAIL, FATAL: errno (0 if none) */
    unsigned err_streak;  /* ABSENT: consecutive failed reads */
    const char *op;       /* READ_ERR, ABSENT, OPEN_FAIL, FATAL: failed step (static string) */
    int64_t deadline_ns;  /* SAMPLE, READ_ERR: scheduled time of this slot */
    int64_t wake_ns;      /* SAMPLE, READ_ERR: when the sampler actually woke */
    int64_t done_ns;      /* SAMPLE, READ_ERR: when the read finished (the sample time) */
    int64_t down_ns;      /* OPEN: time spent absent, -1 on the first open */
    struct mpu_raw raw;   /* SAMPLE */
};

struct imu_ring {
    _Atomic uint32_t head;     /* next slot to write; producer only */
    _Atomic uint32_t tail;     /* next slot to read; consumer only */
    _Atomic uint32_t dropped;  /* records lost to a full ring */
    struct imu_rec buf[IMU_RING_CAP];
};

_Static_assert((IMU_RING_CAP & (IMU_RING_CAP - 1)) == 0, "IMU_RING_CAP must be a power of two");

static inline void imu_ring_init(struct imu_ring *r)
{
    atomic_init(&r->head, 0);
    atomic_init(&r->tail, 0);
    atomic_init(&r->dropped, 0);
}

/* Producer side. Returns 0, or -1 if the ring was full (record dropped). */
static inline int imu_ring_push(struct imu_ring *r, const struct imu_rec *rec)
{
    uint32_t h = atomic_load_explicit(&r->head, memory_order_relaxed);
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_acquire);

    if (h - t >= IMU_RING_CAP) {
        atomic_fetch_add_explicit(&r->dropped, 1, memory_order_relaxed);
        return -1;
    }
    r->buf[h & (IMU_RING_CAP - 1)] = *rec;
    atomic_store_explicit(&r->head, h + 1, memory_order_release);
    return 0;
}

/* Consumer side. Returns 1 and fills *out, or 0 if the ring is empty. */
static inline int imu_ring_pop(struct imu_ring *r, struct imu_rec *out)
{
    uint32_t t = atomic_load_explicit(&r->tail, memory_order_relaxed);
    uint32_t h = atomic_load_explicit(&r->head, memory_order_acquire);

    if (t == h)
        return 0;
    *out = r->buf[t & (IMU_RING_CAP - 1)];
    atomic_store_explicit(&r->tail, t + 1, memory_order_release);
    return 1;
}

#endif
