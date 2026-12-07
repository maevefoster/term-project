#!/usr/bin/env python3
"""Detection and recovery times for mechanism E kill trials.

Usage:
    python3 tools/kill_analyze.py KILLS.csv POSTURE.log [POSTURE.log.1 ...]
    python3 tools/kill_analyze.py --self-test

KILLS.csv comes from tools/kill_trials.py (kill time on CLOCK_MONOTONIC). The
logs are posture.log files written by hub; posture.log.1 (the rotated copy) is
read too if it sits next to the given log. All times are CLOCK_MONOTONIC.

Definitions (DESIGN.md, Step 2, "Kill trials"):
  detection  kill -> the supervisor's SUP_CHILD_EXIT for that pid (its mono= time)
  recovery   kill -> the restarted process doing its job again:
               imu_proc  its first IMU_OPEN (sampling again)
               cam_proc  its first CAM_OPEN, or CAM_ABSENT while the camera is
                         unplugged (reporting device status again)
               hub       hub's mode back to what it was before the kill (after
                         its HUB_START; both sensors reconnected and fresh)
Targets: detection <= 3 s and recovery <= 5 s in at least 9 of 10 trials per
process. A record that cannot be found within 60 s is reported as missing,
never guessed. Standard library only.
"""
import math
import os
import re
import statistics
import sys
import zlib

DETECT_TARGET_S = 3.0
RECOVER_TARGET_S = 5.0
WINDOW_S = 60.0
PASS_FRACTION = 0.9

LINE_RE = re.compile(r"^(\d+\.\d+) (\S+) (\S+) ([A-Z0-9_]+)(?: (.*))? \*([0-9a-f]{8})$")


def parse_log_line(line):
    """(t, proc, event, kv) or None for a malformed or corrupt line."""
    m = LINE_RE.match(line)
    if not m:
        return None
    payload = line[:line.rfind(" *")]
    if zlib.crc32(payload.encode()) != int(m.group(6), 16):
        return None
    kv = {}
    for tok in (m.group(5) or "").split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            kv[k] = v
    return float(m.group(1)), m.group(3), m.group(4), kv


def load_logs(paths):
    records, bad = [], 0
    expanded = []
    for p in paths:
        rot = p + ".1"
        if os.path.exists(rot) and rot not in paths and rot not in expanded:
            expanded.append(rot)  # older records first
        expanded.append(p)
    for p in expanded:
        with open(p, encoding="utf-8", errors="replace") as f:
            for line in f:
                r = parse_log_line(line.rstrip("\n"))
                if r is None:
                    bad += 1
                else:
                    records.append(r)
    records.sort(key=lambda r: r[0])
    return records, bad


def load_kills(path):
    meta, kills = [], []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            if line.startswith("#"):
                meta.append(line[1:].strip())
            elif not line.startswith("trial,"):
                trial, target, pid, t, utc = line.split(",", 4)
                kills.append({"trial": int(trial), "target": target,
                              "pid": int(pid) if pid else None,
                              "t": float(t) if t else None, "utc": utc})
    return meta, kills


def first(records, t_from, t_to, pred):
    for r in records:
        if r[0] <= t_from:
            continue
        if r[0] > t_to:
            return None
        if pred(r):
            return r
    return None


def analyze_kill(k, records):
    res = {"detect": None, "recover": None, "note": ""}
    if k["pid"] is None:
        res["note"] = "skipped (not running)"
        return res
    t0, end = k["t"], k["t"] + WINDOW_S

    exit_rec = first(records, t0 - 1.0, end + 30.0,  # supervisor records may be written late
                     lambda r: r[1] == "supervisor" and r[2] == "SUP_CHILD_EXIT"
                     and r[3].get("child") == k["target"] and r[3].get("pid") == str(k["pid"]))
    if exit_rec and "mono" in exit_rec[3]:
        res["detect"] = float(exit_rec[3]["mono"]) - t0
    else:
        res["note"] = "no SUP_CHILD_EXIT"

    tgt = k["target"]
    if tgt == "imu_proc":
        r = first(records, t0, end, lambda r: r[1] == "imu_proc" and r[2] == "IMU_OPEN")
    elif tgt == "cam_proc":
        r = first(records, t0, end,
                  lambda r: r[1] == "cam_proc" and r[2] in ("CAM_OPEN", "CAM_ABSENT"))
    else:
        before = [x for x in records if x[0] < t0 and x[1] == "hub" and x[2] == "HUB_MODE"]
        mode = before[-1][3].get("to") if before else "NO_SENSORS"
        start = first(records, t0, end, lambda r: r[1] == "hub" and r[2] == "HUB_START")
        res["hub_start"] = start[0] - t0 if start else None
        if start is None:
            r = None
        elif mode == "NO_SENSORS":
            r = start
        else:
            r = first(records, start[0], end,
                      lambda r: r[1] == "hub" and r[2] == "HUB_MODE" and r[3].get("to") == mode)
        res["mode"] = mode
    if r:
        res["recover"] = r[0] - t0
    else:
        res["note"] = (res["note"] + "; " if res["note"] else "") + "no recovery record within 60 s"
    return res


def fmt(x):
    return "   -  " if x is None else f"{x:6.3f}"


def summarize(kills, results):
    by_target = {}
    for k, r in zip(kills, results):
        by_target.setdefault(k["target"], []).append(r)
    out = {}
    for tgt, rs in by_target.items():
        n = len(rs)
        need = math.ceil(PASS_FRACTION * n)
        det = [r["detect"] for r in rs if r["detect"] is not None]
        rec = [r["recover"] for r in rs if r["recover"] is not None]
        det_ok = sum(1 for x in det if x <= DETECT_TARGET_S)
        rec_ok = sum(1 for x in rec if x <= RECOVER_TARGET_S)
        out[tgt] = {
            "n": n, "need": need, "det_ok": det_ok, "rec_ok": rec_ok,
            "det_med": statistics.median(det) if det else None, "det_max": max(det) if det else None,
            "rec_med": statistics.median(rec) if rec else None, "rec_max": max(rec) if rec else None,
            "pass": det_ok >= need and rec_ok >= need,
        }
    return out


def report(meta, kills, results, bad_lines):
    for m in meta:
        print(f"# {m}")
    if bad_lines:
        print(f"# {bad_lines} log line(s) skipped (malformed or CRC mismatch)")
    print("trial target    pid    detect_s recover_s  ok   note")
    for k, r in zip(kills, results):
        ok = ("D" if r["detect"] is not None and r["detect"] <= DETECT_TARGET_S else "-") + \
             ("R" if r["recover"] is not None and r["recover"] <= RECOVER_TARGET_S else "-")
        extra = f" (HUB_START {r['hub_start']:.3f} s, mode {r['mode']})" \
            if k["target"] == "hub" and r.get("hub_start") is not None else ""
        print(f"{k['trial']:5d} {k['target']:8s} {str(k['pid'] or ''):>6s}  {fmt(r['detect'])}    "
              f"{fmt(r['recover'])}  {ok}   {r['note']}{extra}")
    print("\nper process: detect <= 3 s, recover <= 5 s; target: at least 90 % of trials each")
    for tgt, s in summarize(kills, results).items():
        print(f"  {tgt:8s} detect {s['det_ok']}/{s['n']} (median {fmt(s['det_med']).strip()} s, "
              f"max {fmt(s['det_max']).strip()} s)  recover {s['rec_ok']}/{s['n']} "
              f"(median {fmt(s['rec_med']).strip()} s, max {fmt(s['rec_max']).strip()} s)  "
              f"-> {'met' if s['pass'] else 'NOT met'} (need {s['need']})")


def log_line(t, proc, event, body=""):
    payload = f"{t:.9f} 2026-01-01T00:00:00.000Z {proc} {event}" + (f" {body}" if body else "")
    return f"{payload} *{zlib.crc32(payload.encode()):08x}"


def self_test():
    L = [
        log_line(99.0, "hub", "HUB_MODE", "from=NO_SENSORS to=DEGRADED(imu-only) imu=ok cam=ABSENT"),
        # trial 1: imu_proc killed at 100.0
        log_line(100.01, "supervisor", "SUP_CHILD_EXIT", "mono=100.002 child=imu_proc pid=11 signal=9 cause=exit"),
        log_line(101.2, "imu_proc", "IMU_OPEN", "dev=/dev/i2c-1"),
        # trial 2: cam_proc killed at 200.0 (camera unplugged)
        log_line(200.01, "supervisor", "SUP_CHILD_EXIT", "mono=200.003 child=cam_proc pid=22 signal=9 cause=exit"),
        log_line(201.05, "cam_proc", "CAM_ABSENT", "dev=/dev/video0 op=open errno=2"),
        # trial 3: hub killed at 300.0; supervisor records written after the new hub starts
        log_line(301.1, "hub", "HUB_START", "ver=3"),
        log_line(301.2, "hub", "HUB_MODE", "from=NO_SENSORS to=DEGRADED(imu-only) imu=ok cam=ABSENT"),
        log_line(301.3, "supervisor", "SUP_CHILD_EXIT", "mono=300.001 child=hub pid=33 signal=9 cause=exit"),
        # trial 4: imu_proc killed at 400.0, restart too slow
        log_line(400.01, "supervisor", "SUP_CHILD_EXIT", "mono=400.004 child=imu_proc pid=44 signal=9 cause=exit"),
        log_line(406.0, "imu_proc", "IMU_OPEN", "dev=/dev/i2c-1"),
        # trial 5: cam_proc killed at 500.0, no records at all
        "garbage line",
        log_line(600.0, "hub", "HUB_SUMMARY", "mode=x") [:-1] + "0",  # CRC broken
    ]
    records, bad = [], 0
    for line in L:
        r = parse_log_line(line)
        if r is None:
            bad += 1
        else:
            records.append(r)
    records.sort(key=lambda r: r[0])
    assert bad == 2, bad
    kills = [{"trial": 1, "target": "imu_proc", "pid": 11, "t": 100.0, "utc": ""},
             {"trial": 2, "target": "cam_proc", "pid": 22, "t": 200.0, "utc": ""},
             {"trial": 3, "target": "hub", "pid": 33, "t": 300.0, "utc": ""},
             {"trial": 4, "target": "imu_proc", "pid": 44, "t": 400.0, "utc": ""},
             {"trial": 5, "target": "cam_proc", "pid": 55, "t": 500.0, "utc": ""},
             {"trial": 6, "target": "hub", "pid": None, "t": None, "utc": "skipped"}]
    res = [analyze_kill(k, records) for k in kills]
    near = lambda a, b: a is not None and abs(a - b) < 1e-6
    assert near(res[0]["detect"], 0.002) and near(res[0]["recover"], 1.2), res[0]
    assert near(res[1]["detect"], 0.003) and near(res[1]["recover"], 1.05), res[1]
    assert near(res[2]["detect"], 0.001) and near(res[2]["recover"], 1.2), res[2]
    assert near(res[2]["hub_start"], 1.1) and res[2]["mode"] == "DEGRADED(imu-only)", res[2]
    assert near(res[3]["recover"], 6.0), res[3]
    assert res[4]["detect"] is None and res[4]["recover"] is None and "no SUP_CHILD_EXIT" in res[4]["note"]
    assert res[5]["note"].startswith("skipped"), res[5]
    s = summarize(kills, res)
    assert s["imu_proc"]["det_ok"] == 2 and s["imu_proc"]["rec_ok"] == 1, s
    assert s["imu_proc"]["need"] == 2 and not s["imu_proc"]["pass"], s  # 1 of 2 recovered in time
    assert s["hub"]["rec_ok"] == 1 and not s["hub"]["pass"], s           # skipped trial counts against
    print("kill_analyze: self-test passed")


def main(argv):
    if len(argv) == 2 and argv[1] == "--self-test":
        self_test()
        return 0
    if len(argv) < 3:
        print(__doc__)
        return 2
    meta, kills = load_kills(argv[1])
    records, bad = load_logs(argv[2:])
    results = [analyze_kill(k, records) for k in kills]
    report(meta, kills, results, bad)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
