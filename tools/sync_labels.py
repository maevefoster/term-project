#!/usr/bin/env python3
"""sync_labels.py - put the camera session's labels into an imu_proc recording.

Analysis aid only (replay and test support): it computes no angle and decides
nothing.

The camera recorder labels holds with wall-clock (UTC) time; `imu_proc
--record` stamps samples with CLOCK_MONOTONIC. To line the two up, the label
helper `mark` writes a sidecar file with BOTH clocks at the same moment:

    F=natural4
    mark() { t="$(date -u +%FT%T.%3NZ)"; read -r up _ < /proc/uptime
             echo "$t LABEL $*" >> ~/$F.txt
             echo "$t $up LABEL $*" >> ~/${F}_sync.txt; }

(`/proc/uptime` counts the same seconds as CLOCK_MONOTONIC on a Pi that never
suspends; resolution 10 ms.) This tool then copies the recording and inserts
one `# label mono=SECONDS NAME` line per sidecar label, in time order, in the
format `imu_proc --record` writes for typed labels. The result works with
tools/imu_segments.py, build/filter_replay and tools/posture_eval.py, with the
same label names as the camera file.

Usage:
  python3 tools/sync_labels.py rec/natural4.csv ~/natural4_sync.txt rec/natural4_labeled.csv
  python3 tools/sync_labels.py REC.csv SIDECAR.txt OUT.csv --shift -0.3
  python3 tools/sync_labels.py --self-test

--shift SECONDS is added to every label time (use it only with evidence, for
example a tap on the sensor that shows the clocks differ). Labels outside the
recording (more than --margin seconds beyond its first or last sample) are
reported and left out. The input recording is never modified. Standard
library only.
"""
import argparse
import os
import re
import sys

SIDE_RE = re.compile(r"^(\S+)\s+(\d+(?:\.\d+)?)\s+LABEL\s+(.+?)\s*$")
DATA_RE = re.compile(r"^(\d+),")


def parse_sidecar(lines):
    """Returns ([(mono_ns, utc_text, label)], number_of_unparsed_nonblank_lines)."""
    out, bad = [], 0
    for line in lines:
        line = line.strip()
        if not line:
            continue
        m = SIDE_RE.match(line)
        if not m:
            bad += 1
            continue
        out.append((round(float(m.group(2)) * 1e9), m.group(1), m.group(3)))
    return out, bad


def inject(rec_lines, labels, shift_s=0.0, margin_s=2.0):
    """Returns (new_lines, injected, skipped). Each label goes in front of the
    first data row whose t_ns is at or after the label time, so a parser that
    assigns samples to the latest earlier label sees them in order."""
    ts = [int(m.group(1)) for m in (DATA_RE.match(l) for l in rec_lines) if m]
    if not ts:
        return list(rec_lines), [], [(lab, "recording has no samples") for _, _, lab in labels]
    first, last = ts[0], ts[-1]
    margin = int(margin_s * 1e9)
    shift = int(round(shift_s * 1e9))
    keep, skipped = [], []
    for mono_ns, utc, lab in labels:
        t = mono_ns + shift
        if t < first - margin or t > last + margin:
            skipped.append((lab, f"{t / 1e9:.3f} s is outside the recording "
                                 f"({first / 1e9:.3f} to {last / 1e9:.3f} s)"))
        else:
            keep.append((t, lab))
    keep.sort(key=lambda x: x[0])

    out, i = [], 0
    for line in rec_lines:
        m = DATA_RE.match(line)
        if m:
            t_ns = int(m.group(1))
            while i < len(keep) and keep[i][0] <= t_ns:
                out.append(label_line(keep[i]))
                i += 1
        out.append(line)
    while i < len(keep):                     # after the last sample
        out.append(label_line(keep[i]))
        i += 1
    return out, keep, skipped


def label_line(item):
    t, lab = item
    return "# label mono=%d.%09d %s" % (t // 10**9, t % 10**9, lab)


def selftest():
    rec = ["# imu_proc recording: label=none start_utc=2026-12-07T00:00:00Z",
           "t_ns,ax,ay,az,temp,gx,gy,gz"]
    rec += ["%d,0,0,16384,0,0,0,0" % (1000000000 + k * 10000000) for k in range(300)]  # 1.00 .. 3.99 s
    side = ["2026-12-07T00:00:00.500Z 1.50 LABEL tall_start",
            "2026-12-07T00:00:02.000Z 3.00 LABEL typing_good",
            "garbage line",
            "2026-12-07T00:00:09.000Z 10.00 LABEL far_away",       # outside the recording
            "2026-12-07T00:00:00.000Z 1.00 LABEL at_first_sample"]  # out of order in the file
    labels, bad = parse_sidecar(side)
    assert bad == 1 and len(labels) == 4, (labels, bad)
    out, kept, skipped = inject(rec, labels)
    assert [lab for _, lab in kept] == ["at_first_sample", "tall_start", "typing_good"], kept
    assert len(skipped) == 1 and skipped[0][0] == "far_away", skipped
    assert len(out) == len(rec) + 3
    # a label sits directly in front of the first sample at or after its time
    k = out.index("# label mono=1.500000000 tall_start")
    assert out[k + 1].startswith("1500000000,"), out[k + 1]
    assert out[k - 1].startswith("1490000000,"), out[k - 1]
    k0 = out.index("# label mono=1.000000000 at_first_sample")
    assert out[k0 + 1].startswith("1000000000,"), out[k0 + 1]
    assert out[:2] == rec[:2]                                     # header untouched
    # shift moves labels; margin keeps a label just past the end
    out2, kept2, _ = inject(rec, parse_sidecar(["x 1.50 LABEL a"])[0], shift_s=0.25)
    assert "# label mono=1.750000000 a" in out2
    out3, kept3, sk3 = inject(rec, parse_sidecar(["x 4.50 LABEL late"])[0])   # 0.51 s past the last sample
    assert out3[-1] == "# label mono=4.500000000 late" and not sk3, (out3[-1], sk3)
    # no samples: nothing injected
    o4, k4, s4 = inject(["# only a header"], labels)
    assert k4 == [] and len(s4) == 4
    print("sync_labels self-test: all checks passed")


def main(argv=None):
    p = argparse.ArgumentParser(description="Insert the camera session's labels into an imu_proc recording.")
    p.add_argument("recording", nargs="?", help="imu_proc --record CSV")
    p.add_argument("sidecar", nargs="?", help="sidecar file written by mark (UTC, mono seconds, LABEL name)")
    p.add_argument("out", nargs="?", help="labeled copy to write")
    p.add_argument("--shift", type=float, default=0.0, help="seconds added to every label time (default 0)")
    p.add_argument("--margin", type=float, default=2.0,
                   help="labels this many seconds outside the recording are left out (default 2)")
    p.add_argument("--self-test", "--selftest", dest="selftest", action="store_true")
    args = p.parse_args(argv)
    if args.selftest:
        selftest()
        return 0
    if not (args.recording and args.sidecar and args.out):
        p.print_usage(sys.stderr)
        print("sync_labels: give the recording, the sidecar and the output file", file=sys.stderr)
        return 2
    if os.path.abspath(args.out) in (os.path.abspath(args.recording), os.path.abspath(args.sidecar)):
        print("sync_labels: the output must be a new file", file=sys.stderr)
        return 2
    try:
        with open(args.recording, encoding="utf-8", errors="replace") as f:
            rec = [l.rstrip("\r\n") for l in f]
        with open(args.sidecar, encoding="utf-8", errors="replace") as f:
            side = f.readlines()
    except OSError as e:
        print(f"sync_labels: cannot read {e.filename}: {e.strerror}", file=sys.stderr)
        return 1
    labels, bad = parse_sidecar(side)
    if not labels:
        print("sync_labels: no 'UTC MONO LABEL name' lines in the sidecar", file=sys.stderr)
        return 1
    out, kept, skipped = inject(rec, labels, args.shift, args.margin)
    try:
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(out) + "\n")
    except OSError as e:
        print(f"sync_labels: cannot write {args.out}: {e.strerror}", file=sys.stderr)
        return 1
    print(f"sync_labels: {len(kept)} labels inserted into {args.out}")
    if bad:
        print(f"  {bad} sidecar line(s) did not parse and were ignored", file=sys.stderr)
    for lab, why in skipped:
        print(f"  left out '{lab}': {why}", file=sys.stderr)
    return 0 if kept else 1


if __name__ == "__main__":
    sys.exit(main())
