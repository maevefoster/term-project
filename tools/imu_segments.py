#!/usr/bin/env python3
"""imu_segments.py - per-label summary of a raw imu_proc recording (analysis aid only).

Reads an `imu_proc --record` CSV and, for each labeled hold, reports the mean
and spread of the raw accelerometer and gyro readings, converted to g and
degrees/s with the scale factors written in the recording's header. It
computes no angle and decides nothing (CLAUDE.md: the filter and posture
logic are student-written); it is for:

  Phase A  gyro bias and noise on a still sensor (gyro means and SDs), and
           the accelerometer readings at each known tilt;
  Phase B  which axis carries pitch, and its sign: the "change" table shows
           how each axis's mean moved from the reference hold (default: the
           first labeled hold, normally sitting upright) to every other hold.

Usage:
  python3 tools/imu_segments.py rec/B1-S1.csv [--skip 3] [--ref "GOOD upright"]
  python3 tools/imu_segments.py --self-test

A sample belongs to the latest label typed at or before its time (labels
carry their own CLOCK_MONOTONIC time). The first --skip seconds after each
label (default 3) are left out, while the person is still moving.
Standard library only.
"""
import argparse
import io
import math
import re
import sys

AXES = ("ax", "ay", "az", "gx", "gy", "gz")
DEFAULT_ACCEL_LSB = 16384.0  # MPU-6050 +-2 g (register map, AFS_SEL=0)
DEFAULT_GYRO_LSB = 131.0     # +-250 deg/s (FS_SEL=0)


def parse(f):
    """Returns (header_info, samples, labels, events).
    samples: list of (t_s, {axis: scaled value}); labels: list of (t_s, text)."""
    accel_lsb, gyro_lsb = DEFAULT_ACCEL_LSB, DEFAULT_GYRO_LSB
    raw, labels, events, bad = [], [], [], 0
    header = ""
    for line in f:
        line = line.rstrip("\r\n")
        if line.startswith("# imu_proc recording"):
            header = line
            m = re.search(r"accel_lsb_per_g=([0-9.]+)", line)
            if m:
                accel_lsb = float(m.group(1))
            m = re.search(r"gyro_lsb_per_dps=([0-9.]+)", line)
            if m:
                gyro_lsb = float(m.group(1))
            continue
        if line.startswith("# label"):
            m = re.match(r"# label mono=([0-9]+(?:\.[0-9]+)?) ?(.*)$", line)
            if m:
                labels.append((float(m.group(1)), m.group(2).strip()))
            continue
        if line.startswith("# open") or line.startswith("# absent"):
            events.append(line.split()[1])
            continue
        if not line or line.startswith("#") or line.startswith("t_ns"):
            continue
        parts = line.split(",")
        try:
            if len(parts) != 8:
                raise ValueError
            t = int(parts[0]) / 1e9
            v = [int(x) for x in parts[1:]]
        except ValueError:
            bad += 1
            continue
        raw.append((t, v))
    samples = []
    for t, v in raw:
        ax, ay, az, _temp, gx, gy, gz = v
        samples.append((t, {"ax": ax / accel_lsb, "ay": ay / accel_lsb, "az": az / accel_lsb,
                            "gx": gx / gyro_lsb, "gy": gy / gyro_lsb, "gz": gz / gyro_lsb}))
    labels.sort()
    return {"header": header, "bad": bad}, samples, labels, events


def mean_sd(vals):
    if not vals:
        return None, None
    m = sum(vals) / len(vals)
    sd = math.sqrt(sum((x - m) ** 2 for x in vals) / len(vals)) if len(vals) > 1 else 0.0
    return m, sd


def holds(samples, labels, skip):
    """Groups samples by the latest label at or before them. Returns a list of
    dicts: label, start, secs, n, mean{axis}, sd{axis}, norm (mean |a| in g)."""
    out = []
    bounds = labels + [(math.inf, None)]
    # Samples before the first label form a "(no label)" hold.
    if samples and (not labels or samples[0][0] < labels[0][0]):
        bounds = [(samples[0][0], "(no label)")] + bounds
    for (t0, text), (t1, _) in zip(bounds, bounds[1:]):
        sel = [s for t, s in samples if t0 + skip <= t < t1]
        ts = [t for t, _ in samples if t0 + skip <= t < t1]
        h = {"label": text, "start": t0, "n": len(sel),
             "secs": (ts[-1] - ts[0]) if len(ts) > 1 else 0.0, "mean": {}, "sd": {}}
        for a in AXES:
            h["mean"][a], h["sd"][a] = mean_sd([s[a] for s in sel])
        h["norm"] = mean_sd([math.sqrt(s["ax"] ** 2 + s["ay"] ** 2 + s["az"] ** 2) for s in sel])[0]
        out.append(h)
    return out


def f(v, spec="+7.3f"):
    return format(v, spec) if v is not None else "      -"


def report(info, samples, labels, events, skip, ref_label, out):
    span = samples[-1][0] - samples[0][0] if len(samples) > 1 else 0.0
    print(f"{len(samples)} samples over {span:.1f} s ({len(samples) / span if span else 0:.1f} Hz), "
          f"{len(labels)} labels, {events.count('absent')} absent, {events.count('open')} open, "
          f"{info['bad']} bad lines skipped; first {skip:g} s of each hold left out", file=out)
    hs = holds(samples, labels, skip)
    t_first = samples[0][0] if samples else 0.0

    print("\naccelerometer, g: mean (sd)", file=out)
    print(f"  {'start s':>8} {'secs':>6} {'ax':>16} {'ay':>16} {'az':>16} {'|a|':>6}  label", file=out)
    for h in hs:
        cells = " ".join(f"{f(h['mean'][a])} ({f(h['sd'][a], '5.3f')})" for a in ("ax", "ay", "az"))
        print(f"  {h['start'] - t_first:8.1f} {h['secs']:6.1f} {cells} {f(h['norm'], '6.3f')}  {h['label']}",
              file=out)

    print("\ngyro, deg/s: mean (sd)   (a still sensor's means are the bias)", file=out)
    print(f"  {'start s':>8} {'secs':>6} {'gx':>16} {'gy':>16} {'gz':>16}  label", file=out)
    for h in hs:
        cells = " ".join(f"{f(h['mean'][a])} ({f(h['sd'][a], '5.3f')})" for a in ("gx", "gy", "gz"))
        print(f"  {h['start'] - t_first:8.1f} {h['secs']:6.1f} {cells}  {h['label']}", file=out)

    real = [h for h in hs if h["n"] and h["label"] != "(no label)"]
    if ref_label is not None:
        ref = next((h for h in real if h["label"] == ref_label), None)
        if ref is None:
            print(f"\nno hold labeled '{ref_label}'; change table skipped", file=out)
            return hs
    else:
        ref = real[0] if real else None
    if ref is None or len(real) < 2:
        return hs
    print(f"\nchange of mean acceleration from the reference hold '{ref['label']}', g", file=out)
    print(f"  {'d ax':>7} {'d ay':>7} {'d az':>7}  largest  label", file=out)
    for h in real:
        if h is ref:
            continue
        d = {a: h["mean"][a] - ref["mean"][a] for a in ("ax", "ay", "az")}
        big = max(d, key=lambda a: abs(d[a]))
        print(f"  {f(d['ax'])} {f(d['ay'])} {f(d['az'])}  {('+' if d[big] >= 0 else '-') + big:>7}"
              f"  {h['label']}", file=out)
    print("  (gravity moves between axes as the board tilts: the axes that change on a forward"
          "\n   lean, and their signs, give the pitch convention to record in DESIGN.md)", file=out)
    return hs


def self_test():
    lines = ["# imu_proc recording: label=test dev=x accel_lsb_per_g=16384 gyro_lsb_per_dps=131 temp=raw\n",
             "# t_ns: ...\n", "t_ns,ax,ay,az,temp,gx,gy,gz\n", "# open mono=100.000000000\n"]
    # 10 s upright (gravity on +z), then 10 s leaning forward (part of gravity moves to +x).
    lines.append("# label mono=100.000000000 GOOD upright\n")
    for i in range(1000):
        t_ns = 100_000_000_000 + i * 10_000_000
        lean = i >= 500
        if i == 500:
            lines.append("# label mono=105.000000000 SLOUCH forward\n")
        ax = 8192 if lean else 0
        az = 14189 if lean else 16384
        gx = 131 + (1 if i % 2 else -1)  # 1 deg/s bias, +-1 count noise
        lines.append(f"{t_ns},{ax},0,{az},-1200,{gx},0,0\n")
    lines.append("not,a,row\n")
    info, samples, labels, events = parse(io.StringIO("".join(lines)))
    assert len(samples) == 1000 and info["bad"] == 1 and events == ["open"], (len(samples), info, events)
    assert labels == [(100.0, "GOOD upright"), (105.0, "SLOUCH forward")], labels
    sink = io.StringIO()
    hs = report(info, samples, labels, events, 1.0, None, sink)
    assert [h["label"] for h in hs] == ["GOOD upright", "SLOUCH forward"], hs
    up, fwd = hs
    assert up["n"] == 400 and fwd["n"] == 400, (up["n"], fwd["n"])  # 1 s of each 5 s skipped
    assert abs(up["mean"]["az"] - 1.0) < 1e-9 and abs(fwd["mean"]["ax"] - 0.5) < 1e-9
    assert abs(up["mean"]["gx"] - 1.0) < 1e-9 and up["sd"]["gx"] > 0, up
    assert abs(up["norm"] - 1.0) < 1e-6, up["norm"]
    text = sink.getvalue()
    assert "+ax" in text and "SLOUCH forward" in text, text
    # Samples before the first label get their own hold.
    hs2 = holds(samples, [(103.0, "late")], 0.0)
    assert hs2[0]["label"] == "(no label)" and hs2[0]["n"] == 300 and hs2[1]["n"] == 700, hs2
    # Missing reference label: reported, no crash.
    sink = io.StringIO()
    report(info, samples, labels, events, 1.0, "nope", sink)
    assert "no hold labeled 'nope'" in sink.getvalue()
    print("imu_segments: self-test passed")
    return 0


def main(argv):
    if len(argv) > 1 and argv[1] == "--self-test":
        return self_test()
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("recording")
    ap.add_argument("--skip", type=float, default=3.0, help="seconds left out after each label (default 3)")
    ap.add_argument("--ref", default=None, help="label of the reference hold (default: the first)")
    a = ap.parse_args(argv[1:])
    with open(a.recording) as fh:
        info, samples, labels, events = parse(fh)
    if not samples:
        sys.exit(f"imu_segments: no samples in {a.recording}")
    print(f"imu_segments: {a.recording} ({info['header'][2:] or 'no header'})")
    report(info, samples, labels, events, a.skip, a.ref, sys.stdout)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
