# posture-coach design

> Maeve Foster & Tiffany Chen, CS 370. The M2 section below is the submitted **TP-D2 M2 Design Document (10/28/2026)**, imported from `CS-370-001_M2_Design_Document.pdf`. Spelling was corrected; the content is unchanged. Known problems in the submitted text are listed at the end of the M2 section. The M3 section follows it.

## M2 design (TP-D2, 10/28/2026)

### Architecture

![Architecture diagram](docs/architecture.png)

Text summary of the diagram (the image is the source of truth):

- **Hardware to kernel:** MPU-6050 IMU over I2C at 100 kHz (14 bytes per read) to `i2c-bcm2835`. Webcam over USB 2.0 (about 770 KB/s) to `ucvideo - V4L2`. Buzzer/speaker through `gpiochip0` (GPIO high/low). microSD card over SDIO through `ext4 + page cache`.
- **`imu_proc`:** `SCHED_FIFO`, priority 80. `clock_nanosleep` with `ABSTIME` at 10 ms. Reads accel + gyro in one burst (`I2C_RDWR`, 100 Hz). Complementary filter gives pitch. Decimates 100 Hz to 10 Hz and sends to `hub` over a Unix domain socket (UDS).
- **`cam_proc`:** `SCHED_OTHER`, nice 5. 4 mmap buffers, V4L2 stream (`DQBUF`/`QBUF`, 5 Hz). HSV threshold finds 2 marker centroids. Computes the craniovertebral angle plus a confidence. No markers gives status `NO_USER`. Sends to `hub` at 5 Hz over UDS.
- **`hub`:** `SCHED_OTHER`. `epoll` over 3 UDS plus a 1 Hz `timerfd`.
  - Fusion state machine (1 Hz tick): pitch change AND CVA, dwell N s, hysteresis. A camera-confirmed upright posture re-zeroes the IMU. One sensor only gives DEGRADED (stricter rule).
  - Alert controller: chirp, then a longer tone, 60 s cooldown, at most 1 alert per minute to `gpiochip0`.
  - Logger (the sole writer to storage): state changes, 1/min summary, hourly heartbeat. Writes with `O_APPEND`, `fsync` batched.
  - `posturectl` talks to `hub` over UDS on demand.
- **`supervisor`:** started by systemd (`Restart=always`). `fork`/`exec` each child, reaps via `SIGCHLD` + `waitpid`, logs exit status and signal. Each child sends a heartbeat through a pipe at 1 Hz. 3 s of silence gives `SIGKILL` + restart (catches hangs, not just crashes). Restart backoff 1 s up to a 30 s cap. A child reporting ABSENT stays up and is not restarted (no restart storm on unplug).

### Mechanism mapping

We will implement both E and C from the menu mechanism given from the handout.

**E (multi-process architecture with a supervisor):** The components used are `imu_proc`, `cam_proc`, `hub`, and `supervisor`. They'll talk over Unix domain sockets, supervisor will use fork/exec and waitpid to catch crashes, and heartbeat timeouts to catch freezes. The supervisor will be kept alive separately by systemd.

- Justification: a posture coach can go silent without warning the user is unreliable. Especially the camera path can lead to the most failure: the USB device can vanish, memory can run out, or the V4L2 buffer dequeue can block forever and make the program freeze. This is why the camera will run as its own program. If one sensor process dies or hangs, the other can keep coaching in a "degraded" mode while the supervisor tracks down the frozen one and restarts it. The supervisor won't be restarting non-stop if the device is unplugged (not crashed), as the program is still alive and labeled as "absent". Restarting wouldn't help hardware that doesn't exist, so the sensor program retries itself, waiting a bit longer each time.

**C (SCHED_FIFO for the IMU sampler):** The IMU thread in `imu_proc` runs at SCHED_FIFO on a 100 Hz timer.

- Justification: The tilt angle is worked out by adding up the chip's spinning speed (gyro) readings over time, then correcting it with the chip's "which way is down" reading (complementary filter). This would work if readings arrived on schedule. However, with the camera process hogging the Pi's four cores sometimes can make the sampler run late. A skipped or late reading makes the angle drift, giving the user false alerts or missed real ones. Thus, we'll need a 10 ms sampling interval with a p99 jitter of 1 ms or less, no gap longer than 20 ms while the camera is running. Since each reading is time-stamped by the Pi's steady clock (CLOCK_MONOTONIC), and the software uses the real time between readings instead of assuming 10 ms. A reading that arrives a little early or late won't corrupt the filter, but a missed reading will, because the angle estimate goes stale. That's why the evaluation counts missed deadlines/long gaps, not just average jitter. We will test C by comparing the default scheduler against SCHED_FIFO, both with the camera idle and running, and report the results even if SCHED_FIFO shows no benefit.

### Failure-mode table

| Failure | How it's detected | What the system does | Log |
| --- | --- | --- | --- |
| IMU unplugged | I2C reads return errors for 5 consecutive tries | `imu_proc` sends back "absent", keeps running, restarts, hub enters degraded | `WARN imu ABSENT i2c_err=5 -> DEGRADED(cam-only)` |
| `imu_proc` killed | Supervisor `waitpid` returns, or the hub sees 2 s with no IMU packet | Supervisor restarts it. Hub degraded until it resumes | `WARN imu_proc exited sig=9; restart #1 in 1s` |
| IMU slips on the shirt | Camera says good posture while IMU pitch stays past baseline for 60 s | Re-zero IMU baseline from cam and log offset | `INFO imu baseline re-zeroed delta=8.2deg` |
| Webcam unplugged | V4L2 open or DQBUF fails with ENODEV | `cam_proc` sends back "absent", retries every 5 seconds, hub enters degraded | `WARN cam ABSENT ENODEV -> DEGRADED(imu-only)` |
| `cam_proc` hung (blocked dequeue) | Missed heartbeat for 3 s | Supervisor sends SIGKILL, restarts process | `ERROR cam_proc heartbeat timeout 3s; SIGKILL; restart #1` |
| Markers occluded or poor light | No marker centroids for 10 s while the IMU shows the user still seated | Camera status "no markers", hub degraded, stricter thresholds | `WARN cam no-markers 10s -> DEGRADED(imu-only)` |
| User leaves the frame | No markers AND large IMU motion | Go to an away state, suppress alerts | `INFO state AWAY` |
| `hub` crash | Supervisor `waitpid`; children's socket closes | Supervisor restarts hub, children reconnect, restarts with calibration | `ERROR hub exited; restart #1; children reconnecting` |
| `supervisor` crash | systemd `Restart=always` | Systemd relaunches, adopts or restarts children | `systemd: supervisor.service restarted` |
| SD card filling | Free space below 10% at the hourly check | Delete oldest logs, log warning, stop writing summaries, keep heartbeats | `WARN disk free=8% rotating logs` |
| Thermal throttling | Read SoC temperature above 80 C at the hourly check | Just log it | `WARN soc_temp=82C throttled` |
| Power loss mid-write | After reboot, the last log line fails its length or checksum check | Ignore the torn last line, continue appending | `INFO recovery: dropped 1 torn line` |
| Speaker/buzzer failure | Not detectable | System can't do anything :( | `INFO alert commanded level=1` |

### Storage and data

- Camera frames will be stored in memory, never saved to the disk.
- An append only log is stored on the disk. The log includes posture state changes, summaries (time upright/slouched), and hourly heartbeats (liveness, RSS, event counts).

### Constraints and substitutions

| Actual | Ideal | Costs |
| --- | --- | --- |
| USB webcam with two colored stickers, our own HSV detection in C | Pose estimation model or depth camera, no markers needed | The user must wear stickers; the detection is sensitive to light, and clothing hiding the neck marker. |
| Wired MPU-6050, about 1 m of twisted pair cable with I2C at 100 kHz for cable length | Wireless wearable IMU | The user will be connected, and the loose cable can be a fault we test on purpose. |
| Scripted sessions by the two of us, plus we replay recorded sensor data through the system | A week of real people sitting at their desks | Replayed data is always labeled as replay. The 48 hour test and the demo use live sensors only. |

### Evaluation plan

- **C: IMU sampling intervals (p50, p99, max) and deadlines**
  - Method: Log timestamps of the 100 Hz samples for 30 minutes. Compare the default scheduler against SCHED_FIFO. Each idle and under camera + `stress-ng` load.
  - Target: p99 jitter at most 1 ms, no gaps over 20 ms under load with FIFO. Deadline misses under 0.01%.
- **E: Recovery after `kill -9` of children**
  - Method: Kill `imu_proc`, `cam_proc`, and `hub` at random times for 10 trials. Measure time from kill to recovery.
  - Target: Detection within 3 seconds, recovery within 5 in at least 9/10 trials.
- **E: Physically unplugging sensors**
  - Method: Unplug during soak and plug back in after 10 minutes.
  - Target: Degraded within 5 seconds, no repeated restarting, full recovery within 10 seconds of replugging.
- **Posture classification**
  - Method: Sessions with timestamped labels of positions. Report a confusion matrix from IMU, camera, and fused.
  - Target: Fused false positive rate below 5%, fused detection at least 85% and better than either sensor on their own.
- **Alert latency**
  - Method: Time between bad posture to speaker/buzzer going off.
  - Target: Go off within 5 seconds of posture check.
- **Resources**
  - Method: CPU% and RSS per process, sampled every minute, plus temperature over the soak.
  - Target: No RSS growth beyond 5% after 2 hours, temperature below 80 Celsius.
- **48 hour soak**
  - Method: Heartbeat every hour with liveness, RSS and event counts, one injected fault in the log.
  - Target: 48 consecutive hours, no unhandled process death.

### Ownership map

- **Maeve Foster:** `imu_proc` (I2C driver code, complementary filter), the hub fusion state machine, calibration. Mechanism C: SCHED_FIFO experiments, the jitter, and deadline-miss measurements.
- **Tiffany Chen:** `cam_proc` (V4L2 capture, HSV marker detection, CVA), supervisor, IPC sockets, logging and recovery. Mechanism E: kill and unplug fault-injection experiments, log recovery test.
- **Both:** `CLAUDE.md`, build and Makefiles, replay harness, classification experiment, evaluation report.

### AI-use plan

**Claude Code:**

- Plan the supervisor: decide when and how the "watcher" program restarts the others.
- Explain V4L2, I2C and epoll: V4L2 is how Linux talks to the camera, I2C is how the Pi talks to the tilt chip, and epoll is a way for a program to wait on several things at once.
- Build the replay harness: a tool that plays recorded sensor data back through our system, so we can test without sitting in front of the camera.
- Generate test fixtures: make labeled sample data to test against.

**Amendment (2026-12-06, team decision):** the paragraph below is the submitted M2 text. We since learned that generated code is allowed as long as we understand it and can change it ourselves, so Claude generated the complementary filter and the fusion state machine at Maeve's request (recorded in PROMPTLOG_MAEVE.md and the transcript in `transcripts/maeve/`). Every value that is an open decision is a named setting in `posture.conf`, so we tune behavior without code changes. HSV detection and CVA remain Tiffany's to decide on.

**Us:** We will write the posture logic ourselves. The HSV detection (code for finding colored stickers in each camera picture), the CVA computation (a formula that turns the two sticker positions into the head-forward angle), and the complementary filter (blending the gyro and "which way is down" readings into one tilt angle). The fusion state machine, which sets rules to decide Good, Slouch, Away, or Degraded from both sensors.

### Known issues in the submitted M2 text

These are listed so the final `DESIGN.md` can record what M2 got wrong (the handout asks for a changelog).

1. The "IMU unplugged" row says `imu_proc` "restarts". The diagram and the E justification say a child that reports ABSENT stays up and is not restarted.
2. The diagram names the camera's no-marker status `NO_USER`; the failure table calls it "no markers". Pick one name.
3. Dwell time N, hysteresis length, posture angle thresholds and the HSV color ranges have no numeric values yet.
4. The Storage section does not give rates, file format, retention or log size cap. The M3 section below defines the log format. Retention and size cap (team decision 2026-12-07): 64 MiB per file plus one rotated copy, 128 MiB at most. The first cap, 5 MiB, was a placeholder chosen before any data; the overnight run measured about 160 KB/h (almost all per-minute `CAM_SUMMARY`/`IMU_SUMMARY` records), about 8 MB per 48 h, so 5 MiB plus one copy would have dropped the first day of soak evidence. 64 MiB keeps the whole soak in one file with about 8x margin and is 0.1 % of the 117 GB card.
5. "Within 5 seconds of posture check" does not say which timestamps start and stop the measurement.
6. Marker colors (decided 2026-11-12, ranges set 2026-11-19; the green ear range and the purple range here are SUPERSEDED by items 7 and 9 and kept as history): the neck (C7) marker is PURPLE instead of blue. Pink was measured first and its dark pixels read as hue about 357-3, which overlaps skin and red. Ranges in `posture_cfg_default()` were tuned live with `make camdebug` on our sticky notes: EAR (green) hue 90-172, S >= 0.50, V >= 0.25; C7 (purple) hue 250-310, S >= 0.38, V >= 0.40. Evidence: green clicks read hue 156-171 (S 0.86-1.00, V 0.56-0.66); purple clicks read hue 253-303 (S 0.27-0.51, V 0.37-0.88) depending on angle and light. Lowering brightness minimums to 0.15-0.18 flooded the picture with noise pixels, so the purple brightness minimum is raised to 0.40. Still open: `max_sigma_px` stays 12 (14 not yet tested), preferred note size is about 200-300 matched pixels, and the ranges must be re-measured if notes or lighting change.
7. Marker design (decided 2026-11-19): both tags are PURPLE, so the green ear range in item 6 no longer applies. The detector (`posture_detect.c`, written by the team) finds connected clusters of purple pixels, keeps those that look like a sticker, accepts a frame only when exactly two remain, and calls the upper one the ear tag and the lower one the neck tag. Pending team confirmation: (a) the exactly-two rule means a third sticker-sized purple object rejects the frame (the alternative is to keep the two largest clusters); (b) RESOLVED 2026-11-19 from live runs (the range was later revised by item 9): the defaults were then the tuned range (hue 250-310, S >= 0.38, V >= 0.40) with min_pixels = 30 and max_sigma_px = 12 (the submitted looser values were hue 250-320, S >= 0.30, V >= 0.25, min_pixels 12; with them the live runs showed 9-37 clusters per frame, 6 of 30 frames with three good clusters, and a 25-pixel fragment accepted as a tag, while the tuned range showed 2-9 clusters). With tags of about 100-150 pixels, 80-90 percent of seconds with both tags in view gave OK; max_sigma_px = 14 made no visible difference at that tag size; (c) a 2-pixel-wide gap inside a tag splits it into several clusters and rejects the frame, so real sticky notes must be checked with `make camdebug` (watch `clusters` against `good`). `cam_debug` now shows purple pixels, clusters, good clusters and the reject reason; its tuning options are `--hue`, `--smin`, `--vmin`, `--max-sigma`, `--min-pixels`, `--min-fill`, `--max-aspect`, `--min-sep` and `--min-dy`.
8. Posture classes (decided 2026-12-05): two classes only, GOOD and BAD, with no in-between class and no excluded zone. A posture becomes BAD once the neck/back tilt passes a strict margin from the user's own upright baseline, because bad posture happens subconsciously and quickly. The margin is measured from the recordings described in `docs/RECORDING.md` with `tools/posture_summary.py`, against a baseline from a deliberate sit-tall hold at the start of every session (pooled `tall_start` and `tall_mid`), because the user's natural upright drifts between sessions. Camera margin DECIDED 2026-12-06 (Tiffany, from natural3): 12 degrees of CVA below the baseline (`cva_on_deg = 12`), 5 s dwell; EVALUATION.md has the camera-only tables. Both devices are used for the decision: the camera drops out in about 7-10 percent of seconds and cannot see a back-only tilt, while the IMU streams continuously but its pitch needs the complementary filter, so every recording session logs the camera angle and the raw IMU readings with the same labels (`docs/RECORDING.md`) and pitch is computed later from the recorded raw values by the team's filter. The M2 text gates a slouch on pitch change AND CVA (Hub, fusion state machine); 'either the neck or the back tilting counts as bad' would be OR. This conflict is resolved at the end of this item. Measured so far, camera only: head forward drops the CVA about 21-33 degrees below that run's upright average, while a trunk lean with a neutral head left it about unchanged, so the camera cannot see a back-only tilt and the IMU is needed for it. Decided: leaning in to type or read and looking down at a phone count as BAD (Tiffany 2026-12-06, confirmed by Maeve; see "Axis convention and sideways leans"); the dwell is 5 s (`slouch_dwell_s`) with the on/off dead band as hysteresis; drinking was dropped from the protocol on 2026-12-07 because its holds were confounded (Maeve leaned back to drink) and its earlier data are not used (a post hoc re-score without drink is in EVALUATION.md). Not decided: a hip-hinge lean and turning the head. A strict margin makes false positives from natural variation more likely (upright varied about 7 degrees between holds), so the false-positive target (under 5 percent) has to be checked against the natural-activity recording. AND/OR DECIDED 2026-12-07 (Maeve and Tiffany): the rule is the setting `fusion_rule` (`and` is the M2 design and stays available); the shipped value is `fusion_rule = or` with pitch 7 / 4, a deliberate deviation from the M2 AND gate, chosen after scoring F1 both ways (`fusion_replay --set fusion_rule=or`). Evidence (F1, one sitter, REPLAY, EVALUATION.md): with the camera hold, AND detected 33-45 % against 58 % for the IMU alone, because the mild, back-only slouch barely moves the CVA (mean CVA deviation about 5-13 deg, threshold 12); OR 7/4 detected 70.2 % (84.1 % after calibration) with 0.8 % false positives, and was the only rule better than either sensor alone. Cost: a false bad reading from either sensor now counts. F2 (second sitter, REPLAY) checked it: OR detected 80.8 % with 0.0 % false positives (IMU only 80.5 %, camera only 78.1 %, AND 78.1 %), and the team kept pitch 7/4 and CVA 12/8. The 85 % detection target is missed on both fused sessions (F1 70.2 %, F2 80.8 %); the known misses are mild slouches below both thresholds and the 5 s dwell. The 12 degree camera margin did not carry over unchanged to a second person: mae1 (camera only, with the drink holds) had a 6 % false-alarm share and 77 % BAD detection; without the drink holds (post hoc) 0 of 138 GOOD seconds were flagged and 94 % of BAD seconds were detected at the 5 s dwell (81 % at 10 s). EVALUATION.md has the tables.
9. Marker color range revised for lighting (2026-12-06): the purple range is now hue 248-308, S >= 0.18, V >= 0.35 (min_pixels 30 and max_sigma_px 12 unchanged), replacing item 7's 250-310, 0.38, 0.40. Reason: in a darker spot and a brighter spot the webcam's auto-exposure made the tags paler (clicks S 0.21-0.28), so S >= 0.38 lost them (about 14 percent valid seconds). Live runs on the Pi with the new range: darker spot 48 of 49 seconds valid, brighter spot 23 of 24 (after the tags came into view), usual spot 34 of 43. Tag clicks read hue 250-285, S 0.22-0.37, V 0.52-0.89; white wall and background clicks read S 0.00-0.06 and were rejected; clicks on other things (hue 343-357) were rejected by the hue window. A first loosening (S >= 0.15, V >= 0.40, hue 250-310) failed in the usual spot (about 24 percent valid, skin leaking in, and three false OK readings with the neck tag at the picture corner). Still open: in the usual spot the ear tag reads hue 250-253, right at the lower edge, so it sometimes fragments (EAR n=35-104 and good=3 seconds); a lower hue edge near 244 is untested; a fragment can still shift the centroid (one reading 71 instead of about 84); a cluster pair farther apart than the setup allows is still accepted. A fix inside the detector (growing from a strict color core, merging fragments, a maximum separation) is for the team.

## Changes from the M2 design (changelog as of 2026-12-09)

What the finished system does differently from the submitted M2 text. Each row points to where the reason and evidence are.

| Change | M2 design | Now | Where |
|---|---|---|---|
| Buzzer deferred | GPIO18 buzzer/speaker, 60 s cooldown | The alert is the change to SLOUCH, logged as a `POSTURE` record and shown by `tools/posture_watch.py`; alert latency is measured to that record | "Console display instead of the buzzer" |
| Fusion rule | Slouch needs pitch AND CVA | `fusion_rule = or`, pitch 7/4, CVA 12/8 (`and` still available) | item 8 |
| Posture classes | Thresholds unspecified | Two classes, GOOD and BAD, strict margin from a sit-tall baseline; leaning in and phone use count as BAD; sideways leans out of scope | item 8, "Axis convention and sideways leans" |
| Markers | Two colored stickers (green and blue) | Two purple tags found as connected clusters; the upper one is the ear; range hue 248-308, S >= 0.18, V >= 0.35 | items 6, 7, 9 |
| No-marker status name | `NO_USER` and "no markers" both used | `NO_MARKERS` | Step 1 |
| Camera frame rate | 5 Hz | 5 fps requested, the driver's granted rate is used | "Camera capture" |
| Camera freshness and gate | 10 s without markers while seated gives DEGRADED | 2 s freshness; a gate (3 s to acquire, 10 s to lose) and a 2 s hold of the last valid CVA | "Freshness and mode", "Camera gate" |
| No-sensor mode | Not specified | `NO_SENSORS` (no coaching or alerts) | "Freshness and mode" |
| AWAY | No markers and large IMU motion | Off (`away_motion_dps` and `away_s` unset): stepping away shows DEGRADED | settings table, EVALUATION.md |
| Log size | No cap given | 64 MiB plus one rotated copy | known issue 4 |
| Who wrote the posture code | The team writes the filter, fusion, HSV and CVA | Generated code is allowed if the owner understands it: Claude generated the filter and fusion at Maeve's request; the purple detector is the team's own file | AI-use amendment |
| Alert latency timestamps | "Within 5 seconds of posture check" | From the qualifying check to the `POSTURE` record | known issue 5, console section |

Results against the M2 targets (jitter, kill recovery, unplug, posture accuracy, resources, the 48-hour soak) are in `EVALUATION.md`. Two targets are not met: fused detection of 85 % (F1 70.2 %, F2 80.8 %) and supervisor RSS growth under 5 % (5.28 % in the soak).

## M3 interim decisions (camera only)

This section is history. It was written early, while our MPU-6050 boards were defective, so it covers `cam_proc` only; the IMU works now and `imu_proc` has its own sections below. These were deliberate, temporary deviations from the M2 design, and all are now reverted or done:

| # | Deviation | M2 design | Reverts when |
|---|---|---|---|
| 1 | ~~`cam_proc` writes the application log itself~~ **Reverted in Step 1:** hub writes the log | Only `hub` persists application logs | done |
| 2 | ~~No supervisor~~ **Reverted in Step 2:** `build/supervisor` starts and restarts all processes, and the systemd unit runs it (Step 2) | supervisor + Unix domain sockets | done |
| 3 | Log is `./posture.log` in the working directory (`--log PATH` overrides). **Under systemd (Step 2) it is `/var/lib/posture/posture.log`**; runs started by hand still use `./posture.log` | `/var/lib/posture/` | done for the service |
| 4 | ~~Marker detection (`posture_detect.c`, student-written) runs on every good frame but does not accept markers live yet (EVALUATION.md, 2026-11-05)~~ **Reverted:** the two-purple-tag detector (items 7 and 9) accepts markers live, `cam_proc` sends the CVA to hub in `CAM_DATA`, and hub fuses it | HSV markers, centroids, CVA | done |

### Camera capture
- `/dev/video0`, V4L2, YUYV 320×240, 5 fps requested, 4 mmap buffers. The format and frame interval the driver actually grants are logged in `CAM_OPEN` (plus `CAM_FORMAT_MISMATCH` if the size differs).
- **Frame rate (team decision, 2026-11-12):** `cam_proc` still asks for 5 fps but runs at whatever rate the driver grants, so different webcams work without changes. One webcam on our Pi granted 1/30 s per frame. This replaces the M2 "5 Hz". The granted interval is logged in `CAM_OPEN` (`tpf=`) and the measured rate in `CAM_SUMMARY` (`fps=`).
- Frames stay in the mmap buffers and are requeued right after the callback. No pixel data is logged or saved; only derived numbers are (marker counts, CVA and confidence in `CAM_SUMMARY`).
- Each dequeue waits at most 1 s (`poll`). A timeout is a stall. 5 consecutive stalls close the device, report `CAM_ABSENT op=stall`, and reopen it immediately.
- Unplug (`ENODEV`/`EIO`/`ENOENT`/`ENXIO`/`EBUSY`, or `POLLERR`) closes the device, logs `CAM_ABSENT` once, and retries every 5 s. Failed retries are counted in `CAM_SUMMARY`, not logged one by one. Reconnecting logs `CAM_RECONNECTED down_ms=…`.
- A wrong device or unsupported format is `CAM_FATAL`: the process exits 1.
- **Priority:** `cam_proc` sets itself to nice 5 at start-up (M2 diagram: `SCHED_OTHER`, nice 5), so under CPU load image work gives way to hub and `imu_proc`. Lowering priority needs no privilege; `CAM_START` reports the nice value read back, and a failure is logged as `CAM_NICE_FAILED` (the camera still runs).

### Log format
One record per line:

```
<CLOCK_MONOTONIC s.ns> <UTC ISO-8601 ms> <proc> <EVENT> key=value ... *<crc32>
```

- The CRC-32 (IEEE, lowercase hex) covers every byte before ` *`. Records are at most 512 bytes; an oversized body is replaced by `truncated=1`. CR/LF in values become `_`.
- Each record goes out in one `write()` on an `O_APPEND` fd. A failed write is truncated back out of the file.
- **Batched sync** (M2: "fsync batched"): hub calls `fdatasync` on the log every **10 s** if anything was written (team decision), and **at once** after `HUB_MODE`, `DISK_WARN`, `THERMAL_WARN` and supervisor restart/watchdog records. So a power cut loses at most about 10 s of other records, and the torn-line repair handles a half-written last line. A rotated file is synced before it is closed; failures are counted (`sync_failures` in hub's `HEALTH`).
- On open, an unterminated tail is dropped, then the final complete line is dropped if its CRC fails. A `LOG_TORN_REPAIRED bytes=N` record follows.
- Events: `CAM_START`, `CAM_OPEN`, `CAM_FORMAT_MISMATCH`, `CAM_SUMMARY` (capture stats plus `mk_frames`, `mk_found`, `mk_none`, `mk_skip`, `cva_deg`, `cva_conf`), `CAM_STALL`, `CAM_ABSENT`, `CAM_RECONNECTED`, `CAM_FATAL`, `CAM_STOP`, `HEALTH` (hourly: uptime, RSS, totals), `LOG_TORN_REPAIRED`, `LOG_ROTATED`.

### Open decisions (placeholders, team to confirm)
| Item | Placeholder | Where |
|---|---|---|
| Log size cap | 64 MiB, plus one rotated copy `posture.log.1` (128 MiB worst case; was 5 MiB until 2026-12-07, see item 4 above) | `APPLOG_CAP` in `src/common/applog.h` |
| Summary interval | 10 s (per-frame lines would be about 430k/day) | `CAM_SUMMARY_S` in `src/cam_proc/main.c` |
| Whether one rotated `.1` copy fits "single log file" | allowed | `applog.c` `rotate()` |
| Disk-space (<10%) and thermal checks | not in cam_proc; belong to hub | — |

## Interim decisions: basic imu_proc

This section is history: the first `imu_proc` read the MPU-6050 and reported raw values, with no filter, no `SCHED_FIFO` and no hub connection. These were deliberate, temporary deviations from the M2 design, and all are now reverted. The sensor access, absent handling and log events below still describe the current `imu_proc`.

| # | Deviation | M2 design | Reverts when |
|---|---|---|---|
| 1 | ~~`imu_proc` writes its own log, `./imu.log`~~ **Reverted in Step 1:** events go to hub | Only `hub` persists application logs | done |
| 2 | ~~Default scheduler~~ **Reverted in Step 3:** sampler thread at `SCHED_FIFO` 80 | `SCHED_FIFO`, priority 80 (confirmed by the team 2026-12-05) | done |
| 3 | ~~No pitch; converted accel, gyro and temperature only~~ **Reverted:** `imu_filter.c` gives pitch (see "Complementary filter"; generated by Claude at Maeve's request, 2026-12-06) | Complementary filter gives pitch | done |
| 4 | ~~No IPC, no supervisor. Started by hand~~ **Reverted in Steps 1 and 2:** `IMU_DATA` goes to hub at 10 Hz and the supervisor starts it and watches its heartbeat | UDS to hub at 10 Hz, 1 Hz heartbeat | done |

### Sensor access
- `/dev/i2c-1`, address `0x68`. `WHO_AM_I` must read `0x68`; any other value is treated as ABSENT and logged as `who_am_i=0x..`.
- Setup writes `PWR_MGMT_1 = 0x01` (awake, PLL with X gyro reference), gyro ±250 °/s and accel ±2 g. `SMPLRT_DIV` and the DLPF stay as the chip has them. Setup runs again on every reconnect.
- Setup is then verified: after a 100 ms wait, `PWR_MGMT_1` must read back `0x01` and one burst must contain non-zero data. If not, the sensor stays ABSENT (`op=verify_awake` or `op=verify_zero_data`) and setup is retried on the normal schedule. A chip that reset during setup acknowledges writes but sleeps and returns zeros.
- One 14-byte `I2C_RDWR` burst from `ACCEL_XOUT_H` every 10 ms, on `clock_nanosleep` `ABSTIME` deadlines. After an overrun the loop continues from the current time. Each sample is timestamped with `CLOCK_MONOTONIC`.
- Conversion (register map RM-MPU-6000A-00 rev 4.2): 16384 LSB/g, 131 LSB/(°/s), temperature = raw / 340 + 36.53.
- The console shows the current values at 10 Hz. Without a current reading it shows the status instead. Only when stdout is a terminal: under systemd stdout is the journal, which got a new line for every update (about 860,000 a day) until this was changed.

### Absent handling
5 consecutive read errors close the bus and log `IMU_ABSENT` once. Setup is retried after 1, 2, 4, then every 5 s. The 5 s cap keeps replug recovery inside the 10 s target. Permission errors on the device are `IMU_FATAL`: the process exits 1. An all-zero burst counts as a failed read, because a chip that resets after setup keeps answering on the bus but returns only zeros. This extends the M2 trigger, which lists I2C errors only; such a record shows `i2c_err=5 op=all_zero_burst errno=0`, and those reads are included in the `i2c_errors` counts. Data frozen at non-zero values is not detected.

### Log events
Sent to hub as EVENTs and written by hub in the M3 log format above (see Step 1). The failure table's `-> DEGRADED(cam-only)` appears as a separate `HUB_MODE` record from hub.

- `IMU_START`, `IMU_OPEN`, `IMU_ABSENT`, `IMU_RECONNECTED`, `IMU_FATAL`, `IMU_STOP`, `HEALTH` (hourly: uptime, RSS, totals), `LOG_TORN_REPAIRED`, `LOG_ROTATED`.
- `IMU_SUMMARY` every 10 s: status, window, sample and error counts, plus the latest reading and its age. The reading is omitted when none is current. Individual samples are not logged (about 8.6 million lines a day at 100 Hz).

### Open decisions (placeholders, team to confirm)
| Item | Placeholder | Where |
|---|---|---|
| Summary interval | 10 s | `IMU_SUMMARY_S` in `src/imu_proc/main.c` |
| Retry backoff | 1, 2, 4, 5 s | `retry_delay_s` in `src/imu_proc/main.c` |
| DLPF and sample-rate divider | left unset | `src/imu_proc/mpu6050.c` |
| Log size cap | 64 MiB plus one rotated copy, the same hub log as the camera's | `APPLOG_CAP` in `src/common/applog.h` |

## Step 1: IPC and a minimal hub

`hub` receives data and events from both sensor processes, decides once per second which sensors are usable, and is the only writer of the application log. This describes the Step 1 hub. Posture decisions came later (see "Fusion state machine"), and the supervisor (Step 2) now starts hub; starting the processes by hand is still possible.

### Sockets
- One `SOCK_SEQPACKET` Unix socket per source: `<run_dir>/imu.sock` and `<run_dir>/cam.sock`. `run_dir` defaults to `/run/posture` (`--run-dir` overrides, on all three programs). The socket a message arrives on identifies the sender.
- For runs started by hand: `sudo mkdir -p /run/posture && sudo chown $USER /run/posture` once per boot (`/run` is cleared at reboot). Under systemd (Step 2) the unit creates it.
- hub listens; at startup it removes a leftover socket file from an earlier run, never any other kind of file. A new connection from a source replaces the old one, so a restarted sensor process just reconnects.
- Only one hub at a time: hub takes an `flock` on `<run_dir>/hub.lock` before touching the sockets and exits with `HUB_FATAL ... reason=another_hub_running` if another hub holds it. The kernel releases the lock when its holder dies, even by SIGKILL. Before this, a hub started by hand next to the service took over the socket files, and processes that reconnected were silently split between two logs (Pi test, 2026-12-05).
- While hub is not running, or is being killed by the watchdog, the supervisor holds its events in its queue instead of sending them: a paused hub still accepts messages into its socket buffer and then loses them when it is killed (the hub watchdog test lost its `SUP_WATCHDOG` record this way).
- Senders (`src/common/ipc_client.c`) connect lazily, retry at most once per second, and send with `MSG_DONTWAIT | MSG_NOSIGNAL`. A message that can't be sent (hub busy, down or restarting) is dropped and counted (`ipc_dropped` in `HEALTH`/`*_STOP`); its `seq` is still used, so hub counts the gap. Every event is also printed to the sender's stderr (the journal under systemd), so events are not lost while hub is down.

### Messages (`src/common/msg.h`, `MSG_VERSION` 4)
Fixed-size structs with explicit padding, sizes checked at compile time. Same machine and compiler on both ends, so they are sent as-is.

| Type | Sender | Rate | Contents |
|---|---|---|---|
| header (all) | | | version, type, `seq` (+1 per message sent or dropped), sender's `CLOCK_MONOTONIC` ns, status (`OK`/`ABSENT`/`NO_MARKERS`) |
| `IMU_DATA` | imu_proc | 10 Hz | `pitch_deg`, `pitch_valid` (1 once the filter has a pitch), `motion_dps` (message version 4); status `OK` or `ABSENT` |
| `CAM_DATA` | cam_proc | 5 Hz, independent of the camera frame rate (also while ABSENT; the first Pi run measured 4 Hz there because of a fixed 250 ms sleep, since fixed) | `cva_deg`, `confidence`, `cva_valid`, time of the frame behind them |
| `EVENT` | both | as they happen | name `[A-Z0-9_]+` (< 32 bytes), key=value body (< 400 bytes; 200 in version 2, which truncated every `CAM_SUMMARY`) |

- `CAM_DATA` status: `ABSENT` while the device is gone; `NO_MARKERS` when the latest frame (at most 1 s old) had no valid markers; otherwise `OK`. The CVA is marked valid only if its frame is at most 1 s old, so stale CVA is never sent as current. The "no markers for 10 s while the IMU shows the user seated" rule is fusion logic in hub (Step 4).
- hub checks every message: length for its type, version, type allowed on that socket, status in range, valid flags 0/1, finite values, confidence in 0..1, NUL-terminated event text. Rejects are counted per source; the first per connection is logged as `HUB_REJECT`.
- The no-marker status is named `NO_MARKERS` (resolves M2 known issue 2, which also used `NO_USER`).

### Freshness and mode
- A source is usable if it is connected, its last data message is at most 2 s old, and it reports usable data: IMU status `OK` (fusion additionally checks `pitch_valid`); camera status `OK` with a valid CVA.
- 2 s: M2 design value for the IMU; team decision to use the same for the camera.
- Mode, evaluated each second: `OK` (both), `DEGRADED(cam-only)`, `DEGRADED(imu-only)`, `NO_SENSORS` (neither; no coaching or alerts — team decision, not in M2). A sensor process that is alive and reports `ABSENT` is not treated as crashed.

### Log
hub writes `posture.log` (`--log` overrides) with `applog.c`. Sensor events keep their names and bodies and are written under the sender's name, e.g. `imu_proc IMU_ABSENT ...`. hub's own records:

- `HUB_START`, `HUB_STOP`, `HUB_FATAL`, `HUB_ERROR`.
- `HUB_CLIENT source=imu|cam state=connected|disconnected reason=eof|replaced|recv_error`.
- `HUB_MODE from=… to=… imu=<why> cam=<why>`, only on change. `<why>` is `ok`, `disconnected`, `no_data`, `stale`, a status (`ABSENT`, `NO_MARKERS`) or `no_cva`. This is the failure table's `-> DEGRADED(...)`.
- `HUB_SUMMARY` every minute: mode, and per source its state, messages, rejects and seq gaps. Posture time summaries come with fusion.
- `HEALTH` hourly: uptime, RSS, mode, mode changes, log write failures (extended in Step 5, "Hub periodic checks").
- `HUB_REJECT` as above.

Hub's event timestamps are when hub wrote them; the sender's own time is in the message header but is not logged.

## Step 2: supervisor and heartbeats (mechanism E)

`build/supervisor` starts `hub`, then `imu_proc` and `cam_proc` 0.5 s later (from its own directory, or `--bin-dir`), and passes `--run-dir` to all of them and `--log` to hub. systemd keeps the supervisor itself running (see "Running under systemd" below); it can also be started by hand.

### Starting children
- `fork`/`exec`. Before `exec` the child resets its signal mask (the supervisor blocks signals for its `signalfd`, and a blocked mask survives `exec`), resets SIGPIPE, sets `PR_SET_PDEATHSIG(SIGTERM)` so it dies with the supervisor, and gets the write end of a heartbeat pipe on fd 3 with `POSTURE_HEARTBEAT_FD=3`. Every other supervisor fd is close-on-exec.
- A restarted supervisor starts fresh children; it never adopts old ones (they died with the old supervisor).

### Crash and hang handling
- Crash: `SIGCHLD` (via `signalfd`) → `waitpid(WNOHANG)` → `SUP_CHILD_EXIT` with exit code or signal → restart after a backoff.
- Hang: children write one heartbeat byte about once a second (`src/common/heartbeat.c`) from their main loop: imu_proc after each tick's I2C work, cam_proc after each open/dequeue (each bounded by 1 s), hub on its 1 Hz timer. No first heartbeat within **5 s** of start (team rule, CLAUDE.md) or more than **3 s** between heartbeats (M2 design) → `SIGKILL` (`SUP_WATCHDOG`) → reaped and restarted. Checked every 100 ms.
- A sensor that is alive and ABSENT keeps looping and beating, so it is not restarted.
- Backoff: 1 s, doubling to 30 s for repeated quick failures (M2 design). A child that ran at least **60 s** before failing is back to 1 s (team decision). No give-up limit.
- `--no-watchdog` turns hang detection off. Programs started without the supervisor have no `POSTURE_HEARTBEAT_FD` and don't send heartbeats; `*_START` records show `heartbeat=on|off`.

### Stopping
SIGTERM or SIGINT → SIGTERM to the sensors; `SIGKILL` to any still running after **3 s** (team decision). Once both are gone, `SUP_STOP` is sent, then SIGTERM to hub, again with `SIGKILL` after 3 s. Hub reads what is still queued before its `HUB_STOP`, so every `*_STOP`, `SUP_CHILD_EXIT ... cause=stop` and `SUP_STOP` reaches the log. The supervisor exits once all are reaped. No orphans. Each child runs in its own process group, so Ctrl-C in the supervisor's terminal reaches only the supervisor (before this, Ctrl-C hit all four at once and hub exited before the others' stop records arrived; first Pi test, 2026-12-05).

### Supervisor events
- `SUP_START`, `SUP_CHILD_START`, `SUP_CHILD_EXIT` (exit or signal, `cause=exit|watchdog|stop`, run time), `SUP_RESTART` (restart number, delay, consecutive failures), `SUP_WATCHDOG` (silence, whether a first heartbeat ever came), `SUP_STOPPING`, `SUP_STOP_KILL`, `SUP_STOP`, `SUP_ERROR`.
- Every body starts with `mono=<s.ns>`, the supervisor's `CLOCK_MONOTONIC` time when it happened, so kill-trial timings stay exact even when the record is written later.
- Sent to hub on a third socket, `<run_dir>/sup.sock` (`MSG_SRC_SUP`, EVENTs only; data messages are rejected), and logged as `supervisor SUP_...`. While hub is down they wait in a queue of 32 (oldest dropped and counted) and are sent once hub is back, so a hub crash and its restart still reach the log. Every event is also printed to the supervisor's stderr.
- `HUB_SUMMARY` adds `sup=connected|disconnected sup_msgs= sup_rejects=`.

### Running under systemd
- Unit template: `deploy/posture-supervisor.service.in`. `sudo make install` copies the four binaries `make` already built to `/usr/local/lib/posture-coach/`, fills in the service user (the user who ran sudo, or `SERVICE_USER=`) and writes `/etc/systemd/system/posture-supervisor.service`. It does not build as root, enable or start anything. `sudo make uninstall` removes the unit and binaries and keeps the log.
- Installed copies rather than `build/`, so rebuilding while the service runs doesn't swap binaries under it, and because `ProtectHome=yes` hides home directories.
- Start now and at boot: `sudo systemctl enable --now posture-supervisor` (the 48-hour soak needs it at boot). After an update: `make && sudo make install && sudo systemctl restart posture-supervisor`. Diagnostics: `journalctl -u posture-supervisor` (stderr of all four processes); application log: `/var/lib/posture/posture.log`.
- `Restart=always`, `RestartSec=1`, `StartLimitIntervalSec=0` (systemd never gives up; the supervisor's own backoff prevents restart storms of the children).
- `RuntimeDirectory=posture` creates `/run/posture` for the sockets; `StateDirectory=posture` creates `/var/lib/posture` for the log; both owned by the service user, mode 0750. `SupplementaryGroups=i2c video` for `/dev/i2c-1` and `/dev/video0`.
- `KillMode=mixed`: `systemctl stop` sends SIGTERM to the supervisor only, which stops the children in its own way (3 s grace) so their `*_STOP` records reach the log; systemd SIGKILLs anything left after `TimeoutStopSec=10`. If the supervisor itself dies, its children get SIGTERM through `PR_SET_PDEATHSIG` and systemd restarts the whole set after 1 s.
- Hardening: `NoNewPrivileges`, `ProtectSystem=strict`, `ProtectHome`, `PrivateTmp`, and `RestrictAddressFamilies=AF_UNIX` + `IPAddressDeny=any`, which make the offline requirement enforced rather than just followed.
- `LimitRTPRIO=80` and `LimitMEMLOCK=64M` (Step 3) let `imu_proc`'s sampler use `SCHED_FIFO` 80 and lock its memory under the service.

### Kill trials (mechanism E evaluation)
- `make killtrials` (Pi, service running, as the service user) runs `tools/kill_trials.py`, then `tools/kill_analyze.py` on `/var/lib/posture/posture.log` (and `posture.log.1`). Results go to `bench/kills-<date>.csv` and `.txt`.
- The runner sends `SIGKILL` to `imu_proc`, `cam_proc` and `hub`, 10 each by default, in a random interleaved order from a recorded seed. It records each kill time on `CLOCK_MONOTONIC`, the same clock as the log. It only kills a process with that exact name whose parent is the running supervisor.
- **Spacing (team decision):** random 65–95 s between kills, and a target is killed only after it has run at least 61 s. The supervisor's backoff resets after 60 s of running, so each trial measures recovery from the 1 s first restart rather than the backoff. About 40 minutes for 30 kills.
- **Detection:** kill → the supervisor's `SUP_CHILD_EXIT` for that pid (its `mono=` time). Target ≤ 3 s.
- **Recovery (team decision):** kill → the restarted process doing its job again. Target ≤ 5 s.
  - `imu_proc`: its first `IMU_OPEN`.
  - `cam_proc`: its first `CAM_OPEN`, or `CAM_ABSENT` while the camera is unplugged.
  - `hub`: hub's mode back to what it was before the kill, after its `HUB_START`; `HUB_START` is reported too.
- A process passes when both targets are met in at least 90 % of its trials (9 of 10). A record not found within 60 s is reported as missing and counts as a miss; nothing is estimated.
- Only `kill -9` (the design's fault). Hangs (`kill -STOP`) are not part of these trials.

### Unattended evaluation run (`make overnight`)
- Runs `tools/overnight.sh` as root under `systemd-run` (unit `posture-overnight`), so it keeps going after logout. Follow it with `journalctl -u posture-overnight -f`; `sudo systemctl stop posture-overnight` ends it early.
- Phases, each with its own time limit; a failed phase is recorded and the next still runs (only a failed build stops the rest):
  1. **setup:** build and `make test` as the normal user (never as root), `make install`, restart the service, and record the commit, kernel, temperature, disk, memory and camera devices.
  2. **kill trials** (service running): `KILL_TRIALS` per process, about 40 minutes for 10.
  3. **jitter benchmark** (service stopped): four configurations of `BENCH_SECS`, about 2 hours.
  4. **resources** (freshly restarted service): `tools/resmon.py` samples CPU % and RSS of each process and the SoC temperature every minute for `RES_MIN` minutes (default 180).
  5. **report:** `bench/overnight-<date>/overnight-summary.md` with each phase's status and results, plus the raw outputs, the `posture.log` lines from the run and the service journal.
- The service is always started again at the end, also after an early stop.
- **Resource analysis (team decision):** per process, mean RSS over the 10 minutes after a 10-minute warm-up vs the mean over the last 10 minutes; target under 5 % growth when that span is at least 2 hours. Restarts (pid changes) are counted, and growth then uses the latest pid only. Temperature target: peak under 80 °C. CPU % is mean and max (100 % = one core).
- Nothing physical is tested: unplugging, posture sessions and camera runs need people. While the camera is unplugged the report says so (camera devices are listed at the start).

### Soak runner (`make soak`, rehearsal `make soakcheck`; plan approved 2026-12-07)
`tools/soak.sh` runs as root under systemd-run (`make soak`, 48 h, detached) or in the foreground (`make soakcheck`, 20 min, a rehearsal that is never soak evidence). It watches the installed service; it doesn't change the product.
1. **setup:** as for the overnight run (build and `make test` as the user, install, restart), and records whether the service is enabled at boot.
2. **live sensors:** the soak window starts only once hub's status file shows `imu=ok` and a camera present (`ok`, `NO_MARKERS` or `no_cva`) within 90 s; otherwise the run stops (live sensors only, CLAUDE.md section 5).
3. **watch:** `tools/resmon.py` every minute for the whole window; an hourly progress line in the runner's journal.
4. **injected faults:** at minutes 120, 1440 and 2400 (hours 2, 24, 40; `FAULT_MIN`), one `kill -9` each of imu_proc, cam_proc and hub (`tools/kill_trials.py --trials 1`). soakcheck: one round at minute 2.
5. **unplugs (by hand):** each sensor once for 10 minutes, at any time; `python3 tools/soak_report.py --mark "imu unplug"` (and `imu replug`, `cam unplug`, `cam replug`) records the physical moments on CLOCK_MONOTONIC in `bench/soak-marks.txt`.
6. **report:** `bench/soak-<date>/soak-summary.md` from `tools/soak_report.py`, plus the kill-trial and resource analyses, the log excerpt and the journal. Exit status 0 only when every check is met.

Check definitions (`tools/soak_report.py`):
- **Process death:** every `SUP_CHILD_EXIT` in the window is injected (its pid was killed by the runner), a service stop, a watchdog kill, or unexpected. It is **unhandled** if no `SUP_CHILD_START` for that child follows within 60 s (the backoff caps at 30 s). The supervisor itself dying shows as `SUP_START` in the window or a systemd restart (`NRestarts`). Target: no unhandled death and no supervisor restart.
- **Injected faults:** at least one; every killed pid must appear as an exit.
- **Unplug:** each `*_ABSENT` until its `*_RECONNECTED`. DEGRADED = the first `HUB_MODE` reporting that source missing, or "already" when hub was not `OK` before; within 5 s of the unplug mark (or of the ABSENT record, without a mark). Recovery = the first `HUB_MODE` showing the source back after the reconnect (or the reconnect itself when the mode does not change, e.g. camera back with no markers); within 10 s of the replug mark (or of the RECONNECTED record, which leaves out the detection delay). Any `SUP_RESTART` of that child while absent is a restart storm. The full soak requires one reconnected unplug of at least 10 minutes per sensor.
- **Hourly records:** `HEALTH` per process about once per hour of the window (each restart starts that process's hour again); hub's peak temperature under 80 °C and no `THERMAL_WARN`; `log_failures=0`. `throttled`, disk free, `DISK_WARN`, `LOG_ROTATED` and `LOG_TORN_REPAIRED` are reported.
- **Window (fixed 2026-12-09):** a record or mark counts only when both its CLOCK_MONOTONIC time and its UTC time (to the second) fall inside the run. CLOCK_MONOTONIC restarts at every boot while `posture.log` and `bench/soak-marks.txt` keep earlier boots, so the 48-hour soak, started a minute after a reboot, first reported four misses that all came from before the reboot. `soak.sh` passes `--start-utc` / `--end-utc` and gives `kill_analyze.py` the filtered excerpt.

## Step 3: SCHED_FIFO sampler and the jitter benchmark (mechanism C)

### Threads in imu_proc
- **Sampler** (`src/imu_proc/sampler.c`): one pthread at `SCHED_FIFO` priority **80** (M2 diagram, team-confirmed 2026-12-05). Every 10 ms on a fixed `CLOCK_MONOTONIC` grid it sleeps with `clock_nanosleep` `ABSTIME`, does one I2C burst read and pushes a record (scheduled deadline, wake time, read-done time, raw values) into a lock-free single-producer/single-consumer ring of 512 records (`imu_ring.h`). It owns the device: open, wake check, 5-failures-then-ABSENT, and the 1/2/4/5 s retries, all reported as ring records. It never logs, prints, allocates or sends. It starts with all signals blocked and a pre-touched stack.
- **Main thread** (default scheduler): every 20 ms drains the ring; feeds each sample to the filter; turns status records into `IMU_ABSENT`/`IMU_OPEN`/`IMU_RECONNECTED`/`IMU_FATAL` events; sends `IMU_DATA` and updates the console at 10 Hz; logs `IMU_SUMMARY` every 10 s and `HEALTH` hourly.
- **Heartbeat:** sent only if the sampler's wake-up counter moved since the last heartbeat, so a sampler stuck in an I2C call stops it and the supervisor restarts the process. An ABSENT sampler keeps waking every 10 ms and keeps the heartbeat going.
- **Fixed grid:** after an overrun the sampler does not shift its grid; a slot it is already 10 ms or more late for is skipped and counted as missed (reported with the next sample). A reconnect starts a fresh grid.
- **Memory:** `mlockall(MCL_CURRENT | MCL_FUTURE)` before the sampler starts; if not permitted, the process runs unlocked (`mlock_errno` in `IMU_START`).
- **No permission for SCHED_FIFO** (`EPERM`): the sampler runs under the default scheduler and `IMU_RT_FALLBACK wanted=fifo:80 got=other errno=` is logged. `IMU_START` reports `sched=fifo:80` or `sched=other`; `--sched other` forces the default scheduler for the comparison.
- **Filter** (`imu_filter.c`, see "Complementary filter" below): called once per sample, in order, from the main thread with the measured time since the previous sample. `IMU_DATA` carries `pitch_valid=1` once the filter sets `valid`.

### Timing definitions (team decision, 2026-12-05)
Shared by `rt_stats.c` (live) and `tools/jitter_stats.py` (benchmark files):
- interval: time between consecutive wake-ups; **jitter**: |interval − 10 ms|, reported as p99 (target ≤ 1 ms).
- wake latency: wake time − scheduled deadline; **late**: latency > 1 ms.
- **gap**: interval > 20 ms (target: none).
- **deadline miss**: a 10 ms slot skipped because the sampler was 10 ms or more past its deadline; miss % = missed / (wake-ups + missed) (target < 0.01 %).
- Percentiles are nearest-rank.

`IMU_SUMMARY` adds `iv_p50_ms iv_p99_ms iv_max_ms jit_p99_ms lat_max_ms late missed ring_drops` for each 10 s window; `HEALTH` and `IMU_STOP` add `missed_total`.

### Benchmark (`make jitterbench`)
- `imu_proc --bench FILE --bench-secs N --bench-label TEXT [--sched fifo|other]` records every wake-up (deadline, wake, done, missed, ok) in a buffer allocated before sampling (about 24 bytes per record; 30 min ≈ 4.3 MB) and writes it as CSV only at exit. These files are benchmark output in `bench/`, not the application log.
- `tools/jitterbench.sh` (run by `make jitterbench`, on the Pi, as root via sudo so both schedulers run with the same privileges, service stopped so nothing else uses the I2C bus) runs four configurations of `BENCH_SECS` (default 1800 s) each: default scheduler and FIFO, idle and under `stress-ng --cpu 4 --io 2 --vm 1 --vm-bytes 256M`, then prints the comparison with `tools/jitter_stats.py`.
- **Deviation:** the design's load is camera + `stress-ng`. While the camera is unplugged the load is `stress-ng` only; the loaded runs have not been repeated with the camera (EVALUATION.md), so this deviation stands.
- No CPU pinning (team decision); a pinned FIFO run is optional extra evidence.

## Step 5 (part): hub periodic checks

From the M2 failure table and storage section; buzzer alerts are not part of this.

### Disk (at start-up and hourly)
- `statvfs` on the folder holding the log (`/var/lib/posture` under the service): free % and free MB available to unprivileged users.
- **Below 10 % free** (M2): hub deletes **only its own rotated log** (`posture.log.1`), logs `DISK_WARN dir= free_pct= free_mb= warn_pct= deleted=posture.log.1|none summaries=suspended`, and **suspends the optional summaries**: it stops writing `HUB_SUMMARY`, `IMU_SUMMARY` and `CAM_SUMMARY` (counted as `suppressed_1h`). Everything else is still written: `HEALTH`, mode changes, ABSENT/reconnect events, supervisor events, warnings. While still below 10 %, each check warns again.
- **Back at 15 % or more** (team decision; the gap stops it flipping): `DISK_OK ... summaries=resumed`.
- With the log capped at 64 MiB plus one rotated copy, hub's own files cannot fill the disk; if the disk is full, something else filled it, and hub warns but never deletes other files (team decision).

### Temperature (at start-up and hourly)
- `/sys/class/thermal/thermal_zone0/temp`, and the firmware's throttle flags from `/sys/devices/platform/soc/soc:firmware/get_throttled` when readable.
- **Above 80 °C** (M2): `THERMAL_WARN temp_c= warn_c= throttled=`, logged only; nothing is throttled or shut down (M2).

### Hourly HEALTH records (liveness, RSS, event counts)
- **hub:** uptime, RSS, mode, mode changes, imu/cam/sup state, `disk_free_pct`, `temp_c`, `throttled`, `summaries=on|suspended`, and for the past hour `events_1h`, `absent_1h` (`*_ABSENT`), `restarts_1h` (`SUP_RESTART`), `watchdog_1h` (`SUP_WATCHDOG`), `suppressed_1h`; total rejects and gaps; log write failures.
- **supervisor** (new): uptime, RSS, restarts per child (hub/imu/cam), dropped queued events, watchdog on/off.
- **imu_proc, cam_proc:** their own hourly `HEALTH` (RSS and totals), as before.
- Per-minute CPU % and RSS per process are measured by `tools/resmon.py` during evaluation runs (`make overnight`), not written to the production log (team decision: about 6,000 extra lines a day).

### Testing options
`hub --health-s N --disk-warn-pct P --thermal-warn-c C` and `supervisor --health-s N` change the period and thresholds for tests by hand (e.g. `--disk-warn-pct 99` forces a disk warning). The service uses the defaults. `HUB_START` reports the values in use.

## Filter workbench (record on the Pi, replay offline)

Supports the complementary filter: record real IMU motion once, then run `src/imu_proc/imu_filter.c` over the recording as often as needed, without the sensor. The workbench computes no angle of its own.

### Recording (`imu_proc --record`)
- `./build/imu_proc --record rec/NAME.csv [--record-secs N] [--record-label TEXT]`, by hand on the Pi with the service stopped (so only one program reads the sensor). `rec/` is ignored by git: recordings are the team's data.
- Written by the main thread as it drains the ring (the SCHED_FIFO sampler is unchanged), flushed every 20 ms; about 6 KB/s.
- Format: header comments, then `t_ns,ax,ay,az,temp,gx,gy,gz` rows: `t_ns` is `CLOCK_MONOTONIC` when the read finished (the time the live filter's dt comes from), the rest **raw** MPU-6050 counts (exact; scaled at replay with `mpu_scale()`).
- Events in order as comment lines: `# open mono=…` when the sensor is (re)opened and `# absent mono=…` when it is lost.
- **Labels:** while recording from a terminal, a typed line + Enter is stored as `# label mono=… text` (e.g. "tilt forward 30"). Not when stdin isn't a terminal.

### Replay (`build/filter_replay REC.csv [OUT.csv]`)
- Built by `make` / `make replay`; runs on the Pi or in WSL. Uses the same `imu_filter.c` and the same dt rule as `imu_proc`: dt is the time since the previous sample, and **0 for the first sample and the first after each `# open` or `# absent`**.
- Output CSV: `t_s,dt_s,ax_g,ay_g,az_g,gx_dps,gy_dps,gz_dps,valid,pitch_deg,label` (t relative to the first sample; `pitch_deg` empty while the filter says invalid; `label` = latest label, commas made `;`). The first line marks the output as a **REPLAY**.
- Malformed, out-of-range or out-of-order data lines are counted and skipped, never guessed; the count and the first line number are printed.
- Results from recordings must be labeled replay wherever they are used as evidence (CLAUDE.md).

### Fixtures
`tools/make_imu_fixtures.py` writes SYNTHETIC recordings to `tests/fixtures/` (flat and still; a +10 °/s turn about Y with the accelerometer left unchanged, so gyro and accelerometer disagree on purpose; a 30 ms gap and a reconnect). They test the workbench, not posture. `tests/test_imu_replay.c` checks the parser and dt rule with a stand-in filter.

## Posture settings, complementary filter and fusion state machine

What counts as good or bad posture, and how the IMU filter behaves, is set by numbers in a text file, not in code, so the team can change them on the running Pi. The filter (`src/imu_proc/imu_filter.c`) and the fusion state machine (`src/hub/fusion.c`) were generated by Claude at Maeve's request on 2026-12-06 (see the AI-use amendment above and PROMPTLOG_MAEVE.md); both are commented step by step so we can change them by hand.

### The settings file (`/etc/posture/posture.conf`)
- Shipped as `deploy/posture.conf`; `sudo make install` copies it only if `/etc/posture/posture.conf` doesn't exist yet, so live edits survive reinstalls. Read by both hub and imu_proc (`src/common/posture_params.c`).
- One `name = value` per line, `#` comments. `unset` (or nothing) leaves a setting unset. Axis settings take `+x -x +y -y +z -z`. Angles are degrees of deviation from the calibrated upright baseline, in the forward (bad) direction; times are seconds.
- Checked on load: unknown names (typos), repeated names, values of the wrong kind or outside a setting's range are errors; each "good again" angle must not be above its "bad" angle, and the up and forward axes must differ. A file with any error is rejected as a whole and the previous settings stay in force.
- Both processes check the file once a second and reload it when it was saved (hub also on `SIGHUP`). Log records: hub `CONFIG_LOADED` / `CONFIG_VALUES` / `CONFIG_CHANGED name=old->new` / `CONFIG_REJECTED reason=...` / `CONFIG_MISSING`; imu_proc `IMU_CONFIG result=loaded|rejected|missing`. Every `POSTURE` record carries the `config_version` in force.
- Adding a setting: a field in `struct posture_params` and one row in `posture_param_defs[]`.

| Setting | Starting value | Meaning |
|---|---|---|
| `imu_up_axis`, `imu_forward_axis` | unset (Phase B) | board axis pointing up when sitting upright / out of the chest |
| `filter_tau_s` | 1 | filter time constant: how long the gyro is trusted |
| `accel_reject_g` | 0.15 | skip the accelerometer correction while \|a\| is off 1 g by more |
| `gyro_bias_s` | 2 | still this long at start-up measures the gyro bias |
| `calib_hold_s`, `calib_still_deg` | 5, 3 | calibration: sit upright this long, pitch within this range |
| `slouch_on_deg` / `slouch_off_deg` | 7 / 4 (team decision 2026-12-07 from the F1 rescore; was 10 / 6 provisional) | pitch deviation that counts as bad / as good again |
| `cva_on_deg` / `cva_off_deg` | 12 / 8 (12 team decision 2026-12-06 from natural3; 8 starting value 2026-12-07; the 12 did not carry over unchanged to mae1, see item 8) | CVA deviation, same idea |
| `min_cva_confidence` | unset (measured on F1: 96 % of valid readings had confidence 0.45-0.65, so it cannot separate bad ones; stays unset) | CVA readings below this confidence are ignored |
| `slouch_dwell_s` / `good_dwell_s` | 5 (design) / 3 | bad this long before SLOUCH / good this long before GOOD |
| `fusion_rule` | or (team decision 2026-12-07 from F1; deviation from M2 AND, see item 8) | both sensors: bad needs pitch AND CVA (`and`), or either one (`or`) |
| `cam_acquire_s` / `cam_lost_s` | 3 / 10 (team decision 2026-12-07; 10 s is the M2 no-markers time) | camera gate: valid CVA this many ticks in a row before the camera counts / no valid CVA this long before it stops counting (unset: no gate) |
| `cam_hold_s` | 2 (team decision 2026-12-07, from F1) | while the camera counts: use the last valid CVA up to this old; a longer gap pauses camera-only timers (unset: no hold, no pause) |
| `imu_only_slouch_on_deg`, `_off_deg`, `_dwell_s` | 7, 4, 5 (7/4 team decision 2026-12-07 from C1 and C3; was 10/6 provisional) | DEGRADED(imu-only) |
| `cam_only_cva_on_deg`, `_off_deg`, `cam_only_slouch_dwell_s` | 12, 8, 5 (starting values, team decision 2026-12-07) | DEGRADED(cam-only) |
| `away_motion_dps`, `away_s` | unset (AWAY off) | no markers and IMU motion at least this large on this many ticks: AWAY |
| `rezero_after_s` | 60 (design) | camera good while the IMU is off baseline this long: re-zero the IMU |

"Provisional" thresholds exist only so live testing can start; they are replaced by values chosen from the Phase C data (CLAUDE.md section 8).

### Complementary filter (imu_proc, 100 Hz, main thread)
Pitch = forward lean of the upper back in degrees, positive forward. Per sample, with the measured dt:
1. **Gyro bias.** A still MPU-6050's gyro doesn't read 0 (A1: about -0.8, -2.6, -2.2 °/s, drifting about 0.2 °/s in 10 min). At start-up the filter waits for `gyro_bias_s` of stillness (every gyro axis within 6 °/s and \|a\| within 0.05 g of the first sample) and uses the mean as the bias; output is invalid (`measuring_bias`) until then. The start-up limit was 3 °/s until 2026-12-07; a seated person sways by 2-4 °/s, so the first bias took 25-43 s (B1, C3). A rough start-up bias only shifts the pitch by a constant, which calibration removes. Afterwards any 20 s still stretch (every gyro axis within the strict 3 °/s) with less than 1° of accelerometer tilt change moves the bias halfway toward the new mean. The bias survives a reconnect.
2. **Accelerometer tilt** = atan2(-a_forward, a_up): leaning forward moves gravity from the up axis onto the forward axis.
3. **Gyro rate** = bias-corrected gyro about up × forward (the sideways axis); positive = tipping forward.
4. **Blend:** pitch = k·(pitch + rate·dt) + (1-k)·tilt, k = τ/(τ+dt). The gyro gives smooth, quick response; the accelerometer pulls the estimate to the true tilt over about τ, so gyro errors can't accumulate. A leftover gyro error r settles as a constant pitch error r·τ, which is why the bias is removed first.
5. **While accelerating** (\|a\| off 1 g by more than `accel_reject_g`) the accelerometer doesn't show tilt, so that sample uses the gyro only.
6. **Restarts:** at dt = 0 (start, reconnect) or after a gap over 100 ms, pitch restarts from the accelerometer tilt.

`IMU_DATA` (message version 4) carries the pitch, `pitch_valid`, and `motion_dps` (peak bias-corrected gyro rate in the last 100 ms, for AWAY). imu_proc logs `IMU_FILTER state=ok|measuring_bias|axes_unset pitch_deg= accel_tilt_deg= bias_dps=...` on every state change and once a minute; its terminal line shows the pitch.

### Fusion state machine (hub, 1 Hz)
1. **Calibration.** With no baseline (or after a recalibration request: `SIGUSR1`, key `c` in `posture_watch.py`, or an axis setting change) the person sits upright: pitch must stay within `calib_still_deg` for `calib_hold_s` seconds, or the hold restarts. The mean pitch becomes the baseline; the mean CVA too if the camera saw markers for at least half of the hold. Logged as `CALIBRATED`; saved to `/var/lib/posture/calibration` and restored after a hub restart if the axis settings still match (`CALIBRATION_RESTORED` / `CALIBRATION_IGNORED`). State UNKNOWN meanwhile.
2. **Deviations:** pitch_dev = pitch - baseline (positive forward); cva_dev = baseline CVA - CVA (positive = head forward, since the CVA shrinks as the head moves forward).
3. **AWAY** (only with `away_motion_dps` and `away_s` set): the camera reports NO_MARKERS and the IMU motion reached `away_motion_dps` on `away_s` ticks since the markers went. AWAY ends when markers return or the camera disconnects. Alerts are suppressed in AWAY by construction (no SLOUCH).
4. **Rule:** both sensors usable (camera passed the camera gate below, has a CVA baseline and enough confidence): bad = pitch bad AND CVA bad (M2 design, `fusion_rule = and`), or pitch bad OR CVA bad (`fusion_rule = or`, shipped since 2026-12-07, deviation from M2, see item 8); the note shows `both/and` or `both/or`. One sensor: that sensor alone, with the stricter `imu_only_*` / `cam_only_*` settings. A needed setting unset: UNKNOWN, with a note naming it.
5. **Dead band:** each sensor's bad flag turns on at deviation ≥ on, off at ≤ off, and keeps its value in between, so a posture near one threshold can't flicker.
6. **Dwell:** bad for `slouch_dwell_s` consecutive ticks → SLOUCH; good for `good_dwell_s` consecutive ticks → GOOD.
7. **IMU re-zero (M2 design):** both usable, camera good (cva_dev ≤ `cva_off_deg`) while pitch_dev ≥ `slouch_off_deg` for `rezero_after_s` ticks: the sensor has slipped, so the pitch baseline moves by pitch_dev (`IMU_REZERO delta_deg=...`).

hub logs `POSTURE from= to= mode= pitch_deg= cva_deg= config_version= note=` on every change (synced at once) and adds seconds per posture to `HUB_SUMMARY`.

### Camera gate (hub, team decision 2026-12-07)
Why: the soakcheck rehearsal (EVALUATION.md) showed 166 mode changes in 20 minutes, because single stray marker detections (confidence 0.44-0.46) flipped the mode between OK and DEGRADED(imu-only) every few seconds. The gate (`src/hub/cam_gate.c`) decides once per tick whether the camera counts, for both the mode and fusion:
- **Acquire:** valid CVA on `cam_acquire_s` ticks in a row (3) before the camera starts counting.
- **Lose:** while counting, the camera stops counting once no valid CVA has arrived for `cam_lost_s` seconds (10, the M2 no-markers time). Short gaps don't drop it.
- **Unplug:** camera disconnected, stale or ABSENT: it stops counting at once (the M2 unplug path is unchanged).
- Both unset: no gate (the earlier behavior). The status file shows `cam_counts=0|1`.
- **Hold (`cam_hold_s`, added after session F1):** single frames without markers are common with the tags in view; in F1, 217 ticks had no valid CVA while the gate counted the camera, mostly gaps of 1-3 s. Fusion used only the latest message, so those ticks fell back to the IMU rule (both sensors) or reset the timers to UNKNOWN (camera only: 15 % detection). With `cam_hold_s` set, a tick without a valid CVA uses the last valid one if it is at most `cam_hold_s` old (`cam_gate_reading()`, the same code in hub and `fusion_replay`); a longer gap, while the gate still counts, pauses the camera-only slouch and good timers instead of resetting them (note `cam-only: camera gap, timers paused`). Nothing is held across an unplug or once the gate stops counting. `posture_cue.py --camcheck` now also waits for a valid pitch after the restart (F1 lost its first calibration hold to the gyro-bias wait).

### Hub trace for fused sessions (`SIGUSR2`, 2026-12-07)
`SIGUSR2` to hub starts or stops a trace of every received `IMU_DATA` and `CAM_DATA` message, written by hub (the only process that persists data) to `/var/lib/posture/trace-<UTC>.csv` with rows `t_ns,src,status,valid,value,motion_dps,confidence`. Privacy: numbers only (pitch, CVA, confidence, status), never pixels or frames. Bounded: the trace stops itself at 32 MiB (`TRACE_STOP reason=cap`) or on a write error, and stops when hub stops. Logged as `TRACE_START path=` / `TRACE_STOP path= rows= bytes= reason=`; the status file shows `trace=`. `tools/posture_cue.py --trace OUT.csv` starts the trace, shows the cues, stops the trace, copies it to OUT and writes a labeled copy with `# label mono=` lines. `build/fusion_replay --trace [--sensors both|imu|cam] LABELED.csv RESULT.csv` replays it through the same fusion code; `--sensors imu` hides the camera and `--sensors cam` hides the IMU after calibration, which gives the IMU-only, camera-only and fused confusion matrices from one session (labeled REPLAY). During the session a camera line under the cues (from hub's status file, numbers only) shows the camera status, `cam_counts`, CVA, deviation and valid seconds of the last 30. `--camcheck` opens the marker viewer (`build/cam_debug`) first; since the camera has one user, the service is stopped while the viewer is open and restarted when it closes, and the session starts once a new hub reports both sensors (team decision 2026-12-07: the viewer cannot run during the session without changing cam_proc).

### Console display instead of the buzzer (team decision, 2026-12-06)
The buzzer is deferred (deviation from M2). The alert is the change to SLOUCH, logged as a `POSTURE` record and shown by `python3 tools/posture_watch.py`, which reads `/run/posture/status` (rewritten by hub every tick, in RAM, never a growing log) and shows the posture, its duration, pitch and CVA deviation against the thresholds in use, calibration progress and the reason; key `c` recalibrates, `q` quits. Alert latency is measured from the qualifying check to that `POSTURE` record.

### Posture workbench (offline, labeled REPLAY)
Raw recordings first: `python3 tools/imu_segments.py REC.csv [--ref LABEL]` gives per-label means and SDs of the raw accelerometer (g) and gyro (°/s) readings and how each accelerometer axis moved from a reference hold. It computes no angle; it is for Phase A (gyro bias and noise) and Phase B (which axis and sign is pitch).
1. `imu_proc --record` a session on the Pi (service stopped), typing labels as the person changes posture.
2. `build/filter_replay --config posture.conf REC.csv FILT.csv`: the filter over the recording (adds `accel_tilt_deg`, `motion_dps` and the filter state per sample).
3. `python3 tools/posture_eval.py pitch FILT.csv`: pitch p5/p50/p95 and drift per labeled hold, the evidence for choosing thresholds.
4. `build/fusion_replay --config posture.conf [--set imu_only_slouch_on_deg=8] --calib-label "GOOD upright" FILT.csv FUS.csv`: the fusion at a simulated 1 Hz tick, DEGRADED(imu-only) because recordings hold no camera data. Calibration runs at the start; `--calib-label` (2026-12-07) holds it off until the first hold with that label, as a person presses `c` while sitting upright, so a slow start can't put the baseline on a slouch (C3). Use it for all scripted sessions.
5. `python3 tools/posture_eval.py score FUS.csv`: confusion matrix per 1 s tick, detection and false-positive rates (denominators include UNKNOWN ticks).

Label convention: the first word is the truth class, `GOOD`, `SLOUCH` or `AWAY`; any other first word (e.g. `IGNORE reach`) is not scored. The first 5 s after each label change are left out of both reports (`--skip`).

### IMU mounting (team decision, 2026-12-06)
The MPU-6050 sits at the base of the neck, centered over C7/T1 just below the collar line, rather than lower on the upper back, so chair backs don't knock it. Taped to skin or to a snug collar, board orientation marked and kept the same at every mount, cable routed down the back with slack so head turns don't pull it. Expected effect: looking down (phone, keyboard) changes the pitch more than with a mid-back mount, so how that posture is labeled matters (decision pending).

### Test phases on a person (plan, 2026-12-06)
- **A. Bench (no person):** still for 5 min (gyro bias, noise); held at known angles 0/15/30/45° against a protractor or inclinometer (the only check of the filter against a true angle); shaken at a fixed angle.
- **B. Mount and axes:** upright, lean forward, recline, lean left and right, 20 s each. The per-label raw accelerometer means show which axis and sign is pitch; the convention is recorded here before the filter's tilt step is written.
- **C. Scripted sessions (about 15 min, 3 shuffled rounds):** upright, mild slouch, strong slouch, lean forward to type with a straight back, look down at a phone, recline, reach and return, stand and walk away. Cues become labels; an observer's note overrides a cue the subject didn't hold. At least two subjects, remounted between sessions. IMU data only, subjects recorded by ID.
- **D. Natural work (20-30 min):** observer labels posture changes as they happen; the realistic false-positive test.

### Axis convention and sideways leans (team decision, 2026-12-06, from Phase B)
- **Axes (neck mount, chip side toward the neck):** `imu_up_axis = +x`, `imu_forward_axis = +z`; y is sideways. Evidence: B1 recording, EVALUATION.md "Phase B mount and axes". Upright, the board sits about 23° off vertical in the x-z plane; calibration removes that offset. These are set in `deploy/posture.conf`; a different mount must repeat B1.
- **Sideways leans are out of scope.** Leaning right reads about +10° of pitch (left about -4°), so a right lean can trigger SLOUCH: a known false positive of the single-IMU pitch, probably from the board sitting slightly rotated on the neck. The system is meant for sitting at a desk, so the team excludes sideways leans: Phase C scripts don't include them, and any sideways lean that happens is labeled `IGNORE` (not scored). Phase D natural-work sessions still count it if it triggers SLOUCH while the subject was upright, so the false-positive rate stays honest. Possible later fixes (not planned): remount more squarely, or correct for sideways tilt using the y axis.
- **Leaning in and looking down count as SLOUCH** (Maeve, 2026-12-06, confirming Tiffany's working definition in `docs/RECORDING.md`): leaning in to type or read, and looking down at a phone, are labeled `SLOUCH` in Phase C and D. This settles the "decision pending" in "IMU mounting" above. Reclining is `GOOD`; reaching and standing up are `IGNORE` while AWAY is off.
