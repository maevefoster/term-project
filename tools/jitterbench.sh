#!/bin/bash
# Mechanism C experiment: imu_proc's sampler under the default scheduler vs
# SCHED_FIFO priority 80, each idle and under load. Run on the Pi with the
# posture-supervisor service stopped (nothing else may use the I2C bus):
#
#   sudo SECS=1800 tools/jitterbench.sh        (4 x 30 min, the evaluation run)
#   sudo SECS=60 tools/jitterbench.sh          (quick check)
#
# Load is stress-ng only while the camera is unplugged; the design asks for
# camera + stress-ng (DESIGN.md, Step 3). Results go to $OUT (default
# bench/<date>); summarize again with tools/jitter_stats.py.
set -euo pipefail

SECS=${SECS:-1800}
OUT=${OUT:-bench/$(date +%Y%m%d-%H%M%S)}
BIN=${BIN:-./build/imu_proc}
LOAD=${LOAD:-"--cpu 4 --io 2 --vm 1 --vm-bytes 256M"}

if [ "$(id -u)" -ne 0 ]; then
    echo "jitterbench: run with sudo, so both schedulers run with the same privileges" >&2
    exit 1
fi
if systemctl is-active --quiet posture-supervisor 2>/dev/null; then
    echo "jitterbench: stop the service first: sudo systemctl stop posture-supervisor" >&2
    exit 1
fi
if ! command -v stress-ng >/dev/null; then
    echo "jitterbench: stress-ng missing: sudo apt install -y stress-ng" >&2
    exit 1
fi
[ -x "$BIN" ] || { echo "jitterbench: $BIN missing; run make first" >&2; exit 1; }

mkdir -p "$OUT"
RUN_DIR=$(mktemp -d)  # no hub here: imu_proc's events go to stderr only
trap 'rm -rf "$RUN_DIR"' EXIT

run() {
    local name=$1 sched=$2 load=$3 spid=""
    echo "== $name: sched=$sched load=$load ${SECS}s ($(date +%T))"
    if [ "$load" = yes ]; then
        # shellcheck disable=SC2086
        stress-ng $LOAD --timeout "$((SECS + 10))s" --quiet &
        spid=$!
        sleep 2
    fi
    # stdout (the 10 Hz console line, when it is a terminal) is discarded so
    # the run does no terminal output; events go to the .stderr file.
    "$BIN" --sched "$sched" --run-dir "$RUN_DIR" --bench "$OUT/$name.csv" \
        --bench-secs "$SECS" --bench-label "$name load=$load" \
        >/dev/null 2>"$OUT/$name.stderr" || true
    if [ -n "$spid" ]; then
        kill "$spid" 2>/dev/null || true
        wait "$spid" 2>/dev/null || true
    fi
    grep -E "IMU_START|IMU_RT_FALLBACK|IMU_ABSENT|IMU_FATAL" "$OUT/$name.stderr" || true
}

run idle_other other no
run idle_fifo fifo no
run load_other other yes
run load_fifo fifo yes

python3 tools/jitter_stats.py "$OUT"/idle_other.csv "$OUT"/idle_fifo.csv \
    "$OUT"/load_other.csv "$OUT"/load_fifo.csv | tee "$OUT/summary.txt"
[ -n "${SUDO_USER:-}" ] && chown -R "$SUDO_USER": "$OUT"
echo "jitterbench: results in $OUT"
