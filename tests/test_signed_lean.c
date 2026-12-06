/* Specification tests for a SIGNED lean measure (proposed field `lean_deg`).
 *
 * Why: live sweeps (EVALUATION.md, DESIGN.md item 9) showed that cva_deg uses
 * |dx|, the absolute sideways offset of the ear tag from the neck tag. Near
 * upright the ear tag crosses over the neck tag, the absolute value folds, and
 * the angle first goes UP before it goes down (+5 deg at a 1 cm head-forward
 * movement in one sweep, -8 deg in another). The signed angle from vertical,
 * compared with the session's own upright baseline, was consistent across
 * three sweeps (about -8 deg at 1 cm, -16 deg at 4 cm, -27 deg at 8 cm).
 *
 * The measure specified here:
 *     dx = ear.x - neck.x     (signed pixels; + when the ear tag is to the right)
 *     dy = neck.y - ear.y     (> 0: the ear tag, the upper one, is above)
 *     lean_deg = atan2(dx, dy) * 180/pi        (0 = ear tag directly above)
 * It is a property of one frame. The baseline (upright) subtraction is a
 * calibration/fusion matter and is NOT part of the detector.
 *
 * These tests are written BEFORE the implementation and are expected to fail
 * (all but the "directly above" case) until lean_deg is computed in
 * posture_detect.c. They run with `make test-signed-lean`, which is
 * deliberately NOT part of `make test`; add test_signed_lean to TESTS once they
 * pass. The tests also check the fixtures themselves (the reported centroids
 * must show the intended dx and dy), and those checks pass today.
 *
 * If the team picks a different measure (for example dx/dy as a ratio), change
 * these tests deliberately and say so in the commit and in DESIGN.md.
 *
 * Fixtures are synthetic frames built in memory (never read from or written to
 * disk): two 16x16 purple tags whose centroids differ by exactly (dx, dy). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "posture_detect.h"

static int failures;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "  %s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

enum { W = 320, H = 240 };

/* BT.601 limited-range YUV of purple, RGB (128,0,255), hue 270 deg */
static const uint8_t PY = 74, PU = 221, PV = 166;

static uint8_t g_frame[W * 2 * H];

static void fill_grey(void)
{
    for (size_t i = 0; i < sizeof g_frame; i += 2) {
        g_frame[i] = 110;
        g_frame[i + 1] = 128;
    }
}

/* Solid wpx x hpx rectangle at (x0, y0); x0 and wpx must be even. */
static void rect(int x0, int y0, int wpx, int hpx)
{
    for (int r = y0; r < y0 + hpx; r++)
        for (int c = x0; c < x0 + wpx; c += 2) {
            uint8_t *p = &g_frame[((size_t)r * W + (size_t)c) * 2];

            p[0] = PY; p[1] = PU; p[2] = PY; p[3] = PV;
        }
}

static int near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

static float expected_lean(int dx, int dy)
{
    return atan2f((float)dx, (float)dy) * (180.f / (float)M_PI);
}

/* Neck tag fixed at x0=150, y0=160; the ear tag is placed so that the two
 * centroids differ by exactly (dx, dy). dx must be even. Returns the result. */
static posture_obs_t detect_pair(int dx, int dy)
{
    posture_cfg_t cfg;
    posture_obs_t o;

    fill_grey();
    rect(150, 160, 16, 16);              /* neck tag (lower) */
    rect(150 + dx, 160 - dy, 16, 16);    /* ear tag (upper) */
    posture_cfg_default(&cfg);
    memset(&o, 0, sizeof o);
    CHECK(posture_detect(g_frame, W, H, &cfg, &o) == 0);

    /* fixture check, passes today: the intended geometry was produced */
    CHECK(o.status == POSTURE_OK);
    CHECK(near(o.ear.x - o.c7.x, (float)dx, 0.5f));
    CHECK(near(o.c7.y - o.ear.y, (float)dy, 0.5f));
    return o;
}

static void test_directly_above_is_zero(void)
{
    posture_obs_t o = detect_pair(0, 60);

    CHECK(near(o.lean_deg, 0.f, 0.5f));
}

static void test_ear_to_the_right_is_positive(void)
{
    posture_obs_t o = detect_pair(20, 60);

    CHECK(near(o.lean_deg, expected_lean(20, 60), 0.5f));   /* +18.4 */
}

static void test_ear_to_the_left_is_negative(void)
{
    posture_obs_t o = detect_pair(-20, 60);

    CHECK(near(o.lean_deg, expected_lean(-20, 60), 0.5f));  /* -18.4 */
}

static void test_mirror_images_have_opposite_signs(void)
{
    static const int dxs[] = { 6, 12, 20, 40 };

    for (size_t i = 0; i < sizeof dxs / sizeof dxs[0]; i++) {
        posture_obs_t a = detect_pair(dxs[i], 52);
        posture_obs_t b = detect_pair(-dxs[i], 52);

        CHECK(near(a.lean_deg, -b.lean_deg, 0.3f));
        CHECK(a.lean_deg > 0.f && b.lean_deg < 0.f);
    }
}

static void test_keeps_decreasing_while_the_ear_tag_passes_over_the_neck_tag(void)
{
    /* The fold the live sweeps hit: |dx| shrinks and then grows again, but the
     * signed angle must fall at every step, from +16 px to -16 px. */
    float prev = 1000.f;

    for (int dx = 16; dx >= -16; dx -= 4) {
        posture_obs_t o = detect_pair(dx, 52);

        CHECK(o.lean_deg < prev - 2.0f);     /* about 4.4 deg per 4 px here */
        prev = o.lean_deg;
    }
}

static void test_depends_only_on_the_ratio_dx_to_dy(void)
{
    /* Same geometry at twice the size (a camera twice as close, or tags twice
     * as far apart): the same angle. */
    posture_obs_t a = detect_pair(10, 50);
    posture_obs_t b = detect_pair(20, 100);

    CHECK(near(a.lean_deg, expected_lean(10, 50), 0.5f));   /* +11.3 */
    CHECK(near(b.lean_deg, a.lean_deg, 0.5f));
}

static void test_difference_between_two_frames_is_the_head_movement(void)
{
    /* What a session baseline would do with it: the change between an upright
     * frame (ear tag 6 px to the right) and a head-forward frame (18 px to the
     * left) is the sum of the two angles, about -25.7 deg. In the live
     * sweeps the 8 cm gap gave -25.5 to -28.2 deg. */
    posture_obs_t upright = detect_pair(6, 52);
    posture_obs_t forward = detect_pair(-18, 52);

    CHECK(near(forward.lean_deg - upright.lean_deg,
               expected_lean(-18, 52) - expected_lean(6, 52), 0.7f));
    CHECK(forward.lean_deg - upright.lean_deg < -20.f);
}

#define RUN(t)                                                  \
    do {                                                        \
        int before = failures;                                  \
        t();                                                    \
        printf("%s  %s\n", failures == before ? "PASS" : "FAIL", #t); \
        if (failures != before)                                 \
            failed_tests++;                                     \
        total_tests++;                                          \
    } while (0)

int main(void)
{
    int total_tests = 0, failed_tests = 0;

    RUN(test_directly_above_is_zero);
    RUN(test_ear_to_the_right_is_positive);
    RUN(test_ear_to_the_left_is_negative);
    RUN(test_mirror_images_have_opposite_signs);
    RUN(test_keeps_decreasing_while_the_ear_tag_passes_over_the_neck_tag);
    RUN(test_depends_only_on_the_ratio_dx_to_dy);
    RUN(test_difference_between_two_frames_is_the_head_movement);

    printf("test_signed_lean: %d of %d tests failed\n", failed_tests, total_tests);
    return failed_tests ? 1 : 0;
}
