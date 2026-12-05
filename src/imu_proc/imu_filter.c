#include "imu_filter.h"

#include <string.h>

void imu_filter_init(struct imu_filter *f)
{
    memset(f, 0, sizeof *f);
}

void imu_filter_update(struct imu_filter *f, const struct mpu_reading *r, double dt_s)
{
    /* Student-written complementary filter goes here (not implemented). */
    (void)f;
    (void)r;
    (void)dt_s;
}
