#!/usr/bin/env python3
"""Writes synthetic imu_proc recordings for the filter workbench.

Usage: python3 tools/make_imu_fixtures.py [OUT_DIR]   (default tests/fixtures)

These are SYNTHETIC test inputs for build/filter_replay, not measurements:
every file says so in its header. Values are raw MPU-6050 counts at the
ranges imu_proc configures (16384 LSB/g, 131 LSB/(deg/s)), 100 Hz.

  imu_flat_still.csv   60 s board flat and still (accel 0, 0, +1 g; gyro 0)
  imu_gyro_step.csv    10 s still, then 10 s turning at +10 deg/s about Y
                       (accel left unchanged, so gyro and accel disagree on
                       purpose), then 10 s still; labels at each change
  imu_gap_reopen.csv   10 s still, one 30 ms gap, then an absent/open pair
                       (the next sample's dt must be 0)
Standard library only.
"""
import os
import sys

PERIOD_NS = 10_000_000
T0 = 1_000_000_000_000  # arbitrary CLOCK_MONOTONIC start
G = 16384
DPS = 131
TEMP = -1200  # about 33 C


def header(f, name, desc):
    f.write(f"# imu_proc recording: label={name} SYNTHETIC fixture (not a measurement): {desc} "
            "accel_lsb_per_g=16384 gyro_lsb_per_dps=131 temp=raw/340+36.53\n")
    f.write("# t_ns: CLOCK_MONOTONIC when the read finished; then raw MPU-6050 counts\n")
    f.write("t_ns,ax,ay,az,temp,gx,gy,gz\n")


def mono(t):
    return f"{t // 1_000_000_000}.{t % 1_000_000_000:09d}"


def row(f, t, ax=0, ay=0, az=G, gx=0, gy=0, gz=0):
    f.write(f"{t},{ax},{ay},{az},{TEMP},{gx},{gy},{gz}\n")


def flat_still(path):
    with open(path, "w", newline="\n") as f:
        header(f, "flat_still", "60 s flat and still")
        f.write(f"# open mono={mono(T0)}\n")
        for i in range(6000):
            row(f, T0 + i * PERIOD_NS)


def gyro_step(path):
    with open(path, "w", newline="\n") as f:
        header(f, "gyro_step", "still / +10 deg/s about Y / still, 10 s each")
        f.write(f"# open mono={mono(T0)}\n")
        f.write(f"# label mono={mono(T0)} still\n")
        for i in range(3000):
            t = T0 + i * PERIOD_NS
            if i == 1000:
                f.write(f"# label mono={mono(t)} turning +10 deg/s about Y\n")
            if i == 2000:
                f.write(f"# label mono={mono(t)} still\n")
            row(f, t, gy=10 * DPS if 1000 <= i < 2000 else 0)


def gap_reopen(path):
    with open(path, "w", newline="\n") as f:
        header(f, "gap_reopen", "still with a 30 ms gap and a reconnect")
        f.write(f"# open mono={mono(T0)}\n")
        t = T0
        for i in range(1000):
            row(f, t)
            t += 3 * PERIOD_NS if i == 499 else PERIOD_NS  # one 30 ms gap
        f.write(f"# absent mono={mono(t)}\n")
        t += 5_000_000_000
        f.write(f"# open mono={mono(t)}\n")
        for i in range(100):
            row(f, t + i * PERIOD_NS)


def main(argv):
    out = argv[1] if len(argv) > 1 else os.path.join("tests", "fixtures")
    os.makedirs(out, exist_ok=True)
    for name, fn in (("imu_flat_still.csv", flat_still), ("imu_gyro_step.csv", gyro_step),
                     ("imu_gap_reopen.csv", gap_reopen)):
        fn(os.path.join(out, name))
        print(f"wrote {os.path.join(out, name)}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
