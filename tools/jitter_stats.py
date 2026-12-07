#!/usr/bin/env python3
"""Summarize imu_proc benchmark recordings (mechanism C, make jitterbench).

Usage:
    python3 tools/jitter_stats.py RUN.csv [RUN2.csv ...]
    python3 tools/jitter_stats.py --self-test

Each CSV comes from `imu_proc --bench FILE`: '#' lines describe the run,
then one row per sampler wake-up: deadline_ns,wake_ns,done_ns,missed,ok.

Definitions match src/imu_proc/rt_stats.h (DESIGN.md, Step 3):
  interval      time between consecutive wake-ups
  jitter        |interval - period|
  wake latency  wake time minus the slot's scheduled deadline
  late          wake latency over 1 ms
  gap           interval over 20 ms
  missed        slots skipped because the sampler was >= one period late;
                miss % = missed / (wake-ups + missed)
  read time     done - wake (the I2C burst read)

Targets (DESIGN.md evaluation plan, SCHED_FIFO under load):
  p99 jitter <= 1 ms, no gap > 20 ms, deadline misses < 0.01 %.
Percentiles are nearest-rank. Standard library only.
"""
import math
import os
import re
import sys

DEFAULT_PERIOD_NS = 10_000_000
LATE_NS = 1_000_000
GAP_NS = 20_000_000
TARGET_JIT_P99_NS = 1_000_000
TARGET_MISS_PCT = 0.01


def pct(sorted_vals, p):
    """Nearest-rank percentile of a sorted, non-empty list."""
    rank = max(1, math.ceil(len(sorted_vals) * p / 100))
    return sorted_vals[rank - 1]


def load(path):
    meta, rows = [], []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            if line.startswith("#"):
                meta.append(line[1:].strip())
                continue
            if line.startswith("deadline_ns"):
                continue
            d, w, done, missed, ok = line.split(",")
            rows.append((int(d), int(w), int(done), int(missed), int(ok)))
    return meta, rows


def period_from(meta):
    for m in meta:
        found = re.search(r"period_ns=(\d+)", m)
        if found:
            return int(found.group(1))
    return DEFAULT_PERIOD_NS


def analyze(rows, period_ns):
    if len(rows) < 2:
        raise ValueError("need at least two wake-ups")
    wakes = len(rows)
    missed = sum(r[3] for r in rows)
    failed_reads = sum(1 for r in rows if not r[4])
    iv = sorted(rows[i][1] - rows[i - 1][1] for i in range(1, wakes))
    jit = sorted(abs(x - period_ns) for x in iv)
    lat = sorted(r[1] - r[0] for r in rows)
    read = sorted(r[2] - r[1] for r in rows)
    res = {
        "wakes": wakes,
        "duration_s": (rows[-1][1] - rows[0][1]) / 1e9,
        "failed_reads": failed_reads,
        "iv_p50": pct(iv, 50), "iv_p99": pct(iv, 99), "iv_max": iv[-1], "iv_min": iv[0],
        "jit_p50": pct(jit, 50), "jit_p99": pct(jit, 99), "jit_max": jit[-1],
        "lat_p50": pct(lat, 50), "lat_p99": pct(lat, 99), "lat_max": lat[-1],
        "read_p50": pct(read, 50), "read_p99": pct(read, 99), "read_max": read[-1],
        "late": sum(1 for x in lat if x > LATE_NS),
        "gaps": sum(1 for x in iv if x > GAP_NS),
        "missed": missed,
        "miss_pct": 100.0 * missed / (wakes + missed),
    }
    res["ok_jitter"] = res["jit_p99"] <= TARGET_JIT_P99_NS
    res["ok_gaps"] = res["gaps"] == 0
    res["ok_misses"] = res["miss_pct"] < TARGET_MISS_PCT
    return res


def ms(ns):
    return f"{ns / 1e6:.3f}"


def report(name, meta, res):
    print(f"== {name}")
    for m in meta:
        print(f"   {m}")
    print(f"   wake-ups {res['wakes']} over {res['duration_s']:.1f} s, failed reads {res['failed_reads']}")
    print(f"   interval ms   p50 {ms(res['iv_p50'])}  p99 {ms(res['iv_p99'])}  "
          f"max {ms(res['iv_max'])}  min {ms(res['iv_min'])}")
    print(f"   jitter ms     p50 {ms(res['jit_p50'])}  p99 {ms(res['jit_p99'])}  max {ms(res['jit_max'])}")
    print(f"   wake lat ms   p50 {ms(res['lat_p50'])}  p99 {ms(res['lat_p99'])}  max {ms(res['lat_max'])}")
    print(f"   read ms       p50 {ms(res['read_p50'])}  p99 {ms(res['read_p99'])}  max {ms(res['read_max'])}")
    print(f"   late (>1 ms) {res['late']}  gaps (>20 ms) {res['gaps']}  "
          f"missed {res['missed']} ({res['miss_pct']:.4f} %)")
    verdict = lambda ok: "met" if ok else "NOT met"
    print(f"   targets: p99 jitter <= 1 ms {verdict(res['ok_jitter'])}; "
          f"no gap > 20 ms {verdict(res['ok_gaps'])}; "
          f"misses < 0.01 % {verdict(res['ok_misses'])}")


def self_test():
    p = DEFAULT_PERIOD_NS
    rows = [(i * p, i * p + 50_000, i * p + 1_700_000, 0, 1) for i in range(1000)]
    r = analyze(rows, p)
    assert r["iv_p50"] == p and r["iv_max"] == p and r["jit_p99"] == 0, r
    assert r["late"] == 0 and r["gaps"] == 0 and r["missed"] == 0, r
    assert r["ok_jitter"] and r["ok_gaps"] and r["ok_misses"], r

    # Two slots skipped (500 and 501): the next wake-up records missed=2, and
    # the interval across them is 30 ms, one gap.
    rows2 = rows[:500] + [rows[502][:3] + (2, 1)] + rows[503:]
    r = analyze(rows2, p)
    assert r["wakes"] == 998 and r["gaps"] == 1 and r["missed"] == 2 and r["late"] == 0, r
    assert not r["ok_gaps"] and not r["ok_misses"], r
    assert abs(r["miss_pct"] - 0.2) < 1e-9, r
    # 1 of 997 intervals is off: inside the 1 % tail, so p99 jitter stays 0.
    assert r["jit_p99"] == 0 and r["jit_max"] == 20_000_000, r

    # One wake-up 3 ms late (no slot lost): late, jitter 3 ms either side.
    rows3 = list(rows)
    d, w, done, _, ok = rows3[300]
    rows3[300] = (d, w + 3_000_000, done + 3_000_000, 0, ok)
    r = analyze(rows3, p)
    assert r["late"] == 1 and r["gaps"] == 0 and r["missed"] == 0, r
    assert r["iv_max"] == p + 3_000_000 and r["iv_min"] == p - 3_000_000, r

    # Nearest-rank percentiles.
    assert pct(list(range(1, 101)), 99) == 99 and pct([7], 99) == 7
    print("jitter_stats: self-test passed")


def main(argv):
    if len(argv) == 2 and argv[1] == "--self-test":
        self_test()
        return 0
    if len(argv) < 2:
        print(__doc__)
        return 2
    summary = []
    for path in argv[1:]:
        meta, rows = load(path)
        res = analyze(rows, period_from(meta))
        report(path, meta, res)
        summary.append((path, res))
    if len(summary) > 1:
        print("\n   run           jit p99 ms  max iv ms  gaps  missed %   targets")
        for path, r in summary:
            met = sum((r["ok_jitter"], r["ok_gaps"], r["ok_misses"]))
            name = os.path.splitext(os.path.basename(path))[0]
            print(f"   {name[:12]:12}  {ms(r['jit_p99']):>10}  {ms(r['iv_max']):>9}  "
                  f"{r['gaps']:>4}  {r['miss_pct']:>8.4f}  {met}/3")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
