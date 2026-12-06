#!/usr/bin/env python3
"""posture_eval.py - evaluate labeled IMU posture sessions (analysis aid only).

Per CLAUDE.md, Python in tools/ supports the work; it decides nothing. This
script only summarizes numbers that the student-written filter
(imu_filter.c, via build/filter_replay) and fusion (fusion.c, via
build/fusion_replay) already produced, against the labels typed during the
session.

Label convention (the session's cue/observer labels): the first word says
what the posture really was, the rest is free text, e.g.
    GOOD upright          SLOUCH mild           AWAY walked off
    IGNORE reach for cup  (any other first word is not scored)

Commands:

  pitch FILTERED.csv [--skip S]
      For each labeled hold in filter_replay output: seconds of valid pitch,
      pitch p5 / p50 / p95 and drift (median of the hold's last 10 s minus
      its first 10 s after the skip). Then the same per label. This is the
      evidence for choosing slouch_on_deg / slouch_off_deg: compare the GOOD
      holds' p95 with the SLOUCH holds' p5.

  score FUSION.csv [--skip S]
      Confusion matrix of fusion_replay's state per 1 s tick against the
      label's truth class, and the rates the evaluation asks for:
        detection     = SLOUCH ticks / truth-SLOUCH ticks
        false positive = SLOUCH ticks / truth-GOOD ticks
      Denominators include ticks where fusion said UNKNOWN (shown
      separately), so "no decision" never improves a score.

  --self-test

--skip S (default 5) leaves out the first S seconds after every label
change, while the person is still moving into the posture.

Percentiles are nearest-rank, as in tools/jitter_stats.py. Standard library
only.
"""
import argparse
import csv
import io
import math
import sys

TRUTH = ("GOOD", "SLOUCH", "AWAY")
STATES = ("GOOD", "SLOUCH", "AWAY", "UNKNOWN")


def pct(sorted_vals, p):
    """Nearest-rank percentile of an already sorted list."""
    if not sorted_vals:
        return None
    k = max(1, math.ceil(p / 100.0 * len(sorted_vals)))
    return sorted_vals[k - 1]


def median(vals):
    return pct(sorted(vals), 50) if vals else None


def read_rows(f):
    """Rows of a replay CSV as dicts, skipping '#' comment lines."""
    lines = [ln for ln in f if not ln.startswith("#")]
    return list(csv.DictReader(io.StringIO("".join(lines))))


def truth_of(label):
    word = label.strip().split(" ", 1)[0].upper() if label.strip() else ""
    return word if word in TRUTH else None


def segments(rows, skip):
    """Splits rows into holds at every label change. Yields
    (label, start_t, rows_after_skip)."""
    cur, start, keep = None, None, []
    for r in rows:
        t = float(r["t_s"])
        lab = r.get("label", "") or ""
        if lab != cur:
            if cur is not None:
                yield cur, start, keep
            cur, start, keep = lab, t, []
        if t - start >= skip:
            keep.append(r)
    if cur is not None:
        yield cur, start, keep


def fmt(v, spec="7.2f"):
    return format(v, spec) if v is not None else "      -"


def pitch_report(rows, skip, out):
    holds = []
    by_label = {}
    for lab, start, keep in segments(rows, skip):
        pts = [(float(r["t_s"]), float(r["pitch_deg"])) for r in keep
               if r.get("valid") == "1" and r.get("pitch_deg")]
        vals = sorted(p for _, p in pts)
        drift = None
        if pts and pts[-1][0] - pts[0][0] >= 20:
            t0, t1 = pts[0][0], pts[-1][0]
            first = [p for t, p in pts if t < t0 + 10]
            last = [p for t, p in pts if t > t1 - 10]
            drift = median(last) - median(first)
        secs = pts[-1][0] - pts[0][0] if len(pts) > 1 else 0.0
        holds.append((lab, start, secs, vals, drift))
        by_label.setdefault(lab, []).extend(vals)

    print(f"pitch per hold (first {skip:g} s of each hold skipped; degrees)", file=out)
    print(f"  {'start s':>8} {'secs':>6} {'p5':>7} {'p50':>7} {'p95':>7} {'drift':>7}  label", file=out)
    for lab, start, secs, vals, drift in holds:
        print(f"  {start:8.1f} {secs:6.1f} {fmt(pct(vals, 5))} {fmt(pct(vals, 50))} "
              f"{fmt(pct(vals, 95))} {fmt(drift)}  {lab or '(none)'}", file=out)
    print("pitch per label (all holds together)", file=out)
    print(f"  {'samples':>8} {'p5':>7} {'p50':>7} {'p95':>7}  label", file=out)
    for lab, vals in by_label.items():
        vals.sort()
        print(f"  {len(vals):8d} {fmt(pct(vals, 5))} {fmt(pct(vals, 50))} {fmt(pct(vals, 95))}"
              f"  {lab or '(none)'}", file=out)
    if not any(by_label.values()):
        print("  no valid pitch: the filter reported invalid throughout (is imu_filter.c written?)",
              file=out)
    return holds, by_label


def score(rows, skip):
    """Returns (matrix[truth][state], unscored_ticks)."""
    m = {t: {s: 0 for s in STATES} for t in TRUTH}
    unscored = 0
    for lab, _start, keep in segments(rows, skip):
        truth = truth_of(lab)
        for r in keep:
            st = r.get("state", "UNKNOWN")
            if st not in STATES:
                st = "UNKNOWN"
            if truth is None:
                unscored += 1
            else:
                m[truth][st] += 1
    return m, unscored


def rate(num, den):
    return (100.0 * num / den) if den else None


def score_report(rows, skip, out):
    m, unscored = score(rows, skip)
    print(f"confusion matrix, ticks (1 s each; first {skip:g} s after each label change skipped)",
          file=out)
    print(f"  {'truth':8} " + " ".join(f"{s:>8}" for s in STATES) + f" {'total':>8}", file=out)
    for t in TRUTH:
        row = m[t]
        print(f"  {t:8} " + " ".join(f"{row[s]:8d}" for s in STATES) + f" {sum(row.values()):8d}",
              file=out)
    print(f"  not scored (label not GOOD/SLOUCH/AWAY): {unscored} ticks", file=out)
    det = rate(m["SLOUCH"]["SLOUCH"], sum(m["SLOUCH"].values()))
    fp = rate(m["GOOD"]["SLOUCH"], sum(m["GOOD"].values()))
    away = rate(m["AWAY"]["AWAY"], sum(m["AWAY"].values()))
    unk = sum(m[t]["UNKNOWN"] for t in TRUTH)
    print("rates (denominators include UNKNOWN ticks)", file=out)
    print(f"  detection (SLOUCH | truth SLOUCH): {fmt(det, '.1f')} %   target >= 85 %", file=out)
    print(f"  false positive (SLOUCH | truth GOOD): {fmt(fp, '.1f')} %   target < 5 %", file=out)
    print(f"  AWAY recognized (AWAY | truth AWAY): {fmt(away, '.1f')} %", file=out)
    print(f"  UNKNOWN among scored ticks: {unk}", file=out)
    return m, det, fp


def self_test():
    # A filtered session: 20 s GOOD at about 0 deg, 20 s SLOUCH at about 15.
    lines = ["# REPLAY test\n", "t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,label\n"]
    for i in range(400):
        t = i * 0.1
        lab, p = ("GOOD upright", 0.0 + (i % 3) * 0.1) if t < 20 else ("SLOUCH strong", 15.0 + (i % 3) * 0.1)
        lines.append(f"{t:.1f},0.1,0,0,1,0,0,0,1,{p:.1f},{lab}\n")
    rows = read_rows(io.StringIO("".join(lines)))
    sink = io.StringIO()
    holds, by_label = pitch_report(rows, 5, sink)
    assert len(holds) == 2, holds
    assert holds[0][0] == "GOOD upright" and holds[1][1] == 20.0, holds
    assert pct(sorted(by_label["GOOD upright"]), 50) == 0.1, by_label
    assert pct(sorted(by_label["SLOUCH strong"]), 5) == 15.0, by_label
    # 5 s skipped of each 20 s hold: 150 samples per label.
    assert len(by_label["GOOD upright"]) == 150 and len(by_label["SLOUCH strong"]) == 150
    assert holds[0][4] is None  # under 20 s left after the skip: no drift figure

    # Drift: a 60 s hold creeping from 0 to about 6 degrees.
    lines = lines[:2] + [f"{i * 0.1:.1f},0.1,0,0,1,0,0,0,1,{i * 0.01:.2f},GOOD long\n" for i in range(600)]
    holds, _ = pitch_report(read_rows(io.StringIO("".join(lines))), 5, sink)
    # first 10 s after the skip: 5.0-14.9 s (median about 1.0); last 10 s: 50.0-59.9 s (about 5.5)
    assert len(holds) == 1 and 4.3 < holds[0][4] < 4.7, holds[0][4]

    # Fusion output: 1 Hz ticks. GOOD truth 10 ticks, SLOUCH truth 10, IGNORE 3.
    f = ["# REPLAY test\n", "t_s,mode,imu_usable,pitch_valid,pitch_deg,state,label,note\n"]
    states = (["GOOD"] * 9 + ["SLOUCH"]) + (["UNKNOWN"] + ["GOOD"] * 2 + ["SLOUCH"] * 7) + ["SLOUCH"] * 3
    labels = ["GOOD a"] * 10 + ["SLOUCH b"] * 10 + ["IGNORE reach"] * 3
    for i, (s, lab) in enumerate(zip(states, labels)):
        f.append(f"{i + 1}.000,DEGRADED(imu-only),1,1,1.0,{s},{lab},note\n")
    rows = read_rows(io.StringIO("".join(f)))
    m, det, fp = score_report(rows, 0, io.StringIO())
    assert m["GOOD"]["GOOD"] == 9 and m["GOOD"]["SLOUCH"] == 1, m
    assert m["SLOUCH"]["UNKNOWN"] == 1 and m["SLOUCH"]["SLOUCH"] == 7, m
    assert abs(det - 70.0) < 1e-9 and abs(fp - 10.0) < 1e-9, (det, fp)
    m2, unscored = score(rows, 0)
    assert unscored == 3, unscored
    # With a 2 s skip, each hold loses its first 2 ticks.
    m3, _ = score(rows, 2)
    assert sum(m3["GOOD"].values()) == 8 and sum(m3["SLOUCH"].values()) == 8, m3
    assert m3["SLOUCH"]["UNKNOWN"] == 0, m3
    assert truth_of("slouch mild") == "SLOUCH" and truth_of("reach") is None and truth_of("") is None
    print("posture_eval: self-test passed")
    return 0


def main(argv):
    if len(argv) > 1 and argv[1] == "--self-test":
        return self_test()
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("command", choices=("pitch", "score"))
    ap.add_argument("file")
    ap.add_argument("--skip", type=float, default=5.0,
                    help="seconds left out after each label change (default 5)")
    a = ap.parse_args(argv[1:])
    with open(a.file, newline="") as f:
        rows = read_rows(f)
    if not rows:
        sys.exit(f"posture_eval: no data rows in {a.file}")
    need = {"pitch": ("t_s", "valid", "pitch_deg", "label"), "score": ("t_s", "state", "label")}
    missing = [c for c in need[a.command] if c not in rows[0]]
    if missing:
        sys.exit(f"posture_eval: {a.file} has no column(s) {', '.join(missing)} "
                 f"(pitch wants filter_replay output, score wants fusion_replay output)")
    print(f"posture_eval {a.command}: {a.file} (replay output, not a live run)")
    if a.command == "pitch":
        pitch_report(rows, a.skip, sys.stdout)
    else:
        score_report(rows, a.skip, sys.stdout)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
