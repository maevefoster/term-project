#!/usr/bin/env python3
"""Per-process resource monitor for posture-coach (evaluation: "Resources").

Usage:
    python3 tools/resmon.py --out RES.csv --minutes 180 [--interval 60]
    python3 tools/resmon.py --analyze RES.csv [--warmup-min 10 --window-min 10]
    python3 tools/resmon.py --self-test

Sampling: every --interval seconds, for each of supervisor, hub, imu_proc and
cam_proc: pid, CPU % since the previous sample (from /proc/<pid>/stat utime +
stime) and RSS (VmRSS from /proc/<pid>/status); plus the SoC temperature from
/sys/class/thermal/thermal_zone0/temp. Reads /proc only; nothing is changed.

Analysis, per process:
  RSS growth  mean RSS over the first --window-min minutes after a --warmup-min
              warm-up, compared with the mean over the last --window-min minutes
              of the same process (pid). Target: growth < 5 % after 2 hours.
              If the process restarted, the latest pid is used when it ran long
              enough; otherwise the growth is reported as not measurable.
  CPU         mean and max CPU % (100 % = one core).
  restarts    pid changes during the run.
Temperature: max and mean; target < 80 C.
Standard library only.
"""
import argparse
import os
import statistics
import sys
import time
from datetime import datetime, timezone

NAMES = ("supervisor", "hub", "imu_proc", "cam_proc")
RSS_TARGET_PCT = 5.0
TEMP_TARGET_C = 80.0
MIN_SPAN_H = 2.0
THERMAL = "/sys/class/thermal/thermal_zone0/temp"


def find_pid(name):
    """Lowest pid whose comm is `name` (the service's instance), or None."""
    found = []
    for d in os.listdir("/proc"):
        if not d.isdigit():
            continue
        try:
            with open(f"/proc/{d}/comm") as f:
                if f.read().strip() == name:
                    found.append(int(d))
        except OSError:
            pass
    return min(found) if found else None


def cpu_ticks(pid):
    try:
        with open(f"/proc/{pid}/stat") as f:
            s = f.read()
    except OSError:
        return None
    rest = s[s.rfind(")") + 2:].split()
    return int(rest[11]) + int(rest[12])  # utime (14), stime (15)


def rss_kb(pid):
    try:
        with open(f"/proc/{pid}/status") as f:
            for line in f:
                if line.startswith("VmRSS:"):
                    return int(line.split()[1])
    except OSError:
        pass
    return None


def temp_c():
    try:
        with open(THERMAL) as f:
            return int(f.read().strip()) / 1000.0
    except (OSError, ValueError):
        return None


def sample(out_path, minutes, interval):
    tck = os.sysconf("SC_CLK_TCK")
    prev = {}  # name -> (pid, ticks, t)
    end = time.monotonic() + minutes * 60
    with open(out_path, "w") as out:
        out.write(f"# resmon interval_s={interval:g} minutes={minutes:g} names={','.join(NAMES)}\n")
        out.write("mono,utc,name,pid,cpu_pct,rss_kb,temp_c\n")
        out.flush()
        while True:
            t = time.monotonic()
            utc = datetime.now(timezone.utc).isoformat(timespec="seconds")
            tc = temp_c()
            for name in NAMES:
                pid = find_pid(name)
                cpu, rss = "", ""
                if pid is not None:
                    ticks, r = cpu_ticks(pid), rss_kb(pid)
                    rss = "" if r is None else str(r)
                    p = prev.get(name)
                    if ticks is not None and p and p[0] == pid and t > p[2]:
                        cpu = f"{100.0 * (ticks - p[1]) / tck / (t - p[2]):.2f}"
                    if ticks is not None:
                        prev[name] = (pid, ticks, t)
                out.write(f"{t:.3f},{utc},{name},{'' if pid is None else pid},{cpu},{rss},"
                          f"{'' if tc is None else f'{tc:.1f}'}\n")
            out.flush()
            if t >= end:
                break
            time.sleep(max(0.0, min(interval, end - time.monotonic() + 0.001)))
    return 0


def load(path):
    rows = []
    with open(path) as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or line.startswith("mono,"):
                continue
            mono, utc, name, pid, cpu, rss, tc = line.split(",")
            rows.append({"t": float(mono), "name": name, "pid": int(pid) if pid else None,
                         "cpu": float(cpu) if cpu else None, "rss": int(rss) if rss else None,
                         "temp": float(tc) if tc else None})
    return rows


def analyze(rows, warmup_min=10.0, window_min=10.0):
    res = {"procs": {}, "temp_max": None, "temp_mean": None, "span_h": 0.0}
    if not rows:
        return res
    t0, t1 = rows[0]["t"], rows[-1]["t"]
    res["span_h"] = (t1 - t0) / 3600
    temps = [r["temp"] for r in rows if r["temp"] is not None]
    if temps:
        res["temp_max"], res["temp_mean"] = max(temps), statistics.mean(temps)
    for name in sorted({r["name"] for r in rows}, key=lambda n: NAMES.index(n) if n in NAMES else 99):
        rs = [r for r in rows if r["name"] == name and r["pid"] is not None]
        p = {"samples": len(rs), "restarts": 0, "growth_pct": None, "rss_base": None,
             "rss_end": None, "cpu_mean": None, "cpu_max": None, "missing": 0, "note": ""}
        p["missing"] = sum(1 for r in rows if r["name"] == name and r["pid"] is None)
        pids = []
        for r in rs:
            if not pids or pids[-1] != r["pid"]:
                pids.append(r["pid"])
        p["restarts"] = max(0, len(pids) - 1)
        cpus = [r["cpu"] for r in rs if r["cpu"] is not None]
        if cpus:
            p["cpu_mean"], p["cpu_max"] = statistics.mean(cpus), max(cpus)
        if pids:
            seg = [r for r in rs if r["pid"] == pids[-1] and r["rss"] is not None]
            if seg:
                s0, s1 = seg[0]["t"], seg[-1]["t"]
                w0, w1 = s0 + warmup_min * 60, s0 + (warmup_min + window_min) * 60
                base = [r["rss"] for r in seg if w0 <= r["t"] <= w1]
                last = [r["rss"] for r in seg if r["t"] >= s1 - window_min * 60]
                if base and last and s1 - window_min * 60 > w1:
                    p["rss_base"], p["rss_end"] = statistics.mean(base), statistics.mean(last)
                    p["growth_pct"] = 100.0 * (p["rss_end"] - p["rss_base"]) / p["rss_base"]
                    p["span_h"] = (s1 - w0) / 3600
                else:
                    p["note"] = "ran too briefly for a growth measurement"
                if p["restarts"]:
                    p["note"] = (p["note"] + "; " if p["note"] else "") + "growth from the latest pid only"
        res["procs"][name] = p
    return res


def fmt(x, spec):
    if x is None:
        width = spec.split(".")[0]
        return "-".rjust(int(width)) if width.isdigit() else "-"
    return format(x, spec)


def report(res):
    print(f"resource run: {res['span_h']:.2f} h; RSS growth target < {RSS_TARGET_PCT:g} % "
          f"after {MIN_SPAN_H:g} h; temperature target < {TEMP_TARGET_C:g} C")
    print("process     samples restarts  cpu mean/max %   rss base -> end kB     growth %  verdict")
    for name, p in res["procs"].items():
        g = p["growth_pct"]
        if g is None:
            verdict = "not measured"
        elif p.get("span_h", 0) < MIN_SPAN_H:
            verdict = f"met over {p['span_h']:.2f} h only" if g < RSS_TARGET_PCT else "NOT met"
        else:
            verdict = "met" if g < RSS_TARGET_PCT else "NOT met"
        print(f"{name:10s} {p['samples']:8d} {p['restarts']:8d}  {fmt(p['cpu_mean'], '6.2f')} / "
              f"{fmt(p['cpu_max'], '6.2f')}   {fmt(p['rss_base'], '9.0f')} -> {fmt(p['rss_end'], '9.0f')}"
              f"   {fmt(g, '7.2f')}  {verdict}{'  (' + p['note'] + ')' if p['note'] else ''}"
              f"{'  missing ' + str(p['missing']) + ' samples' if p['missing'] else ''}")
    tm = res["temp_max"]
    print(f"temperature: max {fmt(tm, '.1f')} C, mean {fmt(res['temp_mean'], '.1f')} C -> "
          f"{'not measured' if tm is None else ('met' if tm < TEMP_TARGET_C else 'NOT met')}")


def self_test():
    rows = []
    for i in range(181):  # 3 h at 1 per minute
        t = 1000.0 + i * 60
        rows.append({"t": t, "name": "hub", "pid": 10, "cpu": 0.5, "rss": 2000 + i, "temp": 50.0 + (i % 5)})
        # imu_proc restarts at minute 100
        rows.append({"t": t, "name": "imu_proc", "pid": 20 if i < 100 else 21, "cpu": 2.0,
                     "rss": 3000, "temp": None})
        rows.append({"t": t, "name": "cam_proc", "pid": None, "cpu": None, "rss": None, "temp": None})
    r = analyze(rows)
    hub = r["procs"]["hub"]
    # base window minutes 10-20 (mean RSS 2015), end window minutes 170-180 (mean 2175)
    assert hub["restarts"] == 0 and abs(hub["rss_base"] - 2015) < 1e-9, hub
    assert abs(hub["rss_end"] - 2175) < 1e-9 and abs(hub["growth_pct"] - 160 / 2015 * 100) < 1e-9, hub
    imu = r["procs"]["imu_proc"]
    assert imu["restarts"] == 1 and imu["growth_pct"] == 0.0 and "latest pid" in imu["note"], imu
    assert r["procs"]["cam_proc"]["samples"] == 0 and r["procs"]["cam_proc"]["missing"] == 181
    assert r["temp_max"] == 54.0 and abs(r["span_h"] - 3.0) < 1e-9, r
    print("resmon: self-test passed")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--out")
    ap.add_argument("--minutes", type=float, default=180.0)
    ap.add_argument("--interval", type=float, default=60.0)
    ap.add_argument("--analyze")
    ap.add_argument("--warmup-min", type=float, default=10.0)
    ap.add_argument("--window-min", type=float, default=10.0)
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args()
    if a.self_test:
        self_test()
        return 0
    if a.analyze:
        report(analyze(load(a.analyze), a.warmup_min, a.window_min))
        return 0
    if not a.out:
        ap.error("--out, --analyze or --self-test is required")
    return sample(a.out, a.minutes, a.interval)


if __name__ == "__main__":
    sys.exit(main())
