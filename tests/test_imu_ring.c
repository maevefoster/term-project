/* Host unit tests for src/imu_proc/imu_ring.h: single-thread behaviour and a
 * producer/consumer stress test with two real threads. */
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include "imu_ring.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static struct imu_ring g_ring; /* large; keep off the stack */

static struct imu_rec rec_with(int64_t seq)
{
    struct imu_rec r;

    memset(&r, 0, sizeof r);
    r.kind = IMU_REC_SAMPLE;
    r.deadline_ns = seq;
    return r;
}

static void test_basic(void)
{
    struct imu_rec r, out = rec_with(-1); /* initialized: CHECK doesn't stop on failure */

    imu_ring_init(&g_ring);
    CHECK(imu_ring_pop(&g_ring, &out) == 0);

    r = rec_with(7);
    CHECK(imu_ring_push(&g_ring, &r) == 0);
    CHECK(imu_ring_pop(&g_ring, &out) == 1);
    CHECK(out.deadline_ns == 7 && out.kind == IMU_REC_SAMPLE);
    CHECK(imu_ring_pop(&g_ring, &out) == 0);
}

static void test_full_and_wrap(void)
{
    struct imu_rec r, out = rec_with(-1); /* initialized: CHECK doesn't stop on failure */
    int64_t expect = 0;

    imu_ring_init(&g_ring);
    for (int64_t i = 0; i < IMU_RING_CAP; i++) {
        r = rec_with(i);
        CHECK(imu_ring_push(&g_ring, &r) == 0);
    }
    r = rec_with(-1);
    CHECK(imu_ring_push(&g_ring, &r) == -1); /* full: dropped and counted */
    CHECK(atomic_load(&g_ring.dropped) == 1);

    /* Drain half, refill past the wrap point, then drain all in order. */
    for (int i = 0; i < IMU_RING_CAP / 2; i++) {
        CHECK(imu_ring_pop(&g_ring, &out) == 1);
        CHECK(out.deadline_ns == expect++);
    }
    for (int64_t i = IMU_RING_CAP; i < IMU_RING_CAP + IMU_RING_CAP / 2; i++) {
        r = rec_with(i);
        CHECK(imu_ring_push(&g_ring, &r) == 0);
    }
    while (imu_ring_pop(&g_ring, &out) == 1)
        CHECK(out.deadline_ns == expect++);
    CHECK(expect == IMU_RING_CAP + IMU_RING_CAP / 2);
}

#define STRESS_N 2000000

static void *producer(void *arg)
{
    (void)arg;
    for (int64_t i = 0; i < STRESS_N; i++) {
        struct imu_rec r = rec_with(i);

        (void)imu_ring_push(&g_ring, &r); /* drops are counted by the ring */
    }
    return NULL;
}

/* Every record that arrives is intact and in order; popped + dropped adds
 * up to everything pushed. */
static void test_two_threads(void)
{
    pthread_t thr;
    struct imu_rec out = rec_with(-1);
    int64_t last = -1;
    uint64_t popped = 0;
    int in_order = 1, done = 0;

    imu_ring_init(&g_ring);
    CHECK(pthread_create(&thr, NULL, producer, NULL) == 0);
    while (!done) {
        if (imu_ring_pop(&g_ring, &out)) {
            if (out.deadline_ns <= last || out.kind != IMU_REC_SAMPLE)
                in_order = 0;
            last = out.deadline_ns;
            popped++;
            if (last == STRESS_N - 1)
                done = 1;
        } else if (popped + atomic_load(&g_ring.dropped) == STRESS_N) {
            done = 1; /* the last record itself was dropped */
        }
    }
    pthread_join(thr, NULL);
    while (imu_ring_pop(&g_ring, &out)) {
        if (out.deadline_ns <= last)
            in_order = 0;
        last = out.deadline_ns;
        popped++;
    }
    CHECK(in_order);
    CHECK(popped + atomic_load(&g_ring.dropped) == STRESS_N);
}

int main(void)
{
    test_basic();
    test_full_and_wrap();
    test_two_threads();

    if (failures) {
        fprintf(stderr, "test_imu_ring: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_imu_ring: all checks passed\n");
    return 0;
}
