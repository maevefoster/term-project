/* Host unit tests for src/hub/hub_checks.c. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hub_checks.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static void test_disk_decide(void)
{
    const double w = HUB_DISK_WARN_PCT, r = HUB_DISK_RESUME_PCT;

    CHECK(hub_disk_decide(50.0, 0, w, r) == HUB_DISK_NONE);
    CHECK(hub_disk_decide(9.9, 0, w, r) == HUB_DISK_WARN);
    CHECK(hub_disk_decide(9.9, 1, w, r) == HUB_DISK_WARN);   /* re-warn while low */
    CHECK(hub_disk_decide(10.0, 0, w, r) == HUB_DISK_NONE);  /* "below 10 %" */
    CHECK(hub_disk_decide(12.0, 1, w, r) == HUB_DISK_NONE);  /* between: stay suspended */
    CHECK(hub_disk_decide(15.0, 1, w, r) == HUB_DISK_RESUME);
    CHECK(hub_disk_decide(15.0, 0, w, r) == HUB_DISK_NONE);
}

static void test_disk_free(void)
{
    double pct = -1;
    uint64_t mb = 0;

    CHECK(hub_disk_free(".", &pct, &mb) == 0);
    CHECK(pct >= 0.0 && pct <= 100.0);
    CHECK(hub_disk_free("/no/such/dir", &pct, &mb) == -1);
}

static void write_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");

    CHECK(f != NULL);
    if (!f)
        return;
    fputs(text, f);
    fclose(f);
}

static void test_readers(void)
{
    char dir[] = "/tmp/hub_checks.XXXXXX";
    char temp[64], thr[64], bad[64];
    double c = 0;
    unsigned long flags = 1;

    if (!mkdtemp(dir)) {
        perror("mkdtemp");
        failures++;
        return;
    }
    snprintf(temp, sizeof temp, "%s/temp", dir);
    snprintf(thr, sizeof thr, "%s/thr", dir);
    snprintf(bad, sizeof bad, "%s/bad", dir);
    write_file(temp, "55312\n");
    write_file(thr, "50005\n");
    write_file(bad, "hot\n");

    CHECK(hub_read_temp_c(temp, &c) == 0 && c > 55.311 && c < 55.313);
    CHECK(hub_read_throttled(thr, &flags) == 0 && flags == 0x50005);
    CHECK(hub_read_temp_c(bad, &c) == -1);
    CHECK(hub_read_temp_c("/no/such/file", &c) == -1);
    CHECK(hub_read_throttled("/no/such/file", &flags) == -1);

    unlink(temp);
    unlink(thr);
    unlink(bad);
    if (rmdir(dir) < 0)
        perror(dir);
}

static void test_thermal_and_events(void)
{
    CHECK(!hub_thermal_warn(80.0, HUB_THERMAL_WARN_C)); /* "above 80" */
    CHECK(hub_thermal_warn(80.1, HUB_THERMAL_WARN_C));

    CHECK(hub_is_optional_summary("IMU_SUMMARY"));
    CHECK(hub_is_optional_summary("CAM_SUMMARY"));
    CHECK(hub_is_optional_summary("HUB_SUMMARY"));
    CHECK(!hub_is_optional_summary("HEALTH"));
    CHECK(!hub_is_optional_summary("IMU_ABSENT"));

    CHECK(hub_classify_event("IMU_ABSENT") == HUB_EV_ABSENT);
    CHECK(hub_classify_event("CAM_ABSENT") == HUB_EV_ABSENT);
    CHECK(hub_classify_event("SUP_RESTART") == HUB_EV_RESTART);
    CHECK(hub_classify_event("SUP_WATCHDOG") == HUB_EV_WATCHDOG);
    CHECK(hub_classify_event("ABSENT") == HUB_EV_OTHER);
    CHECK(hub_classify_event("IMU_OPEN") == HUB_EV_OTHER);
}

int main(void)
{
    test_disk_decide();
    test_disk_free();
    test_readers();
    test_thermal_and_events();

    if (failures) {
        fprintf(stderr, "test_hub_checks: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_hub_checks: all checks passed\n");
    return 0;
}
