/* Host unit tests for src/imu_proc/imu_replay.c, the filter workbench's
 * recording parser. A stand-in callback records what a filter would get. */
#include <stdio.h>
#include <string.h>

#include "imu_replay.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define MAXCALLS 16

struct calls {
    int n;
    int64_t t[MAXCALLS];
    double dt[MAXCALLS];
    double ax[MAXCALLS], gy[MAXCALLS];
    char label[MAXCALLS][IMU_REPLAY_LABEL_MAX];
};

static void record_call(void *arg, int64_t t_ns, double dt_s, const struct mpu_reading *r,
                        const char *label)
{
    struct calls *c = arg;

    if (c->n >= MAXCALLS)
        return;
    c->t[c->n] = t_ns;
    c->dt[c->n] = dt_s;
    c->ax[c->n] = r->ax_g;
    c->gy[c->n] = r->gy_dps;
    snprintf(c->label[c->n], sizeof c->label[0], "%s", label);
    c->n++;
}

static int near(double a, double b)
{
    return a - b < 1e-9 && b - a < 1e-9;
}

static const char REC[] =
    "# imu_proc recording: label=test dev=/dev/i2c-1 accel_lsb_per_g=16384\n"
    "# t_ns: CLOCK_MONOTONIC when the read finished; then raw MPU-6050 counts\n"
    "t_ns,ax,ay,az,temp,gx,gy,gz\n"
    "# open mono=1.000000000\n"
    "1000000000,16384,0,0,0,0,131,0\n"   /* first: dt 0; ax 1 g; gy 1 dps */
    "1010000000,0,0,16384,0,0,0,0\n"     /* dt 0.010 */
    "# label mono=1.015000000 tilt forward, 30 deg\n"
    "1020000000,0,0,16384,0,0,0,0\n"     /* dt 0.010, labelled */
    "1050000000,0,0,16384,0,0,0,0\n"     /* gap: dt 0.030 */
    "1040000000,0,0,16384,0,0,0,0\n"     /* out of order: bad */
    "1060000000,0,0,banana,0,0,0,0\n"    /* malformed: bad */
    "1070000000,0,0,99999,0,0,0,0\n"     /* out of int16 range: bad */
    "1080000000,0,0,16384,0,0,0,0,7\n"   /* extra column: bad */
    "# absent mono=1.100000000\n"
    "# open mono=3.000000000\n"
    "3000000000,-16384,0,0,0,0,0,0\n"    /* after reopen: dt 0 again */
    "3010000000,-16384,0,0,0,0,0,0\n";

static void test_replay(void)
{
    struct calls c;
    struct imu_replay_stats st;
    FILE *in = fmemopen((void *)REC, sizeof REC - 1, "r");

    CHECK(in != NULL);
    if (!in)
        return;
    memset(&c, 0, sizeof c);
    CHECK(imu_replay_run(in, record_call, &c, &st) == 0);
    fclose(in);

    CHECK(st.samples == 6 && c.n == 6);
    CHECK(st.opens == 2 && st.absents == 1 && st.labels == 1);
    CHECK(st.bad_lines == 4 && st.first_bad_line == 10); /* the out-of-order line */

    CHECK(near(c.dt[0], 0.0) && near(c.dt[1], 0.010) && near(c.dt[2], 0.010));
    CHECK(near(c.dt[3], 0.030));
    CHECK(near(c.dt[4], 0.0) && near(c.dt[5], 0.010));
    CHECK(c.t[4] == 3000000000LL);

    CHECK(near(c.ax[0], 1.0) && near(c.gy[0], 1.0) && near(c.ax[4], -1.0));

    CHECK(strcmp(c.label[1], "") == 0);
    CHECK(strcmp(c.label[2], "tilt forward; 30 deg") == 0); /* comma made CSV-safe */
    CHECK(strcmp(c.label[5], "tilt forward; 30 deg") == 0); /* carried forward */
}

static void test_empty(void)
{
    static const char EMPTY[] = "# only a header\nt_ns,ax,ay,az,temp,gx,gy,gz\n";
    struct calls c;
    struct imu_replay_stats st;
    FILE *in = fmemopen((void *)EMPTY, sizeof EMPTY - 1, "r");

    CHECK(in != NULL);
    if (!in)
        return;
    memset(&c, 0, sizeof c);
    CHECK(imu_replay_run(in, record_call, &c, &st) == 0);
    fclose(in);
    CHECK(st.samples == 0 && c.n == 0 && st.bad_lines == 0);
}

int main(void)
{
    test_replay();
    test_empty();

    if (failures) {
        fprintf(stderr, "test_imu_replay: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_imu_replay: all checks passed\n");
    return 0;
}
