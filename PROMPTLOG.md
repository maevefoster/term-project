# Prompt log

**Submitted prompt logs (6-10 annotated episodes each):** [PROMPTLOG_MAEVE.md](PROMPTLOG_MAEVE.md) and
[PROMPTLOG_TIFFANY.md](PROMPTLOG_TIFFANY.md). Reflection: [REFLECTION.md](REFLECTION.md). Raw transcripts:
`transcripts/`. This file is the full running log of Maeve's session that those episodes were drawn from.

AI use on posture-coach, as planned in DESIGN.md ("AI-use plan"). Tool: Claude Code (Anthropic), desktop app, working
in this repository under the rules in `CLAUDE.md`.

**Coverage.** This log covers Maeve's Claude Code session `1402ab14` (2026-10-28 to 2026-12-09). Prompts
are summarized by phase; each entry says what was asked, what Claude produced, and what we checked or changed.
Prompts from other sessions (for example Tiffany's) are not included here.

**Full record.** The raw transcript is in `transcripts/` (see its README).

**Boundaries.** Until 2026-12-06, following CLAUDE.md section 1 as then written, Claude did not write the posture
algorithms: the complementary filter, HSV marker detection, CVA computation and fusion state machine. It left empty,
documented seams (`src/cam_proc/markers.c` at first, `src/imu_proc/imu_filter.c`). The marker detector
(`posture_detect.c`) was written by Tiffany. On 2026-12-06 we corrected that rule (it was our misreading of the
course rules; section 13 below): from then on Claude generated the filter and the fusion state machine at Maeve's
request, as recorded in sections 13-14. Everything else is infrastructure Claude wrote to our specification, which
we reviewed, built and tested on the Pi.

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

## 8. Kill-trial tooling (2026-12-06, prompts 71-74)

- **Asked:** commit and push the prompt log; then build the kill-trial script for mechanism E while the long tests
  wait, with a plan first.
- **Claude produced:** `tools/kill_trials.py` (kills only children of the running supervisor, random 65-95 s gaps,
  waits until the target has run 61 s so the restart backoff has reset, records monotonic kill times to CSV),
  `tools/kill_analyze.py` (detection and recovery times from the CRC-checked hub log, 9/10 pass rule, self-test) and
  `make killtrials`.
- **Checked/changed:** plan approved; committed locally. Not yet run on the Pi.

## 9. Unattended overnight evaluation run (2026-12-06, prompts 75-77)

- **Asked:** one larger script that runs all the long tests overnight with no one present, so results are ready at
  the next work session.
- **Claude produced:** `tools/overnight.sh` (setup, kill trials, jitter benchmark, resource monitoring and a summary
  report, each phase under its own time limit, the service restarted at the end even on failure),
  `tools/resmon.py` (per-process CPU% and RSS each minute plus temperature, with self-test) and `make overnight`,
  which starts it as a transient systemd unit so it survives logging out.
- **Checked/changed:** plan approved; committed locally. Not yet run on the Pi.

## 10. Hub periodic checks (2026-12-06, prompts 78-80)

- **Asked:** a plan for hub's periodic checks, then build it.
- **Claude produced:** `src/hub/hub_checks.c` with unit tests: hourly disk check (below 10 % free removes the
  rotated log and suspends optional summaries, resuming at 15 %), SoC temperature above 80 °C and throttling flags
  logged only, and an hourly `HEALTH` record from hub and from the supervisor.
- **Checked/changed:** thresholds from the design; the 15 % resume level was our decision. Committed locally;
  not yet built on the Pi.

## 11. Filter workbench (2026-12-06, prompts 81-85)

- **Asked:** a workbench for developing the complementary filter (buzzer work deferred to the next day).
- **Claude produced:** `imu_proc --record` (raw samples with measured timestamps and typed labels to CSV, never
  the production log), `imu_replay.c` and `build/filter_replay`, which feed a recording through the filter seam and
  write the output marked as replay, `make replay`, three synthetic fixtures (labeled SYNTHETIC) and a replay test.
  Claude did not write the filter itself; the seam in `imu_filter.c` stays empty for Maeve.
- **Checked/changed:** plan approved; committed and pushed. A "cannot lock ref" push error was our own push from
  GitHub Desktop at the same moment; Claude confirmed the remote already matched.

## 12. Remaining design elements and two gap fixes (2026-12-06, prompts 86-90)

- **Asked:** a list of the design elements still to implement, split into before and after the overnight test;
  then plans for two gaps it found.
- **Claude produced:** the list (filter, fusion and calibration, buzzer, posture summaries, hub replay harness,
  `posturectl`, `make soakcheck`, open decisions, final documents); then `cam_proc` lowering itself to nice 5 so it
  cannot compete with the sampler, and hub syncing the log to disk every 10 s and immediately after important
  records (mode changes, disk and thermal warnings, restarts), with a sync-failure count in `HEALTH` and a unit test.
- **Checked/changed:** plans approved; committed locally, not yet built on the Pi. Prompt 90 asked for this update
  to the log.

## 13. Overnight run, posture settings, and the generated filter and fusion (2026-12-06, prompts 91 onward)

- **Overnight evaluation:** two short trials (the first exposed a results-folder permission bug in Claude's script,
  fixed), then the full unattended run. Claude recorded the results in EVALUATION.md, including the open
  observations (slower idle I2C reads, `throttled=unknown`).
- **Posture settings:** at our request Claude built a settings file (`posture.conf`) with validation and live reload,
  so thresholds can be changed on the running Pi, plus offline replay and scoring tools (`fusion_replay`,
  `posture_eval.py`, `imu_segments.py`).
- **Change of rule:** Claude first declined to write the complementary filter and fusion state machine, citing
  CLAUDE.md. We told it the handwritten-code reading was a misconception: generated code is allowed as long as we
  understand it and can change it by hand. CLAUDE.md and DESIGN.md were updated (Tiffany to confirm for her HSV/CVA
  code); the buzzer was deferred in favor of a console display.
- **Claude generated, after an approved plan:** the complementary filter (`src/imu_proc/imu_filter.c`: gyro bias
  measurement and refresh, accelerometer tilt from configurable axes, blend with time constant `filter_tau_s`,
  acceleration rejection), the fusion state machine (`src/hub/fusion.c`: calibration and its saved baseline, dead
  band, dwell, pitch-AND-CVA rule, single-sensor rules, AWAY, IMU re-zero), `motion_dps` in `IMU_DATA` (message
  version 4), hub's status file and `tools/posture_watch.py`, and unit tests for both algorithms. Every threshold is
  a named setting; the angle thresholds are provisional until our Phase C measurements.
- **Checked by us:** bench recordings A1 (still: gyro bias and noise) and A2 (hand-held tilts) on the Pi; the new code
  was not yet built or run on the Pi when this entry was written.

## 14. Combining the IMU and camera (2026-12-07)

- **Asked:** "work on combining the imu and camera". Both of us approved the plan and chose the open values together
  (AskUserQuestion, both in the room): `fusion_rule` as a setting with default `and`; camera gate 3 s acquire / 10 s
  lost; CVA 12 on / 8 off, camera-only the same with a 5 s dwell; `min_cva_confidence` left unset until session F1.
- **Claude generated (at Maeve's request, fusion owner):** the `fusion_rule` setting (new choice-type setting in
  `posture_params`), the OR branch in `fusion.c`, the hub camera gate (`src/hub/cam_gate.c`), the `SIGUSR2` hub
  trace (`src/hub/hub_trace.c`, numbers only, 32 MiB cap), `posture_cue.py --trace`, `fusion_replay --trace
  --sensors`, unit tests for each, and the DESIGN.md / posture.conf entries.
- **Checked/changed:** written on a PC without a compiler; not yet built or tested on the Pi when this entry was
  written. The cam-only comment in posture.conf was corrected to say the 12 deg margin did not carry over to mae1.
- **Asked (same day):** show Tiffany's camera viewer while F1 runs. Claude pointed out that `cam_debug` and
  `cam_proc` can't share the camera; we chose "viewer before, numbers during". Claude added `posture_cue.py
  --camcheck` (stops the service, opens `build/cam_debug`, restarts the service and waits for a new hub) and a live
  camera line under the cues, with self-tests. Not yet run on the Pi.
- **Asked (same day, after scoring F1):** F1 missed the 85 % detection target in every configuration. Claude traced
  the main cause to camera gaps (each tick used only the latest camera message) and proposed a camera hold; Maeve
  approved. Claude generated `cam_hold_s` and `cam_gate_reading()` (hub and `fusion_replay`), the camera-only
  timer pause in `fusion.c`, the `--camcheck` wait for a valid pitch, and tests. Not yet built on the Pi.
- **Decided (same day, after the F1 rescore):** we chose `fusion_rule = or` with pitch 7/4 (a deviation from the M2
  AND gate). Claude set them in `deploy/posture.conf` and recorded the decision and evidence in DESIGN.md item 8.
- **F2 (same day):** second sitter, scored by REPLAY; we kept 7/4 and 12/8 (no sweep). Claude recorded the results, the decision and the per-hold analysis in
  EVALUATION.md.

## 15. 48-hour soak and the report fix (2026-12-09)

- **Soak:** Claude recomputed the soak checks from the run's own records after finding that `soak_report.py`
  mixed in records from before a reboot, and wrote the results (including the missed supervisor RSS check) into
  EVALUATION.md.
- **Asked:** "Yes, fix it." Claude added a UTC window to `soak_report.py` (records and marks) and `soak.sh`
  (excerpt, report, kill analysis, marks), with a self-test of records from an earlier boot. Not yet run on the
  Pi when written.
- **Asked (same day):** bring the AI-use deliverables up to the course requirements (6-10 annotated episodes with a
  revised plan, a rejected diff, a hardware debugging loop and a partner review; a one-page REFLECTION.md; raw
  transcripts), with Maeve's episodes in `PROMPTLOG_MAEVE.md`. Claude drafted `PROMPTLOG_MAEVE.md` (8 episodes,
  each citing transcript lines) and `REFLECTION.md` from the transcript, both marked for our review, added the
  transcript to `transcripts/maeve/` with only the email address removed (our choice, as the repository is
  public), and corrected this file's outdated "Boundaries" paragraph.
- **Asked (same day):** a README that takes a TA from a clean Pi to the running system. Claude wrote `README.md`
  from the repository (Makefile install, systemd unit, settings, docs/RECORDING.md) and the wiring diagram Maeve
  supplied (VCC pin 1, SDA pin 3, SCL pin 5, GND pin 6). Not yet followed end to end on a fresh SD card.
