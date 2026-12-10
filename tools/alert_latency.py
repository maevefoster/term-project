#!/usr/bin/env python3
"""alert_latency.py - alert latency from a labeled fused session (analysis aid only).

Per CLAUDE.md, Python in tools/ supports the work; it decides nothing. This
script reads numbers that fusion.c already produced (via build/fusion_replay)
and the cue labels typed into the hub trace by tools/posture_cue.py. It is a
REPLAY measurement: hub's 1 Hz tick is simulated, and the time to write the
POSTURE record on the Pi is not included.

The buzzer is deferred (DESIGN.md), so the alert is the change to SLOUCH.
Which timestamp starts the measurement is an open team decision (DESIGN.md
known issue 5, CLAUDE.md section 8), so two are reported:

  cue -> SLOUCH        from the cue label's CLOCK_MONOTONIC time (the moment
                       the person was told to slouch) to the first tick in
                       that hold whose state is SLOUCH. Includes the time the
                       person took to move and the time the sensors took to
                       pass the thresholds.
  first bad -> SLOUCH  from the first tick of the bad run that ended in
                       SLOUCH (fusion's note shows "bad=1 s") to the SLOUCH
                       tick. This is the dwell as fusion runs it.

Only holds whose label starts with SLOUCH are measured. A hold that was
already SLOUCH when its cue came, or that never reached SLOUCH, is counted
and listed, not given a time. A bad run that started before the cue has no
first-bad time in this hold.

Usage:
  python3 tools/alert_latency.py FUSION.csv LABELED.csv
      FUSION.csv  = build/fusion_replay --trace output (has t_s, state, note)
      LABELED.csv = the labeled trace it was made from ('# label mono=' lines)
  python3 tools/alert_latency.py --self-test
"""
import csv
import io
import re
import sys

LABEL_RE = re.compile(r"# label mono=([0-9.]+) (.*)")
BAD_RE = re.compile(r"\bbad=(\d+) s")


def read_cues(lines):
    """[(mono_s, label)] from '# label mono=' lines, in file order."""
    out = []
    for ln in lines:
        m = LABEL_RE.match(ln.rstrip("\n"))
        if m:
            out.append((float(m.group(1)), m.group(2)))
    return out


def read_ticks(lines):
    rows = [ln for ln in lines if not ln.startswith("#")]
    return list(csv.DictReader(io.StringIO("".join(rows))))


def measure(cues, ticks):
    """One result per SLOUCH-labeled hold:
    (label, cue_s, cue_to_slouch_s or None, first_bad_to_slouch_s or None, outcome)
    outcome is 'slouch', 'already' or 'missed'."""
    results = []
    for i, (t0, label) in enumerate(cues):
        if not label.strip().upper().startswith("SLOUCH"):
            continue
        t1 = cues[i + 1][0] if i + 1 < len(cues) else float("inf")
        before = [r for r in ticks if float(r["t_s"]) < t0]
        hold = [r for r in ticks if t0 <= float(r["t_s"]) < t1]
        if before and before[-1]["state"] == "SLOUCH":
            results.append((label, t0, None, None, "already"))
            continue
        hit = next((k for k, r in enumerate(hold) if r["state"] == "SLOUCH"), None)
        if hit is None:
            results.append((label, t0, None, None, "missed"))
            continue
        t_alert = float(hold[hit]["t_s"])
        first_bad = None
        k = hit
        while k >= 0:  # walk back through bad=N, bad=N-1, ... to bad=1
            m = BAD_RE.search(hold[k].get("note", ""))
            if not m:
                break
            if m.group(1) == "1":
                first_bad = float(hold[k]["t_s"])
                break
            k -= 1
        results.append((label, t0, t_alert - t0,
                        None if first_bad is None else t_alert - first_bad, "slouch"))
    return results


def median(vals):
    v = sorted(vals)
    n = len(v)
    return v[n // 2] if n % 2 else (v[n // 2 - 1] + v[n // 2]) / 2


def report(results, out):
    out.write("REPLAY: alert latency per SLOUCH hold (alert = change to SLOUCH)\n")
    for label, t0, a, b, outcome in results:
        sa = "" if a is None else "%.2f s" % a
        sb = "" if b is None else "%.2f s" % b
        note = {"slouch": "", "already": "already SLOUCH at the cue",
                "missed": "never SLOUCH in this hold"}[outcome]
        out.write("  %-18s cue %.3f  cue->SLOUCH %8s  first bad->SLOUCH %8s  %s\n"
                  % (label, t0, sa, sb, note))
    a = [r[2] for r in results if r[2] is not None]
    b = [r[3] for r in results if r[3] is not None]
    out.write("SLOUCH holds %d: reached SLOUCH %d, already SLOUCH %d, missed %d\n" % (
        len(results), len(a),
        sum(r[4] == "already" for r in results), sum(r[4] == "missed" for r in results)))
    if a:
        out.write("cue->SLOUCH: n=%d median %.2f s, min %.2f s, max %.2f s; <= 5 s: %d of %d\n"
                  % (len(a), median(a), min(a), max(a), sum(x <= 5 for x in a), len(a)))
    if b:
        out.write("first bad->SLOUCH: n=%d median %.2f s, min %.2f s, max %.2f s; <= 5 s: %d of %d\n"
                  % (len(b), median(b), min(b), max(b), sum(x <= 5 for x in b), len(b)))


def self_test():
    fails = 0

    def check(cond, msg):
        nonlocal fails
        if not cond:
            fails += 1
            print("FAIL:", msg)

    labeled = [
        "# label mono=100.000 GOOD upright\n",
        "# label mono=110.000 SLOUCH mild\n",      # reaches SLOUCH at 117
        "# label mono=125.000 SLOUCH strong\n",    # already SLOUCH at the cue
        "# label mono=130.000 GOOD upright\n",
        "# label mono=140.000 SLOUCH phone\n",     # never SLOUCH
        "# label mono=150.000 GOOD end\n",
    ]
    rows = ["t_s,state,note\n"]
    for t in range(100, 160):
        if 113 <= t <= 116:
            st, note = "GOOD", "both/or bad=%d s" % (t - 112)
        elif 117 <= t <= 129:
            st, note = "SLOUCH", "both/or bad=%d s" % (t - 112)
        elif 140 <= t <= 143:
            st, note = "GOOD", "both/or bad=%d s" % (t - 139)
        else:
            st, note = "GOOD", "both/or good=1 s"
        rows.append("%d.5,%s,%s\n" % (t, st, note))
    res = measure(read_cues(labeled), read_ticks(rows))
    check(len(res) == 3, "three SLOUCH holds")
    check(res[0][4] == "slouch" and abs(res[0][2] - 7.5) < 1e-9, "cue->SLOUCH 7.5 s")
    check(res[0][3] is not None and abs(res[0][3] - 4.0) < 1e-9, "first bad->SLOUCH 4.0 s")
    check(res[1][4] == "already", "already SLOUCH at the cue")
    check(res[2][4] == "missed", "never reached SLOUCH")
    check(median([1.0, 3.0, 2.0]) == 2.0 and median([1.0, 2.0, 3.0, 4.0]) == 2.5, "median")
    buf = io.StringIO()
    report(res, buf)
    check("reached SLOUCH 1, already SLOUCH 1, missed 1" in buf.getvalue(), "report counts")
    print("alert_latency self-test: %s" % ("ok" if fails == 0 else "%d failed" % fails))
    return 1 if fails else 0


def main(argv):
    if argv[1:] == ["--self-test"]:
        return self_test()
    if len(argv) != 3:
        sys.stderr.write(__doc__)
        return 2
    with open(argv[1], encoding="utf-8") as f:
        ticks = read_ticks(f.readlines())
    with open(argv[2], encoding="utf-8") as f:
        cues = read_cues(f.readlines())
    if not ticks or "state" not in ticks[0] or "t_s" not in ticks[0]:
        sys.stderr.write("alert_latency: %s has no t_s/state columns\n" % argv[1])
        return 1
    if not cues:
        sys.stderr.write("alert_latency: %s has no '# label mono=' lines\n" % argv[2])
        return 1
    report(measure(cues, ticks), sys.stdout)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
