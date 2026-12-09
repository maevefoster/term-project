#!/usr/bin/env python3
"""soak_report.py - check a soak (or soakcheck rehearsal) window of posture.log.

Evaluation support only: reads the application log and the runner's files and
writes a Markdown report; it changes nothing on the system. Used by
tools/soak.sh at the end of a run (make soak / make soakcheck).

What it checks (CLAUDE.md section 5, "Soak" and "Physical sensor unplug"):
  process deaths   every SUP_CHILD_EXIT in the window: injected (its pid is in
                   the kill list), service stop, or unexpected. A death is
                   UNHANDLED if no SUP_CHILD_START for that child follows within
                   60 s (the restart backoff caps at 30 s). The supervisor itself
                   dying shows as a SUP_START inside the window, or as systemd
                   restarts (--sup-restarts).
  injected faults  each kill in kills.csv must show up as an exit of that pid.
  unplug periods   each IMU_ABSENT / CAM_ABSENT until its *_RECONNECTED:
                   time to DEGRADED (target <= 5 s), time from reconnect to full
                   recovery (target <= 10 s), and restarts of that child while it
                   was absent (must be 0: no restart storm). With marks (below)
                   the times start at the physical unplug / replug; without them
                   they start at the software's ABSENT / RECONNECTED record and
                   the report says so (the replug delay is then not measured).
  hourly records   HEALTH per process against the hours in the window; hub's
                   temperature (target < 80 C), throttled flag, disk free, log
                   write failures; THERMAL_WARN / DISK_WARN counts.
  activity         HUB_MODE and POSTURE changes, LOG_ROTATED, LOG_TORN_REPAIRED.

Marks: when you physically unplug or replug a sensor, run on the Pi
    python3 tools/soak_report.py --mark "imu unplug"     (or "imu replug",
                                                          "cam unplug", "cam replug")
which appends "UTC MONO MARK text" to bench/soak-marks.txt (CLOCK_MONOTONIC,
the log's clock). The report pairs each ABSENT period with the closest
"<sensor> unplug" mark up to 60 s before it and the closest "<sensor> replug"
mark up to 60 s before its RECONNECTED record.

Usage:
  python3 tools/soak_report.py --log EXCERPT.log --start MONO --end MONO [--start-utc T --end-utc T]
        [--kills kills-1.csv ...] [--marks bench/soak-marks.txt] [--sup-restarts N]
        [--require-faults] [--require-unplugs] > soak-summary-checks.md
  python3 tools/soak_report.py --mark "imu unplug" [--marks-file PATH]
  python3 tools/soak_report.py --self-test
Exit status: 0 all checks met, 1 a check missed (listed at the top), 2 usage.
Standard library only.
"""
import argparse
import csv
import datetime
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_MARKS = os.path.join(os.path.dirname(HERE), "bench", "soak-marks.txt")
PROCS = ("supervisor", "hub", "imu_proc", "cam_proc")
RESTART_LIMIT_S = 60.0       # a death not followed by a restart within this is unhandled
DEGRADED_TARGET_S = 5.0
RECOVER_TARGET_S = 10.0
TEMP_TARGET_C = 80.0
MARK_WINDOW_S = 60.0
UTC_RE = re.compile(r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d")   # --start-utc / --end-utc
UNPLUG_MIN_S = 600.0         # the required unplug length (10 minutes)
GONE = ("disconnected", "no_data", "stale", "ABSENT")   # hub's words for a missing source
SENSORS = {"imu": ("IMU_ABSENT", "IMU_RECONNECTED", "imu_proc", "imu"),
           "cam": ("CAM_ABSENT", "CAM_RECONNECTED", "cam_proc", "cam")}


# ---------------------------------------------------------------- parsing --

def parse_line(line):
    """A posture.log record as a dict, or None. Format (DESIGN.md "Log
    format"): MONO UTC PROC EVENT key=value ... *CRC. The event's own time is
    its mono= field when it has one (supervisor events relayed through hub),
    else the first field."""
    parts = line.split()
    if len(parts) < 4:
        return None
    try:
        t = float(parts[0])
    except ValueError:
        return None
    kv = {}
    for tok in parts[4:]:
        if "=" in tok and not tok.startswith("*"):
            k, v = tok.split("=", 1)
            kv[k] = v
    if "mono" in kv:
        try:
            t = float(kv["mono"])
        except ValueError:
            pass
    return {"t": t, "utc": parts[1], "proc": parts[2], "event": parts[3], "kv": kv}


def in_utc(utc, start_utc, end_utc):
    """True when a record's UTC time (to the second) is inside the run's UTC
    window, or when no window is given. ISO texts of the same format compare
    in time order, so only the first 19 characters (YYYY-MM-DDTHH:MM:SS) are
    compared.

    Why both windows (2026-12-09 soak): CLOCK_MONOTONIC restarts at every
    boot, and posture.log keeps records across boots, so a run that starts
    soon after a reboot shares its monotonic range with records from before
    the reboot. Selecting by monotonic time alone pulled those older records
    (earlier sessions, kills and unplugs) into the soak report. The UTC
    window keeps only this run's records."""
    if start_utc is None or end_utc is None:
        return True
    return start_utc[:19] <= utc[:19] <= end_utc[:19]


def load_events(lines, start, end, start_utc=None, end_utc=None):
    out = [e for e in (parse_line(l) for l in lines)
           if e and start <= e["t"] <= end and in_utc(e["utc"], start_utc, end_utc)]
    out.sort(key=lambda e: e["t"])
    return out


def load_kills(path):
    """[(pid, target, kill_mono)] from kill_trials.py's CSV ('#' lines skipped)."""
    if not path or not os.path.exists(path):
        return []
    with open(path, newline="") as f:
        rows = csv.DictReader(l for l in f if not l.startswith("#"))
        return [(int(r["pid"]), r["target"], float(r["kill_mono"])) for r in rows]


def load_marks(path, start_utc=None, end_utc=None):
    """[(mono, text)] from the --mark file; with a UTC window, only the marks
    made inside it (the marks file also lives across reboots)."""
    out = []
    if not path or not os.path.exists(path):
        return out
    with open(path, errors="replace") as f:
        for line in f:
            parts = line.split(None, 3)
            if (len(parts) == 4 and parts[2] == "MARK"
                    and in_utc(parts[0], start_utc, end_utc)):
                try:
                    out.append((float(parts[1]), parts[3].strip().lower()))
                except ValueError:
                    pass
    return sorted(out)


# ----------------------------------------------------------------- checks --

def deaths(events, kills):
    """One row per SUP_CHILD_EXIT: dict(t, child, pid, how, cause, kind,
    restart_s). kind: injected / stop / watchdog / unexpected."""
    kill_pids = {pid for pid, _, _ in kills}
    rows = []
    for i, e in enumerate(events):
        if e["event"] != "SUP_CHILD_EXIT":
            continue
        kv = e["kv"]
        child, pid, cause = kv.get("child", "?"), int(kv.get("pid", "0") or 0), kv.get("cause", "?")
        how = f"signal {kv['signal']}" if "signal" in kv else f"exit {kv.get('exit', '?')}"
        if pid in kill_pids:
            kind = "injected"
        elif cause in ("stop", "watchdog"):
            kind = cause
        else:
            kind = "unexpected"
        restart_s = None
        for e2 in events[i + 1:]:
            if e2["t"] - e["t"] > RESTART_LIMIT_S:
                break
            if e2["event"] == "SUP_CHILD_START" and e2["kv"].get("child") == child:
                restart_s = e2["t"] - e["t"]
                break
        rows.append({"t": e["t"], "child": child, "pid": pid, "how": how, "cause": cause,
                     "kind": kind, "restart_s": restart_s})
    return rows


def mode_at(events, t):
    """hub's mode just before time t (from HUB_MODE records), or None."""
    mode = None
    for e in events:
        if e["t"] >= t:
            break
        if e["event"] == "HUB_MODE":
            mode = e["kv"].get("to")
    return mode


def closest_mark(marks, words, before_t):
    """Latest mark containing all `words` in the MARK_WINDOW_S before before_t."""
    best = None
    for t, text in marks:
        if before_t - MARK_WINDOW_S <= t <= before_t and all(w in text for w in words):
            best = t
    return best


def absences(events, marks, end):
    """One row per ABSENT period of each sensor."""
    rows = []
    for name, (absent_ev, back_ev, child, field) in SENSORS.items():
        i = 0
        while i < len(events):
            e = events[i]
            if not (e["event"] == absent_ev):
                i += 1
                continue
            t_abs = e["t"]
            t_back, j = None, i + 1
            while j < len(events):
                if events[j]["event"] == back_ev:
                    t_back = events[j]["t"]
                    break
                j += 1
            row = {"sensor": name, "absent": t_abs, "back": t_back}
            row["unplug_mark"] = closest_mark(marks, (name, "unplug"), t_abs)
            row["replug_mark"] = closest_mark(marks, (name, "replug"), t_back) if t_back else None
            ref = row["unplug_mark"] if row["unplug_mark"] is not None else t_abs

            # DEGRADED: the first mode change after ABSENT that reports this
            # source missing, or "already" if hub was degraded before.
            before = mode_at(events, t_abs)
            row["degraded_s"], row["degraded_note"] = None, ""
            for e2 in events[i + 1:]:
                if t_back is not None and e2["t"] > t_back:
                    break
                if e2["event"] == "HUB_MODE" and e2["kv"].get(field) in GONE:
                    row["degraded_s"] = e2["t"] - ref
                    break
            if row["degraded_s"] is None and before and before != "OK":
                row["degraded_s"], row["degraded_note"] = 0.0, f"already {before}"

            # Recovery: the first mode change after the reconnect that shows
            # this source present again; if the mode didn't change (e.g. the
            # camera came back but sees no markers), the reconnect itself.
            row["recover_s"], row["recover_note"] = None, ""
            if t_back is not None:
                ref2 = row["replug_mark"] if row["replug_mark"] is not None else t_back
                for e2 in events[j + 1:]:
                    if e2["t"] - t_back > 60:
                        break
                    if e2["event"] == "HUB_MODE" and e2["kv"].get(field) not in GONE:
                        row["recover_s"] = e2["t"] - ref2
                        break
                    if e2["event"] == absent_ev:
                        break
                if row["recover_s"] is None:
                    row["recover_s"], row["recover_note"] = t_back - ref2, "mode unchanged; reconnect time"
            stop = t_back if t_back is not None else end
            row["restarts"] = sum(1 for e2 in events if t_abs <= e2["t"] <= stop + 15
                                  and e2["event"] == "SUP_RESTART" and e2["kv"].get("child") == child)
            row["length_s"] = (t_back if t_back is not None else end) - t_abs
            rows.append(row)
            i = j + 1 if t_back is not None else len(events)
    rows.sort(key=lambda r: r["absent"])
    return rows


def health(events):
    """HEALTH records per process, and hub's last/maximum figures."""
    per = {p: [] for p in PROCS}
    for e in events:
        if e["event"] == "HEALTH" and e["proc"] in per:
            per[e["proc"]].append(e)
    temps = []
    for e in per["hub"]:
        try:
            temps.append(float(e["kv"].get("temp_c", "nan")))
        except ValueError:
            pass
    temps = [t for t in temps if t == t]
    last = per["hub"][-1]["kv"] if per["hub"] else {}
    return per, (max(temps) if temps else None), last


def count(events, name, proc=None):
    return sum(1 for e in events if e["event"] == name and (proc is None or e["proc"] == proc))


# ----------------------------------------------------------------- report --

def fmt(v, spec=".2f"):
    return "-" if v is None else format(v, spec)


def report(events, start, end, kills, marks, sup_restarts=0, require_faults=False,
           require_unplugs=False):
    """(markdown lines, [missed check texts])."""
    out, missed = [], []
    hours = (end - start) / 3600.0
    out.append(f"Window: CLOCK_MONOTONIC {start:.3f} to {end:.3f} ({hours:.2f} h), "
               f"{len(events)} log records.")
    out.append("")

    # Process deaths.
    rows = deaths(events, kills)
    out.append("### Process deaths")
    out.append("")
    if rows:
        out.append("| mono | child | pid | how | cause | kind | restarted after (s) |")
        out.append("|---|---|---|---|---|---|---|")
        for r in rows:
            out.append(f"| {r['t']:.3f} | {r['child']} | {r['pid']} | {r['how']} | {r['cause']} "
                       f"| {r['kind']} | {fmt(r['restart_s'], '.3f')} |")
    else:
        out.append("No child process exited.")
    out.append("")
    unhandled = [r for r in rows if r["kind"] != "stop" and r["restart_s"] is None]
    unexpected = [r for r in rows if r["kind"] in ("unexpected", "watchdog")]
    sup_starts = count(events, "SUP_START")
    out.append(f"- Unhandled deaths (no restart within {RESTART_LIMIT_S:.0f} s): {len(unhandled)}")
    out.append(f"- Not injected (crash or watchdog), all restarted unless listed above: {len(unexpected)}")
    out.append(f"- Supervisor restarts: SUP_START in window {sup_starts}, systemd restarts {sup_restarts}")
    if unhandled:
        missed.append(f"{len(unhandled)} unhandled process death(s)")
    if sup_starts or sup_restarts:
        missed.append("the supervisor itself restarted")
    stops = [r for r in rows if r["kind"] == "stop"]
    if stops:
        missed.append(f"{len(stops)} child stop(s) inside the window (the service was stopped)")

    # Injected faults.
    out.append("")
    out.append("### Injected faults")
    out.append("")
    seen = {r["pid"] for r in rows}
    out.append(f"{len(kills)} kill(s) in the kill list: " +
               (", ".join(f"{tgt} pid {pid} at {t:.3f}" + ("" if pid in seen else " (NOT SEEN)")
                          for pid, tgt, t in kills) or "none"))
    lost = [k for k in kills if k[0] not in seen]
    if lost:
        missed.append(f"{len(lost)} injected kill(s) not found in the log")
    if require_faults and not kills:
        missed.append("no injected fault recorded (the soak needs at least one)")
    out.append("Detection and recovery times per kill: see the kill-trial analysis section.")

    # Unplug periods.
    out.append("")
    out.append("### Sensor unplug periods")
    out.append("")
    abs_rows = absences(events, marks, end)
    if abs_rows:
        out.append("| sensor | ABSENT at | length (s) | to DEGRADED (s) | recover (s) | restarts while absent | marks | note |")
        out.append("|---|---|---|---|---|---|---|---|")
        for r in abs_rows:
            mk = ("unplug" if r["unplug_mark"] is not None else "-") + "/" + \
                 ("replug" if r["replug_mark"] is not None else "-")
            note = "; ".join(x for x in (r["degraded_note"], r["recover_note"],
                                         "" if r["back"] is not None else "never reconnected") if x)
            out.append(f"| {r['sensor']} | {r['absent']:.3f} | {r['length_s']:.0f} | {fmt(r['degraded_s'])} "
                       f"| {fmt(r['recover_s'])} | {r['restarts']} | {mk} | {note} |")
            if r["degraded_s"] is None or r["degraded_s"] > DEGRADED_TARGET_S:
                missed.append(f"{r['sensor']} unplug at {r['absent']:.0f}: DEGRADED not within "
                              f"{DEGRADED_TARGET_S:.0f} s")
            if r["back"] is not None and (r["recover_s"] is None or r["recover_s"] > RECOVER_TARGET_S):
                missed.append(f"{r['sensor']} replug at {r['back']:.0f}: recovery not within "
                              f"{RECOVER_TARGET_S:.0f} s")
            if r["restarts"]:
                missed.append(f"{r['sensor']} unplug at {r['absent']:.0f}: {r['restarts']} restart(s) "
                              f"while absent")
        out.append("")
        out.append("Times start at the physical unplug/replug when a mark exists (marks column), "
                   "else at the ABSENT/RECONNECTED record, which leaves out the detection delay.")
    else:
        out.append("No IMU_ABSENT or CAM_ABSENT in the window.")
    if require_unplugs:
        for name in SENSORS:
            if not any(r["sensor"] == name and r["back"] is not None and r["length_s"] >= UNPLUG_MIN_S
                       for r in abs_rows):
                missed.append(f"no {UNPLUG_MIN_S / 60:.0f}-minute {name} unplug with reconnect")

    # Hourly records.
    out.append("")
    out.append("### Hourly records and health")
    out.append("")
    per, tmax, last = health(events)
    expect = int(hours)
    restarts = {p: sum(1 for r in rows if r["child"] == p) for p in PROCS}
    out.append(f"Expected about {expect} HEALTH record(s) per process "
               "(each restart starts that process's hour again).")
    out.append("")
    out.append("| process | HEALTH records | restarts |")
    out.append("|---|---|---|")
    for p in PROCS:
        out.append(f"| {p} | {len(per[p])} | {restarts[p]} |")
        if len(per[p]) < expect - 1 - restarts[p]:
            missed.append(f"{p}: {len(per[p])} HEALTH records, expected about {expect}")
    out.append("")
    out.append(f"- Hub temperature max {fmt(tmax, '.1f')} C (target < {TEMP_TARGET_C:.0f} C); "
               f"THERMAL_WARN {count(events, 'THERMAL_WARN')}")
    out.append(f"- Last hub HEALTH: disk_free_pct={last.get('disk_free_pct', '-')} "
               f"throttled={last.get('throttled', '-')} log_failures={last.get('log_failures', '-')} "
               f"sync_failures={last.get('sync_failures', '-')} rejects={last.get('rejects', '-')}")
    out.append(f"- DISK_WARN {count(events, 'DISK_WARN')}, LOG_ROTATED {count(events, 'LOG_ROTATED')}, "
               f"LOG_TORN_REPAIRED {count(events, 'LOG_TORN_REPAIRED')}")
    if tmax is not None and tmax >= TEMP_TARGET_C or count(events, "THERMAL_WARN"):
        missed.append("temperature reached the 80 C limit")
    if last.get("log_failures", "0") not in ("0", "-"):
        missed.append(f"log write failures: {last.get('log_failures')}")
    if last.get("throttled") == "unknown":
        out.append("- Note: `throttled=unknown`: hub could not read the throttle flag, so throttling "
                   "is not shown.")

    # Activity.
    out.append("")
    out.append("### Activity")
    out.append("")
    modes, postures = {}, {}
    for e in events:
        if e["event"] == "HUB_MODE":
            modes[e["kv"].get("to", "?")] = modes.get(e["kv"].get("to", "?"), 0) + 1
        if e["event"] == "POSTURE":
            st = e["kv"].get("to", e["kv"].get("state", "?"))
            postures[st] = postures.get(st, 0) + 1
    out.append("- HUB_MODE changes: " + (", ".join(f"to {k} {v}" for k, v in sorted(modes.items()))
                                         or "none"))
    out.append("- POSTURE changes: " + (", ".join(f"to {k} {v}" for k, v in sorted(postures.items()))
                                        or "none"))
    return out, missed


def mark(text, path):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    d = datetime.datetime.now(datetime.timezone.utc)
    utc = d.strftime("%Y-%m-%dT%H:%M:%S.") + "%03dZ" % (d.microsecond // 1000)
    with open(path, "a") as f:
        f.write(f"{utc} {time.monotonic():.3f} MARK {text}\n")
    print(f"marked '{text}' at {utc} in {path}")
    return 0


# -------------------------------------------------------------- self-test --

def self_test():
    import tempfile

    L = []

    def rec(t, proc, event, kv=""):
        L.append(f"{t:.6f} 2026-12-07T00:00:00.000Z {proc} {event} {kv} *00000000")

    def sup(t, event, kv):
        rec(t + 0.01, "supervisor", event, f"mono={t:.6f} " + kv)

    for h in range(1, 3):                       # 2 hours of HEALTH for everyone
        for p in PROCS:
            rec(1000 + 3600 * h, p, "HEALTH",
                "temp_c=55.0 disk_free_pct=89.0 throttled=0x0 log_failures=0 sync_failures=0 rejects=0"
                if p == "hub" else "uptime_s=3600")
    rec(1001, "hub", "HUB_MODE", "from=NO_SENSORS to=OK imu=ok cam=ok")
    # Injected kill of imu_proc pid 50, restarted 1.1 s later.
    sup(2000.0, "SUP_CHILD_EXIT", "child=imu_proc pid=50 signal=9 cause=exit ran_ms=900000")
    sup(2001.1, "SUP_CHILD_START", "child=imu_proc pid=51 restart=1")
    # Unexpected crash of cam_proc, restarted.
    sup(3000.0, "SUP_CHILD_EXIT", "child=cam_proc pid=60 exit=1 cause=exit ran_ms=900000")
    sup(3001.5, "SUP_CHILD_START", "child=cam_proc pid=61 restart=1")
    # IMU unplug at 4000 (mark 3999.9), mode change 0.2 s later; replug mark
    # 4699, RECONNECTED 4700, mode back 4701.
    rec(4000.0, "imu_proc", "IMU_ABSENT", "i2c_err=5")
    rec(4000.2, "hub", "HUB_MODE", "from=OK to=DEGRADED(cam-only) imu=ABSENT cam=ok")
    rec(4700.0, "imu_proc", "IMU_RECONNECTED", "")
    rec(4701.0, "hub", "HUB_MODE", "from=DEGRADED(cam-only) to=OK imu=ok cam=ok")
    rec(5000.0, "hub", "POSTURE", "from=GOOD to=SLOUCH")
    marks = [(3999.9, "imu unplug"), (4699.0, "imu replug")]
    kills = [(50, "imu_proc", 1999.99)]
    ev = load_events(L, 1000, 8300)

    d = deaths(ev, kills)
    assert [r["kind"] for r in d] == ["injected", "unexpected"], d
    assert abs(d[0]["restart_s"] - 1.1) < 1e-6 and abs(d[1]["restart_s"] - 1.5) < 1e-6, d
    a = absences(ev, marks, 8300)
    assert len(a) == 1 and a[0]["sensor"] == "imu", a
    assert abs(a[0]["degraded_s"] - 0.3) < 1e-6, a          # from the unplug mark
    assert abs(a[0]["recover_s"] - 2.0) < 1e-6, a           # from the replug mark
    assert a[0]["restarts"] == 0 and abs(a[0]["length_s"] - 700) < 1e-6, a
    lines, missed = report(ev, 1000, 8300, kills, marks, require_faults=True)
    assert missed == [], missed
    text = "\n".join(lines)
    assert "| imu | 4000.000 | 700 | 0.30 | 2.00 | 0 | unplug/replug |" in text, text
    assert "to SLOUCH 1" in text

    # Requiring 10-minute unplugs of both sensors: the camera one is missing.
    _, missed = report(ev, 1000, 8300, kills, marks, require_unplugs=True)
    assert missed == ["no 10-minute cam unplug with reconnect"], missed

    # A death with no restart, a lost kill, a supervisor restart, a restart
    # storm during an unplug, and an over-temperature are all reported.
    L2 = list(L)
    L.clear()
    sup(6000.0, "SUP_CHILD_EXIT", "child=hub pid=70 signal=11 cause=exit ran_ms=1")
    sup(6500.0, "SUP_START", "pid=1")
    rec(7000.0, "cam_proc", "CAM_ABSENT", "errno=19")
    sup(7003.0, "SUP_RESTART", "child=cam_proc n=1 delay_ms=1000 consecutive=1")
    rec(8250.0, "hub", "HEALTH", "temp_c=81.5 disk_free_pct=89.0 throttled=unknown log_failures=2")
    ev2 = load_events(L2 + L, 1000, 8300)
    _, missed = report(ev2, 1000, 8300, kills + [(99, "hub", 5000.0)], marks)
    joined = " | ".join(missed)
    for want in ("1 unhandled process death", "supervisor itself restarted",
                 "1 injected kill(s) not found", "restart(s) while absent",
                 "80 C", "log write failures: 2"):
        assert want in joined, (want, missed)
    # The cam period that never reconnects: DEGRADED from "already" the
    # earlier mode is not claimed, since hub was OK before; it is a miss.
    assert any("cam unplug at 7000: DEGRADED" in m for m in missed), missed

    # A reboot before the run (the 2026-12-09 soak): records from the earlier
    # boot have monotonic times inside the run's range. Without a UTC window
    # they count (a supervisor restart, an unplug); with it they are dropped.
    old = ["2500.000000 2026-12-06T05:00:00.000Z supervisor SUP_START mono=2500.0 pid=9 *0",
           "2600.000000 2026-12-06T05:01:40.000Z cam_proc CAM_ABSENT errno=19 *0"]
    _, missed = report(load_events(L2 + old, 1000, 8300), 1000, 8300, kills, marks)
    assert any("supervisor itself restarted" in m for m in missed), missed
    ev3 = load_events(L2 + old, 1000, 8300, "2026-12-07T00:00:00", "2026-12-07T23:59:59")
    assert len(ev3) == len(load_events(L2, 1000, 8300)), (len(ev3), len(L2))
    _, missed = report(ev3, 1000, 8300, kills, marks, require_faults=True)
    assert missed == [], missed
    assert in_utc("2026-12-07T07:52:25.999Z", "2026-12-07T07:52:05", "2026-12-07T07:52:25")
    assert not in_utc("2026-12-07T07:52:04.999Z", "2026-12-07T07:52:05", "2026-12-07T07:52:25")
    assert in_utc("anything", None, None)

    # Parsing details: mono= wins, '*crc' ignored, junk lines skipped.
    e = parse_line("12.5 2026-12-07T00:00:00.000Z supervisor SUP_RESTART mono=11.0 child=hub *abc")
    assert e["t"] == 11.0 and e["kv"] == {"mono": "11.0", "child": "hub"}, e
    assert parse_line("garbage") is None and parse_line("x y z w") is None

    with tempfile.TemporaryDirectory() as d_:
        mp = os.path.join(d_, "sub", "marks.txt")
        mark("imu unplug", mp)
        m = load_marks(mp)
        assert len(m) == 1 and m[0][1] == "imu unplug", m
        with open(mp, "a") as f:                    # a mark from an earlier boot
            f.write("2020-01-01T00:00:00.000Z 5.000 MARK cam unplug\n")
        assert len(load_marks(mp)) == 2
        m = load_marks(mp, "2021-01-01T00:00:00", "2999-01-01T00:00:00")
        assert len(m) == 1 and m[0][1] == "imu unplug", m
        kp = os.path.join(d_, "kills.csv")
        with open(kp, "w") as f:
            f.write("# kill_trials seed=1\ntrial,target,pid,kill_mono,kill_utc\n1,hub,42,100.5,x\n")
        assert load_kills(kp) == [(42, "hub", 100.5)]
        assert load_kills(os.path.join(d_, "none.csv")) == []
    print("soak_report: self-test passed")
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--log")
    ap.add_argument("--start", type=float)
    ap.add_argument("--end", type=float)
    ap.add_argument("--start-utc", help="run start, UTC (YYYY-MM-DDTHH:MM:SS); with --end-utc "
                                        "keeps only this run's records (see in_utc)")
    ap.add_argument("--end-utc")
    ap.add_argument("--kills", nargs="*", default=[], help="kill_trials CSVs (one per fault round)")
    ap.add_argument("--marks", default=DEFAULT_MARKS)
    ap.add_argument("--sup-restarts", type=int, default=0)
    ap.add_argument("--require-faults", action="store_true")
    ap.add_argument("--require-unplugs", action="store_true")
    ap.add_argument("--mark", help="record a physical unplug/replug, e.g. 'imu unplug'")
    ap.add_argument("--marks-file", default=DEFAULT_MARKS)
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args(argv[1:])
    if a.self_test:
        return self_test()
    if a.mark:
        return mark(a.mark.strip(), a.marks_file)
    if not a.log or a.start is None or a.end is None:
        ap.error("--log, --start and --end are required (or --mark / --self-test)")
    if (a.start_utc is None) != (a.end_utc is None):
        ap.error("give both --start-utc and --end-utc, or neither")
    for v in (a.start_utc, a.end_utc):
        if v is not None and not UTC_RE.match(v):
            ap.error(f"'{v}' is not a UTC time like 2026-12-07T07:52:05")
    with open(a.log, errors="replace") as f:
        events = load_events(f, a.start, a.end, a.start_utc, a.end_utc)
    marks = [m for m in load_marks(a.marks, a.start_utc, a.end_utc)
             if a.start - 120 <= m[0] <= a.end]
    lines, missed = report(events, a.start, a.end, [k for p in a.kills for k in load_kills(p)],
                           marks, a.sup_restarts, a.require_faults, a.require_unplugs)
    print("**Checks: " + ("all met.**" if not missed else f"{len(missed)} missed.**"))
    for m in missed:
        print(f"- MISSED: {m}")
    print()
    if a.start_utc:
        print(f"Records and marks limited to UTC {a.start_utc[:19]}Z to {a.end_utc[:19]}Z "
              "(this boot's run only).")
    else:
        print("No UTC window given: records are selected by CLOCK_MONOTONIC only, so a run "
              "soon after a reboot can include records from before it.")
    print()
    print("\n".join(lines))
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
