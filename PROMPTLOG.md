# Prompt log

AI use on posture-coach, as planned in DESIGN.md ("AI-use plan"). Tool: Claude Code (Anthropic), desktop app, working
in this repository under the rules in `CLAUDE.md`.

**Coverage.** This log covers Maeve's Claude Code session `1402ab14` (70 prompts, 2026-10-28 to 2026-12-06). Prompts
are summarized by phase; each entry says what was asked, what Claude produced, and what we checked or changed.
Prompts from other sessions (for example Tiffany's) are not included here.

**Full record.** The complete transcript is kept outside the repository (it contains pasted logs and tool output):
`C:\Users\maeve\Documents\posture-coach-chatlog\` holds the exported session (`session-export-*.zip`) and
`prompts.md`, every prompt with its timestamp.

**Boundaries kept.** Following CLAUDE.md section 1, Claude did not write the student-graded algorithms: the
complementary filter, HSV marker detection, CVA computation and fusion state machine. Where those plug in, Claude
left empty, documented seams (`src/cam_proc/markers.c` at first, `src/imu_proc/imu_filter.c`). The marker detector
(`posture_detect.c`) was written by Tiffany. Everything else listed below is infrastructure Claude wrote to our
specification, which we reviewed, built and tested on the Pi.

**How results were verified.** Claude had no compiler on the development PC, so every build and test result in
`EVALUATION.md` comes from our runs on the Pi (and `make asan` in WSL). Claude's commits were labeled "unverified"
until those runs passed.

---

## 1. Milestone 3 plan: camera half only (2026-10-28, prompts 1-3)

- **Asked:** plan M3 from the design document while the MPU-6050 boards were defective: camera capture only, no frames
  stored to disk, no marker tracking yet, one log file in the repo folder.
- **Claude produced:** the M3 plan; after we chose "cam_proc writes the log directly" and "build on the Pi",
  `cam_proc` (V4L2 mmap capture, ABSENT/retry on unplug), `applog.c` (CRC-framed log with torn-line repair and a size
  cap), frame statistics, unit tests and the Makefile.
- **Checked/changed:** we approved the plan and Tiffany approved the edits to her area. On the Pi, `make asan` failed
  at start-up; prompt 3 asked for an explanation only. Claude identified the cause as the Pi kernel's 39-bit address
  space (ASan wants a fixed address the kernel cannot map), which we confirmed from the kernel config. We then
  adopted the policy in EVALUATION.md: ASan in WSL, valgrind on the Pi.

## 2. Basic IMU process and the power-loss bug (2026-11-05, prompts 4-12)

- **Asked:** a basic `imu_proc` once working sensors arrived: read the MPU-6050, show readings, log as the design
  specifies, nothing the implementation could not yet produce.
- **Claude produced:** a plan (approved), then `mpu6050.c` (I2C burst read, unit conversion with register-map
  references) and `imu_proc` with 5-errors-then-ABSENT and a 1/2/4/5 s retry backoff.
- **Problem found by us:** after cutting the sensor's power, readings came back as all zeros while the log said OK.
  We asked for analysis without implementation (prompt 9). Claude explained that the chip resets to sleep mode and
  ignores the wake-up while starting, and proposed two fixes. We had it implement them one at a time: verify the
  wake-up in `mpu_open` (wait, read back `PWR_MGMT_1`, require non-zero data), then treat all-zero data as a failed
  read. We verified both on the Pi: the disconnect test then passed for data-wire and power-only unplugs.
- **Also asked (prompt 7, no implementation):** options for markerless body tracking if the course allowed it.
  Claude compared pose models for the Pi 4; we did not pivot.

## 3. Roadmap and Step 1: IPC and a minimal hub (2026-11-12, prompts 13-21)

- **Asked:** a plan for the remaining steps of the design, then each step with a plan before any code.
- **Claude produced:** the Step 0-6 roadmap (approved); Step 0 clean-up (DESIGN.md duplicates, our decision to run
  the camera at the driver's frame rate); Step 1: message format `msg.h` (versioned, validated), non-blocking
  `ipc_client`, the `hub` process (epoll, sensor freshness, DEGRADED modes, sole writer of the log), both sensors
  switched to IPC, and tests.
- **Checked/changed:** defaults approved by us and Tiffany (2 s camera staleness, 5 Hz camera data, NO_SENSORS mode,
  NO_MARKERS name, `/run/posture`). We committed locally before pushing and asked Claude to merge Tiffany's purple
  marker change before one combined push.

## 4. Step 2: supervisor, heartbeats and systemd (2026-11-19, prompts 22-33)

- **Asked:** an overview before changes, then the supervisor in four approved parts, committing between parts.
- **Claude produced:** `supervisor` (fork/exec, `signalfd` + `waitpid`, 1-30 s restart backoff reset after 60 s,
  watchdog: 5 s first heartbeat / 3 s silence), heartbeats from all three children, hub's `sup.sock` for supervisor
  events (queued while hub is down), and the systemd unit with `make install`. Claude merged Tiffany's tuned
  marker colors into these commits and pushed once.
- **Checked/changed:** defaults approved (60 s reset, 3 s stop grace, log in `/var/lib/posture`, no-network
  hardening, never give up restarting). Claude wrote the Pi test checklists we followed.

## 5. Testing Steps 1 and 2 on the Pi, and fixes (2026-12-05, prompts 34-56)

- **Asked:** where to run the kill commands, then analysis of each set of logs we pasted, then fixes and records.
- **Problems found in our runs and fixed by Claude:**
  - every `CAM_SUMMARY` was truncated (event bodies limited to 200 bytes); limit raised to 400, message version 3;
  - camera data at 4 Hz instead of 5 Hz while the camera was absent;
  - Ctrl-C and `systemctl stop` lost the stop records; now sensors stop first, then hub;
  - a hub started by hand took over the service's sockets; hub now takes a lock and refuses to start twice;
  - the hub watchdog record was lost in the paused hub's buffer; the supervisor now holds events until hub restarts;
  - `imu_proc`'s console line flooded the systemd journal; now printed only on a terminal.
- **Our mistakes Claude caught from the logs:** the first re-test ran the old binaries (the Pi was on another
  branch), and one hang test read the wrong log while a second hub was running.
- **Recorded:** all results in EVALUATION.md (Step 1 and Step 2 sections), with what was not measured stated.

## 6. Step 3: SCHED_FIFO sampler and the jitter benchmark (2026-12-05 to 06, prompts 57-64)

- **Asked:** keep RT priority 80 as in the design and record it in CLAUDE.md; plan SCHED_FIFO, then build it.
- **Claude produced:** the CLAUDE.md/DESIGN.md decision; a plan with timing definitions (approved: deadline miss =
  slot lost by being 10 ms late, no CPU pinning, stress-ng-only load while the camera is unplugged, benchmark under
  sudo); then the sampler thread at SCHED_FIFO 80 with a lock-free ring, timing statistics, an empty filter seam,
  benchmark mode, `tools/jitter_stats.py` and `make jitterbench`.
- **Checked/changed:** the Pi build stopped on a `-Werror` warning in Claude's new ring test; Claude fixed the test.
  Our 60 s quick benchmark showed SCHED_FIFO meeting all three targets under load and the default scheduler none;
  recorded in EVALUATION.md as a pipeline check, not the 30-minute evaluation run.

## 7. Logistics (2026-12-06, prompts 65-70)

- Where the benchmark results are (ignored by git, copied with `scp`), why the run should stay 30 minutes per
  configuration (the 0.01 % miss target needs about 180,000 slots), and what can be done before the full run.
- This prompt log and the transcript copy outside the repository.
