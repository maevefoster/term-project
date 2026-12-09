#!/bin/bash
# 48-hour soak runner for posture-coach (Pi, live sensors), and its short
# rehearsal. Evaluation support only: it starts nothing new in the product,
# it watches the installed service and injects the planned faults.
#
#   make soak         48 h, detached (systemd-run as root, survives logout).
#                     Follow: journalctl -u posture-soak -f
#                     Stop early: sudo systemctl stop posture-soak (report still written)
#   make soakcheck    about 20 min in the foreground: the same steps, shorter;
#                     a rehearsal only, never evidence for the 48 h soak.
#
# Steps:
#   setup     build and make test as RUN_USER, make install, restart the service,
#             record commit, system, whether the service is enabled at boot
#   live      refuse to start unless hub's status shows the IMU ok and a camera
#             present (the soak must use live sensors, CLAUDE.md section 5)
#   watch     tools/resmon.py every minute for the whole run (CPU, RSS, temperature);
#             a progress line in the journal every hour
#   faults    at each minute in FAULT_MIN: one kill -9 each of imu_proc, cam_proc
#             and hub (tools/kill_trials.py --trials 1), as RUN_USER
#   unplugs   done by hand during the soak, 10 minutes per sensor; mark them with
#               python3 tools/soak_report.py --mark "imu unplug"   (and "imu replug",
#               "cam unplug", "cam replug")
#   report    soak-summary.md: tools/soak_report.py checks (deaths, faults, unplugs,
#             hourly records), kill-trial times, resources; log excerpt and journal
# The service is left running at the end. Exit status: 0 when every check is met.
set -uo pipefail

REPO=${REPO:-$(pwd)}
RUN_USER=${RUN_USER:-${SUDO_USER:-}}
MODE=${MODE:-soak}                        # soak | check
if [ "$MODE" = check ]; then
    SOAK_MIN=${SOAK_MIN:-20}
    FAULT_MIN=${FAULT_MIN:-2}
else
    SOAK_MIN=${SOAK_MIN:-2880}            # 48 h
    FAULT_MIN=${FAULT_MIN:-"120 1440 2400"}   # hours 2, 24 and 40 (team plan, 2026-12-07)
fi
SERVICE=posture-supervisor
POSTURE_LOG=/var/lib/posture/posture.log
STATUS_FILE=/run/posture/status
MARKS="$REPO/bench/soak-marks.txt"

if [ "$(id -u)" -ne 0 ]; then
    echo "soak: run as root (make soak / make soakcheck do this)" >&2
    exit 2
fi
if [ -z "$RUN_USER" ] || [ "$RUN_USER" = root ]; then
    echo "soak: set RUN_USER to the service user (not root)" >&2
    exit 2
fi
cd "$REPO" || exit 2

STAMP=$(date +%Y%m%d-%H%M%S)
OUT="$REPO/bench/$MODE-$STAMP"
mkdir -p "$OUT" && chown "$RUN_USER": "$REPO/bench" "$OUT" || exit 2
SUMMARY="$OUT/soak-summary.md"
mono() { python3 -c 'import time; print(f"{time.monotonic():.3f}")'; }
as_user() { runuser -u "$RUN_USER" -- "$@"; }
log() { echo "soak [$(date +%T)] $*"; }
START_ISO=$(date --iso-8601=seconds)
START_UTC=$(date -u +%Y-%m-%dT%H:%M:%S)   # with the monotonic window: this boot's records only
START_MONO=""
SETUP_STATUS="not run"
LIVE_STATUS="not run"
RES_PID=""
NR_START=""
FAULTS_DONE=0
FINISHED=0
RC=1

setup() {
    {
        echo "== mode $MODE: ${SOAK_MIN} min, faults at minute(s) $FAULT_MIN"
        echo "== commit"; as_user git -C "$REPO" log --oneline -1; as_user git -C "$REPO" status --short
        echo "== system"; uname -a; uptime
        echo "== service enabled at boot: $(systemctl is-enabled "$SERVICE" 2>&1)"
        echo "== temperature"; cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null
        echo "== disk"; df -h / /var/lib
        echo "== memory"; free -m
        echo "== camera devices"; ls /dev/video* 2>/dev/null || echo "none"
        echo "== i2c"; ls /dev/i2c-* 2>/dev/null || echo "none"
    } > "$OUT/environment.txt" 2>&1
    as_user make > "$OUT/build.txt" 2>&1 || { SETUP_STATUS="FAILED: make (build.txt)"; return 1; }
    as_user make test > "$OUT/test.txt" 2>&1 || { SETUP_STATUS="FAILED: make test (test.txt)"; return 1; }
    make install SERVICE_USER="$RUN_USER" >> "$OUT/build.txt" 2>&1 ||
        { SETUP_STATUS="FAILED: make install"; return 1; }
    systemctl restart "$SERVICE" || { SETUP_STATUS="FAILED: service restart"; return 1; }
    SETUP_STATUS="ok"
}

# hub rewrites the status file every second; the soak needs the IMU ok and a
# camera that is present (markers may come and go).
live_check() {
    local deadline=$(( $(date +%s) + 90 )) imu cam
    while [ "$(date +%s)" -lt "$deadline" ]; do
        imu=$(sed -n 's/^imu=//p' "$STATUS_FILE" 2>/dev/null)
        cam=$(sed -n 's/^cam=//p' "$STATUS_FILE" 2>/dev/null)
        case "$cam" in ok|NO_MARKERS|no_cva) cam_ok=1 ;; *) cam_ok=0 ;; esac
        if [ "$imu" = ok ] && [ "$cam_ok" = 1 ]; then
            LIVE_STATUS="ok (imu=$imu cam=$cam)"
            return 0
        fi
        sleep 2
    done
    LIVE_STATUS="FAILED: imu=${imu:-?} cam=${cam:-?} after 90 s (plug in both sensors; live only)"
    return 1
}

elapsed_min() { python3 -c "import time; print(int((time.monotonic() - $START_MONO) // 60))"; }

watch_and_inject() {
    as_user python3 tools/resmon.py --out "$OUT/resources.csv" --minutes "$SOAK_MIN" \
        > "$OUT/resources-run.txt" 2>&1 &
    RES_PID=$!
    local n=0 last_hour=0 m h
    for m in $FAULT_MIN; do
        while [ "$(elapsed_min)" -lt "$m" ]; do
            sleep 30
            h=$(( $(elapsed_min) / 60 ))
            if [ "$h" -gt "$last_hour" ]; then
                last_hour=$h
                log "hour $h of $(( SOAK_MIN / 60 )): service $(systemctl is-active "$SERVICE")"
            fi
        done
        n=$(( n + 1 ))
        log "fault round $n at minute $m: one kill -9 each of imu_proc, cam_proc, hub"
        as_user python3 tools/kill_trials.py --trials 1 --out "$OUT/kills-$n.csv" \
            > "$OUT/kills-$n-run.txt" 2>&1 || log "fault round $n: kill_trials exit $? (see kills-$n-run.txt)"
        FAULTS_DONE=$n
    done
    while [ "$(elapsed_min)" -lt "$SOAK_MIN" ]; do
        sleep 30
        h=$(( $(elapsed_min) / 60 ))
        if [ "$h" -gt "$last_hour" ]; then
            last_hour=$h
            log "hour $h of $(( SOAK_MIN / 60 )): service $(systemctl is-active "$SERVICE")"
        fi
    done
    wait "$RES_PID" 2>/dev/null
    RES_PID=""
}

section() {  # title, file
    echo "## $1"; echo
    if [ -s "$2" ]; then echo '```'; cat "$2"; echo '```'; else echo "_No output (\`$(basename "$2")\`)._"; fi
    echo
}

report() {
    [ "$FINISHED" -eq 1 ] && return
    FINISHED=1
    [ -n "$RES_PID" ] && kill "$RES_PID" 2>/dev/null
    systemctl start "$SERVICE" 2>/dev/null || true
    local end_mono end_utc nr_end sup_restarts=0 kills=() checks_rc=1 f
    end_mono=$(mono)
    end_utc=$(date -u +%Y-%m-%dT%H:%M:%S)
    nr_end=$(systemctl show -p NRestarts --value "$SERVICE" 2>/dev/null)
    if [ -n "$NR_START" ] && [ -n "$nr_end" ]; then sup_restarts=$(( nr_end - NR_START )); fi
    if [ -n "$START_MONO" ]; then
        # Both windows: CLOCK_MONOTONIC restarts at each boot while posture.log
        # keeps earlier boots, so the UTC window drops records from before a
        # reboot (the 2026-12-09 soak report counted them; EVALUATION.md).
        cat "$POSTURE_LOG.1" "$POSTURE_LOG" 2>/dev/null |
            awk -v a="$START_MONO" -v b="$end_mono" -v su="$START_UTC" -v eu="$end_utc" \
                '$1 >= a - 5 && $1 <= b + 5 && substr($2, 1, 19) >= su && substr($2, 1, 19) <= eu' \
                > "$OUT/posture-excerpt.log"
        for f in "$OUT"/kills-[0-9]*.csv; do [ -e "$f" ] && kills+=("$f"); done
        local req=(--require-faults)
        [ "$MODE" = soak ] && req+=(--require-unplugs)
        python3 tools/soak_report.py --log "$OUT/posture-excerpt.log" --start "$START_MONO" \
            --end "$end_mono" --start-utc "$START_UTC" --end-utc "$end_utc" \
            --kills "${kills[@]}" --marks "$MARKS" --sup-restarts "$sup_restarts" \
            "${req[@]}" > "$OUT/checks.md" 2>&1
        checks_rc=$?
        for f in "${kills[@]}"; do
            echo "== $(basename "$f")"
            python3 tools/kill_analyze.py "$f" "$OUT/posture-excerpt.log" 2>&1   # this run's records only
        done > "$OUT/kills.txt"
        [ -s "$OUT/resources.csv" ] &&
            python3 tools/resmon.py --analyze "$OUT/resources.csv" > "$OUT/resources.txt" 2>&1
        [ -s "$MARKS" ] && awk -v su="$START_UTC" -v eu="$end_utc" \
            'substr($1, 1, 19) >= su && substr($1, 1, 19) <= eu' "$MARKS" > "$OUT/marks.txt"
    fi
    journalctl -u "$SERVICE" --since "$START_ISO" --no-pager > "$OUT/journal.txt" 2>&1 || true
    local verdict="ok: every check met"
    [ "$checks_rc" -eq 0 ] || verdict="NOT MET: see the checks below"
    [ "$SETUP_STATUS" = ok ] && [ "${LIVE_STATUS%% *}" = ok ] || verdict="NOT RUN: setup or live-sensor check failed"
    {
        if [ "$MODE" = check ]; then
            echo "# Soak rehearsal (make soakcheck) $STAMP: not evidence for the 48-hour soak"
        else
            echo "# 48-hour soak $STAMP"
        fi
        echo
        echo "**Live run on the Pi, live sensors, not replay.** Started $START_ISO, ended $(date --iso-8601=seconds)."
        echo "CLOCK_MONOTONIC ${START_MONO:-?} to $end_mono; planned ${SOAK_MIN} min; fault rounds done:"
        echo "$FAULTS_DONE (planned at minute(s) $FAULT_MIN); systemd restarts of the supervisor: $sup_restarts."
        echo
        echo "| Step | Status |"
        echo "|---|---|"
        echo "| setup | $SETUP_STATUS |"
        echo "| live sensors | $LIVE_STATUS |"
        echo "| result | $verdict |"
        echo
        if [ -s "$OUT/checks.md" ]; then echo "## Checks"; echo; cat "$OUT/checks.md"; echo; fi
        section "Kill-trial analysis (injected faults)" "$OUT/kills.txt"
        section "Resources" "$OUT/resources.txt"
        section "Unplug/replug marks" "$OUT/marks.txt"
        section "Environment" "$OUT/environment.txt"
        echo "Full outputs in this folder: posture-excerpt.log, journal.txt, resources.csv, kills-*.csv,"
        echo "build.txt, test.txt."
    } > "$SUMMARY"
    chown -R "$RUN_USER": "$OUT"
    [ "$verdict" = "ok: every check met" ] && RC=0
    log "report: $SUMMARY ($verdict)"
}

trap 'report; exit $RC' EXIT
trap 'log "stopped early"; exit 143' TERM INT HUP   # HUP: the ssh session dropped (soakcheck)

log "mode $MODE, ${SOAK_MIN} min, faults at minute(s) $FAULT_MIN; results in $OUT"
setup || { log "setup: $SETUP_STATUS"; exit 1; }
log "setup ok; waiting for live sensors"
live_check || { log "live sensors: $LIVE_STATUS"; exit 1; }
START_MONO=$(mono)
NR_START=$(systemctl show -p NRestarts --value "$SERVICE" 2>/dev/null)
log "live sensors $LIVE_STATUS; soak window starts at CLOCK_MONOTONIC $START_MONO"
[ "$MODE" = soak ] && log "unplug each sensor for 10 min at some point; mark it with: python3 tools/soak_report.py --mark \"imu unplug\""
watch_and_inject
log "soak window done"
