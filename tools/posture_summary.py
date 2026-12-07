#!/usr/bin/env python3
"""posture_summary.py - summarize a labeled cam_debug recording.

Analysis aid only (CLAUDE.md: Python is for tools/ support, not graded logic).
It reads the numbers that a recording already holds and computes per-posture
statistics. It does not detect anything and never touches frames or images.

Input: a text file made like this (see the recording steps in the chat/docs):

    ./build/cam_debug | while IFS= read -r l; do echo "$(date -u +%FT%T.%3NZ) $l"; done | tee -a FILE
    mark() { echo "$(date -u +%FT%T.%3NZ) LABEL $*" >> FILE; }

Lines it uses:
    <timestamp> LABEL <name>                     starts a hold (or "transition")
    <timestamp> ... | OK CVA=63.1 reject=none     a valid reading
    <timestamp> ... | NO_USER CVA=-1.0 reject=..  a second with no valid reading

A hold runs from its LABEL line to the next LABEL line (the "transition"
labels the timer script writes between holds end it), and at most --max-hold
seconds, so readings recorded after the timer finished are ignored.

For each hold it prints how many seconds had a valid reading and the CVA
statistics. "Settled" statistics skip the first --skip seconds of the hold,
because that is when the posture is still changing.

Usage:
    python3 tools/posture_summary.py ~/posture_run3.txt
    python3 tools/posture_summary.py --skip 10 run_a.txt run_b.txt
    python3 tools/posture_summary.py --baseline fwd_0cm --skip 5 --max-hold 16 sweep.txt
    python3 tools/posture_summary.py --selftest

With --baseline LABEL it also prints, for every label, the share of settled
readings that fall more than M degrees below the baseline (M from --margins).
That is a measurement to help the team pick a threshold; it does not pick one.
"""
import argparse
import re
import statistics
import sys
from datetime import datetime, timedelta

TS_FMT = "%Y-%m-%dT%H:%M:%S.%fZ"
LINE_RE = re.compile(r"^(\S+)\s+(.*)$")
LABEL_RE = re.compile(r"^LABEL\s+(\S+)")
STATUS_RE = re.compile(r"\|\s*(OK|NO_USER)\s+CVA=(-?\d+(?:\.\d+)?)")
# Tag centroids in the same line: EAR n=.. sig=.. at=(x,y) | NECK n=.. sig=.. at=(x,y)
POS_RE = re.compile(r"EAR n=\d+ sig=[\d.]+ at=\((\d+),(\d+)\)\s*\|\s*"
                    r"NECK n=\d+ sig=[\d.]+ at=\((\d+),(\d+)\)")
BOUNDARY_LABELS = {"transition"}


_FRAC_RE = re.compile(r"\.(\d+)Z$")


def parse_ts(s):
    """Parses 2026-11-20T00:38:51.519Z. Accepts any number of fractional digits
    (GNU date %3N gives 3, some other `date` implementations give 9)."""
    m = _FRAC_RE.search(s)
    if m:
        s = s[:m.start()] + "." + (m.group(1) + "000000")[:6] + "Z"
    return datetime.strptime(s, TS_FMT)


def parse_hold_data(lines, max_hold):
    """Returns a list of holds:
    {label, start, readings=[(secs_into_hold, cva or None, (ear_x, ear_y, neck_x, neck_y) or None)]}."""
    holds = []
    current = None
    for line in lines:
        m = LINE_RE.match(line.rstrip("\n"))
        if not m:
            continue
        try:
            t = parse_ts(m.group(1))
        except ValueError:
            continue
        rest = m.group(2)
        lm = LABEL_RE.match(rest)
        if lm:
            if lm.group(1) in BOUNDARY_LABELS:
                current = None
            else:
                current = {"label": lm.group(1), "start": t, "readings": []}
                holds.append(current)
            continue
        sm = STATUS_RE.search(rest)
        if sm and current is not None:
            dt = (t - current["start"]).total_seconds()
            if 0 <= dt <= max_hold:
                cva = float(sm.group(2)) if sm.group(1) == "OK" else None
                pos = None
                pm = POS_RE.search(rest)
                if cva is not None and pm:
                    pos = tuple(int(g) for g in pm.groups())
                current["readings"].append((dt, cva, pos))
    return holds


def summarize_hold(hold, skip):
    readings = hold["readings"]
    valid = [c for _, c, _ in readings if c is not None]
    settled = [c for dt, c, _ in readings if c is not None and dt >= skip]
    # Settled readings in time order, None where the tags were lost (breaks a run).
    settled_seq = [c for dt, c, _ in readings if dt >= skip]
    # Signed tag offsets over the settled readings, in pixels: dx = ear.x - neck.x
    # (the sign is the side of the neck tag the ear tag is on), dy = neck.y - ear.y
    # (positive = ear tag above the neck tag).
    poss = [p for dt, c, p in readings if c is not None and dt >= skip and p is not None]
    dxs = [p[0] - p[2] for p in poss]
    dys = [p[3] - p[1] for p in poss]
    return {
        "settled_dx": statistics.mean(dxs) if dxs else None,
        "settled_dy": statistics.mean(dys) if dys else None,
        "label": hold["label"],
        "start": hold["start"],
        "secs": len(readings),
        "valid": len(valid),
        "mean_all": statistics.mean(valid) if valid else None,
        "settled_vals": settled,
        "settled_seq": settled_seq,
        "settled_n": len(settled),
        "settled_mean": statistics.mean(settled) if settled else None,
        "settled_min": min(settled) if settled else None,
        "settled_max": max(settled) if settled else None,
    }


def fmt(v, spec=".1f"):
    return "-" if v is None else format(v, spec)


def baseline_values(rows, baseline_label):
    """Settled readings of every hold whose label is in `baseline_label`
    (one label, or several joined by commas; pooled, not a mean of means)."""
    wanted = {x.strip() for x in baseline_label.split(",") if x.strip()}
    return [v for r in rows if r["label"] in wanted for v in r["settled_vals"]]


def margin_rows(rows, baseline_label, margins):
    """For each label: share of settled readings more than `margin` degrees
    below the baseline (mean of the settled readings of the baseline holds).

    This only measures; it does not choose a threshold. Returns
    (baseline, [(label, n, mean_drop, [percent per margin])]) or (None, []).
    """
    base_vals = baseline_values(rows, baseline_label)
    if not base_vals:
        return None, []
    base = statistics.mean(base_vals)
    labels = []
    for r in rows:
        if r["label"] not in labels:
            labels.append(r["label"])
    out = []
    for label in labels:
        vals = [v for r in rows if r["label"] == label for v in r["settled_vals"]]
        if not vals:
            continue
        pcts = [100.0 * sum(1 for v in vals if v < base - m) / len(vals) for m in margins]
        out.append((label, len(vals), base - statistics.mean(vals), pcts))
    return base, out


def print_margin_table(rows, baseline_label, margins):
    base, table = margin_rows(rows, baseline_label, margins)
    if base is None:
        print(f"  margin table: no settled readings for baseline label '{baseline_label}'\n")
        return
    print(f"  baseline '{baseline_label}' = {base:.1f} deg (mean of its settled readings)")
    print("  share of settled readings more than M degrees BELOW the baseline, one column per M "
          "(measurement only; the threshold is a team decision):")
    head = "".join(f"{'-' + format(m, 'g'):>7}" for m in margins)
    print(f"  {'label':<24} {'secs':>5} {'avg drop':>9}{head}")
    for label, n, drop, pcts in table:
        cells = "".join(f"{p:>6.0f}%" for p in pcts)
        print(f"  {label:<24} {n:>5} {drop:>9.1f}{cells}")
    print()


def run_counts(seq, threshold, min_run, gap=0):
    """(inside, valid): how many of the valid readings in `seq` sit inside a run
    of at least `min_run` readings below `threshold`. A run survives up to `gap`
    consecutive lost (None) readings; each bridged gap counts toward the run's
    length but not toward `inside`. A longer gap, or a reading at or above the
    threshold, ends the run. With gap=0 any lost reading ends it."""
    valid = sum(1 for v in seq if v is not None)
    inside = run_len = run_valid = pending = 0
    for v in list(seq) + [float("inf")]:    # inf flushes the last run
        if v is not None and v < threshold:
            if run_valid:
                run_len += pending           # the gap was bridged
            pending = 0
            run_len += 1
            run_valid += 1
        elif v is None and run_valid and pending < gap:
            pending += 1
        else:
            if run_len >= min_run:
                inside += run_valid
            run_len = run_valid = pending = 0
    return inside, valid


def run_share(seq, threshold, min_run, gap=0):
    """run_counts as a percent of the valid readings, or None with no valid readings."""
    inside, valid = run_counts(seq, threshold, min_run, gap)
    return None if not valid else 100.0 * inside / valid


def dwell_rows(rows, baseline_label, margin, dwells, gap=0):
    """Like margin_rows, but for one margin and several minimum run lengths.
    Runs never span holds. Returns (baseline, [(label, n, [percent per N])])."""
    base_vals = baseline_values(rows, baseline_label)
    if not base_vals:
        return None, []
    base = statistics.mean(base_vals)
    threshold = base - margin
    labels = []
    for r in rows:
        if r["label"] not in labels:
            labels.append(r["label"])
    out = []
    for label in labels:
        holds = [r for r in rows if r["label"] == label]
        n = sum(len(r["settled_vals"]) for r in holds)
        if not n:
            continue
        pcts = []
        for d in dwells:
            inside = sum(run_counts(r["settled_seq"], threshold, d, gap)[0] for r in holds)
            pcts.append(100.0 * inside / n)
        out.append((label, n, pcts))
    return base, out


def print_dwell_table(rows, baseline_label, margin, dwells, gap=0):
    base, table = dwell_rows(rows, baseline_label, margin, dwells, gap)
    if base is None:
        print(f"  dwell table: no settled readings for baseline label '{baseline_label}'\n")
        return
    print(f"  dwell: share of settled readings inside a run of at least N consecutive seconds more than "
          f"{margin:g} deg below the baseline ({base:.1f}); "
          + ("a run survives up to %d lost readings in a row" % gap if gap else "a lost reading breaks the run")
          + " (measurement only; the dwell time is a team decision):")
    head = "".join(f"{'N>=' + format(d, 'd'):>7}" for d in dwells)
    print(f"  {'label':<24} {'secs':>5}{head}")
    for label, n, pcts in table:
        cells = "".join(f"{p:>6.0f}%" for p in pcts)
        print(f"  {label:<24} {n:>5}{cells}")
    print()


def add_groups(rows, groups):
    """Extra rows for pooled groups. `groups` is a list of (name, [labels]); every hold
    whose label is in a group is copied once more under the group's name, so the margin
    and dwell tables get one pooled row per group (e.g. all GOOD labels together)."""
    extra = []
    for name, labels in groups:
        for r in rows:
            if r["label"] in labels:
                g = dict(r)
                g["label"] = name
                extra.append(g)
    return rows + extra


def print_report(name, holds, skip, baseline=None, margins=(), dwells=(), dwell_margin=10.0, gap=0,
                 groups=()):
    rows = [summarize_hold(h, skip) for h in holds]
    print(f"file: {name}")
    if not rows:
        print("  no labeled holds found (need LABEL lines other than 'transition')")
        return rows
    print(f"  settled = readings after the first {skip:g} s of each hold")
    print("  dx = ear.x - neck.x and dy = neck.y - ear.y, settled means in pixels "
          "(dx sign = which side of the neck tag the ear tag is on)")
    print(f"  {'#':>2} {'start':>8}  {'label':<28} {'secs':>4} {'valid':>5} {'valid%':>6} "
          f"{'mean_all':>8} {'n':>3} {'settled':>8} {'range':>11} {'dx':>6} {'dy':>6}")
    for i, r in enumerate(rows, 1):
        pct = f"{100 * r['valid'] / r['secs']:.0f}%" if r["secs"] else "-"
        rng = "-" if r["settled_n"] == 0 else f"{r['settled_min']:.1f}-{r['settled_max']:.1f}"
        print(f"  {i:>2} {r['start'].strftime('%H:%M:%S'):>8}  {r['label']:<28} {r['secs']:>4} "
              f"{r['valid']:>5} {pct:>6} {fmt(r['mean_all']):>8} {r['settled_n']:>3} "
              f"{fmt(r['settled_mean']):>8} {rng:>11} {fmt(r['settled_dx']):>6} {fmt(r['settled_dy']):>6}")

    by_label = {}
    for r in rows:
        by_label.setdefault(r["label"], []).append(r)
    print("\n  by label (mean of the holds' settled means):")
    print(f"  {'label':<28} {'holds':>5} {'mean':>7} {'range of means':>15} {'valid%':>7}")
    for label, rs in by_label.items():
        means = [r["settled_mean"] for r in rs if r["settled_mean"] is not None]
        secs = sum(r["secs"] for r in rs)
        valid = sum(r["valid"] for r in rs)
        rng = "-" if not means else f"{min(means):.1f}-{max(means):.1f}"
        pct = f"{100 * valid / secs:.0f}%" if secs else "-"
        print(f"  {label:<28} {len(rs):>5} {fmt(statistics.mean(means) if means else None):>7} "
              f"{rng:>15} {pct:>7}")
    print()
    if baseline:
        trows = add_groups(rows, groups)
        print_margin_table(trows, baseline, margins)
        if dwells:
            print_dwell_table(trows, baseline, dwell_margin, dwells, gap)
    return rows


def selftest():
    """Synthetic recording with known answers (no real data involved)."""
    t0 = datetime(2026, 11, 20, 0, 0, 0)

    def ts(sec):
        return (t0 + timedelta(seconds=sec)).strftime(TS_FMT.replace("%fZ", "%f"))[:-3] + "Z"

    lines = ["%s cam_debug: header line that must be ignored" % ts(0)]
    lines.append("%s LABEL transition" % ts(1))
    lines.append("%s LABEL upright" % ts(2))
    for s in range(30):                       # hold 1: first 8 s at 60, then 70; every 10th second lost
        if s % 10 == 9:
            lines.append("%s purple=1 clusters=1 good=1 (9 px) | NO_USER CVA=-1.0 reject=not-two-clusters" % ts(2 + s + 0.5))
        else:
            cva = 60.0 if s < 8 else 70.0
            lines.append("%s purple=9 clusters=2 good=2 (9 px) | OK CVA=%.1f reject=none" % (ts(2 + s + 0.5), cva))
    lines.append("%s LABEL transition" % ts(40))
    lines.append("%s LABEL both" % ts(48))
    for s in range(10):                       # hold 2: ten seconds at 40
        lines.append("%s purple=9 clusters=2 good=2 (9 px) | OK CVA=40.0 reject=none" % ts(48 + s + 0.5))
    for s in range(100):                      # recorded after the timer ended: beyond max-hold, ignored
        lines.append("%s purple=9 clusters=2 good=2 (9 px) | OK CVA=1.0 reject=none" % ts(100 + s))

    holds = parse_hold_data(lines, max_hold=31.0)
    assert [h["label"] for h in holds] == ["upright", "both"], holds
    a = summarize_hold(holds[0], skip=8.0)
    assert a["secs"] == 30 and a["valid"] == 27, a                       # seconds 9, 19, 29 lost
    assert abs(a["mean_all"] - (8 * 60.0 + 19 * 70.0) / 27) < 1e-9, a   # 8 at 60 + 19 at 70
    assert a["settled_n"] == 19 and a["settled_mean"] == 70.0, a
    assert a["settled_min"] == 70.0 and a["settled_max"] == 70.0, a
    b = summarize_hold(holds[1], skip=8.0)
    assert b["secs"] == 10 and b["valid"] == 10 and b["settled_n"] == 2 and b["settled_mean"] == 40.0, b
    assert b["mean_all"] == 40.0, b
    # tag offsets: ear at (110,100), neck at (100,140) -> dx +10 (ear on the + side), dy +40 (ear above)
    pos_lines = ["%s LABEL pos" % ts(200)]
    for s in range(10):
        pos_lines.append("%s purple=9 | EAR n=100 sig=5.0 at=(110,100) | NECK n=100 sig=5.0 at=(100,140) "
                         "| OK CVA=76.0 reject=none" % ts(200 + s + 0.5))
    pos_lines.append("%s purple=9 | NO_USER CVA=-1.0 reject=not-two-clusters" % ts(210.5))
    ph = parse_hold_data(pos_lines, max_hold=31.0)
    c = summarize_hold(ph[0], skip=5.0)
    assert c["settled_dx"] == 10.0 and c["settled_dy"] == 40.0 and c["settled_n"] == 5, c
    assert summarize_hold(holds[0], skip=8.0)["settled_dx"] is None   # no positions in those lines

    # timestamps with 3 or 9 fractional digits both parse
    assert parse_ts("2026-11-20T00:38:51.519Z").microsecond == 519000
    assert parse_ts("2026-11-20T00:38:51.519695780Z").microsecond == 519695

    # margin table: baseline 70 everywhere except half of "dip" at 60
    def hold(label, vals):
        return {"label": label, "settled_vals": [v for v in vals if v is not None],
                "settled_seq": vals}
    base, table = margin_rows([hold("base", [70.0] * 10), hold("dip", [70.0] * 5 + [60.0] * 5)],
                              "base", [5.0, 15.0])
    assert base == 70.0, base
    by = {label: (n, drop, pcts) for label, n, drop, pcts in table}
    assert by["base"] == (10, 0.0, [0.0, 0.0]), by["base"]
    assert by["dip"][0] == 10 and abs(by["dip"][1] - 5.0) < 1e-9 and by["dip"][2] == [50.0, 0.0], by["dip"]
    assert margin_rows([hold("x", [1.0])], "missing", [5.0]) == (None, [])

    # dwell: baseline 80, margin 5 -> threshold 75; 12 valid readings, one lost
    seq = [80, 70, 70, 70, 80, 70, 70, None, 70, 70, 70, 70, 70]
    assert abs(run_share(seq, 75.0, 1) - 100 * 10 / 12) < 1e-9
    assert abs(run_share(seq, 75.0, 3) - 100 * 8 / 12) < 1e-9
    assert abs(run_share(seq, 75.0, 5) - 100 * 5 / 12) < 1e-9
    assert run_share([None, None], 75.0, 1) is None
    base, table = dwell_rows([hold("base", [80.0] * 4), hold("x", seq)], "base", 5.0, [1, 3, 5])
    assert base == 80.0 + 0 * len(table)
    got = {label: pcts for label, n, pcts in table}
    assert got["base"] == [0.0, 0.0, 0.0], got
    assert abs(got["x"][1] - 100 * 8 / 12) < 1e-9, got
    # gap tolerance: a bridged gap counts toward run length but not toward the share
    g = [70, 70, None, 70, 70]
    assert run_share(g, 75.0, 4) == 0.0                       # gap 0: runs of 2 only
    assert run_share(g, 75.0, 4, gap=1) == 100.0              # bridged: length 5, 4 valid
    assert run_share(g, 75.0, 5, gap=1) == 100.0
    assert run_share(g, 75.0, 6, gap=1) == 0.0
    assert run_share([70, None, None, 70], 75.0, 2, gap=1) == 0.0   # two lost in a row ends it
    assert run_share([70, None, None, 70], 75.0, 2, gap=2) == 100.0
    assert run_share([70, None, 80, 70], 75.0, 2, gap=1) == 0.0     # a good reading ends it
    assert run_counts([None, 70, 70], 75.0, 2, gap=3) == (2, 2)     # leading gap does not extend
    _, t2 = dwell_rows([hold("base", [80.0] * 4), hold("g", g)], "base", 5.0, [4], gap=1)
    assert t2 == [("base", 4, [0.0]), ("g", 4, [100.0])], t2
    # pooled baseline of several labels
    assert baseline_values([hold("a", [80.0, 80.0]), hold("b", [70.0, 70.0]), hold("c", [1.0])], "a, b") == [80.0, 80.0, 70.0, 70.0]
    assert margin_rows([hold("a", [80.0]), hold("b", [70.0]), hold("c", [60.0])], "a,b", [5.0])[0] == 75.0
    # pooled groups: "good" = two holds (4 s at 80, 4 s at 70) -> 50% below 75; "bad" = 4 s at 60
    rows_g = [hold("base", [80.0] * 4), hold("g1", [80.0] * 4), hold("g2", [70.0] * 4), hold("b1", [60.0] * 4)]
    both = add_groups(rows_g, [("good", ["g1", "g2"]), ("bad", ["b1"])])
    assert [r["label"] for r in both[-3:]] == ["good", "good", "bad"]
    _, tbl = margin_rows(both, "base", [5.0])
    by_g = {label: (n, pcts) for label, n, _, pcts in tbl}
    assert by_g["good"] == (8, [50.0]) and by_g["bad"] == (4, [100.0]), by_g
    _, dt = dwell_rows(both, "base", 5.0, [4])
    assert {label: pcts for label, n, pcts in dt}["good"] == [50.0]
    print("posture_summary selftest: all checks passed")


def main(argv=None):
    p = argparse.ArgumentParser(description="Summarize a labeled cam_debug recording.")
    p.add_argument("files", nargs="*", help="recording file(s)")
    p.add_argument("--skip", type=float, default=8.0,
                   help="seconds at the start of each hold to leave out of 'settled' (default 8)")
    p.add_argument("--max-hold", type=float, default=31.0,
                   help="ignore readings later than this many seconds after a hold starts "
                        "(default 31: the timer holds each posture for 30 s)")
    p.add_argument("--baseline", metavar="LABEL",
                   help="label of the upright/reference holds (several labels joined by commas are pooled, e.g. tall_start,tall_mid); adds a table of how often each label's "
                        "readings fall more than M degrees below that baseline")
    p.add_argument("--margins", default="3,5,8,10,12,15,20",
                   help="comma-separated margins M in degrees for the --baseline table "
                        "(default 3,5,8,10,12,15,20)")
    p.add_argument("--dwell", default="",
                   help="comma-separated minimum run lengths N in seconds; with --baseline, adds a table "
                        "of how much of each label sits in runs of >= N consecutive readings beyond "
                        "--dwell-margin (e.g. 3,5,10)")
    p.add_argument("--dwell-margin", type=float, default=10.0,
                   help="margin in degrees below the baseline used by --dwell (default 10)")
    p.add_argument("--gap", type=int, default=0,
                   help="with --dwell: a run survives up to this many lost readings in a row "
                        "(default 0: any lost reading ends the run)")
    p.add_argument("--group", action="append", default=[], metavar="NAME=LABEL,LABEL",
                   help="pool labels into one extra row in the margin and dwell tables, e.g. "
                        "--group good=typing_good,reading_good --group bad=typing_bad,reading_bad "
                        "(can be given several times)")
    p.add_argument("--selftest", action="store_true", help="run the built-in self-test and exit")
    args = p.parse_args(argv)
    try:
        margins = [float(x) for x in args.margins.split(",") if x.strip()]
    except ValueError:
        print("posture_summary: --margins must be numbers like 3,5,8", file=sys.stderr)
        return 2
    try:
        dwells = [int(x) for x in args.dwell.split(",") if x.strip()]
        if any(d < 1 for d in dwells):
            raise ValueError
    except ValueError:
        print("posture_summary: --dwell must be whole seconds >= 1 like 3,5,10", file=sys.stderr)
        return 2

    groups = []
    for g in args.group:
        gname, eq, glabels = g.partition("=")
        names = [x.strip() for x in glabels.split(",") if x.strip()]
        if not gname.strip() or not eq or not names:
            print("posture_summary: --group must look like NAME=label1,label2", file=sys.stderr)
            return 2
        groups.append((gname.strip(), names))

    if args.selftest:
        selftest()
        return 0
    if not args.files:
        p.print_usage(sys.stderr)
        print("posture_summary: give at least one recording file (or --selftest)", file=sys.stderr)
        return 2
    status = 0
    for name in args.files:
        try:
            with open(name, encoding="utf-8", errors="replace") as f:
                lines = f.readlines()
        except OSError as e:
            print(f"posture_summary: cannot read {name}: {e.strerror}", file=sys.stderr)
            status = 1
            continue
        print_report(name, parse_hold_data(lines, args.max_hold), args.skip, args.baseline, margins,
                     dwells, args.dwell_margin, args.gap, groups)
    return status


if __name__ == "__main__":
    sys.exit(main())
