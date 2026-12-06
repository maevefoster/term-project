#!/usr/bin/env python3
"""Mechanism E kill trials: kill -9 the supervisor's children at random times.

Usage (on the Pi, as the service user, with posture-supervisor running):
    python3 tools/kill_trials.py --out bench/kills.csv [--trials 10]
    python3 tools/kill_analyze.py bench/kills.csv /var/lib/posture/posture.log
or simply: make killtrials

Each trial sends SIGKILL to one of imu_proc, cam_proc or hub (10 each by default,
in a random interleaved order) and records the kill time on CLOCK_MONOTONIC, the
same clock as the first field of posture.log, so tools/kill_analyze.py can
measure detection and recovery from the log.

Safety: only a process with exactly that name whose parent is the running
supervisor is killed; programs started by hand are never touched.

Spacing: random 65-95 s between kills (team decision, DESIGN.md), and a target
is only killed once it has run at least 61 s. The supervisor's restart backoff
resets after 60 s of running, so every trial starts from the 1 s first-restart
delay instead of testing the backoff.

Standard library only.
"""
import argparse
import os
import random
import signal
import sys
import time
from datetime import datetime, timezone

TARGETS = ("imu_proc", "cam_proc", "hub")
STABLE_S = 61.0      # backoff reset (SUP_STABLE_NS) plus a margin
SETTLE_S = 20.0      # wait after the last kill so its recovery is in the log
FIND_TIMEOUT_S = 60.0


def clk_tck():
    return os.sysconf("SC_CLK_TCK")


def read_stat(pid):
    """(comm, ppid, starttime_ticks) from /proc/<pid>/stat, or None."""
    try:
        with open(f"/proc/{pid}/stat") as f:
            s = f.read()
    except OSError:
        return None
    lp, rp = s.find("("), s.rfind(")")
    comm = s[lp + 1:rp]
    rest = s[rp + 2:].split()
    return comm, int(rest[1]), int(rest[19])  # fields 3 (state) .. : ppid=4, starttime=22


def pids():
    for name in os.listdir("/proc"):
        if name.isdigit():
            yield int(name)


def find_supervisor():
    found = []
    for pid in pids():
        st = read_stat(pid)
        if st and st[0] == "supervisor":
            found.append(pid)
    if len(found) != 1:
        sys.exit(f"kill_trials: expected one running supervisor, found {len(found)} "
                 "(is posture-supervisor running? sudo systemctl start posture-supervisor)")
    return found[0]


def find_child(sup, target):
    """(pid, age_s) of the supervisor's child named `target`, or None."""
    with open("/proc/uptime") as f:
        uptime = float(f.read().split()[0])
    for pid in pids():
        st = read_stat(pid)
        if st and st[0] == target and st[1] == sup:
            return pid, uptime - st[2] / clk_tck()
    return None


def wait_for_child(sup, target, stop_at):
    """Waits until the child exists and has run STABLE_S; returns its pid or None."""
    while time.monotonic() < stop_at:
        if read_stat(sup) is None:
            sys.exit("kill_trials: the supervisor went away; stopping")
        c = find_child(sup, target)
        if c and c[1] >= STABLE_S:
            return c[0]
        time.sleep(0.5 if c is None else min(1.0, STABLE_S - c[1] + 0.1))
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out", required=True, help="CSV of kills to write")
    ap.add_argument("--trials", type=int, default=10, help="kills per target (default 10)")
    ap.add_argument("--targets", default=",".join(TARGETS))
    ap.add_argument("--min-gap", type=float, default=65.0)
    ap.add_argument("--max-gap", type=float, default=95.0)
    ap.add_argument("--seed", type=int, default=None)
    a = ap.parse_args()

    targets = [t for t in a.targets.split(",") if t]
    if not targets or any(t not in TARGETS for t in targets) or a.trials < 1:
        sys.exit("kill_trials: --targets must name imu_proc, cam_proc and/or hub; --trials >= 1")
    seed = a.seed if a.seed is not None else int(time.time())
    rng = random.Random(seed)
    order = [t for t in targets for _ in range(a.trials)]
    rng.shuffle(order)
    sup = find_supervisor()

    est_min = len(order) * (a.min_gap + a.max_gap) / 2 / 60
    print(f"kill_trials: {len(order)} kills ({a.trials} each of {', '.join(targets)}), "
          f"seed {seed}, supervisor pid {sup}, about {est_min:.0f} min", flush=True)
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w") as out:
        out.write(f"# kill_trials seed={seed} trials={a.trials} targets={','.join(targets)} "
                  f"gap_s={a.min_gap:g}-{a.max_gap:g} supervisor_pid={sup}\n")
        out.write("trial,target,pid,kill_mono,kill_utc\n")
        out.flush()
        try:
            for i, target in enumerate(order, 1):
                time.sleep(rng.uniform(a.min_gap, a.max_gap))
                pid = wait_for_child(sup, target, time.monotonic() + FIND_TIMEOUT_S + STABLE_S)
                if pid is None:
                    print(f"  {i:2d} {target:8s} not running after {FIND_TIMEOUT_S + STABLE_S:.0f} s; skipped",
                          flush=True)
                    out.write(f"{i},{target},,,skipped\n")
                    out.flush()
                    continue
                t_mono = time.monotonic()  # CLOCK_MONOTONIC, as in posture.log
                os.kill(pid, signal.SIGKILL)
                utc = datetime.now(timezone.utc).isoformat(timespec="milliseconds")
                out.write(f"{i},{target},{pid},{t_mono:.9f},{utc}\n")
                out.flush()
                print(f"  {i:2d} {target:8s} pid {pid:6d} killed at mono {t_mono:.3f} ({utc})", flush=True)
            print(f"kill_trials: waiting {SETTLE_S:.0f} s for the last recovery to be logged", flush=True)
            time.sleep(SETTLE_S)
        except KeyboardInterrupt:
            print("\nkill_trials: interrupted; kills so far are in the CSV", flush=True)
            return 130
    print(f"kill_trials: wrote {a.out}", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
