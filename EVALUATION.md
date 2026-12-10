# Evaluation

## Summary against the CLAUDE.md section 5 targets (as of 2026-12-09)

One row per required evaluation. Every number is copied from the section named in the last column; read that section for the method, the definitions and the limits. **Live** means live sensors; **REPLAY** means a recorded session played back through the code. Misses are listed as misses.

| Evaluation | Target | Result | Verdict | Section |
|---|---|---|---|---|
| C: IMU jitter, 30 min per configuration | FIFO under load: p99 jitter <= 1 ms, no gap > 20 ms, misses < 0.01 % | FIFO 80 under load: p99 jitter 0.170 ms, max interval 10.519 ms, 0 gaps, 0 missed. Default scheduler under load: p99 2.284 ms, 2 gaps (worst 20.3 ms), 13398 wake-ups > 1 ms late. Idle: both met. Camera not running (stress-ng only) | met, with a deviation (no camera load) | "Overnight evaluation run", Mechanism C |
| E: `kill -9` recovery, 10 trials per process | detect <= 3 s, recover <= 5 s in >= 9/10 | hub, cam_proc, imu_proc each 10/10; detection max 0.340 s, recovery max 2.084 s. Three more rounds (9/9) during the soak | met | "Overnight evaluation run", Mechanism E; "48-hour soak" |
| E: sensor unplug for 10 min | DEGRADED <= 5 s, no restart storm, recovery <= 10 s | IMU (683 s): absent 1.60 s after the mark, back 5.50 s, 0 restarts. Camera (625 s): absent 1.26 s, back 2.43 s, 0 restarts. Caveat: nobody was in view, so the camera's OK to DEGRADED change was not exercised | met, with that caveat | "48-hour soak" |
| Posture accuracy (IMU, camera, fused) | fused false positives < 5 %, detection >= 85 %, better than either sensor alone | REPLAY, fused OR 7/4: F1 detection 70.2 %, false positives 0.8 %; F2 detection 80.8 %, false positives 0.0 %. IMU only: F1 57.9 %, F2 80.5 %. Camera only: F1 56.6 %, F2 78.1 %. IMU-only C3: 96.0 % and 0.0 % (live recording, scored by replay, one subject). Camera-only margin sessions at 12 degrees: see the natural3 and mae1 sections | detection **missed** on both fused sessions; false positives met; better than either alone met by OR (F2 by a small margin) | "F1", "F2", "Phase C session C3", "natural3", "mae1" |
| Alert latency | alert <= 5 s after the qualifying check | REPLAY of F1 and F2 (alert = change to SLOUCH): first bad tick -> SLOUCH 4.00 s in all 14 measured holds (the dwell); cue -> SLOUCH median 7.00 s (F1) and 7.08 s (F2), 1 of 15 within 5 s. Not measured live | depends on the start timestamp, an open team decision (DESIGN.md known issue 5) | "Alert latency from the F1 and F2 traces" |
| Resources | no RSS growth > 5 % after 2 hours, temperature < 80 C | 3-hour run: supervisor 4.72 %, cam_proc 2.72 %, others 0.00 %, max 74.0 C. 48-hour soak: supervisor **5.28 % (not met)**, cam_proc 2.93 %, hub and imu_proc 0.00 %, max 52.6 C | RSS **not met** (supervisor, by resmon's definition); temperature met | "Resources: 3 hours", "48-hour soak" |
| 48-hour soak | 48 consecutive hours, live sensors, hourly records, at least one injected fault, no unhandled death | 48.00 h live; 0 unhandled deaths, 0 supervisor restarts; 9 injected kills and two 10-minute unplugs; hourly `HEALTH` from every process; regenerated report: all checks met. `throttled` stayed unknown | met | "48-hour soak" |

Other evidence in this file, not part of the matrix above:
- **Camera marker detection:** live color checks (2026-11-05, 2026-11-19), the two-purple-tag detector review (synthetic frames), four-posture CVA recordings, and the color range across three lighting conditions.
- **Process and IPC checks:** Step 1 (hub and IPC), Step 2 (supervisor and systemd), the 60 s jitter check, the soak rehearsals.
- **Posture decision data:** Phase B (mount and axes), Phase C session C1, and the GOOD/BAD margin and dwell sessions (natural3, mae1, other margins, re-scored without drink).
- **Tooling and settings these results fed:** the 12 degree camera margin, `fusion_rule = or` with pitch 7/4, `cam_hold_s = 2`. The decisions are in `DESIGN.md` item 8.

Open items across the whole file: a live alert latency measurement and the team's choice of its start timestamp (the replay numbers are in "Alert latency from the F1 and F2 traces"); the combined camera and IMU session `natural4` (not recorded); `cva_off_deg` 8 and the camera-only DEGRADED values (starting values, not measured); jitter with the camera running; AWAY (off); the camera's OK to DEGRADED path under an unplug; the throttle flag; a decision on which baseline the supervisor RSS target means; natural-work false positives (Phase D). The raw files (`bench/`, `rec/`) are ignored by git and live on the Pi and on Maeve's computer, not in this repository; the exception is the 48-hour soak run, copied to `docs/logs/soak-2026-12-07/`.

## Limitations (as of 2026-12-09)

What the results above can and cannot support. Each point is taken from the section named.

**Posture accuracy**
- *Few people and sessions.* The two team members are the only subjects. The fused results come from two scripted sessions, one sitter each (F1 and F2, about 14 minutes each). The IMU-only sessions C1 and C3 have one subject; the camera-only margin sessions natural3 and mae1 have one person each. Nobody outside the team was tested.
- *Thresholds chosen on the scored data.* Pitch 7/4 was chosen on C1, so C3 is the only IMU session it was not tuned on. `fusion_rule = or` and the fused pitch 7/4 were chosen from F1 and then scored on F1, so F1's fused numbers are optimistic; F2 was recorded after that choice. The 12 degree camera margin was chosen from natural3 and scored on natural3 and mae1. Dropping the drink holds was decided after seeing the results ("natural3 and mae1 re-scored without the drink holds").
- *Scripted, not natural work.* All scored sessions are cued 30 s holds of chosen postures. Natural-work false positives (Phase D) were not measured, so the false-positive rates apply to the scripted GOOD holds only.
- *Replay scoring.* F1, F2, C1 and C3 were recorded live and scored by REPLAY through `fusion.c` and `cam_gate.c`, not by the hub running live. The live hub's decisions were not scored against labels.
- *One setup.* Other rooms were not tested; one camera placement (about 2 ft, lens at neck level, one side), one neck mount for the IMU. The cable kept the sitter partly in view in the F1 "away" holds. Marker color was checked in three lighting conditions, but the posture sessions used only the usual lighting. Camera distance range was not tested.
- *Session problems inside the numbers.* F1 calibrated late (50 of its 302 SLOUCH seconds were before calibration, scored as UNKNOWN) and its upright pitch drifted 5.1-15.7 deg. These are counted in the reported rates, not removed.
- *Small denominators.* About 240-300 scored seconds per class per fused session, in 30 s holds, so one hold moves a rate by several percent. Seconds within a hold are not independent.

**Alert latency**
- Measured only by REPLAY on F1 and F2 (14 timed holds); it excludes the time to write the `POSTURE` record on the Pi. The start timestamp is an open team decision, and the two choices give opposite verdicts. The buzzer is deferred, so no physical alert was timed.

**Mechanism C (jitter)**
- The load was `stress-ng` only; the camera was not running, which the design asks for. One 30-minute run per configuration (with 3/3 short trials), on one Pi. The I2C read time changed between nights (about 1.6 ms vs 3.98 ms) and the cause was not found.

**Mechanism E, unplug and soak**
- Kill trials: 10 per process in the overnight run, plus 3 per process in the soak, all on one Pi.
- The 10-minute camera unplug in the soak happened with nobody in view, so the camera's OK to DEGRADED change under an unplug was not exercised. Each sensor was unplugged once for 10 minutes.
- Most of the 48-hour soak had nobody seated (12 posture changes), so it shows the processes stay up, not that coaching works for 48 hours.
- No power-cut test is recorded in this file; the soak had no torn-line repair to exercise the recovery path. The hub's throttle flag read `unknown` throughout, so throttling is not ruled out (maximum temperature was 74.0 C in the 3-hour run and 52.6 C in the soak).

**Resources**
- The RSS verdict depends on the baseline: resmon uses the mean of the first window (supervisor 5.28 %, not met). Which baseline the target means is still a team decision.

**Not tested at all:** AWAY (turned off), `cva_off_deg` and the camera-only DEGRADED values (starting values), the camera plus IMU session `natural4`, and a live alert latency measurement.

**Raw evidence:** the CSVs, traces and soak logs are in `bench/` and `rec/`, which git ignores. They are on the Pi and on the team's computers, not in this repository, except the 48-hour soak run (`docs/logs/soak-2026-12-07/`).

Several sections below were written earlier and end with a "Not done" or "Not covered" list. Those lists are kept as written; a line in italics after each one points to where an item was done later.

## Memory and undefined-behavior checking: where each check runs

*Note (2026-12-09): this table is the 2026-11-05 state. Later `make`, `make test` and `make asan` results are reported per commit in the sections below (for example the F1 rescore at 75eb90c). No run at the final commit is recorded here yet.*

CLAUDE.md section 7 lists `make asan` as part of "done". AddressSanitizer
cannot start on our Raspberry Pi, so the checks are split across two machines.
Each result below is labeled with where it was run.

| Check | Machine | Result |
|---|---|---|
| `make`, `make test` | Raspberry Pi 4 (`goober-pi`) | `test_applog`, `test_frame_stats` and `test_posture_detect` all print "all checks passed" |
| `make asan` (ASan + UBSan) | PC, WSL | Built and all 3 tests passed, no sanitizer reports. Run when posture_detect was integrated (commit 71c1225). |
| `make asan` | Raspberry Pi 4 | **Could not run** (see below). Not a pass. |
| `make memcheck` (valgrind 3.24.0) | Raspberry Pi 4 | Ran all 3 tests; the output showed "ERROR SUMMARY: 0 errors" and no leaks for the tests visible in the captured output. |

### Why ASan does not run on the Pi

The ASan runtime aborts at startup, before any test code runs (it fails in
`test_applog`, which is unchanged by the posture_detect work):

    AddressSanitizer: CHECK failed: sanitizer_allocator_primary64.h:131 ...
    (0x500000000000, ...)

The Pi kernel (`6.18.50+rpt-rpi-v8`, aarch64, GCC 14.2.0 Debian 14.2.0-19) is
built with `CONFIG_ARM64_VA_BITS_39=y` and 4 KB pages (confirmed from
`/proc/config.gz` and `/boot/config-$(uname -r)`). A 39-bit address space tops
out at about `0x8000000000`; ASan tried to reserve memory at `0x500000000000`.
This is an environment limit, not a defect in our code.

### Policy

- Run `make asan` on the PC (WSL or any Linux machine with a 48-bit address
  space) before committing. Report it as run there.
- Run `make test` and `make memcheck` on the Pi. Valgrind covers memory errors
  and leaks there but is not a substitute for UBSan; UBSan results come from
  the PC run only.
- Never report `make asan` as passing on the Pi. A bare "`make asan` passed"
  without a machine name is not acceptable in the report.
- Still not run on the Pi: `make memcheck-cam` (live camera under valgrind).

## Live color-detection check with tools/cam_debug (2026-11-05)

**Live run on the Pi, not replay.** Raw output: `docs/logs/camdebug_2026-11-05_pi.txt`
(numbers only; no frames or images saved). Tool: `tools/cam_debug.c` on branch
`camdebug-wip`, commit b09bbf4. Default detector ranges, not changed.

**Question:** do the detector's HSV ranges catch the sticker colors on the live camera picture?

**Setup:** `/dev/video0`, 320x240 YUYV (driver reported tpf=1/30). Hand-held Wii
remotes (green, blue) stood in for stickers. A blue poster was also in view.
Lighting not measured. Clicks were only on pixels of the target colors.

**Result: the color ranges catch the target colors; the marker is not accepted yet.**

| Item | Observed | Detector limit |
|---|---|---|
| Green remote clicks: H / S / V | 154-160 / 0.94-1.00 / 0.25-0.27 | 90-165 / >= 0.50 / >= 0.25 |
| Blue remote clicks accepted: H / S / V | 204-210 / 0.50-1.00 / 0.30-0.57 | 200-255 / >= 0.50 / >= 0.20 |
| Blue remote clicks rejected: H / S / V | 215-229 / 0.38-0.47 / 0.38-0.46 | rejected for S < 0.50 |
| EAR `raw` pixels per second | 34-159 | min_pixels = 12 |
| C7 `raw` pixels per second | 95-612 | min_pixels = 12 |
| EAR blob spread `sig` (px) | 57.0-172.4 | max_sigma_px = 12 |
| C7 blob spread `sig` (px) | 47.0-111.8 | max_sigma_px = 12 |
| `found` | 0 on every status line, both colors | |
| Status | NO_USER, CVA=-1.0 throughout | |

The green clicks sit on the V >= 0.25 limit, so accept/reject flips at V=0.25.
The same blue spot read S=0.78 and later S=0.40, so saturation is lighting-sensitive.

**Not achieved:** a valid CVA. Every blob had a spread far above the limit of 12,
with centroids jumping across the frame, which means matching pixels were
scattered over the frame (the blue poster, and possibly noise). The outlier
step removed almost nothing (`kept` close to `raw`). The source of the scattered
pixels is **not confirmed**: only target pixels were clicked.

**This is not a posture-accuracy result.** No sticky notes, no controlled background,
no labeled sessions.

**Retest plan:**
1. Plain background with nothing else in the HSV ranges (check the tint picture shows no specks).
2. Real neon/fluorescent sticky notes, small in frame (a square blob of side s px has
   spread of about s / 2.45, so max_sigma_px = 12 means roughly 29 px across).
3. Record the `found`, `sig`, `at` fields and click lines again.
4. If scattered pixels persist on a clean background, the team decides how the
   detector should handle them (CLAUDE.md section 8). Ranges are not changed from this one run.

**Frame rate (resolved 2026-11-12):** the driver reported tpf=1/30 and cam_proc
measured about 10 fps earlier, but the design says 5 fps. The team decided to run
at the rate the driver grants, so other webcams work unchanged (DESIGN.md, Camera
capture). Why the measured rate was below the granted 30 fps was not investigated.

## Marker color tuning with tools/cam_debug (2026-11-19)

**Live runs on the Pi, not replay.** Numbers only; no frames or images saved.
Question: which HSV limits catch our green and purple sticky notes at the angles
they take, without picking up the background?

| Try | Limits | Result |
|---|---|---|
| Purple S >= 0.35, V >= 0.20 | C7 hue 260-310 | Purple accepted on only about 8 of about 110 seconds; extra scattered pixels inflated the blob spread (20-80 vs 4-9). |
| "Lenient": green hue to 175, S >= 0.40, V >= 0.18; purple hue 258-312, S >= 0.38, V >= 0.15; spread limit 18 | | Worse. Green raw 100-3,700 with spread 23-149, found=0 on every line; purple boxes appeared at random places (noise). Lowering brightness minimums let dark noisy pixels in. |
| Defaults (green hue 90-165, S 0.50, V 0.25; purple hue 260-310, S 0.50, V 0.20) | | Green note works (clicks H 156-162, S 0.86-1.00, V 0.56-0.65); only hue edge is tight (162 vs 165). Purple clicks H 253-265, S 0.33-0.44, V 0.69-0.88: below the hue floor and the saturation minimum. |
| Tuned: green hue 90-172; purple hue 250-310, S >= 0.38, V >= 0.40 | | Best so far. Purple found on nearly every second in view (raw about 100-270, spread 5-8); no stray pixels when the notes were out of view (raw 0-12). Many `OK CVA` seconds with both notes in view. |

**Observations:**
- Green stays steady at about 200-300 matched pixels (spread 6-8); at about 450-650 the spread reaches 10-13.5 and
  the blob is sometimes rejected (limit 12). A limit of 14 is untested.
- CVA reads about 89 deg with the green note directly above the purple one and 40-66 deg when the notes were moved
  sideways by hand. These were hand-placed notes, not labeled postures: this shows the number follows note
  geometry, not posture detection.
- A pair is accepted only when the green note is above the purple one and the notes are at least 15 pixels apart.

**Decision:** the tuned limits became the defaults (see DESIGN.md, known-issues item 6).

**Not done:** posture accuracy, distance range, and a second lighting condition. The earlier 4-posture CVA run
(pasted in chat, not saved in the repo) predates this tuning.

*Done later: a second lighting condition ("Marker color range across three lighting conditions"); posture accuracy ("F1", "F2"). Distance range: still not done.*

## Two-purple-tag detector review (2026-11-19, synthetic frames, not live)

Scratch review of the submitted connected-cluster detector, run on synthetic frames
(no camera, no images saved). Results with the submitted default config:

| Scenario | Result |
|---|---|
| Compile with `-Wall -Wextra -Werror -Wvla`; detector self-test (25 checks); self-test under ASan/UBSan | clean / all pass / clean |
| Spec tests (`tests/test_purple_pair.c`) | 9 of 10 passed before the policy flip; the 10th expected "two largest win" while the detector uses "exactly two" |
| Tags with 0-40% of their pixels randomly missing (200 trials each) | OK in 100% of trials (99% at 50% missing) |
| A 2-pixel-wide gap crossing each tag | rejected: each tag split into 4 clusters, 8 good clusters |
| Random isolated purple noise pixels over the frame | OK in 100% of trials up to about 1% of pixels; about 1% OK at 5% of pixels |
| Run time | about 0.5 ms per 320x240 frame on the dev PC (Pi not measured) |

Open items are listed in DESIGN.md (item 7). Live behavior with real sticky notes is not yet measured.

## Four-posture CVA recordings with two purple tags (2026-11-20, live, camera only)

Two live recordings on the Pi (`cam_debug` output with timestamps and `LABEL` lines; numbers only, no images).
Defaults at the time: purple hue 250-310, S >= 0.38, V >= 0.40, min_pixels 30, max_sigma_px 12; tags about 100-200
pixels each. Each posture was held for 30 s; "settled" leaves out the first seconds of each hold. The means below were
computed by hand from the pasted logs; `tools/posture_summary.py` produces the same table from a recording file.

| Recording | Hold (what was actually done) | Settled mean CVA (deg) | Valid seconds |
|---|---|---|---|
| 1 | upright | about 77 | 19 of 28 |
| 1 | head forward (file label said trunk_lean_head_neutral; misread) | 57.6 | 28 of 28 |
| 1 | upright | 72.2 | 27 of 29 |
| 1 | head forward, trunk upright | 55.3 | 29 of 29 |
| 1 | upright | 79.4 | 27 of 28 |
| 1 | both (rounded back, head down) | 54.4 | 28 of 28 |
| 1 | upright | 85.9 | 26 of 28 |
| 2 | upright | 80.7 | 17 of 27 |
| 2 | trunk lean, head neutral | 77.3 | 24 of 27 |
| 2 | upright | 78.1 | 27 of 27 |
| 2 | both | about 44 (38-53; steadiest stretch about 41) | 27 of 27 |
| 2 | upright | 72.5 | 28 of 28 |

**Findings (camera only):**
- The angle follows the head: upright 72-86, head forward 55-58, both 41-54 across the two recordings.
- Trunk lean with a neutral head barely moved it (77 vs 72-81 upright), so the two-tag angle was not fooled by that lean.
  The size of the lean was not measured (no IMU data yet), so a larger lean is still untested.
- "Upright" is not one number: it varied 72-86 between holds, so a per-session upright baseline is needed (fusion/calibration).
- Valid readings were about 93% (recording 1) and 90% (recording 2); lost seconds are mostly one tag dropping out
  (the neck tag shrinks to 45-125 pixels when it tilts away).

**Not done:** IMU pitch alongside the angle, fused/IMU-only/camera-only confusion matrices, definitions of positive and
negative classes, different people or lighting. This is not the accuracy evaluation.

*Done later: IMU pitch and the IMU-only, camera-only and fused confusion matrices ("F1", "F2"); the class definitions (DESIGN.md item 8); a second person ("mae1"); lighting ("Marker color range across three lighting conditions").*

## Step 1 hub/IPC checks: IMU unplug and hub restart (2026-12-05, live, IMU only)

**Live run on the Pi, not replay.** hub, imu_proc and cam_proc started by hand (no supervisor, so `heartbeat=off`).
Camera disconnected on purpose for the whole run, so cam_proc reported ABSENT throughout. Build: before commit
23df1f4, so `ver=2` (see "Known problems in this build" below). Times are the first field of each `posture.log` line
(`CLOCK_MONOTONIC`, seconds).

**IMU fully unplugged (whole connector), twice:**

| | `IMU_ABSENT` (5 failed reads) | hub mode change | hub delay | `IMU_RECONNECTED` | hub mode back | hub delay |
|---|---|---|---|---|---|---|
| 1 | 127964.173 | DEGRADED(imu-only) to NO_SENSORS, 127964.637 | 0.46 s | 127967.296 (down_ms=3123) | 127967.637 | 0.34 s |
| 2 | 127987.847 | DEGRADED(imu-only) to NO_SENSORS, 127988.637 | 0.79 s | 127994.983 (down_ms=7136) | 127995.637 | 0.65 s |

- imu_proc stayed up and kept sending `IMU_DATA` with status ABSENT (`imu_gaps=0`, no new `IMU_START`); hub treated it
  as absent, not crashed.
- Readings after each reconnect were real (non-zero, total acceleration near 1 g once still); the board was being moved
  around in between.
- **Target "DEGRADED within 5 s": met** in both trials, measured from `IMU_ABSENT` to hub's mode change. The time from
  the physical unplug to `IMU_ABSENT` was not recorded (5 reads at 10 ms, so about 50 ms by design, not measured).
- **Target "full recovery within 10 s of replug": not measured.** The moment of replugging was not recorded, only
  `IMU_RECONNECTED`. Next time, note the clock time of the replug.
- This was a short unplug, not the 10-minute unplug in the evaluation plan.

**hub `kill -9` and restart by hand:**
- Last hub record 128057.899; no `HUB_STOP` (killed); new `HUB_START` at 128093.390 (restarted by hand about 35 s later).
- cam_proc reconnected 0.28 s and imu_proc 0.74 s after the new hub started (retry once per second); neither was
  restarted (no new `*_START`, `open_failures` continued). Mode back to DEGRADED(imu-only) at hub's first tick.
- Events sent while hub was down were not logged (they went only to the senders' stderr), as designed.

**Rates:** `imu_msgs` rose 607 per minute (target 10 Hz, about 600). `cam_msgs` rose 245 per minute while the camera was
absent (target 5 Hz, about 300).

**Known problems in this build (fixed in 23df1f4; re-run below):**
- Every `CAM_SUMMARY` was logged as `truncated=1`: event bodies were limited to 200 bytes and `CAM_SUMMARY` is about
  280 characters. Limit raised to 400 (`MSG_VERSION` 3).
- `cam_msgs` at 4 Hz instead of 5 Hz while the camera is absent, from a fixed 250 ms sleep.

### Re-run with the fixes (2026-12-05, commit 23df1f4, live, IMU only)

Same setup: started by hand, camera disconnected on purpose. All three programs report `ver=3`.

- **Fix 1 verified:** every `CAM_SUMMARY` arrived whole (all fields, e.g. `status=ABSENT ... open_failures=2 mk_frames=0 ...
  cva_deg=-1.0 cva_conf=-1.00`); no `truncated=1`.
- **Fix 2 verified:** cam_proc connected at 128424.08 and `HUB_SUMMARY` at 128478.02 showed `cam_msgs=277`, about
  5.1 per second (target 5 Hz).
- **IMU fully unplugged:** `IMU_ABSENT` 128472.765; hub DEGRADED(imu-only) to NO_SENSORS 128473.015 (**0.25 s**).
  `IMU_RECONNECTED` 128494.928 (down_ms=22163, open_failures=5); hub back 128495.015 (0.09 s). The retries match the
  1, 2, 4, 5, 5, 5 s schedule (the sixth attempt at about +22.0 s succeeded), so recovery after a replug is bounded by
  the 5 s retry period plus the 100 ms wake check; the replug moment itself was again not recorded.
- **hub `kill -9` and restart by hand:** last record of the old hub 128524.081, no `HUB_STOP`; new `HUB_START` 128533.097.
  imu_proc reconnected after 0.71 s and cam_proc after 1.18 s (each retries once per second; cam_proc's previous
  attempt fell just before the new socket existed). Neither restarted. `imu_rejects=0 imu_gaps=0 cam_rejects=0 cam_gaps=0`.

**Step 1 result:** passes on everything that can run without the camera.

**Not done:** mode `OK` and the camera unplug/replug (need the camera), the 10-minute unplug, and a measured
replug-to-recovery time.

*Done later: the 10-minute unplugs and recovery times ("48-hour soak"); a short camera and IMU unplug rehearsal ("Short unplug rehearsal"). Mode `OK` under an unplug: still not exercised.*

## Step 2 supervisor and systemd checks (2026-12-05, live, IMU only)

**Live runs on the Pi, not replay.** Camera disconnected on purpose throughout, so cam_proc reported ABSENT. Section A:
supervisor started by hand from `build/` (log `./posture.log`). Section B: systemd service from `/usr/local/lib/posture-coach`
(log `/var/lib/posture/posture.log`). Build: commit 56fc5c1. Times are `CLOCK_MONOTONIC` seconds: the first field of
each line, or the `mono=` field of supervisor records. These are single runs of each check, not the 10 random-time
kill trials of the evaluation plan (those come with the kill-trial script and its logged kill times).

| Check | Result |
|---|---|
| Startup | `SUP_START ... watchdog=on`, three `SUP_CHILD_START`, every `*_START heartbeat=on`. |
| Steady run | No watchdog kills; cam_proc stayed ABSENT and was not restarted. |
| Crash (`kill -9`) | Restarted after the 1 s backoff and working again within 1.0-1.2 s (table below). Exit seen at once. |
| Hang (`kill -STOP`) | Watchdog fired after 3.02-3.10 s of silence; working again about 1.2 s later (table below). |
| IMU fully unplugged | `IMU_ABSENT` 129004.493, hub NO_SENSORS 0.05 s later; no watchdog kill or restart of imu_proc; reconnected after 12.1 s down. |
| Backoff | Quick repeated kills of imu_proc: delays 1000, 2000, 4000, 8000 ms (`consecutive` 1-4); after 61 s of running, 1000 ms again. |
| Clean stop, by hand (Ctrl-C) | No orphans (`pgrep` empty), but only `HUB_STOP` reached the log: Ctrl-C reached all four processes at once. Fixed after this test (see below). |
| Service running | Active with 4 processes; `IMU_OPEN` works under the hardening (no permission errors); 612 `IMU_DATA` and 311 `CAM_DATA` per minute. |
| Supervisor killed (`systemctl kill -s KILL --kill-whom=main`) | Whole set back 1.27 s later (systemd `RestartSec=1`); `ps` showed exactly one new set, all children of the new supervisor. The old children logged nothing (systemd SIGKILLs them). |
| `systemctl stop` | `SUP_STOPPING`, cam_proc exit and `CAM_STOP`, `HUB_STOP`; but no `IMU_STOP`, no hub/imu `SUP_CHILD_EXIT`, no `SUP_STOP`: hub stopped together with the sensors. Fixed after this test. |
| Reboot | Service active again without action; `SUP_START mono=9.50`, about 9.5 s after boot. |

**Crash recovery (single kills, section A):**

| Child | Exit seen (`mono`) | Restarted | Working again | Exit to working |
|---|---|---|---|---|
| imu_proc | 128932.661 | 128933.737 | `IMU_OPEN` 128933.844 | 1.18 s (hub mode back 1.78 s) |
| cam_proc | 128952.616 | 128953.637 | `CAM_ABSENT` 128953.639 (camera unplugged) | 1.02 s |
| hub | 128962.495 | 128963.537 | `HUB_START` 128963.539 | 1.04 s (sensors back 2.04 s) |

When `imu_proc` was killed during the backoff check, `SUP_RESTART` was logged at 22:19:25.473 UTC and the shell's
`kill` returned at 15:19:25.477 local (UTC-7): the exit is seen within milliseconds. The kill time itself is not logged
by these tools, so "detection" here means kill to `SUP_CHILD_EXIT`, observed but not timed precisely.

**Hang recovery (`kill -STOP`):**

| Child | Watchdog (`mono`) | `silent_ms` | Restarted | Working again |
|---|---|---|---|---|
| cam_proc (section A) | 128990.737 | 3098 | +2.10 s (2 s delay: second failure within 60 s) | `CAM_ABSENT` at once |
| imu_proc (section B) | 591.764 | 3020 | +1.10 s | `IMU_OPEN` +1.21 s |
| hub (section B) | about 611.66 | not logged | `HUB_START` 612.765 (+1.10 s) | `HUB_START` |

The hub's own `SUP_WATCHDOG` record was lost: the supervisor sent it into the paused hub's socket buffer just before
killing it. `SUP_CHILD_EXIT ... cause=watchdog` (mono 611.665) did reach the new hub.

**Also found:** a hub started by hand next to the service took over the socket files, and a restarted cam_proc then
reported to that hub and its log. And imu_proc's 10 Hz console line went to the journal as a new line each time
(about 860,000 lines a day).

**Fixes made after these tests (commit 850ec58):**
1. Stop order: sensors first, then `SUP_STOP`, then hub; hub reads what is queued before `HUB_STOP`; each child in its
   own process group so Ctrl-C reaches only the supervisor.
2. imu_proc prints its console line only when stdout is a terminal.
3. hub takes an `flock` on `<run_dir>/hub.lock` and refuses to start (`HUB_FATAL ... reason=another_hub_running`) if
   another hub holds it.
4. The supervisor holds its events while hub is not running or is being killed, so `SUP_WATCHDOG` for hub reaches the
   new hub.

### Re-test of the fixes (2026-12-05, commit 850ec58, live, as a service)

| Fix | Check | Result |
|---|---|---|
| 1 Stop order | `sudo systemctl stop posture-supervisor`, twice (mono 2633.65 and 2844.53) | **Pass.** Both times the log has `SUP_STOPPING ... order=sensors,hub`, `IMU_STOP`, `CAM_STOP`, `SUP_CHILD_EXIT ... cause=stop` for both sensors, `SUP_STOP`, then `HUB_STOP`, within 0.08 s. |
| 2 Quiet journal | `journalctl -u posture-supervisor -n 20` | **Pass.** No `accel[g]` lines (reported by the team; output not saved). |
| 3 Second hub | `./build/hub` by hand while the service ran | **Pass.** Printed that another hub is already running and exited (reported by the team; output not saved). |
| 4 Hub watchdog record | `kill -STOP` on hub | **Pass.** `SUP_WATCHDOG child=hub silent_ms=3098` (mono 2711.961) is now in the log, with `cause=watchdog`; the new hub started at 2713.061 (+1.10 s) and both sensors reconnected 0.20 s and 0.30 s later without restarting. |

During the hub hang and restart the sensors dropped 12 (imu_proc) and 7 (cam_proc) messages they could not send,
counted in `ipc_dropped` in their `*_STOP` records: about 4 s of hub outage.

The Ctrl-C stop of a supervisor started by hand was not re-tested (same stop code as `systemctl stop`).

**Not done:** the 10 random-time kill trials per process with logged kill times, the 10-minute unplug, and anything
needing the camera.

*Done later: the 10 kill trials per process ("Overnight evaluation run", Mechanism E) and the 10-minute unplugs ("48-hour soak").*

## Marker color range across three lighting conditions (2026-12-06, live, camera only)

Live runs on the Pi with `cam_debug` (numbers only, no images saved). The three spots: a darker spot, a brighter
spot, and the usual spot. The webcam's auto-exposure changes how pale the tags look. Counts below were made by
hand from the pasted logs; the tags were not moved on purpose, so these are valid-reading rates, not accuracy.

| Setting (hue, S min, V min) | Darker spot | Brighter spot | Usual spot |
|---|---|---|---|
| 250-310, 0.38, 0.40 (previous default) | tags rejected: clicks S 0.21-0.28; about 14% valid seconds in the failing session | not run | about 90% in earlier sessions |
| 250-310, 0.15, 0.40 (first loosening) | 38 of 51 | 15 of 27 | 20 of about 85, three false OK readings (neck tag at the picture corner), clusters up to 44 |
| **248-308, 0.18, 0.35 (new default)** | **48 of 49** | **23 of 24** (after the tags came into view) | **34 of 43** (after the tags came into view) |

Tag clicks with the new setting: hue 250-285, S 0.22-0.37, V 0.52-0.89. White wall and background clicks: S 0.00-0.06
(rejected). Clicks on other things, hue 343-357 (rejected by the hue window). Details and open items: DESIGN.md item 9.

**Not done:** the lower hue edge near 244 (the ear tag reads 250-253 in the usual spot), fragments that shift a centroid,
a maximum pair separation, other people and rooms, and recording sessions of the labeled postures in these conditions.

## Mechanism C quick check: jitter benchmark, 60 s per configuration (2026-12-05, live, IMU only)

**Live run on the Pi, not replay. A pipeline check, not the evaluation run:** the design asks for 30 minutes per
configuration; this ran `make jitterbench BENCH_SECS=60` (commit c9f4766) with the posture-supervisor service stopped,
as root, camera disconnected. Load was `stress-ng --cpu 4 --io 2 --vm 1 --vm-bytes 256M` only (design: camera +
stress-ng; deviation recorded in DESIGN.md, Step 3). No CPU pinning. Definitions: DESIGN.md, Step 3 ("Timing
definitions"). Raw recordings in `bench/20261205-171128/` on the Pi (not in the repo).

| Configuration | Wake-ups | Interval p50 / p99 / max (ms) | Jitter p99 (ms) | Wake latency p99 / max (ms) | Late > 1 ms | Gaps > 20 ms | Missed | Targets met |
|---|---|---|---|---|---|---|---|---|
| idle, default scheduler | 5992 | 9.999 / 10.151 / 12.510 | 0.447 | 0.233 / 2.639 | 16 | 0 | 0 (0 %) | 3/3 |
| idle, SCHED_FIFO 80 | 5991 | 9.999 / 10.105 / 10.284 | 0.122 | 0.131 / 0.296 | 0 | 0 | 0 (0 %) | 3/3 |
| load, default scheduler | 5987 | 10.000 / 15.971 / 27.151 | **7.091** | 6.576 / 16.990 | **706** | **17** | **5 (0.0834 %)** | **0/3** |
| load, SCHED_FIFO 80 | 5991 | 10.000 / 10.210 / 10.309 | **0.228** | 0.291 / 0.440 | 0 | 0 | 0 (0 %) | **3/3** |

Targets (SCHED_FIFO under load): p99 jitter ≤ 1 ms, no gap > 20 ms, deadline misses < 0.01 %.

- Every run: no failed reads, no ring drops, no recording overflow. The FIFO runs reported `sched=fifo:80 rt_errno=0
  mlock_errno=0`.
- I2C burst read time (done − wake): p50 about 1.6 ms in every run (14 bytes at 100 kHz). Under load with the default
  scheduler the read itself stretched to p99 6.6 ms, max 26.8 ms, because the thread was preempted during the read;
  under FIFO p99 1.9 ms, max 2.5 ms.
- **Finding (60 s only):** under load the default scheduler missed all three targets and SCHED_FIFO 80 met all three;
  idle, both met them, with FIFO tighter (jitter p99 0.12 vs 0.45 ms, worst interval 10.3 vs 12.5 ms).

**Not done:** the 30-minute runs, the loaded runs with the camera running, and repeat runs.

*Done later: the 30-minute runs ("Overnight evaluation run", Mechanism C). The loaded runs with the camera running: still not done.*

## Overnight evaluation run: kill trials, 30-minute jitter benchmark, 3-hour resources (2026-12-06, live)

**Live run on the Pi, not replay.** `make overnight` at commit 1d900c7, started 02:32:14 MST, ended 08:12:57 MST
(CLOCK_MONOTONIC 34353.471 to 54795.985). Run unattended by `tools/overnight.sh`: setup (`make`, `make test`,
install, service restart) ok in 33 s, then the three phases below, all ok. IMU wired and still, camera plugged in;
nobody in front of the camera, so the camera reported `NO_MARKERS` and hub was in `DEGRADED(imu-only)` throughout.
Raw results in `bench/overnight-20261206-023214/` on the Pi (copied to `C:\Users\maeve\bench\`, not in the repo).
Two short trial runs came first (`KILL_TRIALS=1 BENCH_SECS=60 RES_MIN=5`): the first found that the kill-trial
runner could not write its CSV into the root-owned results folder (fixed in 1d900c7); the second passed all phases.

### Mechanism E: kill -9 recovery, 10 trials per process

`tools/kill_trials.py` (seed 1796549567), 30 kills in random interleaved order, 65-95 s apart, each target running
at least 61 s before its kill. Definitions (`tools/kill_analyze.py`): **detection** = supervisor's `SUP_CHILD_EXIT`
time minus the kill time; **recovery** = the restarted process's `IMU_OPEN` / `CAM_OPEN` (for hub: hub's mode is
logged again after `HUB_START`) minus the kill time. Both on CLOCK_MONOTONIC.

| Process | Detected ≤ 3 s | Detection median / max | Recovered ≤ 5 s | Recovery median / max | Target (≥ 9/10 each) |
|---|---|---|---|---|---|
| hub | 10/10 | 0.001 / 0.001 s | 10/10 | 2.061 / 2.084 s | **met** |
| cam_proc | 10/10 | 0.316 / 0.340 s | 10/10 | 1.681 / 1.723 s | **met** |
| imu_proc | 10/10 | 0.002 / 0.003 s | 10/10 | 1.161 / 1.221 s | **met** |

- Recovery is dominated by the supervisor's 1 s first-restart delay. Hub's extra second: `HUB_START` came 1.02-1.08
  s after the kill and its first mode record about 1 s later (the 1 Hz tick).
- cam_proc's detection was about 0.3 s, against about 0.001 s for the others. A likely cause is the kernel releasing
  the V4L2 buffers before the exit is reported, but this was not investigated.
- The log has 30 `SUP_RESTART` records, one per kill, and no watchdog records.

### Mechanism C: jitter benchmark, 30 minutes per configuration

`tools/jitterbench.sh` with `BENCH_SECS=1800`, as root, posture-supervisor service stopped (so `cam_proc` was **not**
running). Load: `stress-ng --cpu 4 --io 2 --vm 1 --vm-bytes 256M` only (design: camera + stress-ng; deviation
recorded in DESIGN.md, Step 3). No CPU pinning. Definitions: DESIGN.md, Step 3 ("Timing definitions").

| Configuration | Wake-ups | Interval p50 / p99 / max (ms) | Jitter p99 / max (ms) | Wake latency p99 / max (ms) | Late > 1 ms | Gaps > 20 ms | Missed | Targets met |
|---|---|---|---|---|---|---|---|---|
| idle, default scheduler | 179992 | 10.000 / 10.019 / 10.099 | 0.021 / 0.107 | 0.089 / 0.176 | 0 | 0 | 0 (0 %) | 3/3 |
| idle, SCHED_FIFO 80 | 179991 | 10.000 / 10.010 / 10.067 | 0.011 / 0.067 | 0.026 / 0.084 | 0 | 0 | 0 (0 %) | 3/3 |
| load, default scheduler | 179990 | 10.000 / 12.246 / 20.265 | **2.284** / 10.265 | 2.365 / 12.388 | **13398** | **2** | 0 (0 %) | **1/3** |
| load, SCHED_FIFO 80 | 179991 | 10.001 / 10.125 / 10.519 | **0.170** / 0.519 | 0.208 / 0.546 | 0 | 0 | 0 (0 %) | **3/3** |

Targets (SCHED_FIFO under load): p99 jitter ≤ 1 ms, no gap > 20 ms, deadline misses < 0.01 %.

- **Finding:** under load, SCHED_FIFO 80 met all three targets; the default scheduler missed the jitter target
  (p99 2.28 ms, 13398 wake-ups more than 1 ms late, 7.4 %) and the gap target (2 gaps, worst 20.3 ms), but lost no
  slot. Idle, both met all targets, FIFO tighter. The 60 s check on 2026-12-05 showed the same ranking, with a
  harsher default-scheduler result (0.083 % missed) over its shorter run.
- Every run: no failed reads, no ring drops, no recording overflow; FIFO runs reported `sched=fifo:80 rt_errno=0
  mlock_errno=0`.
- **Open observation, not diagnosed:** the I2C burst read (done − wake) took p50 about 3.98 ms in both idle runs,
  and in both short trial runs that night, against about 1.6 ms in every run on 2026-12-05; under load it was about
  2.4 ms. The cause is not known (one candidate: the I2C clock follows the VPU core clock, which changes with load).
  Bench evidence needed before any claim: `vcgencmd measure_clock core` idle and loaded, and the
  `i2c_arm_baudrate` setting in `/boot/firmware/config.txt`. The read stays well inside the 10 ms period either way.

### Resources: 3 hours, one sample per minute

`tools/resmon.py --minutes 180` on a freshly restarted service, no kills during this phase. RSS growth = mean RSS
over the last 10 minutes against the mean over minutes 10-20.

| Process | Samples | Restarts | CPU mean / max % | RSS base → end (kB) | Growth | Target < 5 % |
|---|---|---|---|---|---|---|
| supervisor | 181 | 0 | 0.05 / 0.07 | 1440 → 1508 | 4.72 % | met (close) |
| hub | 181 | 0 | 0.07 / 0.10 | 1504 → 1504 | 0.00 % | met |
| imu_proc | 181 | 0 | 0.50 / 0.57 | 2520 → 2520 | 0.00 % | met |
| cam_proc | 181 | 0 | 4.98 / 7.22 | 2500 → 2568 | 2.72 % | met |

- SoC temperature max 74.0 °C, mean 49.5 °C: target < 80 °C met.
- The supervisor's 4.72 % is 68 kB and close to the limit; with no restarts in this phase it says little about a
  leak per restart. The 48-hour soak, which includes injected faults, is the real check.
- Hub's hourly `HEALTH` at 3 h: `log_failures=0 sync_failures=0 rejects=0 gaps=0`, disk 89.2 % free, temperature
  49.7 °C, `throttled=unknown` (hub could not read the firmware's throttle flag; to check on the Pi).
  cam_proc `HEALTH`: 108992 frames in 10800 s, about 10 frames/s.

**Not covered by this run:** the 10-minute unplug test, the loaded jitter runs with the camera running, posture
accuracy, alert latency, and the 48-hour soak.

*Done later: the 10-minute unplugs and the 48-hour soak ("48-hour soak"); posture accuracy ("F1", "F2"). Alert latency and the loaded runs with the camera: still not done.*

## Phase B mount and axes, and the first live posture check (2026-12-06, IMU only)

**B1 recording (live recording, analyzed offline).** IMU at the base of the neck (C7/T1), chip side toward the
neck. `imu_proc --record`, 180 s at 100.0 Hz (17990 samples, 0 absent), holds of about 20 s labeled by hand.
`tools/imu_segments.py --ref upright`, accelerometer means in g:

| Hold | ax | ay | az | Pitch (filter p50) | From upright |
|---|---|---|---|---|---|
| upright | +0.943 | +0.082 | -0.402 | - (bias not yet measured) | - |
| forward | +0.745 | +0.164 | -0.663 | 43.2° | +20° |
| recline | +1.028 | +0.043 | -0.168 | 9.3° | -14° |
| right | +0.831 | -0.273 | -0.505 | 33.2° | +10° |
| left | +0.807 | +0.557 | -0.282 | 19.3° | -4° |
| upright 2 | +0.957 | +0.117 | -0.366 | 23.3° | 0° |

- Up is +x (about +0.94 g upright; the board sits about 23° off vertical, removed by calibration). Forward is +z:
  az drops on the forward lean and rises on the recline. y is sideways. Set as `imu_up_axis = +x`,
  `imu_forward_axis = +z` (DESIGN.md "Axis convention and sideways leans").
- **Replay, not live:** `build/filter_replay --set imu_up_axis=+x --set imu_forward_axis=+z` then
  `tools/posture_eval.py pitch`. The filter's pitch matches the accelerometer-only tilt (forward 43.2° vs 41.7°,
  recline 9.3° vs 9.3°, left 19.3° vs 19.3°) and upright repeats (23.2° → 23.3°).
- The filter waited 43 s (4303 samples `measuring_bias`) for a still 2-s window, so the first upright hold has no
  pitch. Gyro bias measured -1.27, -2.13, -1.46 °/s; no 20-s refreshes in 180 s.
- Leaning right reads +10° of pitch, enough for the provisional 10° slouch threshold: a known false positive.
  Team decision: sideways leans are out of scope for scoring (DESIGN.md).

**Live check (as a service, console only).** After setting the axes in `/etc/posture/posture.conf`, the live
reload picked them up. `tools/posture_watch.py`: after `systemctl restart posture-supervisor` a pitch appeared
within about 3 s (the subject sitting normally, so the 43 s in B1 is not the usual case); after calibration,
leaning forward past 10° gave SLOUCH and sitting up straight returned to GOOD; leaning right also gave SLOUCH,
as B1 predicted. Times were observed on the console, not measured from the log.

**Not covered:** labeled scoring (Phase C), alert latency measured from the log, and the camera.

*Done later: labeled scoring ("Phase C session C1", "C3") and the camera in fused sessions ("F1", "F2"). Alert latency: still not done.*

## Phase C session C1: scripted postures, IMU only (2026-12-06, live recording, scored by replay)

**Live recording, analyzed by replay.** One subject, neck mount as in Phase B, axes +x/+z. `imu_proc --record`,
900 s at 100 Hz (89990 samples, 0 absent), 26 hand-typed labels: 3 shuffled rounds of upright, mild slouch,
strong slouch, recline, lean-in, phone, reach and stand-away, about 30 s each. Labels per DESIGN.md (lean-in and
phone are SLOUCH; reach and away are IGNORE). Gyro bias -1.01, -3.08, -1.95 °/s, no refreshes. Then
`filter_replay`, `posture_eval.py pitch`, `fusion_replay` and `posture_eval.py score`, all with
`/etc/posture/posture.conf`. No camera data, so the fusion ran DEGRADED(imu-only) with the `imu_only_*` settings.
Three labels had typos (`SLOUCh`, `lean0in`, `IGNORe`); scoring reads the first word case-insensitively, so they
counted as intended.

**Pitch per hold (p50, degrees; first 5 s of each hold skipped).** Calibration baseline from the first upright hold,
about 16.5°.

| Posture | Hold p50s | From baseline |
|---|---|---|
| upright (7 holds) | 16.5, 14.7, 9.8, 17.2, 15.8, 11.4, 10.9 | -7 to +1 |
| recline (3) | 3.5, -0.4, 2.8 | -13 to -17 |
| mild slouch (3) | 30.5, 22.3, 22.6 | +6 to +14 |
| lean-in (3) | 33.4, 30.3, 25.1 | +9 to +17 |
| phone (3) | 27.5, 34.0, 35.3 | +11 to +19 |
| strong slouch (3) | 33.7, 35.2, 35.3 | +17 to +19 |

- Upright varied about 7° between holds and drifted down through the session; the highest upright moment was
  about +6.6° (p95 of the hold at 806 s). The weakest slouch holds (two mild, one lean-in) sat at +6 to +9°.

**Score at the provisional thresholds (imu_only on 10 / off 6, dwell 5 s), 1-s ticks:** GOOD truth 338 ticks:
329 GOOD, 0 SLOUCH, 9 UNKNOWN (calibration). SLOUCH truth 305 ticks: 230 SLOUCH, 75 GOOD. 127 ticks not scored.
**Detection 75.4 % (target ≥ 85 %, missed); false positives 0.0 % (target < 5 %, met).**

**Threshold sweep on the same recording (replay; off = on - 3):**

| imu_only on / off | Detection | False positive |
|---|---|---|
| 5 / 2 | 99.3 % | 0.0 % |
| 6 / 3 | 98.7 % | 0.0 % |
| 7 / 4 | 93.4 % | 0.0 % |
| 8 / 5 | 82.0 % | 0.0 % |
| 9 / 6 | 75.7 % | 0.0 % |
| 10 / 7 | 75.4 % | 0.0 % |

- on = 5 first failed: each `--set` was checked on its own, so `on=5` was rejected while the file still had
  off = 6. Fixed in 793bf8d (`posture_params_apply_all`, the overrides are checked together) and rerun.
- C1 has no false positives at any threshold, even 5 / 2 (the 5-s dwell outlasts the brief upright peaks), so it
  cannot show where they start. **Candidate: 7 / 4**, about
  0.4° above the highest upright moment. Chosen on C1, so these rates are optimistic; the reported accuracy must
  come from a session not used for tuning (C2, ideally another subject or a fresh mount).

**Not covered:** a second session or subject, the camera and fused confusion matrices, AWAY (off), and
natural-work false positives (Phase D).

*Done later: a second session ("Phase C session C3", chosen thresholds not tuned on it) and the camera and fused confusion matrices ("F1", "F2", two sitters). AWAY (off) and Phase D natural-work false positives: still not done.*

## Posture margin and dwell: labeled GOOD/BAD activities, camera only (session natural3, live, one person)

**Live camera, scripted, one person (Tiffany), camera only: no IMU, no fusion, not replay.** Not the fused
accuracy evaluation (target: fused false-positive rate < 5 %, detection >= 85 %, better than either sensor
alone); it is the camera half of that comparison and the evidence for the camera deviation threshold.
Recorded with `cam_debug` and the Session 4 timer (`docs/RECORDING.md`); the recording `~/natural3.txt` stays on
the Pi (numbers only, no frames). Analysis: `tools/posture_summary.py` (commit 481ea31).

**Protocol.** Two sit-tall holds (start, halfway), then 16 holds of 30 s: typing, reading, drinking and using a
phone, each done twice sitting tall (GOOD) and twice leaning in or slumping (BAD), in shuffled order, plus a final
sit-tall hold. Hold labels are the intended posture, set by the person, not judged afterwards.

**Definitions (all measured per second of camera reading).**
- *Settled valid reading:* a reading with `OK CVA` taken at least 5 s after a hold started (`--skip 5`), within 36 s
  of the hold label (`--max-hold 36`). Seconds with no valid CVA are not counted in any denominator.
- *Baseline:* mean of the settled readings of `tall_start` and `tall_mid` pooled (28 readings) = **87.0 deg**.
  Margin M: a reading is "beyond" when its CVA is more than M deg below the baseline.
- *Dwell run:* at least N consecutive one-second readings beyond M; a run survives up to 2 lost readings in a row
  (`--gap 2`); the share is the fraction of valid readings that sit inside such runs.
- *Pooled GOOD* = reading/typing/drink/phone `_good` holds (157 settled valid seconds); *pooled BAD* = the same
  four `_bad` holds (168 seconds).

**Per-second share beyond the margin (no dwell).**

| Pooled | 3 deg | 5 deg | 8 deg | 10 deg | **12 deg** | 15 deg | 20 deg |
|---|---|---|---|---|---|---|---|
| GOOD (157 s) | 30 % | 22 % | 17 % | 5 % | **3 %** | 3 % | 2 % |
| BAD (168 s) | 100 % | 99 % | 99 % | 96 % | **96 %** | 87 % | 74 % |

**With the chosen margin, 12 deg (team decision, 2026-12-06), share of seconds inside a run of N or more.**

| Pooled / label | N >= 3 | N >= 5 | N >= 10 |
|---|---|---|---|
| **GOOD, all four** | **0 %** | **0 %** | **0 %** |
| **BAD, all four** | **96 %** | **95 %** | **83 %** |
| typing_bad (43 s) | 95 % | 91 % | 79 % |
| reading_bad (41 s) | 100 % | 100 % | 100 % |
| phone_bad (43 s) | 100 % | 100 % | 100 % |
| drink_bad (41 s) | 88 % | 88 % | 51 % |
| reading_good, typing_good, drink_good, phone_good | 0 % | 0 % | 0 % |
| tall_start, tall_mid | 0 % | 0 % | 0 % |

With a 5 s dwell (the design's 5 s hysteresis): no GOOD second was flagged and 95 % of BAD seconds were. A 10 s
dwell drops BAD detection to 83 %, below the 85 % target, and would also leave less of the 5 s alert-latency
allowance. Without a dwell, `drink_good` (the one GOOD activity that pulls the head forward, hold means 9 to 12
deg below baseline) is flagged for 62 % of seconds at 8 deg, 14 % at 10 deg and 5 % at 12 deg; the dwell removes the
rest.

**Limits.** One person, one session, one camera placement (about 2 ft, lens at neck level). Postures were chosen
deliberately and are far apart: BAD holds averaged 21 to 26 deg below baseline and GOOD holds 0 to 10 deg, so the
in-between region, where subconscious slouching spends time, is hardly covered. The margin was chosen from the same
data it is scored on (no held-out data). The camera lost the tags more when the phone or cup covered them
(valid 61 to 71 % in `drink_good` and `phone_good`); those seconds are not counted, so the camera alone would be
silent there. A few single readings at 24 to 28 deg (false clusters) appear in the per-hold ranges; the dwell hides
them. The `tall_end` hold runs 31 s against a 20 s timer, so about 11 s were recorded after the timer ended and 21 %
of its readings are beyond the margin (not used for the baseline).

**Not done:** a second person (planned with Maeve, camera only), a second lighting condition, IMU and fused results,
`cva_off_deg` ("good again" angle) and the camera-only DEGRADED values, the 5 s alert-latency measurement with the
real buzzer path.

*Done later: a second person ("mae1") and IMU and fused results ("F1", "F2"; different sessions and sitters, not these holds). Still not done: a second lighting condition for the margin sessions, `cva_off_deg` (8 is a starting value), the camera-only DEGRADED values, alert latency.*

## Posture margin and dwell: second person, same protocol (session mae1, live, camera only)

**Live camera, scripted, one person (Maeve), camera only: no IMU, no fusion, not replay.** Same protocol,
definitions, 12 deg margin, `--gap 2` and `--skip 5 --max-hold 36` as the natural3 section above (commit
481ea31); recording `~/mae1.txt` stays on the Pi (numbers only, no frames). Her baseline is the pooled
`tall_start` and `tall_mid` settled readings (27 readings) = **79.1 deg** (`tall_start` 81.2, `tall_mid` 77.0, so
her two sit-tall holds differ by 4 deg; Tiffany's differed by 1.8 deg). Pooled GOOD = 181 settled valid seconds,
pooled BAD = 172.

**At 12 deg, share of seconds inside a run of N or more (with the natural3 numbers beside them).**

| Pooled / label | Maeve N >= 3 | N >= 5 | N >= 10 | Tiffany N >= 5 |
|---|---|---|---|---|
| **GOOD, all four** | **6 %** | **6 %** | **6 %** | 0 % |
| **BAD, all four** | **80 %** | **77 %** | **61 %** | 95 % |
| typing_bad (44 s) | 95 % | 95 % | 82 % | 91 % |
| reading_bad (46 s) | 100 % | 100 % | 100 % | 100 % |
| phone_bad (39 s) | 95 % | 85 % | 59 % | 100 % |
| drink_bad (43 s) | 28 % | 28 % | 0 % | 88 % |
| drink_good (43 s) | 26 % | 26 % | 26 % | 0 % |
| reading_good, typing_good, phone_good, tall_start, tall_mid | 0 % | 0 % | 0 % | 0 % |

Per-second share beyond the margin, no dwell, pooled: GOOD 52 / 35 / 13 / 10 / **9** / 4 / 0 % and BAD
87 / 85 / 84 / 84 / **81** / 77 / 58 % at 3 / 5 / 8 / 10 / **12** / 15 / 20 deg.

**Result: the natural3 numbers did not carry over to this person.** With a 5 s dwell at 12 deg her GOOD
false-alarm share is 6 % (above the 5 % target; Tiffany 0 %) and BAD detection 77 % (below 85 %; Tiffany 95 %).
Both misses are camera only and from one scripted session each, so they are not the fused result.

**Where the misses are.**
- *drink_bad:* the first hold averaged 78.5 deg (0.6 deg below baseline, dx 5.5, dy 32.0 px, almost the same as
  her `tall_start`), so the camera saw an upright head; the second averaged 67.9 deg. The tags measure the head
  against the neck marker; if the trunk slumps and the head follows, that angle does not change. This is a
  hypothesis; only IMU data from the same holds can confirm it. It bears on the open AND/OR question in DESIGN.md.
- *drink_good:* one hold ran 11 s or more beyond the margin (mean 70.3 deg, range 60.9 to 89.3). Drinking pulled
  the head forward for both people (Tiffany's drink_good was 9 to 12 deg below baseline), so it is the activity
  most likely to cause false alarms.
- *phone_bad:* 59 % at a 10 s dwell, 85 % at 5 s (one hold with 25 % lost readings).

**Limits.** Two scripted sessions, one person each; no held-out data; the margin was chosen from the first
person's data. The pooled two-person figures were not computed by the script (it reads one file at a time).
Hold labels are the intended posture, not checked against the camera, which matters for `drink_bad`.

**Not done:** the same session at other margins for Maeve (10 and 15 deg), IMU and fused results, a third person,
a second lighting condition and camera side, `cva_off_deg` and the camera-only DEGRADED values, the 5 s
alert-latency measurement.

*Done later: the same session at 10 and 15 degrees ("mae1 at other margins"), the re-score without drink ("natural3 and mae1 re-scored without the drink holds"), and IMU and fused results ("F1", "F2"). Still not done: a third person, a second lighting condition and camera side, `cva_off_deg`, the camera-only DEGRADED values, alert latency.*

### mae1 at other margins (same recording, same definitions; 10 and 15 deg re-run)

Pooled share of seconds inside a run of N or more at M deg below her 79.1 deg baseline (GOOD 181 s, BAD 172 s):

| Margin | GOOD N>=3 / 5 / 10 | BAD N>=3 / 5 / 10 | drink_bad N>=5 | drink_good N>=5 |
|---|---|---|---|---|
| 10 deg | 9 / 7 / 7 % | 83 / 78 / 65 % | 30 % | 30 % |
| 12 deg | 6 / 6 / 6 % | 80 / 77 / 61 % | 28 % | 26 % |
| 15 deg | 3 / 3 / 0 % | 75 / 70 / 58 % | 12 % | 14 % |

**No single margin meets both targets for this person with the camera alone:** the false-alarm share only falls
under 5 % at 15 deg, where detection is 70 % (N >= 5); at 10 and 12 deg detection is 77 to 78 % with 6 to 7 %
false alarms. Changing the margin moves the numbers by a few points; the two largest contributions stay where they
are: `drink_bad` is caught for only 12 to 30 % of its seconds (the camera reads an almost upright head), and
`drink_good` is flagged for 14 to 30 %. Without the `drink_bad` holds the other three BAD activities are caught
for about 94 % of their seconds at 12 deg and N >= 5 (a diagnostic split made after seeing the data, not a result).
A longer dwell does not remove the `drink_good` alarms (26 to 30 % at N >= 10): that hold has a sustained
forward head. Not run: the same margins on the natural3 recording.

### Note on the mae1 drink holds (added after the analysis)

Maeve reports that in the `drink_good` and `drink_bad` holds she leaned back to take the drink. That is a second
explanation for the `drink_bad` hold that read almost upright to the camera (leaning back does not lower the
CVA), besides the trunk-slump hypothesis above, and it means these holds did not test what their labels say.
The numbers above are left as measured; they are not removed or re-scored. Whether to keep the drink activity,
and with what instruction (for example "bring the cup to you, do not lean back"), is a team decision to make
before the next recording; a changed protocol must be reported as a changed protocol, with the mae1 figures
kept alongside.

**Decision (team, 2026-12-07): drinking is dropped from the labeled GOOD/BAD protocol** (`docs/RECORDING.md`,
Session 4: typing, reading and phone only). The natural3 and mae1 figures above include the drink holds and stay as
measured. Drinking caused most of the false alarms in both sessions, so later results without it will look better
for that reason alone and say nothing about drinking; any comparison with natural3 or mae1 must name this.

## natural3 and mae1 re-scored without the drink holds (team decision 2026-12-07; chosen after the fact)

Same recordings, definitions, 12 deg margin, `--gap 2`, `--skip 5 --max-hold 36` and baseline method as the two
sections above; only the pooled groups change: GOOD = reading_good + typing_good + phone_good, BAD = reading_bad +
typing_bad + phone_bad (`--group`, commit 481ea31). The as-measured tables above stay as they are. **Drinking was
left out after it was seen to cause most of the misses, so these figures are expected to look better for that
reason alone and say nothing about drinking.** Live camera, camera only, scripted, no IMU, not replay.

Share of seconds inside a run of N or more at 12 deg below the person's own sit-tall baseline:

| Person (baseline) | Pooled | Seconds | N >= 3 | N >= 5 | N >= 10 |
|---|---|---|---|---|---|
| Tiffany, natural3 (87.0 deg) | GOOD | 120 | 0 % | 0 % | 0 % |
| | BAD | 127 | 98 % | 97 % | 93 % |
| Maeve, mae1 (79.1 deg) | GOOD | 138 | 0 % | 0 % | 0 % |
| | BAD | 129 | 97 % | 94 % | 81 % |

Per-second share beyond 12 deg with no dwell: Tiffany GOOD 2 %, BAD 98 %; Maeve GOOD 4 %, BAD 97 %. BAD by activity at
N >= 5: typing 91 % (Tiffany) and 95 % (Maeve), reading 100 % and 100 %, phone 100 % and 85 %.

With a 5 s dwell both people meet the camera-only false-alarm (< 5 %) and detection (>= 85 %) levels on these three
activities; at a 10 s dwell Maeve's detection (81 %) falls below 85 %. The earlier statement that the natural3 numbers
did not carry over to Maeve holds for the all-activity scoring; without drink they do. Limits: two people, one
scripted session each, no held-out data (the margin was chosen from natural3), camera only so this is not the fused
result (target: fused false positives < 5 %, detection >= 85 %, better than either sensor alone), and drinking, the
hardest activity, is not covered. Not run: the margin sweep for Maeve without drink.

## Soak rehearsal: make soakcheck (2026-12-06, live, 20 minutes; not soak evidence)

**Live run on the Pi, not replay; a rehearsal only.** `make soakcheck` at commit 13f5511, started 21:26:14 MST,
CLOCK_MONOTONIC 102398.814 to 103605.715 (0.34 h). Raw results in `bench/check-20261206-212614/` (copied to
`C:\Users\maeve\bench\`). An earlier attempt (`check-20261206-211205`) ended without a report when the ssh session
dropped; `tools/soak.sh` now also handles the hang-up signal, so a dropped session still writes the report.

- **Result: every check met.** Setup ok (service enabled at boot), live sensors ok (`imu=ok cam=no_cva`).
- **Injected faults, one round at minute 2:**

| Target | Detect (s) | Recover (s) | Restarted after (s) |
|---|---|---|---|
| cam_proc | 0.343 | 1.749 | 1.089 |
| imu_proc | 0.003 | 1.168 | 1.039 |
| hub | 0.001 | 2.092 | 1.089 |

- No unhandled deaths, no other deaths, no supervisor restart (systemd `NRestarts` unchanged).
- Resources: CPU mean imu_proc 0.55 %, cam_proc 4.97 %, hub 0.12 %, supervisor 0.05 %; temperature max 54.0 °C.
  RSS growth not measurable in 20 minutes.
- Not covered (a rehearsal leaves them out): unplugs, hourly `HEALTH` records (none in 20 minutes), RSS growth.

**Observations for the real soak:**
- **Mode flapping:** 166 `HUB_MODE` changes in 20 minutes (118 less than 5 s apart), alternating `OK` (cam=ok)
  and `DEGRADED(imu-only)` (cam=NO_MARKERS). The camera reported markers in about 6-10 % of frames
  (`CAM_SUMMARY mk_found=6..10 of 100`, CVA 63-88°) with, as far as the IMU shows, nobody wearing the sensor
  (pitch about 72° against a 24° baseline). Each mode change is synced to disk at once. The M2 rule "no markers
  for 10 s while seated" is not implemented yet: hub switches on every camera status change. To fix before the soak
  (hub/fusion and camera owners).
- The camera was not used by fusion at all: the restored calibration has no CVA baseline (`cva_base_deg=none`),
  so fusion ran imu-only throughout. With a CVA baseline and the CVA thresholds unset, the both-sensor rule would
  give UNKNOWN instead.

## Phase C session C3: one-terminal cues, IMU only (2026-12-07, live recording, scored by replay)

**Live recording, analyzed by replay.** `python3 tools/posture_cue.py --record ~/bench/c3.csv` (recording, cues and
labels in one command), 28 cued holds of 30 s (15 s calibration first), 3 shuffled rounds, 82814 samples at 100 Hz,
0 absent. Labels inserted by `tools/sync_labels.py` from the cue tool's sidecar; all 29 were kept. Raw files in
`bench/` (copied to `C:\Users\maeve\bench\`). A session C2 before it lost its calibration hold (the cues started
9.5 s before the recording, while the sudo prompt waited); that is why the cue tool now starts the recording itself.

**First replay (commit 8e445ab): not usable for thresholds.** The filter's start-up bias waited 25.5 s for 2 s
within 3 °/s (2553 samples `measuring_bias`), so the 15-s calibration hold had no pitch and the replay calibrated
on the next still stretch, a phone hold (baseline 23.5°). Detection was 48-53 % at every threshold.

**Rescored at commit 34a7f2b** (start-up bias accepts 6 °/s; `fusion_replay --calib-label "GOOD upright"`), same
recording. Pitch valid after 2.4 s (241 samples `measuring_bias`); calibration in the first upright hold at 7 s,
baseline 8.90° (range 1.15° over 5 s). `make test` passed on the Pi at this commit.

| imu_only on / off | Detection | False positive |
|---|---|---|
| 5 / 2 | 96.4 % (291/302) | 17.8 % (42/236) |
| 6 / 3 | 96.4 % (291/302) | 11.0 % (26/236) |
| 7 / 4 | 96.0 % (290/302) | 0.0 % (0/236) |
| 8 / 5 | 96.0 % (290/302) | 0.0 % (0/236) |

1-s ticks, first 5 s after each label change left out, UNKNOWN ticks in the denominators (4 GOOD ticks before
calibration finished). 7/4 was chosen on C1, so C3 is a session it was not tuned on: **both targets met at 7/4
(detection ≥ 85 %, false positives < 5 %), IMU only, one subject.**

Pitch per hold, deviation from the 8.90° baseline (p50): upright +0.9, +5.4, +1.8, -1.5, -6.8, -6.4, +0.6;
recline -1.7, +2.3, -2.0; mild slouch +10.7, +16.6, +12.3; lean-in +25.2, +22.0, +16.2; phone +15.1, +25.7, +24.2;
strong +28.2, +30.6, +29.9.
- The gap between upright and slouch is narrow: the upright hold at 76 s sat at +5.4° (it was all SLOUCH at 6/3 and
  all GOOD at 7/4), and the weakest slouch at +10.7°. Upright varied 12° across the session (-6.8 to +5.4).
- The 12 missed slouch ticks at 7/4 are at hold starts (the 5-s dwell after the 5-s skip), mostly phone holds.

**Not covered:** a second subject, the camera, fused and camera-only confusion matrices, natural work (Phase D).

## F1: first fused session (IMU and camera together), scored by REPLAY (2026-12-07)

**Session:** live on the Pi, one sitter, cable-limited, `posture_cue.py --trace ~/bench/f1bb.csv --camcheck`
(seed in `f1bb_sync.txt`): 15 s calibration hold, 3 shuffled rounds of 30 s holds, 33 cues, 14.3 min. Hub's
SIGUSR2 trace held 8,607 IMU and 4,304 camera messages (10 Hz and 5 Hz throughout). `f1.csv` and `f1b.csv` are
false starts (stopped after one or two cues), not used. **Scoring is a REPLAY** of the trace through
`src/hub/cam_gate.c` and `src/hub/fusion.c` (`build/fusion_replay --trace --sensors imu|cam|both --calib-label
"GOOD upright"`, `/etc/posture/posture.conf` of commit 8cfe579), `tools/posture_eval.py score` (first 5 s after
each label skipped; IGNORE labels not scored; denominators include UNKNOWN ticks).

| Run | Detection | False positives | UNKNOWN of 564 scored s |
|---|---|---|---|
| IMU only (`imu_only` 7/4) | 57.9 % | 0.0 % | 65 |
| Camera only (`cam_only` 12/8) | 14.6 % | 0.0 % | 361 |
| Both, AND (pitch 10/6, CVA 12/8) | 42.4 % | 0.0 % | 65 |
| Both, OR | 63.9 % | 0.0 % | 65 |
| Both, AND, pitch 7/4 | 45.0 % | 0.0 % | 65 |
| Both, AND, pitch 8/5 | 43.4 % | 0.0 % | 65 |
| Both, OR, pitch 7/4 | 68.9 % | 0.0 % | 65 |
| Both, OR, pitch 8/5 | 66.2 % | 0.0 % | 65 |

**Targets:** fused detection >= 85 %: **missed in every configuration**; fused false positives < 5 %: met;
fused better than either sensor alone: met for OR only (AND is below IMU-only).

**Why (from the trace and the replay notes):**
- *Calibration came late.* `--camcheck` restarted the service just before the cues; pitch became valid 14.3 s
  into the 15 s calibration hold, so the replay calibrated on the second upright hold (about 75 s in). 50 of
  the 65 UNKNOWN seconds are the two slouch holds before that.
- *Camera gaps.* In the fused run, 217 ticks had no valid CVA while the gate counted the camera (gaps of 1 s:
  49, 2 s: 29, 3 s: 14, 4 s: 4, 5 s or more: 8). Each tick used only the latest camera message, so those ticks
  fell back to the IMU-only rule; camera-only reset its timers to UNKNOWN on each one, so it rarely reached the
  5 s dwell.
- *AND misses back-only slouches.* Mean CVA deviation from the calibrated upright in the mild holds was about 5,
  9 and 13 deg (CVA threshold 12), consistent with DESIGN.md item 8 (the camera cannot see a back-only tilt).
  Per-hold detection under AND: mild 0, 0, 9 of 25; strong 25, 22; lean-in 25, 10; phone 19, 18, and 0 for a
  phone hold where the pitch read at the baseline.
- *IMU baseline drift.* Mean pitch of the upright holds ranged 5.1-15.7 deg within the session.
- *Confidence.* 96 % of valid camera readings had confidence 0.45-0.65; readings in the second away hold
  (0.52-0.59, the sitter stayed partly in view because of the cable) looked like any other, so
  `min_cva_confidence` cannot separate them; it stays unset.
- *Away holds* are not an AWAY test: the cable kept the sitter partly in view (the camera still found the tags
  in parts of all three away holds). AWAY settings stay unset.

**Changes made from this (unverified when written):** `cam_hold_s = 2` and the camera-only timer pause
(DESIGN.md, camera gate), and `--camcheck` waits for a valid pitch. Re-score F1 with them before choosing
`fusion_rule` and the fused pitch thresholds.

**F1 rescored with the camera hold (commit 75eb90c, `cam_hold_s = 2`; REPLAY, same trace and scoring).** `make`
and `make test` passed on the Pi at 75eb90c (all C tests and tool self-tests); `make asan` not run (needs WSL).

| Run | Detection | False positives | Detection after calibration (of 252 s) |
|---|---|---|---|
| IMU only | 57.9 % | 0.0 % | 69.4 % |
| Camera only | 56.6 % (was 14.6 %) | 0.8 % | 67.9 % |
| Both, AND, pitch 10/6 | 33.1 % (was 42.4 %) | 0.0 % | 39.7 % |
| Both, AND, pitch 7/4 | 45.0 % | 0.0 % | 54.0 % |
| Both, OR, pitch 10/6 | 61.9 % | 0.8 % | 74.2 % |
| Both, OR, pitch 7/4 | 70.2 % | 0.8 % | 84.1 % |

The first two columns use the standard denominators (all 302 scored SLOUCH seconds and 262 GOOD seconds,
UNKNOWN included). The last column leaves out the 50 SLOUCH seconds before the late calibration; it is given
only to separate that session problem from the rule, not as the reported result. AND got worse with the hold:
camera gaps used to fall back to the IMU-only rule (pitch 7/4 alone), and now they keep the AND rule, so a
back-only slouch needs the CVA too. Only OR beats each sensor alone; OR 7/4 is closest to the targets (85 %
detection still missed on the standard denominator; false positives met).

## F2: second fused session, scored by REPLAY (2026-12-07)

**Session:** live on the Pi, the other team member as sitter, same protocol and tools as F1
(`posture_cue.py --trace ~/bench/f2.csv --camcheck`, which now waits for a valid pitch), 28 cues, 13.8 min.
Calibration landed in the first hold this time (`CALIBRATED pitch_base_deg=6.60 cva_base_deg=75.07`, 5 s in).
REPLAY with `/etc/posture/posture.conf` of commit 4f6420d (OR, pitch 7/4, CVA 12/8, `cam_hold_s = 2`), scored
as F1 (first 5 s after each label skipped, UNKNOWN in the denominators).

| Run | Detection | False positives | UNKNOWN of 538 scored s |
|---|---|---|---|
| IMU only (7/4) | 80.5 % | 0.0 % | 2 |
| Camera only (12/8) | 78.1 % | 0.0 % | 6 |
| Both, OR (shipped) | **80.8 %** | **0.0 %** | 2 |
| Both, AND | 78.1 % | 0.0 % | 2 |

**Targets:** detection >= 85 %: **missed** (80.8 %); false positives < 5 %: met; fused better than either sensor
alone: met by OR, by a small margin (80.8 vs 80.5 and 78.1 %).

**Where the misses are (58 SLOUCH seconds, OR run):**
- *Two mild holds:* 5 of 25 and 0 of 25 seconds. Mean deviations there were pitch +5.9 / +4.0 deg and CVA
  +9.0 / +7.5 deg, under both thresholds (7 and 12). The third mild hold (pitch +9.7, CVA +14.0) scored 21/26.
- *The 5 s dwell:* in holds that were caught, SLOUCH arrived 6-9 s after the cue, so 1-4 scored seconds per hold
  are the dwell itself (about 13 seconds in all).
- *GOOD holds:* mean pitch deviation -6.2 to +1.6 deg and CVA deviation -10.6 to +0.8 deg, well below the
  thresholds (no false positives). The IMU baseline did not drift the way it did in F1.

**Reading:** with a good calibration, each sensor alone is near 80 %; the remaining gap is the mild slouch,
which sits below the current thresholds for this sitter, plus the dwell. Lower thresholds are a team decision and
must be checked on F1 too (F1's upright holds drifted 5-16 deg in pitch).

**Decision after F2 (team, 2026-12-07):** keep pitch 7/4 and CVA 12/8 with OR; no lower-threshold sweep. The
85 % detection target stays **missed** on both fused sessions (F1 70.2 %, F2 80.8 %, REPLAY), with false
positives met (0.8 % and 0.0 %). The known misses are mild slouches below both thresholds and the 5 s dwell.

## Alert latency from the F1 and F2 traces (REPLAY, measured 2026-12-09)

**REPLAY, not live.** `python3 tools/alert_latency.py FUSION.csv LABELED.csv` on the saved fusion_replay outputs that give the reported F1 and F2 numbers: F1 `f1bb-h-or-7.csv` (OR, pitch 7/4, `cam_hold_s = 2`; scores 70.2 % / 0.8 %) and F2 `f2-FUS-both.csv` (shipped config; scores 80.8 % / 0.0 %), each with its `*_labeled.csv` (from `bench.zip`, not in the repo). The alert is the change to SLOUCH (buzzer deferred). Hub's 1 Hz tick is simulated, so the time to write the `POSTURE` record on the Pi is not included.

Which timestamp starts the measurement is still an open team decision (DESIGN.md known issue 5), so two are reported:
- **first bad -> SLOUCH:** first tick of the bad run that ended in SLOUCH (fusion note `bad=1 s`) to the SLOUCH tick.
- **cue -> SLOUCH:** the cue label's CLOCK_MONOTONIC time to the first SLOUCH tick in that hold (includes the person moving).

| Session | SLOUCH holds | Reached SLOUCH | Already SLOUCH at cue | Never SLOUCH | first bad -> SLOUCH | cue -> SLOUCH (median / min / max) | cue -> SLOUCH <= 5 s |
|---|---|---|---|---|---|---|---|
| F1 | 12 | 8 | 1 | 3 | 4.00 s in all 7 measured | 7.00 / 1.01 / 11.99 s | 1 of 8 |
| F2 | 12 | 7 | 4 | 1 | 4.00 s in all 7 measured | 7.08 / 5.46 / 25.53 s | 0 of 7 |

- first bad -> SLOUCH is 4.00 s every time: the 5 s dwell is 5 consecutive bad ticks, the first and fifth 4 s apart. It is the dwell by construction, so under that definition the 5 s target is met in replay, but it only checks the fusion logic.
- F1: two of the three "never" holds were before the late calibration (state UNKNOWN for all 60 ticks); the third is a mild hold. The 1.01 s phone hold's bad run started 3 s before its cue, at the end of the missed mild hold, so it has no first-bad time.
- F2: the 25.53 s mild hold stayed under 7 degrees of pitch for most of the hold before the run started; the missed hold is a mild one (see "F2").

**Not covered:** a live measurement on the Pi (cue to the `POSTURE` record in `posture.log`), and the team's choice of definition.

## Short unplug rehearsal before the soak (2026-12-07, live, `soak.sh` MODE=check, not soak evidence)

Run `check-20261206-235844` (local time; 07:00 UTC on 2026-12-07), planned 10 min, **stopped by us after
4.5 min**, so the fault round was cut short: only the hub kill ran (detect 0.001 s, recover 2.04 s), not
imu_proc or cam_proc. No supervisor restarts, no unhandled deaths, temperature max 57.5 C. Unplugs were short
(IMU 47 s, camera 15 s), not the 10 minutes the soak needs. AWAY settings stay unset for the soak (team
decision, 2026-12-07): stepping away shows DEGRADED, not AWAY.

| Sensor | Report: to DEGRADED | Report: recover | From the log |
|---|---|---|---|
| IMU | 8.13 s from the mark: **MISSED** (target 5 s) | 0.79 s (no replug mark matched) | `IMU_ABSENT` 111659.816, hub DEGRADED(cam-only) 0.96 s later; no imu_proc restart |
| Camera | 0.24 s (no unplug mark matched) | 8.02 s | `CAM_ABSENT` 111735.543, hub DEGRADED(imu-only) 0.24 s later; `CAM_RECONNECTED` after 15.3 s down; no cam_proc restart |

**Reading:**
- *IMU miss:* the "imu unplug" mark (111652.651) came 7.2 s before `IMU_ABSENT`, but imu_proc's
  `IMU_SUMMARY` at 111659.293 still shows 1000 samples and 0 I2C errors for the 10 s before it, so the sensor
  was still being read for about 6.6 s after the mark: the mark was most likely typed before the cable came out.
  From the first failed read, DEGRADED took 0.96 s. The check stays recorded as missed for this run; it is not
  evidence either way about the 5 s target.
- *Camera marks:* the "cam unplug" mark came 1.2 s after `CAM_ABSENT` and the "cam replug" mark 3.1 s after
  `CAM_RECONNECTED`, so neither matched (the report only looks for a mark before the event). The camera
  recovery time overlaps the hub kill at 111756.842, so it isn't a clean replug measurement.
- *For the soak:* type the mark command first and press Enter at the moment the cable comes out or goes in.

## 48-hour soak (2026-12-07 07:52Z to 2026-12-09 07:52Z, live sensors, not replay)

Run `soak-20261207-005205` (`make soak` at commit 0e176f6, local times in the folder name; the run folder is copied
in the repository as `docs/logs/soak-2026-12-07/`, without the later `checks-fixed.md`), 48.00 h, planned
faults at minutes 120, 1440 and 2400 all done, two 10-minute unplugs done by hand with marks. The Pi had been
rebooted just before (`up 1 min`), so CLOCK_MONOTONIC restarted near 0. The service is enabled at boot.

**The generated report says "4 missed", but it is wrong: tool defect.** `soak_report.py` selects log records by
CLOCK_MONOTONIC only, and `/var/lib/posture/posture.log` still held records from the previous boot (2026-12-05 and
-06) whose monotonic times fall inside 73-172873 s. The four "missed" checks (supervisor restarted, 49 child
stops, "cam unplug at 556" with 15 restarts, "imu unplug at 111660") all come from those older records (our
F1/F2 sessions, installs, the 12-06 kill trials and the unplug rehearsal). The results below were recomputed by
Claude from the same `posture-excerpt.log`, keeping only records with UTC inside the soak window (40,642 records);
`soak_report.py` needs a fix before its verdict can be used.

| Check (CLAUDE.md section 5) | Result | Target | Verdict |
|---|---|---|---|
| Unhandled process deaths | 0; only exits: the setup restart (2 stops) and the 9 injected kills | none | met |
| Supervisor restarts | 0 (`SUP_START` once, at setup; systemd restarts 0) | - | met |
| Injected `kill -9` (3 rounds × 3 processes) | detect 0.001-0.366 s, recover 1.15-2.03 s; 9/9 | detect <= 3 s, recover <= 5 s | met (3 trials per process, not the 10-trial evaluation) |
| IMU unplug, 683 s (mark 23:14:56Z) | `IMU_ABSENT` 1.60 s after the mark, hub NO_SENSORS 2.60 s; replug: `IMU_RECONNECTED` 5.50 s, hub back 5.61 s; 0 restarts | DEGRADED <= 5 s, recover <= 10 s, no restarts | met |
| Camera unplug, 625 s (mark 23:27:02Z) | `CAM_ABSENT` 1.26 s after the mark; replug: `CAM_RECONNECTED` 2.43 s; 0 restarts | as above | met, with a caveat: nobody was in view, so the camera wasn't counting and the mode was already DEGRADED(imu-only); the OK -> DEGRADED change was not exercised |
| Hourly HEALTH records | supervisor 48, imu_proc 47, cam_proc 46, hub 45 (each restart starts that process's hour again) | hourly | met |
| Mode stability | 16 `HUB_MODE` changes in 48 h (the 20-min rehearsal before the camera gate had 166) | - | - |
| Disk / thermal / log | disk free 89.1 %; temperature max 52.6 C, mean 48.9 C; no DISK_WARN, THERMAL_WARN, rotation or torn-line repair; log_failures 0, sync_failures 0, rejects 0 | < 80 C | met |
| Throttle flag | `throttled=unknown` all run | - | still unknown |

**RSS (`tools/resmon.py`, one sample a minute, 2,878 per process):** hub 0.00 %, imu_proc 0.00 %, cam_proc
2.93 % (each from its latest pid), **supervisor 5.28 %: NOT met** by resmon's definition (base = mean of the
first window after warm-up, 1,440 kB; end 1,516 kB). The supervisor's RSS changed only three times: 1,440 ->
1,508 kB at minute 61 (its first hourly HEALTH record), 1,512 kB at minute 123 (the first kill round), 1,516 kB at
minute 241, then flat for the remaining 44 hours. Measured from the 2-hour point (1,508 kB) the growth is 0.5 %.
Which baseline the target means ("no RSS growth > 5 % after 2 hours") is a team decision; until then the
recorded verdict is resmon's: not met.

**Not covered:** posture accuracy (nobody seated most of the time; 12 posture changes), AWAY (off), the camera's
OK -> DEGRADED path under an unplug, the throttle flag.

**Soak report regenerated with the fixed tool (2026-12-09, on the Pi, commit 0c21f50).** `soak_report.py
--self-test` passed. Rerun on the soak's saved files with `--start-utc 2026-12-07T07:52:05 --end-utc
2026-12-09T07:52:25` (output `bench/soak-20261207-005205/checks-fixed.md`): **exit 0, "Checks: all met"**, 40,613
records (the hand count of 40,642 also included the setup restart a few seconds before the monotonic window), the
9 injected kills only, each restarted after 1.00-1.09 s, plus the 10-minute IMU and camera unplugs. This supersedes
the "4 missed" in `soak-summary.md`. The supervisor RSS result is from `resmon.py`, not `soak_report.py`, and
stays **not met** (5.28 %) as above.

**Soak verdict:** all soak, fault and unplug checks met over 48.00 h on live sensors; supervisor RSS growth not
met by resmon's definition (one-time steps in the first 4 hours, then flat); `throttled` unknown.
