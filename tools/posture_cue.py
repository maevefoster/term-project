#!/usr/bin/env python3
"""posture_cue.py - on-screen cues for a scripted posture session; writes the labels itself.

Test support only (Phase C sessions): it shows the subject which posture to
hold and for how long, and records when each cue started, so nobody has to
type labels during the session. It reads no sensor and decides nothing.

Each cue change is written to a sidecar file in the format of
tools/sync_labels.py (UTC time, CLOCK_MONOTONIC seconds, LABEL name):

    2026-12-07T18:03:31.250Z 5231.402 LABEL SLOUCH mild

Python's time.monotonic() is CLOCK_MONOTONIC on Linux, the clock
`imu_proc --record` stamps its samples with, so after the session
sync_labels.py puts the labels into the IMU recording at the right samples.
With --cam-labels it also appends "UTC LABEL name" lines, the form the
camera recorder's `mark` helper writes (docs/RECORDING.md), so the camera
file gets the same labels.

Session plan (Phase C, DESIGN.md "Test phases" and "Axis convention"):
  - GOOD upright for --calib seconds first (the replay calibrates on it);
  - --rounds rounds, each a shuffle of the postures below (upright twice),
    each held --hold seconds, never the same posture twice in a row;
  - GOOD upright again at the end.
Label first words are the truth class used by tools/posture_eval.py:
GOOD, SLOUCH, or IGNORE (not scored). Drinking and sideways leans are left
out (team decisions, 2026-12-06/07).

Keys (on a terminal): space pause/resume (writes "IGNORE paused", then the
current label again), q quit (writes "IGNORE stopped").

Usage:
  python3 tools/posture_cue.py --sidecar ~/bench/c2_sync.txt
  python3 tools/posture_cue.py --sidecar ~/bench/c2_sync.txt --cam-labels ~/c2.txt
  python3 tools/posture_cue.py --plan-only [--seed N]     print the plan and its length
  python3 tools/posture_cue.py --self-test
Options: --hold S (30), --calib S (15), --rounds N (3), --seed N (random,
printed so a session can be repeated), --no-bell. Standard library only.
"""
import argparse
import datetime
import os
import random
import select
import sys
import time

# (label, what the subject is told). The first word of the label is the truth
# class; change the wording here, not the labels, unless the team changes how
# a posture is scored.
POSTURES = [
    ("GOOD upright", "Sit tall: back against the chair, ears over shoulders, chin level."),
    ("SLOUCH mild", "Slouch a little: let your shoulders and upper back round slightly."),
    ("SLOUCH strong", "Slouch fully: round your back and let your head come forward."),
    ("SLOUCH lean-in", "Lean in toward the screen, as if reading small text or typing."),
    ("SLOUCH phone", "Hold your phone in your lap and look down at it."),
    ("GOOD recline", "Lean back in the chair, relaxed."),
    ("IGNORE reach", "Reach for something on the desk, bring it back, put it down. Repeat."),
    ("IGNORE away", "Stand up and step away from the chair (mind the cable), then wait."),
]
UPRIGHT = POSTURES[0]
ROUND = POSTURES + [UPRIGHT]          # upright twice per round
BIG = "\033[1m"
DIM = "\033[2m"
RESET = "\033[0m"
COLORS = {"GOOD": "\033[1;32m", "SLOUCH": "\033[1;33m", "IGNORE": "\033[1;36m"}


def make_plan(rounds, hold_s, calib_s, rng):
    """[(label, text, seconds)]: calibration, shuffled rounds, final upright.
    Reshuffles a round until no posture follows itself (also across rounds)."""
    plan = [(UPRIGHT[0], UPRIGHT[1] + "  (calibration: keep still)", calib_s)]
    for _ in range(rounds):
        for _attempt in range(1000):
            order = ROUND[:]
            rng.shuffle(order)
            prev = plan[-1][0]
            ok = True
            for p in order:
                if p[0] == prev:
                    ok = False
                    break
                prev = p[0]
            if ok:
                break
        else:
            raise RuntimeError("could not shuffle a round without repeats")
        plan += [(lab, text, hold_s) for lab, text in order]
    if plan[-1][0] != UPRIGHT[0]:
        plan.append((UPRIGHT[0], UPRIGHT[1], hold_s))
    return plan


def plan_seconds(plan):
    return sum(s for _, _, s in plan)


def utc_now():
    d = datetime.datetime.now(datetime.timezone.utc)
    return d.strftime("%Y-%m-%dT%H:%M:%S.") + "%03dZ" % (d.microsecond // 1000)


def sidecar_line(utc, mono, label):
    return "%s %.3f LABEL %s\n" % (utc, mono, label)


class Labeler:
    """Appends each label to the sidecar (and camera label file), flushed at
    once so a crash or Ctrl+C loses nothing already shown."""

    def __init__(self, sidecar, cam):
        self.side = open(sidecar, "a")
        self.cam = open(cam, "a") if cam else None
        self.count = 0

    def mark(self, label):
        utc, mono = utc_now(), time.monotonic()
        self.side.write(sidecar_line(utc, mono, label))
        self.side.flush()
        if self.cam:
            self.cam.write("%s LABEL %s\n" % (utc, label))
            self.cam.flush()
        self.count += 1

    def close(self):
        self.side.close()
        if self.cam:
            self.cam.close()


def bar(left, total, width=40):
    done = 0 if total <= 0 else int(round(width * (total - left) / total))
    return "[" + "#" * done + "." * (width - done) + "]"


def screen(plan, i, left, paused, color=True):
    """The display for cue i with `left` seconds to go, as a list of lines."""
    lab, text, secs = plan[i]
    cls = lab.split(" ", 1)[0]
    head = lab if not color else COLORS.get(cls, BIG) + " " + lab + " " + RESET
    lines = ["", f"   cue {i + 1} of {len(plan)}" + ("     PAUSED - space to resume" if paused else ""),
             "", f"   {head}", "", f"   {text}", "",
             f"   {bar(left, secs)}  {left:4.0f} s", ""]
    if i + 1 < len(plan):
        nlab, ntext, _ = plan[i + 1]
        nxt = f"   next: {nlab} - {ntext}"
        lines.append(DIM + nxt + RESET if color else nxt)
    else:
        lines.append("   last cue")
    total_left = left + plan_seconds(plan[i + 1:])
    lines += ["", f"   session ends in {total_left / 60:.1f} min     [space] pause   [q] quit"]
    return lines


def run(plan, labeler, bell):
    import termios
    import tty

    fd = sys.stdin.fileno()
    old = termios.tcgetattr(fd)
    try:
        tty.setcbreak(fd)
        sys.stdout.write("\033[?25l")
        for i, (lab, _text, secs) in enumerate(plan):
            labeler.mark(lab)
            if bell:
                sys.stdout.write("\a")
            end = time.monotonic() + secs
            paused_at = None
            while True:
                ref = paused_at if paused_at is not None else time.monotonic()
                left = max(0.0, end - ref)          # frozen while paused
                sys.stdout.write("\033[H\033[J" + "\n".join(screen(plan, i, left, paused_at is not None)) + "\n")
                sys.stdout.flush()
                if paused_at is None and left <= 0:
                    break
                r, _, _ = select.select([sys.stdin], [], [], 0.25)
                if not r:
                    continue
                key = sys.stdin.read(1).lower()
                if key == "q":
                    labeler.mark("IGNORE stopped")
                    return 1
                if key == " ":
                    if paused_at is None:
                        paused_at = time.monotonic()
                        labeler.mark("IGNORE paused")
                    else:
                        end += time.monotonic() - paused_at   # the hold keeps its full length
                        paused_at = None
                        labeler.mark(lab)
        labeler.mark("IGNORE done")
        sys.stdout.write("\033[H\033[J\n   DONE - you can relax. Stop the recording now.\n")
        return 0
    except KeyboardInterrupt:
        labeler.mark("IGNORE stopped")
        return 1
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, old)
        sys.stdout.write("\033[?25h\n")
        sys.stdout.flush()


def print_plan(plan, seed, out=sys.stdout):
    t = 0
    for lab, _text, secs in plan:
        print(f"{t // 60:3d}:{t % 60:02d}  {secs:3d} s  {lab}", file=out)
        t += secs
    print(f"{len(plan)} cues, {t} s ({t / 60:.1f} min), seed {seed}", file=out)


def self_test():
    import importlib.util
    import io

    rng = random.Random(7)
    plan = make_plan(3, 30, 15, rng)
    labels = [lab for lab, _, _ in plan]
    assert labels[0] == "GOOD upright" and plan[0][2] == 15, plan[0]
    assert labels[-1] == "GOOD upright", labels[-1]
    assert all(a != b for a, b in zip(labels, labels[1:])), labels
    for lab, _ in POSTURES:
        want = 6 if lab == "GOOD upright" else 3
        assert labels.count(lab) in (want, want + 1, want + 2), (lab, labels.count(lab))
    assert all(lab.split()[0] in ("GOOD", "SLOUCH", "IGNORE") for lab in labels)
    assert not any("drink" in lab for lab in labels)
    assert plan_seconds(plan) == 15 + 30 * (len(plan) - 1)
    # The same seed gives the same plan; another seed (almost surely) not.
    assert make_plan(3, 30, 15, random.Random(7)) == plan
    assert make_plan(3, 30, 15, random.Random(8)) != plan

    # A sidecar line must parse with sync_labels.py's own parser.
    here = os.path.dirname(os.path.abspath(__file__))
    spec = importlib.util.spec_from_file_location("sync_labels", os.path.join(here, "sync_labels.py"))
    sl = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(sl)
    line = sidecar_line("2026-12-07T18:03:31.250Z", 5231.4024, "SLOUCH mild")
    parsed, bad = sl.parse_sidecar([line])
    assert bad == 0 and parsed == [(5231402000000, "2026-12-07T18:03:31.250Z", "SLOUCH mild")], parsed
    assert utc_now().endswith("Z") and len(utc_now()) == 24, utc_now()

    lines = screen(plan, 0, 15.0, False, color=False)
    assert any("GOOD upright" in ln for ln in lines) and any("next:" in ln for ln in lines), lines
    assert any("cue 1 of" in ln for ln in lines)
    assert any("PAUSED" in ln for ln in screen(plan, 1, 10.0, True, color=False))
    assert any("last cue" in ln for ln in screen(plan, len(plan) - 1, 5.0, False, color=False))
    assert bar(0, 30, 10) == "[##########]" and bar(30, 30, 10) == "[..........]"
    buf = io.StringIO()
    print_plan(plan, 7, buf)
    assert "seed 7" in buf.getvalue()
    print("posture_cue: self-test passed")
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--sidecar", help="label file for tools/sync_labels.py (appended)")
    ap.add_argument("--cam-labels", help="also append 'UTC LABEL name' lines here (camera file)")
    ap.add_argument("--hold", type=int, default=30)
    ap.add_argument("--calib", type=int, default=15)
    ap.add_argument("--rounds", type=int, default=3)
    ap.add_argument("--seed", type=int)
    ap.add_argument("--no-bell", action="store_true")
    ap.add_argument("--plan-only", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args(argv[1:])
    if a.self_test:
        return self_test()
    if a.hold < 10 or a.calib < 5 or a.rounds < 1:
        ap.error("--hold must be at least 10, --calib at least 5, --rounds at least 1")
    seed = a.seed if a.seed is not None else random.SystemRandom().randrange(10000)
    plan = make_plan(a.rounds, a.hold, a.calib, random.Random(seed))
    if a.plan_only:
        print_plan(plan, seed)
        return 0
    if not a.sidecar:
        ap.error("--sidecar is required (or use --plan-only)")
    if not (sys.stdin.isatty() and sys.stdout.isatty()):
        ap.error("needs a terminal for the display and keys")
    print_plan(plan, seed)
    print(f"\nlabels go to {a.sidecar}" + (f" and {a.cam_labels}" if a.cam_labels else ""))
    print("Start the recording first. Press Enter to begin (the first cue is calibration).")
    try:
        input()
    except (EOFError, KeyboardInterrupt):
        return 1
    labeler = Labeler(a.sidecar, a.cam_labels)
    try:
        return run(plan, labeler, not a.no_bell)
    finally:
        labeler.close()
        print(f"{labeler.count} labels written to {a.sidecar}; seed {seed}")


if __name__ == "__main__":
    sys.exit(main(sys.argv))
