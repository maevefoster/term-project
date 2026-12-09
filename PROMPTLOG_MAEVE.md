# Prompt log: Maeve (Claude Code)

**Tool.** Claude Code (Anthropic), desktop app, working in this repository under `CLAUDE.md`.
**Session.** One continuous session, `1402ab14-2a4e-4e7c-8000-282cf26d1bf0`, 2026-10-28 to 2026-12-09
(194 prompts). Raw transcript: see "Transcripts" at the end. Tiffany's episodes are in `PROMPTLOG_TIFFANY.md`.
**References.** `L<n>` is the line number in the raw `.jsonl` transcript where that message appears, with its UTC
time, so each episode can be checked against the record. Commit hashes refer to this repository.
**How this file was written.** Drafted by Claude from the transcript at Maeve's request (2026-12-09). REVIEW BEFORE
SUBMITTING: the "Annotation" paragraphs are meant to be Maeve's assessment; edit them, then replace this note.

**Required episode types**

| Requirement | Episode |
|---|---|
| Revised plan | 5 (the IMU test plan, revised by us to mount the sensor at the base of the neck) |
| Rejected diff | 6 (Claude's SSH commands and memory-file write rejected; later, its threshold sweep declined) |
| Tool-output debugging loop with real hardware evidence | 2, 4 and 7 (main one: 4, the supervisor tests on the Pi) |
| Review of partner's work | 3 (Tiffany's detector merges) |

---

## 1. ASan fails on the Pi (2026-10-28, L293)

- **Prompt:** we pasted the Pi's failure from `make asan`:
  `sanitizer_allocator_primary64.h:131 "((kSpaceBeg)) == ((address_range.Init(...)))"` and asked for an
  explanation only.
- **Claude:** traced it to the Pi kernel's 39-bit virtual address space. AddressSanitizer on AArch64 wants a
  fixed shadow region the kernel can't map, so this is the toolchain, not our code.
- **Evidence and outcome:** we confirmed the kernel's address-space setting on the Pi. We adopted the policy
  now in EVALUATION.md: `make asan` in WSL, valgrind (`make memcheck`) on the Pi (commit 65f5a4c).
- **Annotation:** a good use of the agent: explain, don't change anything. It would have been easy to "fix" this
  by weakening the sanitizer flags; it didn't, and the split policy kept both checks.

## 2. MPU-6050 comes back as all zeros after a power cut (2026-11-05, L472-L652)

- **Prompt:** "when disconnecting power, the sensor doesnt seem able to come back to life", then
  "Do not implement yet, analyze the problem and propose a solution to be reviewed."
- **Claude:** after a power cycle the chip wakes in sleep mode and ignores a wake-up written while it is still
  starting, so reads return zeros while the log says OK. It proposed two fixes: verify the wake-up in `mpu_open`
  (wait, read back `PWR_MGMT_1`, require non-zero data), and treat an all-zero burst as a failed read.
- **What we did:** had it implement them one at a time (L516, L601), testing each on the Pi.
- **Evidence and outcome:** "The testing for disconnect was fully successful" (L652): data-wire and
  power-only unplugs both recovered (commits 1185b01, 08e67bc).
- **Annotation:** asking for analysis first, then one change at a time, meant each fix could be tested on its
  own against the real sensor. The diagnosis matched what we saw on the hardware.

## 3. Review of Tiffany's work during merges (2026-11-12 L1198-L1272; 2026-11-19 L1838-L1902; 2026-12-07 L7153-L7275)

- **Prompts:** "tiffany has pushed her current changes ... Pull those changes and merge to the master to ensure
  that her new functionality is maintained", and later "tiffany did a merge with her work from the other branch
  and now we should merge with the new code here as well."
- **Claude's review of her changes** (it reported these and left her code alone):
  - `posture_detect.c` still said the purple range was "not yet measured", while her DESIGN.md note recorded hue
    282-303: a stale comment for her to fix (L1272).
  - at the driver's 30 fps, `frame_stats` keeps only 256 intervals for the median, so `iv_p50_ms` would come
    from the first 256 of about 300 (L812); a one-constant fix in her area.
  - her new test `test_blue_is_not_c7` uses the `markers.c` interface and still works with the Step 1 changes.
  - (12-07) her `test_signed_lean` is a spec test that should fail until `lean_deg` exists, and is correctly
    kept out of `make test`; it checked that her detector header changes don't affect hub before committing.
  - (12-07) a real design conflict: her DESIGN.md item 8 said either the neck or the back tilting should count
    as bad (OR), while the fusion code followed the M2 design (AND). Claude raised it instead of choosing.
- **Outcome:** clean merges 1514c6e, 7fa2a3b, 295a538. The AND/OR conflict became a setting and was decided by
  data in episode 7.
- **Annotation:** the review was useful because it stayed in its lane: it found issues in her files and told us
  instead of editing them (CLAUDE.md §6 cross-owner rule). One thing to watch: the 11-12 push went to `master`
  before it was built, which CLAUDE.md §7 doesn't allow; Claude flagged that in the merge message, but we should
  have built first.

## 4. Supervisor tests on the Pi: journal flood and a second hub (2026-12-05, L2289-L2786)

- **Prompts:** the Step 2 checklist run on the Pi, pasting each result: `systemctl status`, the `SUP_START`
  record after a reboot, then `kill -STOP` on each child.
- **Loop, with the hardware evidence:**
  1. The status output showed the journal full of `supervisor[777]: accel[g] +0.515 ...` lines. Claude worked
     out that imu_proc's live console line goes to the journal under systemd, about 860,000 lines a day, which
     would hide real errors and wear the SD card during the soak (L2387).
  2. Our `kill -STOP` test read `posture.log` in the repo folder, not the service's `/var/lib/posture/` log.
     From the records' `mono=381-401` (6 minutes after boot) and `sup=disconnected sup_msgs=0`, Claude spotted
     that a hub started by hand was running beside the service's hub and had silently taken over its sockets,
     so the results were split across two logs (L2402).
  3. We cleaned up, redid the test one child at a time, and pasted the watchdog records (L2407).
  4. Claude then fixed four problems in one approved change: stop order (sensors first, hub last), console
     line only on a terminal, hub refusing to start when another hub answers on the socket, and the hub
     watchdog record that was lost in the paused hub's buffer (commit 850ec58).
  5. Re-test on the Pi passed (L2744; recorded in commit 108ac0b, "all four pass").
- **Annotation:** the agent was at its best reading our pasted logs: the two-hub problem was our mistake, and it
  found it from numbers in the log, not from anything we told it. It also refused to judge check 4 from the
  split logs instead of guessing a result.

## 5. Revised plan: where the IMU is mounted (2026-12-06, L5601-L5649)

- **Prompt:** "Lets create a plan to develop the gyroscope/IMU6050 logic ... Make the testing plan so we can
  attach the imu to someone, and start developing the posture determining system."
- **Claude's first plan (L5623):** three test phases: A, bench checks (still, known angles, shaking); B, mounting
  and axes on a person; C, scripted labeled posture sessions. Phase B put the sensor on the upper back, between
  the shoulder blades, with an elastic strap or tape over a thin shirt.
- **Our revision (L5639):** "lets attach the imu closer to the base of the neck to avoid it being knocked around by
  the backs of chairs." Two reasons: it is easier to attach and keep in the same place each time, and it gives
  better readings, since a sensor between the shoulder blades gets bumped by the chair back and the bumps would
  show up in the pitch.
- **Claude's revised plan (L5644):** the sensor centered over C7/T1, just below the collar line (still "upper
  back" in the design's terms), taped to skin or a snug collar, its orientation marked so every mount matches,
  and the cable routed down the back with slack so head turns don't pull it. It also pointed out what the new
  spot changes: looking down at a phone or keyboard tilts the neck base more than the mid-back, so how that
  posture is labeled needed a team decision before the scripted sessions. Recorded in DESIGN.md ("IMU mounting
  (team decision, 2026-12-06)").
- **Evidence and outcome:** Phase B on a person with the neck mount (chip side toward the neck) gave the axis
  convention: up = +x, forward = +z, the board about 23 deg off vertical when upright, which calibration
  removes. A live check then showed a pitch within about 3 s of starting, SLOUCH past 10 deg of forward lean,
  and GOOD again on sitting up (L7457, L7467). The neck mount was used for every later session (C1-C3, F1, F2).
- **Annotation:** the agent's first plan was reasonable on paper, but where the sensor sits on a real person in a
  real chair was something only we could judge. Moving it to the base of the neck made it easier to attach the
  same way every session and kept the chair from disturbing the readings.

## 6. Rejected changes: SSH access and a memory write; a threshold sweep (2026-12-06 L5208-L5302; 2026-12-07 L11508)

- **What Claude tried (L5208-L5286):** to fetch the overnight results itself, it ran `Resolve-DnsName goober-pi`
  and `ssh ... admin@goober-pi.local "ls -d .../bench/overnight-*"`, and tried to write a memory file
  (`pi-ssh-host.md`) recording the Pi's host name.
- **Rejected:** we stopped the commands twice and rejected the file write, then said: "just tell me the command
  and Ill run it myself." From then on Claude gave the commands and we ran them on the Pi.
- **Second rejection (L11508):** after session F2, Claude proposed a sweep of lower thresholds over both fused
  sessions. We declined ("Keep 7/4 and 12/8"), and the missed 85 % detection target stayed recorded as missed.
- **Annotation:** we wanted every action on the Pi to be one we typed, so the record of what ran on the
  hardware is ours. The sweep might have found better numbers, but tuning thresholds on the same two sessions
  we report would have overfit them.

## 7. Combining the sensors: session F1 to the shipped rule (2026-12-07, L9500-L11406)

- **Prompts:** "work on combining the imu and camera"; both of us approved the plan and chose the open values
  together (L9500). Then "Lets edit it so that when its running, itll display the camera view made for
  tiffany's testing" (L10444), and the F1 results.
- **Camera view:** Claude pointed out that Tiffany's viewer (`cam_debug`) and `cam_proc` can't share the camera
  ("one camera, one user" in her file), and offered options; we chose the viewer before the session and live
  numbers during it (`--camcheck`).
- **Loop, with the hardware evidence:**
  1. F1 (live, both sensors, 14 min): detection 58 % IMU-only, 15 % camera-only, 42 % AND, 64 % OR; no false
     positives.
  2. From the trace and the replay's per-tick notes, Claude found that 217 ticks had no valid neck angle while
     the camera gate still counted it (mostly 1-3 s gaps), because each tick used only the latest camera
     message, and that the mild (back-only) slouch barely moves the neck angle. It also found the first
     calibration hold was lost (pitch valid only 14.3 s into the 15 s hold after `--camcheck` restarted the
     service).
  3. Approved fix: a 2 s camera hold, camera-only timers that pause instead of resetting, and `--camcheck`
     waiting for a pitch (commit 75eb90c). Rescore: camera-only 15 % to 57 %, OR 7/4 70 % (84 % after
     calibration), AND worse.
  4. We chose OR with pitch 7/4, recorded as a deviation from the M2 AND gate (commit 4f6420d). F2 (other
     sitter): OR 80.8 % detection, 0 % false positives.
- **Annotation:** the code passed every unit test before F1; the camera-gap flaw only showed up on live data.
  Claude also corrected one of its own claims here ("camera alone met both targets at 12 deg" was wrong; the
  second person's session didn't carry over). The 85 % target is still missed, and we kept it that way in
  EVALUATION.md rather than tuning to it.

## 8. A bug Claude introduced, caught by our test run on the Pi (2026-12-07, L10679-L10704)

- **Bug:** Claude's new self-test for `posture_cue.py --camcheck` (commit 199f2b3) asserted "status file
  missing" on a path an earlier part of the same test had already written. It was written on the PC, which
  (Claude believed) had no Python, so it was never run before the push.
- **Caught:** our `make test` on the Pi stopped with
  `assert "status file missing" in cl.lines(color=False)[1]` / `AssertionError` (screenshot, then the full log).
- **Fix:** the check now reads a path that doesn't exist (commit 8cfe579). The assertion wasn't weakened; the
  setup was wrong. The full log also showed every C test passing, including the new fusion tests.
- **Annotation:** this is why every Claude commit was marked "unverified" until the Pi ran it. A second example
  is in REFLECTION_MAEVE.md: the soak report bug.

---

## Transcripts

The raw `.jsonl` transcript of this session is in `transcripts/` (see `transcripts/README.md`). An earlier
partial copy (to 2026-11-12) was kept as a backup outside the repository; it is a prefix of the same file.
