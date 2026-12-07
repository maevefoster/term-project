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

One-command session (--record, the normal way): the tool does every step in
order, so the cues can't start before the recording does:
  1. asks for the sudo password once (before anything starts);
  2. stops posture-supervisor if it is running (imu_proc needs the sensor
     to itself) and starts it again at the end, whatever happens;
  3. starts `sudo build/imu_proc --record FILE` (its output goes to
     FILE_imu.log, not the screen) and waits until samples are in the file;
  4. runs the cues; if imu_proc stops early, the session stops and says so;
  5. stops imu_proc (SIGINT, as Ctrl+C would) and runs tools/sync_labels.py:
     FILE_labeled.csv is the recording with the labels, ready for
     build/filter_replay. The labels themselves are in FILE_sync.txt.
It refuses to overwrite an existing recording.

Fused session (--trace, both sensors, 2026-12-07): the service keeps
running with the IMU and the camera live. The tool checks hub's status file
(IMU ok, camera present, no trace running), sends hub SIGUSR2 to start its
message trace (src/hub/hub_trace.h), runs the cues (stopping if the trace
ends early, e.g. hub restarted), sends SIGUSR2 again, copies the trace to
FILE and labels it into FILE_labeled.csv, ready for
`build/fusion_replay --trace --sensors imu|cam|both`. No sudo needed: hub
runs as the same user.

Usage:
  python3 tools/posture_cue.py --record ~/bench/c3.csv [--record-label C3-subjectB]
  python3 tools/posture_cue.py --trace ~/bench/f1.csv            fused session (both sensors)
  python3 tools/posture_cue.py --sidecar ~/bench/c2_sync.txt     cues only (recording run by hand)
  python3 tools/posture_cue.py ... --cam-labels ~/c3.txt          also label the camera file
  python3 tools/posture_cue.py --plan-only [--seed N]             print the plan and its length
  python3 tools/posture_cue.py --self-test
Options: --hold S (30), --calib S (15), --rounds N (3), --seed N (random,
printed so a session can be repeated), --no-bell. Standard library only.
"""
import argparse
import datetime
import os
import random
import re
import select
import shutil
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
IMU_PROC = os.path.join(REPO, "build", "imu_proc")
SERVICE = "posture-supervisor"
STATUS_FILE = "/run/posture/status"   # hub rewrites it every second
START_TIMEOUT_S = 15.0      # imu_proc must deliver samples within this
DATA_ROW = re.compile(r"^\d+,")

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

    def __init__(self, sidecar, cam, fresh=False):
        # fresh: a new session's own sidecar starts empty, so labels from an
        # earlier run with the same name can't end up in this recording.
        self.side = open(sidecar, "w" if fresh else "a")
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


def session_paths(record):
    """The files a --record session writes, next to the recording."""
    base = record[:-4] if record.endswith(".csv") else record
    return {"record": record, "sidecar": base + "_sync.txt",
            "labeled": base + "_labeled.csv", "log": base + "_imu.log"}


def has_samples(path):
    """True once the recording holds at least one sample row."""
    try:
        with open(path, errors="replace") as f:
            return any(DATA_ROW.match(line) for line in f)
    except OSError:
        return False


def log_tail(path, n=5):
    try:
        with open(path, errors="replace") as f:
            return "".join(f.readlines()[-n:]).rstrip()
    except OSError:
        return "(no log)"


def sudo(args, **kw):
    """sudo -n: never prompts (the password was asked for up front)."""
    return subprocess.run(["sudo", "-n"] + args, **kw)


class Recorder:
    """imu_proc --record as a child process, started and stopped by this tool,
    with posture-supervisor stopped around it."""

    def __init__(self, paths, label):
        self.paths, self.label = paths, label
        self.proc, self.log, self.service_was_active = None, None, False

    def start(self):
        """Returns None when samples are arriving, else why not."""
        active = subprocess.run(["systemctl", "is-active", "--quiet", SERVICE])
        self.service_was_active = active.returncode == 0
        if self.service_was_active:
            print(f"stopping {SERVICE} (imu_proc needs the sensor to itself) ...")
            if sudo(["systemctl", "stop", SERVICE]).returncode != 0:
                return f"could not stop {SERVICE}"
        cmd = [IMU_PROC, "--record", self.paths["record"]]
        if self.label:
            cmd += ["--record-label", self.label]
        self.log = open(self.paths["log"], "w")
        # stdin is not a terminal, so imu_proc takes no typed labels; its
        # console line goes to the log instead of over the cues.
        self.proc = subprocess.Popen(["sudo", "-n"] + cmd, stdin=subprocess.DEVNULL,
                                     stdout=self.log, stderr=subprocess.STDOUT)
        print(f"recording to {self.paths['record']}; waiting for samples ...")
        deadline = time.monotonic() + START_TIMEOUT_S
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                return "imu_proc exited at start:\n" + log_tail(self.paths["log"])
            if has_samples(self.paths["record"]):
                return None
            time.sleep(0.2)
        return (f"no samples after {START_TIMEOUT_S:.0f} s (sensor plugged in?):\n"
                + log_tail(self.paths["log"]))

    def check(self):
        """For the cue loop: an error text once imu_proc has stopped."""
        if self.proc and self.proc.poll() is not None:
            return ("the recording stopped (imu_proc exited); see "
                    + self.paths["log"] + "\n" + log_tail(self.paths["log"]))
        return None

    def stop(self):
        """Stops imu_proc as Ctrl+C would (it closes the file cleanly), then
        restarts the service if it was running. Safe to call twice."""
        if self.proc and self.proc.poll() is None:
            # sudo passes SIGINT on to imu_proc; we may signal sudo because
            # its real user id is ours.
            self.proc.send_signal(signal.SIGINT)
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.terminate()
                try:
                    self.proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    print("imu_proc did not stop; stop it by hand (sudo pkill imu_proc)")
        if self.log:
            self.log.close()
            self.log = None
        if self.service_was_active:
            print(f"starting {SERVICE} again ...")
            if sudo(["systemctl", "start", SERVICE]).returncode != 0:
                print(f"could not start {SERVICE}: sudo systemctl start {SERVICE}")
            self.service_was_active = False


def read_status(path):
    """hub's status file (key=value lines) as a dict, or None if missing."""
    try:
        with open(path, errors="replace") as f:
            return dict(line.rstrip("\n").split("=", 1) for line in f if "=" in line)
    except OSError:
        return None


class HubTrace:
    """--trace: the running service records every IMU_DATA and CAM_DATA hub
    receives (src/hub/hub_trace.h), switched on and off with SIGUSR2. Both
    sensors stay live; the trace is copied next to the labels at the end."""

    def __init__(self, paths, status_path=STATUS_FILE, wait_s=5.0):
        self.paths, self.status_path, self.wait_s = paths, status_path, wait_s
        self.src, self.pid = None, None

    def _wait_trace(self, want_on):
        deadline = time.monotonic() + self.wait_s
        while time.monotonic() < deadline:
            st = read_status(self.status_path) or {}
            tr = st.get("trace", "none")
            if want_on and tr != "none":
                return tr
            if not want_on and tr != self.src:
                return "none"
            time.sleep(0.2)
        return None

    def start(self):
        """Returns None once hub is tracing, else why not."""
        st = read_status(self.status_path)
        if st is None:
            return f"hub is not running ({self.status_path} missing); start {SERVICE}"
        if st.get("trace", "none") != "none":
            return f"a trace is already running: {st['trace']} (send hub SIGUSR2 to stop it)"
        if st.get("imu") != "ok":
            return f"the IMU is not ok (imu={st.get('imu', '?')}); a fused session needs both sensors"
        if st.get("cam") not in ("ok", "NO_MARKERS", "no_cva"):
            return f"the camera is not present (cam={st.get('cam', '?')})"
        try:
            self.pid = int(st["hub_pid"])
            os.kill(self.pid, signal.SIGUSR2)
        except (KeyError, ValueError):
            return "no hub_pid in the status file"
        except PermissionError:
            return "not allowed to signal hub: run as the service user"
        except ProcessLookupError:
            return "hub is not running"
        self.src = self._wait_trace(True)
        if not self.src:
            return f"hub did not start a trace within {self.wait_s:.0f} s (see journalctl -u {SERVICE})"
        return None

    def check(self):
        st = read_status(self.status_path)
        if st is None:
            return "hub stopped (status file gone); the trace ended"
        if self.src and st.get("trace") != self.src:
            return "the trace stopped (hub restarted, or the trace reached its size cap)"
        return None

    def stop(self):
        """Stops the trace if it still runs and copies it to the session file.
        Returns None, or why the copy is missing."""
        if not self.src:
            return "no trace was started"
        st = read_status(self.status_path) or {}
        if st.get("trace") == self.src:
            try:
                os.kill(int(st.get("hub_pid", self.pid)), signal.SIGUSR2)
            except (ValueError, OSError):
                pass
            self._wait_trace(False)
        try:
            shutil.copyfile(self.src, self.paths["record"])
        except OSError as e:
            return f"could not copy {self.src}: {e.strerror}"
        return None


def add_labels(paths):
    """Runs tools/sync_labels.py: recording + sidecar -> labeled recording."""
    return subprocess.run([sys.executable, os.path.join(HERE, "sync_labels.py"),
                           paths["record"], paths["sidecar"], paths["labeled"]]).returncode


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


def run(plan, labeler, bell, check=None, done_text="Stop the recording now."):
    """Shows the cues. check() returns an error text when the session must stop
    (the recorder died), else None. Returns 0 when all cues ran, 1 if stopped."""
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
                problem = check() if check else None
                if problem:
                    labeler.mark("IGNORE stopped")
                    sys.stdout.write("\033[H\033[J\n   STOPPED: " + problem + "\n")
                    return 1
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
        sys.stdout.write("\033[H\033[J\n   DONE - you can relax. " + done_text + "\n")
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

    # --record session pieces that don't need sudo or a sensor.
    p = session_paths("/x/bench/c3.csv")
    assert p == {"record": "/x/bench/c3.csv", "sidecar": "/x/bench/c3_sync.txt",
                 "labeled": "/x/bench/c3_labeled.csv", "log": "/x/bench/c3_imu.log"}, p
    assert session_paths("/x/c3")["labeled"] == "/x/c3_labeled.csv"
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        rec_path = os.path.join(d, "r.csv")
        assert not has_samples(rec_path)                     # not there yet
        with open(rec_path, "w") as f:
            f.write("# imu_proc recording: label=t\n# t_ns: ...\nt_ns,ax,ay,az,temp,gx,gy,gz\n")
        assert not has_samples(rec_path)                     # header only
        with open(rec_path, "a") as f:
            f.write("96977672000000,1,2,3,4,5,6,7\n")
        assert has_samples(rec_path)

        side = os.path.join(d, "s.txt")
        with open(side, "w") as f:
            f.write("old run LABEL GOOD upright\n")
        lab = Labeler(side, None, fresh=True)               # a new session starts empty
        lab.mark("GOOD upright")
        lab.close()
        with open(side) as f:
            got = f.readlines()
        assert len(got) == 1 and got[0].endswith(" LABEL GOOD upright\n"), got

        class FakeProc:
            def __init__(self, code):
                self.code = code

            def poll(self):
                return self.code

        r = Recorder(session_paths(rec_path), None)
        assert r.check() is None                             # nothing started
        r.proc = FakeProc(None)
        assert r.check() is None                             # running
        r.proc = FakeProc(1)
        assert "recording stopped" in r.check()              # exited early

        # --trace pieces that don't signal anything: the status file checks,
        # the running check, and the copy at the end.
        stp = os.path.join(d, "status")
        ht = HubTrace(session_paths(os.path.join(d, "f1.csv")), status_path=stp, wait_s=0.3)
        assert "not running" in ht.start()                   # no status file
        good = "hub_pid=1\nimu=ok\ncam=NO_MARKERS\ntrace=none\nnote=x=y\n"
        for text, want in ((good.replace("trace=none", "trace=/x/t.csv"), "already running"),
                           (good.replace("imu=ok", "imu=disconnected"), "IMU is not ok"),
                           (good.replace("cam=NO_MARKERS", "cam=ABSENT"), "camera is not present")):
            with open(stp, "w") as f:
                f.write(text)
            assert want in ht.start(), (want, ht.start())
        st = read_status(stp)
        assert st["imu"] == "ok" and st["cam"] == "ABSENT" and st["note"] == "x=y", st
        src = os.path.join(d, "trace-1.csv")
        with open(src, "w") as f:
            f.write("t_ns,src,status,valid,value,motion_dps,confidence\n1,imu,OK,1,2.0,0.1,\n")
        ht.src = src
        with open(stp, "w") as f:
            f.write(good.replace("trace=none", "trace=" + src))
        assert ht.check() is None                            # still tracing
        with open(stp, "w") as f:
            f.write(good)
        assert "trace stopped" in ht.check()                 # hub restarted
        assert ht.stop() is None                             # trace already off: just copy
        with open(os.path.join(d, "f1.csv")) as f:
            assert f.read().endswith("1,imu,OK,1,2.0,0.1,\n")
    print("posture_cue: self-test passed")
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--record", help="run the whole session: record to this file (normal)")
    ap.add_argument("--record-label", help="label stored in the recording's header")
    ap.add_argument("--trace", help="fused session: the running service traces both sensors "
                                    "into this file (labels added)")
    ap.add_argument("--sidecar", help="cues only: label file for tools/sync_labels.py (appended)")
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
    if sum(bool(x) for x in (a.record, a.trace, a.sidecar)) != 1:
        ap.error("give one of --record FILE (IMU only), --trace FILE (both sensors) "
                 "or --sidecar FILE (cues only)")
    if not (sys.stdin.isatty() and sys.stdout.isatty()):
        ap.error("needs a terminal for the display and keys")
    if a.record:
        return session(a, plan, seed)
    if a.trace:
        return trace_session(a, plan, seed)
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


def session(a, plan, seed):
    """--record: recording, cues and labeling in one go (see the top of the file)."""
    paths = session_paths(os.path.expanduser(a.record))
    if os.path.exists(paths["record"]):
        print(f"posture_cue: {paths['record']} exists; pick a new name (nothing was changed)",
              file=sys.stderr)
        return 2
    if not os.access(IMU_PROC, os.X_OK):
        print(f"posture_cue: {IMU_PROC} not found; run make first", file=sys.stderr)
        return 2
    print_plan(plan, seed)
    print(f"\nrecording {paths['record']}, labels {paths['sidecar']}, "
          f"labeled copy {paths['labeled']}")
    print("Press Enter to start. The first cue (calibration) appears once the recording runs.")
    try:
        input()
        if subprocess.run(["sudo", "-v"]).returncode != 0:      # the only password prompt
            print("posture_cue: sudo failed; nothing was started", file=sys.stderr)
            return 1
    except (EOFError, KeyboardInterrupt):
        return 1

    rec = Recorder(paths, a.record_label)
    labeler = None
    rc = 1
    try:
        problem = rec.start()
        if problem:
            print("posture_cue: " + problem, file=sys.stderr)
            return 1
        labeler = Labeler(paths["sidecar"], a.cam_labels, fresh=True)
        rc = run(plan, labeler, not a.no_bell, check=rec.check,
                 done_text="Stopping the recording ...")
    except KeyboardInterrupt:
        rc = 1
    finally:
        if labeler:
            labeler.close()
        rec.stop()
    if labeler is None or labeler.count == 0:
        return 1
    print(f"{labeler.count} labels; seed {seed}" + ("" if rc == 0 else "  (session stopped early)"))
    if add_labels(paths) != 0:
        print("posture_cue: labeling failed; the recording and labels are kept, rerun\n"
              f"  python3 tools/sync_labels.py {paths['record']} {paths['sidecar']} {paths['labeled']}",
              file=sys.stderr)
        return 1
    print(f"\nnext: build/filter_replay --config /etc/posture/posture.conf "
          f"{paths['labeled']} FILT.csv")
    return rc


def trace_session(a, plan, seed):
    """--trace: fused session. The service keeps running with both sensors;
    hub traces their messages while the cues run (see HubTrace)."""
    paths = session_paths(os.path.expanduser(a.trace))
    if os.path.exists(paths["record"]):
        print(f"posture_cue: {paths['record']} exists; pick a new name (nothing was changed)",
              file=sys.stderr)
        return 2
    print_plan(plan, seed)
    print(f"\ntrace copied to {paths['record']}, labels {paths['sidecar']}, "
          f"labeled copy {paths['labeled']}")
    print("Both sensors stay live (the service keeps running). Sit in front of the camera with")
    print("both tags in view. Press Enter to start; the first cue is the calibration hold.")
    try:
        input()
    except (EOFError, KeyboardInterrupt):
        return 1

    tr = HubTrace(paths)
    labeler = None
    rc = 1
    copy_problem = None
    try:
        problem = tr.start()
        if problem:
            print("posture_cue: " + problem, file=sys.stderr)
            return 1
        labeler = Labeler(paths["sidecar"], a.cam_labels, fresh=True)
        rc = run(plan, labeler, not a.no_bell, check=tr.check,
                 done_text="Stopping the trace ...")
    except KeyboardInterrupt:
        rc = 1
    finally:
        if labeler:
            labeler.close()
        copy_problem = tr.stop() if tr.src else None
    if labeler is None or labeler.count == 0:
        return 1
    if copy_problem:
        print(f"posture_cue: {copy_problem}; the labels are in {paths['sidecar']}", file=sys.stderr)
        return 1
    print(f"{labeler.count} labels; seed {seed}" + ("" if rc == 0 else "  (session stopped early)"))
    if add_labels(paths) != 0:
        print("posture_cue: labeling failed; the trace and labels are kept, rerun\n"
              f"  python3 tools/sync_labels.py {paths['record']} {paths['sidecar']} {paths['labeled']}",
              file=sys.stderr)
        return 1
    print("\nnext (each sensor alone, then fused):")
    for s in ("imu", "cam", "both"):
        print(f"  build/fusion_replay --config /etc/posture/posture.conf --trace --sensors {s} "
              f"--calib-label \"GOOD upright\" {paths['labeled']} FUS-{s}.csv")
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
