#include "sampler.h"

#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <string.h>
#include <time.h>

#include "rt_stats.h"
#include "timeutil.h"

#define SAMPLER_STACK_SIZE  (256 * 1024)
#define SAMPLER_PREFAULT    (64 * 1024) /* stack touched up front: no page faults mid-sample */

/* ABSENT retry delays; the last one repeats. Capped at 5 s so a replugged
 * sensor is back well inside the 10 s recovery target. */
static const int64_t retry_delay_s[] = { 1, 2, 4, 5 };
#define RETRY_STEPS (sizeof retry_delay_s / sizeof retry_delay_s[0])

void sampler_init(struct sampler *s, const char *dev_path, int want_fifo)
{
    memset(s, 0, sizeof *s);
    s->dev_path = dev_path;
    s->want_fifo = want_fifo;
    s->policy = SCHED_OTHER;
    imu_ring_init(&s->ring);
    atomic_init(&s->loops, 0);
    atomic_init(&s->stop, 0);
    atomic_init(&s->exited, 0);
    mpu_init(&s->mpu);
    s->absent_since_ns = -1;
}

static void push(struct sampler *s, struct imu_rec *rec)
{
    (void)imu_ring_push(&s->ring, rec); /* a full ring counts the drop itself */
}

static void schedule_retry(struct sampler *s, int64_t now)
{
    s->next_retry_ns = now + retry_delay_s[s->retry_step] * NS_PER_S;
    if (s->retry_step + 1 < RETRY_STEPS)
        s->retry_step++;
}

/* Reported once per outage; failed retries after that are OPEN_FAIL. */
static void go_absent(struct sampler *s, int64_t now)
{
    struct imu_rec rec;

    if (s->absent_since_ns >= 0)
        return;
    s->absent_since_ns = now;
    s->retry_step = 0;
    memset(&rec, 0, sizeof rec);
    rec.kind = IMU_REC_ABSENT;
    rec.op = s->mpu.last_op;
    rec.err = s->mpu.last_errno;
    rec.who_am_i = s->mpu.who_am_i;
    rec.err_streak = s->err_streak;
    push(s, &rec);
}

/* Returns 0 (opened or still absent) or -1 on a fatal setup error. */
static int try_open(struct sampler *s, int64_t now)
{
    enum mpu_result r = mpu_open(&s->mpu, s->dev_path, MPU_DEFAULT_ADDR);
    struct imu_rec rec;

    memset(&rec, 0, sizeof rec);
    rec.op = s->mpu.last_op;
    rec.err = s->mpu.last_errno;
    rec.who_am_i = s->mpu.who_am_i;

    if (r == MPU_GONE) {
        int first = s->absent_since_ns < 0;

        go_absent(s, now);
        if (!first) {
            rec.kind = IMU_REC_OPEN_FAIL;
            push(s, &rec);
        }
        schedule_retry(s, now);
        return 0;
    }
    if (r != MPU_OK) {
        rec.kind = IMU_REC_FATAL;
        push(s, &rec);
        return -1;
    }
    rec.kind = IMU_REC_OPEN;
    rec.down_ns = s->absent_since_ns >= 0 ? mono_ns() - s->absent_since_ns : -1;
    push(s, &rec);
    s->absent_since_ns = -1;
    s->err_streak = 0;
    s->pending_missed = 0;
    return 0;
}

static void read_once(struct sampler *s, int64_t deadline, int64_t wake)
{
    struct imu_rec rec;
    int ok;

    memset(&rec, 0, sizeof rec);
    ok = mpu_read_raw(&s->mpu, &rec.raw) == 0;
    rec.done_ns = mono_ns();
    rec.deadline_ns = deadline;
    rec.wake_ns = wake;
    rec.missed = s->pending_missed;
    s->pending_missed = 0;

    if (ok) {
        rec.kind = IMU_REC_SAMPLE;
        s->err_streak = 0;
        push(s, &rec);
        return;
    }
    rec.kind = IMU_REC_READ_ERR;
    rec.op = s->mpu.last_op;
    rec.err = s->mpu.last_errno;
    push(s, &rec);
    if (++s->err_streak >= SAMPLER_ERR_LIMIT) {
        mpu_close(&s->mpu);
        go_absent(s, rec.done_ns);
        s->err_streak = 0;
        schedule_retry(s, rec.done_ns);
    }
}

static void prefault_stack(void)
{
    volatile char touch[SAMPLER_PREFAULT];

    for (size_t i = 0; i < sizeof touch; i += 1024)
        touch[i] = 0;
}

static void sleep_until(int64_t deadline_ns)
{
    struct timespec ts = {
        .tv_sec = (time_t)(deadline_ns / NS_PER_S),
        .tv_nsec = (long)(deadline_ns % NS_PER_S),
    };

    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR)
        ; /* signals are blocked here, but be safe */
}

static void *sampler_main(void *arg)
{
    struct sampler *s = arg;
    int64_t deadline;

    prefault_stack();
    deadline = mono_ns();
    while (!atomic_load_explicit(&s->stop, memory_order_relaxed)) {
        int64_t wake, now;

        sleep_until(deadline);
        wake = mono_ns();
        atomic_fetch_add_explicit(&s->loops, 1, memory_order_relaxed);

        if (s->mpu.fd >= 0) {
            read_once(s, deadline, wake);
        } else if (wake >= s->next_retry_ns) {
            if (try_open(s, wake) < 0)
                break;
            if (s->mpu.fd >= 0)
                deadline = mono_ns(); /* fresh grid after (re)connecting */
        }

        /* Next slot on the fixed grid. A slot we are already 10 ms or more
         * late for is skipped and counted as missed (only while sampling). */
        deadline += RT_PERIOD_NS;
        now = mono_ns();
        while (now - deadline >= RT_PERIOD_NS) {
            deadline += RT_PERIOD_NS;
            if (s->mpu.fd >= 0)
                s->pending_missed++;
        }
    }
    atomic_store_explicit(&s->exited, 1, memory_order_release);
    return NULL;
}

static int create_thread(struct sampler *s, int fifo)
{
    pthread_attr_t attr;
    int r;

    if ((r = pthread_attr_init(&attr)) != 0)
        return r;
    r = pthread_attr_setstacksize(&attr, SAMPLER_STACK_SIZE);
    if (r == 0 && fifo) {
        struct sched_param sp;

        memset(&sp, 0, sizeof sp);
        sp.sched_priority = SAMPLER_RT_PRIORITY;
        r = pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
        if (r == 0)
            r = pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
        if (r == 0)
            r = pthread_attr_setschedparam(&attr, &sp);
    }
    if (r == 0)
        r = pthread_create(&s->thr, &attr, sampler_main, s);
    pthread_attr_destroy(&attr);
    return r;
}

int sampler_start(struct sampler *s)
{
    sigset_t all, old;
    int r = EINVAL;

    /* Signals stay with the main thread; the sampler's mask is inherited. */
    sigfillset(&all);
    pthread_sigmask(SIG_SETMASK, &all, &old);

    if (s->want_fifo) {
        r = create_thread(s, 1);
        if (r == 0)
            s->policy = SCHED_FIFO;
        else
            s->rt_errno = r; /* usually EPERM: no CAP_SYS_NICE / RLIMIT_RTPRIO */
    }
    if (!s->want_fifo || r != 0) {
        r = create_thread(s, 0);
        s->policy = SCHED_OTHER;
    }

    pthread_sigmask(SIG_SETMASK, &old, NULL);
    if (r != 0) {
        errno = r;
        return -1;
    }
    s->started = 1;
    return 0;
}

void sampler_stop(struct sampler *s)
{
    if (!s->started)
        return;
    atomic_store_explicit(&s->stop, 1, memory_order_relaxed);
    pthread_join(s->thr, NULL);
    s->started = 0;
    mpu_close(&s->mpu);
}
