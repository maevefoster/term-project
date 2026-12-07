#!/usr/bin/env python3
"""posture_watch.py - live console view of the posture decision (replaces the buzzer for now).

Reads the status file hub rewrites every second (/run/posture/status, in
RAM) and shows the current posture, how long it has lasted, the pitch and
CVA deviation from the calibrated baseline against the thresholds in use,
and calibration progress. It only displays; hub decides (src/hub/fusion.c).

Keys (on a terminal):  c  recalibrate (sit upright and still)   q  quit

Usage:
  python3 tools/posture_watch.py                 live view
  python3 tools/posture_watch.py --once          print the current status once
  python3 tools/posture_watch.py --status PATH   another status file (testing)
  python3 tools/posture_watch.py --self-test

Recalibrating sends hub SIGUSR1, which needs the same user as the service
(the Pi user) or sudo. Standard library only.
"""
import argparse
import os
import select
import signal
import sys
import time

DEFAULT_STATUS = "/run/posture/status"
STALE_S = 3.0
COLORS = {"GOOD": "\033[1;32m", "SLOUCH": "\033[1;41;97m", "AWAY": "\033[1;33m",
          "UNKNOWN": "\033[2m"}
RESET = "\033[0m"


def parse_status(text):
    out = {}
    for line in text.splitlines():
        if "=" in line:
            k, v = line.split("=", 1)
            out[k.strip()] = v.strip()
    return out


def read_status(path):
    try:
        with open(path) as f:
            return parse_status(f.read())
    except FileNotFoundError:
        return None


def num(st, key):
    try:
        return float(st.get(key, "none"))
    except ValueError:
        return None


def fmt_dev(v):
    return f"{v:+6.1f} deg" if v is not None else "     -    "


def render(st, now_mono, color):
    """The status as a list of lines."""
    if st is None:
        return ["hub is not running (no status file). Is posture-supervisor started?"]
    state = st.get("state", "UNKNOWN")
    lines = []
    age = now_mono - (num(st, "mono_s") or 0.0)
    head = f" {state:^8} "
    if color:
        head = COLORS.get(state, "") + head + RESET
    lines.append(f"posture {head}  for {st.get('since_s', '?')} s    mode {st.get('mode', '?')}"
                 f"    rule {st.get('rule', '?')}")
    if num(st, "calibrating"):
        done, total = int(num(st, "calib_done_s") or 0), int(num(st, "calib_total_s") or 0)
        bar = "#" * done + "." * max(total - done, 0)
        lines.append(f"CALIBRATING  [{bar}]  {done}/{total} s  - sit upright and still")
    pon, poff = num(st, "pitch_on"), num(st, "pitch_off")
    con, coff = num(st, "cva_on"), num(st, "cva_off")
    thr = f"(bad >= {pon:g}, good <= {poff:g})" if pon is not None and poff is not None else ""
    lines.append(f"pitch  {fmt_dev(num(st, 'pitch_dev'))} from baseline  {thr}")
    thr = f"(bad >= {con:g}, good <= {coff:g})" if con is not None and coff is not None else ""
    lines.append(f"CVA    {fmt_dev(num(st, 'cva_dev'))} from baseline  {thr}")
    lines.append(f"imu {st.get('imu', '?')}   cam {st.get('cam', '?')}   motion "
                 f"{st.get('motion_dps', '?')} deg/s   settings v{st.get('config_version', '?')}")
    lines.append(f"note: {st.get('note', '')}")
    if age > STALE_S:
        lines.append(f"WARNING: status is {age:.0f} s old - hub may be stuck or stopped")
    return lines


def recalibrate(st):
    try:
        os.kill(int(st["hub_pid"]), signal.SIGUSR1)
        return "recalibration requested: sit upright and still"
    except (KeyError, ValueError):
        return "no hub pid in the status file"
    except PermissionError:
        return "not allowed to signal hub: run as the service user or with sudo"
    except ProcessLookupError:
        return "hub is not running"


def live(path):
    import termios
    import tty

    fd = sys.stdin.fileno()
    old = termios.tcgetattr(fd)
    msg = ""
    try:
        tty.setcbreak(fd)
        sys.stdout.write("\033[?25l")  # hide the cursor
        while True:
            st = read_status(path)
            lines = render(st, time.monotonic(), True)
            lines.append("")
            lines.append("[c] recalibrate   [q] quit   " + msg)
            sys.stdout.write("\033[H\033[J" + "\n".join(lines) + "\n")
            sys.stdout.flush()
            r, _, _ = select.select([sys.stdin], [], [], 0.5)
            if r:
                key = sys.stdin.read(1).lower()
                if key == "q":
                    break
                if key == "c" and st:
                    msg = recalibrate(st)
    except KeyboardInterrupt:
        pass
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, old)
        sys.stdout.write("\033[?25h\n")
    return 0


def plain(path):
    """Not a terminal: one line per second (e.g. piped to a file)."""
    try:
        while True:
            st = read_status(path)
            print(" | ".join(render(st, time.monotonic(), False)), flush=True)
            time.sleep(1.0)
    except KeyboardInterrupt:
        return 0


def self_test():
    text = ("hub_pid=123\nmono_s=100.000\nstate=SLOUCH\nsince_s=7\nmode=DEGRADED(imu-only)\n"
            "rule=imu-only\npitch_deg=12.50\npitch_dev=12.30\npitch_on=10.00\npitch_off=6.00\n"
            "cva_deg=none\ncva_dev=none\ncva_on=none\ncva_off=none\nmotion_dps=3.0\n"
            "calibrated=1\ncalibrating=0\ncalib_done_s=0\ncalib_total_s=5\nconfig_version=2\n"
            "imu=ok\ncam=disconnected\nnote=imu-only pitch_dev=+12.3 on=10 off=6 bad=7 s\n")
    st = parse_status(text)
    assert st["state"] == "SLOUCH" and st["note"].endswith("bad=7 s"), st
    lines = render(st, 101.0, False)
    assert "SLOUCH" in lines[0] and "for 7 s" in lines[0], lines
    assert "+12.3 deg" in lines[1] and "bad >= 10, good <= 6" in lines[1], lines
    assert "     -    " in lines[2] and "bad >=" not in lines[2], lines
    assert not any("WARNING" in ln for ln in lines)
    assert any("WARNING" in ln for ln in render(st, 110.0, False))  # stale
    assert "\033[" in render(st, 101.0, True)[0]
    st2 = parse_status(text.replace("calibrating=0", "calibrating=1").replace("calib_done_s=0",
                                                                            "calib_done_s=2"))
    cal = render(st2, 101.0, False)
    assert any("[##...]" in ln and "2/5 s" in ln for ln in cal), cal
    assert "not running" in render(None, 0.0, False)[0]
    assert recalibrate({}) == "no hub pid in the status file"
    print("posture_watch: self-test passed")
    return 0


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--status", default=DEFAULT_STATUS)
    ap.add_argument("--once", action="store_true")
    ap.add_argument("--self-test", action="store_true")
    a = ap.parse_args(argv[1:])
    if a.self_test:
        return self_test()
    if a.once:
        print("\n".join(render(read_status(a.status), time.monotonic(), sys.stdout.isatty())))
        return 0
    if sys.stdin.isatty() and sys.stdout.isatty():
        return live(a.status)
    return plain(a.status)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
