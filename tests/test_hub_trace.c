/* Host unit tests for src/hub/hub_trace.c (the SIGUSR2 message trace). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hub_trace.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static char g_dir[] = "/tmp/hub_trace_test.XXXXXX";

static void read_all(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "r");
    size_t n = 0;

    buf[0] = '\0';
    if (!f)
        return;
    n = fread(buf, 1, cap - 1, f);
    buf[n] = '\0';
    fclose(f);
}

static void test_rows(void)
{
    struct hub_trace t;
    struct msg_imu_data imu;
    struct msg_cam_data cam;
    char text[2048];

    hub_trace_init(&t);
    /* Off: nothing happens. */
    memset(&imu, 0, sizeof imu);
    hub_trace_imu(&t, 1, &imu);
    CHECK(t.rows == 0 && hub_trace_tick(&t) == 0 && hub_trace_stop(&t) == 0);

    CHECK(hub_trace_start(&t, g_dir, "20261207-031500", "2026-12-07T03:15:00Z") == 0);
    CHECK(strstr(t.path, "/trace-20261207-031500.csv") != NULL);
    CHECK(hub_trace_start(&t, g_dir, "x", "x") == -1); /* already running */

    imu.h.status = SENSOR_OK;
    imu.pitch_valid = 1;
    imu.pitch_deg = 12.5f;
    imu.motion_dps = 3.25f;
    hub_trace_imu(&t, 5000000000LL, &imu);
    imu.pitch_valid = 0;
    hub_trace_imu(&t, 5100000000LL, &imu);

    memset(&cam, 0, sizeof cam);
    cam.h.status = SENSOR_OK;
    cam.cva_valid = 1;
    cam.cva_deg = 81.25f;
    cam.confidence = 0.75f;
    hub_trace_cam(&t, 5200000000LL, &cam);
    cam.h.status = SENSOR_NO_MARKERS;
    cam.cva_valid = 0;
    hub_trace_cam(&t, 5400000000LL, &cam);
    CHECK(t.rows == 4);
    CHECK(hub_trace_tick(&t) == 0);
    CHECK(hub_trace_stop(&t) == 0 && t.f == NULL);

    read_all(t.path, text, sizeof text);
    CHECK(strstr(text, "# hub trace: start_utc=2026-12-07T03:15:00Z") != NULL);
    CHECK(strstr(text, "\nt_ns,src,status,valid,value,motion_dps,confidence\n") != NULL);
    CHECK(strstr(text, "\n5000000000,imu,OK,1,12.500,3.25,\n") != NULL);
    CHECK(strstr(text, "\n5100000000,imu,OK,0,,3.25,\n") != NULL);
    CHECK(strstr(text, "\n5200000000,cam,OK,1,81.250,,0.750\n") != NULL);
    CHECK(strstr(text, "\n5400000000,cam,NO_MARKERS,0,,,\n") != NULL);
    CHECK(t.bytes == (long long)strlen(text));
    unlink(t.path);
}

static void test_bad_dir(void)
{
    struct hub_trace t;

    hub_trace_init(&t);
    CHECK(hub_trace_start(&t, "/nonexistent/dir/for/trace", "s", "u") == -1 && t.f == NULL);
}

int main(void)
{
    if (!mkdtemp(g_dir)) {
        perror("mkdtemp");
        return 1;
    }
    test_rows();
    test_bad_dir();
    rmdir(g_dir);
    if (failures) {
        fprintf(stderr, "test_hub_trace: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_hub_trace: all checks passed\n");
    return 0;
}
