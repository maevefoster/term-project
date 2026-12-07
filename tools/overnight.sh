#!/bin/bash
# Unattended evaluation run for posture-coach (Pi, about 6 hours by default).
# Start with `make overnight` (runs this as root under systemd-run, so it keeps
# going after logout). Follow with: journalctl -u posture-overnight -f
# Stop early with: sudo systemctl stop posture-overnight
#
# Phases, each with its own time limit; a failed phase is recorded and the
# next one still runs (except after a failed build):
#   0 setup      build as RUN_USER, make test, install, restart the service
#   1 kills      mechanism E kill trials (service running)       ~40 min
#   2 jitter     mechanism C benchmark (service stopped)          ~2 h
#   3 resources  CPU/RSS/temperature, fresh service               RES_MIN (3 h)
#   4 report     overnight-summary.md, log and journal excerpts
# The service is always started again at the end, even when stopped early.
# Nothing physical is tested (no unplugging, no posture sessions).
set -uo pipefail

REPO=${REPO:-$(pwd)}
RUN_USER=${RUN_USER:-${SUDO_USER:-}}
KILL_TRIALS=${KILL_TRIALS:-10}
BENCH_SECS=${BENCH_SECS:-1800}
RES_MIN=${RES_MIN:-180}
SERVICE=posture-supervisor
POSTURE_LOG=/var/lib/posture/posture.log

if [ "$(id -u)" -ne 0 ]; then
    echo "overnight: run as root (make overnight does this)" >&2
    exit 1
fi
if [ -z "$RUN_USER" ] || [ "$RUN_USER" = root ]; then
    echo "overnight: set RUN_USER to the service user (not root)" >&2
    exit 1
fi
cd "$REPO" || exit 1

STAMP=$(date +%Y%m%d-%H%M%S)
OUT="$REPO/bench/overnight-$STAMP"
SUMMARY="$OUT/overnight-summary.md"
mkdir -p "$OUT"
# The kill trials run as RUN_USER and write here, so the folder must be theirs.
chown "$RUN_USER": "$OUT" || exit 1
START_ISO=$(date --iso-8601=seconds)
mono() { python3 -c 'import time; print(f"{time.monotonic():.3f}")'; }
START_MONO=$(mono)
as_user() { runuser -u "$RUN_USER" -- "$@"; }
log() { echo "overnight [$(date +%T)] $*"; }

declare -A STATUS
declare -A TOOK
FINISHED=0

run_phase() {  # name, limit_s (the phase function has the same name)
    local name=$1 limit=$2 t0 rc
    log "phase $name: start (limit ${limit}s)"
    t0=$(date +%s)
    # timeout signals the whole process group, so stress-ng and the Python
    # tools stop with the phase.
    timeout --kill-after=60 "$limit" bash -c "$name"
    rc=$?
    TOOK[$name]=$(( $(date +%s) - t0 ))
    if [ $rc -eq 0 ]; then
        STATUS[$name]="ok"
    elif [ $rc -eq 124 ] || [ $rc -eq 137 ]; then
        STATUS[$name]="TIMED OUT (exit $rc)"
    else
        STATUS[$name]="FAILED (exit $rc)"
    fi
    log "phase $name: ${STATUS[$name]} after ${TOOK[$name]}s"
    return $rc
}

ensure_service() {
    systemctl start "$SERVICE" 2>/dev/null || true
}

setup() {
    {
        echo "== commit"; as_user git -C "$REPO" log --oneline -1; as_user git -C "$REPO" status --short
        echo "== system"; uname -a; uptime
        echo "== temperature"; cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null
        echo "== disk"; df -h / /var/lib
        echo "== memory"; free -m
        echo "== tools"; command -v stress-ng python3 || true
        echo "== camera devices"; ls /dev/video* 2>/dev/null || echo "none"
    } > "$OUT/environment.txt" 2>&1
    as_user make > "$OUT/build.txt" 2>&1 || return 10
    as_user make test > "$OUT/test.txt" 2>&1 || TEST_FAILED=1
    make install SERVICE_USER="$RUN_USER" >> "$OUT/build.txt" 2>&1 || return 11
    systemctl restart "$SERVICE" || return 12
    sleep 30
    systemctl is-active --quiet "$SERVICE" || return 13
    [ -z "${TEST_FAILED:-}" ] || return 14
}

kills() {
    ensure_service
    as_user python3 tools/kill_trials.py --trials "$KILL_TRIALS" --out "$OUT/kills.csv" \
        > "$OUT/kills-run.txt" 2>&1
    local rc=$?
    if ! python3 tools/kill_analyze.py "$OUT/kills.csv" "$POSTURE_LOG" > "$OUT/kills.txt" 2>&1; then
        [ $rc -eq 0 ] && rc=1
    fi
    return $rc
}

jitter() {
    systemctl stop "$SERVICE"
    SECS="$BENCH_SECS" BIN=./build/imu_proc OUT="$OUT/jitter" bash tools/jitterbench.sh \
        > "$OUT/jitter.txt" 2>&1
    local rc=$?
    ensure_service
    return $rc
}

resources() {
    systemctl restart "$SERVICE"
    sleep 5
    python3 tools/resmon.py --out "$OUT/resources.csv" --minutes "$RES_MIN" \
        > "$OUT/resources-run.txt" 2>&1
    local rc=$?
    python3 tools/resmon.py --analyze "$OUT/resources.csv" > "$OUT/resources.txt" 2>&1 || rc=1
    return $rc
}

# Phases run in `bash -c` under timeout, so they need these.
export REPO RUN_USER KILL_TRIALS BENCH_SECS RES_MIN SERVICE POSTURE_LOG OUT
export -f log mono as_user ensure_service setup kills jitter resources

section() {  # title, file, [grep pattern]
    echo "## $1"; echo
    if [ -s "$2" ]; then
        echo '```'
        if [ -n "${3:-}" ]; then grep -E "$3" "$2" || cat "$2"; else cat "$2"; fi
        echo '```'
    else
        echo "_No output (\`$(basename "$2")\` missing or empty)._"
    fi
    echo
}

report() {
    [ "$FINISHED" -eq 1 ] && return
    FINISHED=1
    ensure_service
    local end_mono
    end_mono=$(mono)
    {
        echo "# Overnight evaluation run $STAMP"
        echo
        echo "**Live run on the Pi, not replay.** Started $START_ISO, ended $(date --iso-8601=seconds)."
        echo "CLOCK_MONOTONIC $START_MONO to $end_mono. Kill trials: $KILL_TRIALS per process;"
        echo "jitter: ${BENCH_SECS} s per configuration; resources: ${RES_MIN} min."
        echo "Camera devices at start: $(ls /dev/video* 2>/dev/null | tr '\n' ' ' || true)"
        echo
        echo "| Phase | Status | Took (s) |"
        echo "|---|---|---|"
        for p in setup kills jitter resources; do
            echo "| $p | ${STATUS[$p]:-not run} | ${TOOK[$p]:--} |"
        done
        echo
        section "Kill trials (mechanism E)" "$OUT/kills.txt" "^#|per process|detect [0-9]"
        section "Kill-trial runner output" "$OUT/kills-run.txt"
        section "Jitter benchmark (mechanism C)" "$OUT/jitter.txt" "^ +run |^ +[a-z_]+ +[0-9.]+ +[0-9.]+|targets:|^== "
        section "Resources" "$OUT/resources.txt"
        section "Environment" "$OUT/environment.txt"
        echo "Full outputs are in this folder: kills.csv/.txt, jitter/ (CSV per configuration),"
        echo "resources.csv/.txt, build.txt, test.txt, posture-excerpt.log, journal.txt."
    } > "$SUMMARY"
    if [ -r "$POSTURE_LOG" ]; then
        cat "$POSTURE_LOG.1" "$POSTURE_LOG" 2>/dev/null |
            awk -v a="$START_MONO" -v b="$end_mono" '$1 >= a && $1 <= b' > "$OUT/posture-excerpt.log"
    fi
    journalctl -u "$SERVICE" --since "$START_ISO" --no-pager > "$OUT/journal.txt" 2>&1 || true
    chown -R "$RUN_USER": "$OUT"
    log "report: $SUMMARY"
}

trap report EXIT
trap 'log "stopped early"; exit 143' TERM INT

log "results in $OUT"
if run_phase setup 1800; then
    run_phase kills $(( KILL_TRIALS * 3 * 100 + 900 ))
    run_phase jitter $(( BENCH_SECS * 4 + 900 ))
    run_phase resources $(( RES_MIN * 60 + 900 ))
else
    log "setup failed; later phases skipped (see build.txt / test.txt)"
    # A failing unit test alone still lets the measurements run.
    if [ "${STATUS[setup]}" = "FAILED (exit 14)" ]; then
        STATUS[setup]="ok, but make test FAILED (see test.txt)"
        run_phase kills $(( KILL_TRIALS * 3 * 100 + 900 ))
        run_phase jitter $(( BENCH_SECS * 4 + 900 ))
        run_phase resources $(( RES_MIN * 60 + 900 ))
    fi
fi
log "done"
