/* Host unit tests for src/hub/posture_params.c (the settings file parser). */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "posture_params.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static int parse(const char *text, struct posture_params *p, char *err)
{
    return posture_params_parse(text, strlen(text), p, err, POSTURE_ERR_MAX);
}

static void test_clear(void)
{
    struct posture_params p;

    posture_params_clear(&p);
    CHECK(posture_params_count_set(&p) == 0);
    for (size_t i = 0; i < posture_param_count; i++)
        CHECK(!posture_param_set(posture_param_get(&p, i)));
}

static void test_good_file(void)
{
    static const char text[] =
        "# posture settings\n"
        "\n"
        "slouch_on_deg = 12        # bad past 12 degrees\n"
        "  slouch_off_deg=8\r\n"
        "slouch_dwell_s = 5\n"
        "good_dwell_s =\n"
        "calib_hold_s = unset\n"
        "min_cva_confidence = 0.5";  /* last line without '\n' */
    struct posture_params p;
    char err[POSTURE_ERR_MAX];

    CHECK(parse(text, &p, err) == 0);
    CHECK(p.slouch_on_deg == 12.0);
    CHECK(p.slouch_off_deg == 8.0);
    CHECK(p.slouch_dwell_s == 5.0);
    CHECK(p.min_cva_confidence == 0.5);
    CHECK(!posture_param_set(p.good_dwell_s));
    CHECK(!posture_param_set(p.calib_hold_s));
    CHECK(!posture_param_set(p.cva_on_deg)); /* not mentioned */
    CHECK(posture_params_count_set(&p) == 4);

    CHECK(parse("", &p, err) == 0);
    CHECK(posture_params_count_set(&p) == 0);
}

static void expect_error(const char *text, const char *want)
{
    struct posture_params p;
    char err[POSTURE_ERR_MAX];

    CHECK(parse(text, &p, err) == -1);
    if (!strstr(err, want)) {
        fprintf(stderr, "  error was '%s', expected it to contain '%s'\n", err, want);
        failures++;
    }
}

static void test_errors(void)
{
    expect_error("slouch_on = 12\n", "line 1: unknown setting 'slouch_on'");
    expect_error("# x\nslouch_on_deg = 12\nslouch_on_deg = 11\n", "line 3: 'slouch_on_deg' is set twice");
    expect_error("slouch_on_deg = twelve\n", "is not a number");
    expect_error("slouch_on_deg = 12deg\n", "is not a number");
    expect_error("slouch_on_deg = nan\n", "is not a number");
    expect_error("slouch_on_deg = 900\n", "outside 0..90");
    expect_error("slouch_on_deg = -1\n", "outside 0..90");
    expect_error("min_cva_confidence = 1.5\n", "outside 0..1");
    expect_error("slouch_on_deg 12\n", "line 1: expected 'name = value'");
    expect_error("slouch_on_deg = 8\nslouch_off_deg = 10\n",
                 "slouch_off_deg (10) must not be above slouch_on_deg (8)");
    expect_error("cam_only_cva_on_deg = 5\ncam_only_cva_off_deg = 6\n", "cam_only_cva_off_deg");

    {
        static const char nul[] = "slouch_on_deg = 1\0\n";
        struct posture_params p;
        char err[POSTURE_ERR_MAX];

        CHECK(posture_params_parse(nul, sizeof nul - 1, &p, err, sizeof err) == -1);
        CHECK(strstr(err, "NUL") != NULL);
    }
    {
        char longline[400];

        memset(longline, ' ', sizeof longline - 1);
        longline[sizeof longline - 1] = '\0';
        expect_error(longline, "longer than");
    }

    /* off == on is allowed (no dead band, but not contradictory). */
    {
        struct posture_params p;
        char err[POSTURE_ERR_MAX];

        CHECK(parse("slouch_on_deg = 10\nslouch_off_deg = 10\n", &p, err) == 0);
    }
}

static void test_axes(void)
{
    struct posture_params p;
    char err[POSTURE_ERR_MAX], text[16];

    CHECK(parse("imu_up_axis = -y\nimu_forward_axis = Z\n", &p, err) == 0);
    CHECK(p.imu_up_axis == -2.0 && p.imu_forward_axis == 3.0);
    CHECK(posture_axis_index(p.imu_up_axis) == 1 && posture_axis_sign(p.imu_up_axis) == -1);
    CHECK(posture_axis_index(p.imu_forward_axis) == 2 && posture_axis_sign(p.imu_forward_axis) == 1);
    for (size_t i = 0; i < posture_param_count; i++) {
        if (strcmp(posture_param_defs[i].name, "imu_up_axis") == 0) {
            posture_param_text(i, p.imu_up_axis, text, sizeof text);
            CHECK(strcmp(text, "-y") == 0);
        }
    }
    CHECK(parse("imu_up_axis = +x\n", &p, err) == 0 && p.imu_up_axis == 1.0);
    expect_error("imu_up_axis = w\n", "is not an axis");
    expect_error("imu_up_axis = +xy\n", "is not an axis");
    expect_error("imu_up_axis = 2\n", "is not an axis");
    expect_error("imu_up_axis = +y\nimu_forward_axis = -y\n", "must be different axes");
}

/* Choice settings: fusion_rule = and | or (any case), stored 1 / 2. */
static void test_choice(void)
{
    struct posture_params p;
    char err[POSTURE_ERR_MAX], text[16];

    CHECK(parse("fusion_rule = and\n", &p, err) == 0 && p.fusion_rule == POSTURE_RULE_AND);
    CHECK(parse("fusion_rule = OR\n", &p, err) == 0 && p.fusion_rule == POSTURE_RULE_OR);
    for (size_t i = 0; i < posture_param_count; i++) {
        if (strcmp(posture_param_defs[i].name, "fusion_rule") == 0) {
            posture_param_text(i, p.fusion_rule, text, sizeof text);
            CHECK(strcmp(text, "or") == 0);
            posture_param_text(i, POSTURE_RULE_AND, text, sizeof text);
            CHECK(strcmp(text, "and") == 0);
        }
    }
    CHECK(parse("fusion_rule = unset\n", &p, err) == 0 && !posture_param_set(p.fusion_rule));
    expect_error("fusion_rule = xor\n", "is not one of and|or");
    expect_error("fusion_rule = an\n", "is not one of and|or");
    expect_error("fusion_rule = 1\n", "is not one of and|or");
    CHECK(parse("cam_acquire_s = 3\ncam_lost_s = 10\n", &p, err) == 0);
    CHECK(p.cam_acquire_s == 3.0 && p.cam_lost_s == 10.0);
    expect_error("cam_lost_s = 500\n", "outside");
    CHECK(parse("cam_hold_s = 2\n", &p, err) == 0 && p.cam_hold_s == 2.0);
    expect_error("cam_hold_s = 11\n", "outside");
}

static void test_format_and_diff(void)
{
    struct posture_params a, b;
    char err[POSTURE_ERR_MAX], buf[1024], small[48];
    size_t next = 0, total = 0;

    CHECK(parse("slouch_on_deg = 12\nslouch_dwell_s = 5\n", &a, err) == 0);
    CHECK(posture_params_format(&a, &next, buf, sizeof buf) == posture_param_count);
    CHECK(strstr(buf, "slouch_on_deg=12") != NULL);
    CHECK(strstr(buf, "cva_on_deg=unset") != NULL);

    /* A small buffer: several calls together cover every setting once. */
    next = 0;
    for (int calls = 0; next < posture_param_count && calls < 100; calls++) {
        size_t n = posture_params_format(&a, &next, small, sizeof small);

        CHECK(n > 0);
        CHECK(strlen(small) < sizeof small);
        total += n;
        if (n == 0)
            break;
    }
    CHECK(total == posture_param_count);

    b = a;
    CHECK(posture_params_diff(&a, &b, buf, sizeof buf) == 0);
    CHECK(buf[0] == '\0');
    b.slouch_on_deg = 10;
    b.good_dwell_s = 3;
    CHECK(posture_params_diff(&a, &b, buf, sizeof buf) == 2);
    CHECK(strstr(buf, "slouch_on_deg=12->10") != NULL);
    CHECK(strstr(buf, "good_dwell_s=unset->3") != NULL);
    /* Too small for any pair: still counts them. */
    CHECK(posture_params_diff(&a, &b, small, 8) == 2);
}

static void test_apply(void)
{
    struct posture_params p, before;
    char err[POSTURE_ERR_MAX];

    CHECK(parse("slouch_on_deg = 12\nslouch_off_deg = 8\n", &p, err) == 0);
    CHECK(posture_params_apply(&p, "slouch_on_deg=10", err, sizeof err) == 0);
    CHECK(p.slouch_on_deg == 10.0 && p.slouch_off_deg == 8.0);
    CHECK(posture_params_apply(&p, "slouch_off_deg=unset", err, sizeof err) == 0);
    CHECK(!posture_param_set(p.slouch_off_deg));

    before = p;
    CHECK(posture_params_apply(&p, "no_such=1", err, sizeof err) == -1);
    CHECK(posture_params_apply(&p, "slouch_on_deg", err, sizeof err) == -1);
    CHECK(posture_params_apply(&p, "slouch_off_deg=11", err, sizeof err) == -1); /* above on */
    CHECK(memcmp(&p, &before, sizeof p) == 0);
}

/* Several --set options are checked together, so lowering both halves of a
 * pair works in either order (C1 sweep, 2026-12-06: on=5 failed while the
 * file still had off=6). */
static void test_apply_all(void)
{
    struct posture_params p, before;
    char err[POSTURE_ERR_MAX];
    const char *lower[] = { "imu_only_slouch_on_deg=5", "imu_only_slouch_off_deg=2" };
    const char *lower_rev[] = { "imu_only_slouch_off_deg=2", "imu_only_slouch_on_deg=5" };
    const char *bad_pair[] = { "imu_only_slouch_on_deg=5", "imu_only_slouch_off_deg=7" };
    const char *bad_name[] = { "imu_only_slouch_on_deg=5", "no_such=1" };
    const char *twice[] = { "imu_only_slouch_on_deg=5", "imu_only_slouch_on_deg=8" };

    CHECK(parse("imu_only_slouch_on_deg = 10\nimu_only_slouch_off_deg = 6\n", &p, err) == 0);
    before = p;
    CHECK(posture_params_apply_all(&p, lower, 2, err, sizeof err) == 0);
    CHECK(p.imu_only_slouch_on_deg == 5.0 && p.imu_only_slouch_off_deg == 2.0);

    p = before;
    CHECK(posture_params_apply_all(&p, lower_rev, 2, err, sizeof err) == 0);
    CHECK(p.imu_only_slouch_on_deg == 5.0 && p.imu_only_slouch_off_deg == 2.0);

    p = before;
    CHECK(posture_params_apply_all(&p, twice, 2, err, sizeof err) == 0);
    CHECK(p.imu_only_slouch_on_deg == 8.0); /* the later one wins */

    p = before;
    CHECK(posture_params_apply_all(&p, bad_pair, 2, err, sizeof err) == -1);
    CHECK(strstr(err, "imu_only_slouch_off_deg") != NULL);
    CHECK(memcmp(&p, &before, sizeof p) == 0);
    CHECK(posture_params_apply_all(&p, bad_name, 2, err, sizeof err) == -1);
    CHECK(strstr(err, "no_such") != NULL);
    CHECK(memcmp(&p, &before, sizeof p) == 0);
    CHECK(posture_params_apply_all(&p, lower, 0, err, sizeof err) == 0); /* none: no change */
    CHECK(memcmp(&p, &before, sizeof p) == 0);
}

static void test_load(void)
{
    char path[] = "/tmp/posture_params.XXXXXX";
    struct posture_params p, keep;
    char err[POSTURE_ERR_MAX];
    int fd = mkstemp(path);
    FILE *f;

    CHECK(fd >= 0);
    if (fd < 0)
        return;
    f = fdopen(fd, "w");
    CHECK(f != NULL);
    if (!f) {
        close(fd);
        unlink(path);
        return;
    }
    fputs("slouch_on_deg = 7\n", f);
    fclose(f);
    CHECK(posture_params_load(path, &p, err, sizeof err) == 0);
    CHECK(p.slouch_on_deg == 7.0);

    f = fopen(path, "w");
    CHECK(f != NULL);
    if (f) {
        fputs("slouch_on_deg = 7\nbogus = 1\n", f);
        fclose(f);
    }
    keep = p;
    CHECK(posture_params_load(path, &p, err, sizeof err) == -2);
    CHECK(strstr(err, "line 2") != NULL);
    CHECK(memcmp(&p, &keep, sizeof p) == 0); /* unchanged on error */

    CHECK(unlink(path) == 0);
    errno = 0;
    CHECK(posture_params_load(path, &p, err, sizeof err) == -1);
    CHECK(errno == ENOENT);
}

/* The settings file the repository ships must always load. */
static void test_shipped_file(void)
{
    struct posture_params p;
    char err[POSTURE_ERR_MAX];
    int rc = posture_params_load("deploy/posture.conf", &p, err, sizeof err);

    if (rc != 0)
        fprintf(stderr, "  deploy/posture.conf: %s\n", err);
    CHECK(rc == 0);
}

int main(void)
{
    test_clear();
    test_good_file();
    test_errors();
    test_axes();
    test_choice();
    test_format_and_diff();
    test_apply();
    test_apply_all();
    test_load();
    test_shipped_file();
    if (failures) {
        fprintf(stderr, "test_posture_params: %d check(s) failed\n", failures);
        return 1;
    }
    printf("test_posture_params: all checks passed\n");
    return 0;
}
