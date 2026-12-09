# Reflection: working with Claude Code on posture-coach

> DRAFT written by Claude from the session transcript and EVALUATION.md (2026-12-09). REVIEW BEFORE
> SUBMITTING: rewrite in our own words, add Tiffany's experience, then delete this note.

**Most reliable against real hardware: reading the evidence we pasted.** Claude never touched the Pi; every
command ran in our terminal and we pasted the output. Working from that output, it was consistently good at
finding causes we had missed. During the supervisor tests it noticed from `mono=381-401` and `sup=disconnected`
that a hub we had started by hand was running beside the service and had taken over its sockets, so our
`kill -STOP` results were split across two logs (PROMPTLOG_MAEVE episode 4). It caught that a re-test ran old
binaries because the Pi was on another branch. After the 48-hour soak it saw that the report's four "misses" came
from before a reboot (the run started at `up 1 min`) and recomputed the checks from the right records. The
plumbing it built held up on hardware: in the soak, nine `kill -9` faults were detected in at most 0.37 s and
recovered in at most 2.03 s, and 10-minute unplugs of both sensors caused no restarts. It also stated what was
not measured instead of filling gaps, and it kept the missed 85 % detection target and the 5.28 % supervisor RSS
growth recorded as missed.

**Least reliable: anything it could not run, and assumptions about real signals.** Claude wrote code on a PC it
believed had no compiler and no Python, so nearly every commit went to the Pi "unverified" and our `make test`
was the first run. (It later turned out the PC did have Python as `py`; the self-tests could have run locally.)
Its unit tests passed, yet the first live fused session (F1) scored 42 % detection: each 1 Hz tick used only the
latest camera message, and the camera drops single frames all the time, which no test fixture had. The same
pattern appeared elsewhere: the driver's 30 fps instead of the 5 fps the design assumed; the first calibration
hold lost because the IMU was still measuring its gyro bias after a restart; a report that selected records by
CLOCK_MONOTONIC and broke after a reboot. Each was invisible until real hardware ran long enough. It once
claimed the camera alone "met both targets" at a 12° margin, which the second sitter's data didn't support; it
corrected that itself. Its shell edits sometimes mangled files (a `sed` replacement turned `\033` into a back-
reference), which it fixed, but which is why we read every diff.

**A bug it introduced that we caught.** For the `--camcheck` feature, Claude added a self-test to
`tools/posture_cue.py` that asserted "status file missing" on a path an earlier part of the same test had just
written (commit 199f2b3). It pushed the test without running it. We caught it by running `make test` on the Pi,
which stopped with `AssertionError` at that line; we sent the screenshot and then the full log. Claude found the
setup mistake and changed the check to use a path that doesn't exist, without weakening the assertion (commit
8cfe579); our next `make test` on the Pi passed in full. The first log also showed every new C test passing, so the bug
was confined to the test. A second, larger one: the soak report's monotonic-only window (commit 13f5511),
exposed by the 48-hour soak and fixed with a UTC window and a pre-reboot self-test (commit 0c21f50).

**What we would keep doing.** Plans before code and one change at a time; nothing runs on the Pi unless we type
it; "unverified" on every commit until the Pi passes; and live sessions early, because the hardware found the
problems the tests could not.
