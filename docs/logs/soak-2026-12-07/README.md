# 48-hour soak run (live sensors, 2026-12-07 to 2026-12-09)

The run folder `bench/soak-20261207-005205/` from the Pi, as `tools/soak.sh` wrote it (`make soak` at commit
`0e176f6`; the folder name is in the Pi's local time). Copied 2026-12-10 from the team's `bench.zip`; the files are
unchanged. Results and how they were checked: `EVALUATION.md`, "48-hour soak".

| File | What it is |
|---|---|
| `environment.txt` | Mode and planned fault minutes, commit, `uname`, uptime, disk and temperature at the start |
| `build.txt`, `test.txt` | `make` / `make install` and `make test` output before the run |
| `posture-excerpt.log` | Hub's application log for the run (`/var/lib/posture/posture.log` excerpt; one record per line with a checksum) |
| `journal.txt` | `journalctl -u posture-supervisor` for the run (service messages only) |
| `resources.csv`, `resources.txt` | Per-process CPU and RSS each minute, and the summary (`tools/resmon.py`) |
| `kills-1..3.csv`, `kills-*-run.txt`, `kills.txt` | The three injected `kill -9` rounds and their analysis (`tools/kill_analyze.py`) |
| `marks.txt` | Hand-typed unplug and replug marks: the first four (2026-12-07 07:00-07:02Z) are from the short rehearsal before the soak; the last four are the 10-minute IMU and camera unplugs on 2026-12-08 |
| `checks.md`, `soak-summary.md` | The report `tools/soak_report.py` wrote at the end of the run |

Not included: `checks-fixed.md`, the report regenerated afterwards for this boot's records only (EVALUATION.md
explains why it supersedes the "4 missed" in `soak-summary.md`); it was not in the copy we had. Raw camera frames do
not exist: the system never writes them, and these logs hold only numbers derived from them.

Checked before committing: no email addresses, IP addresses, passwords or keys. The logs name the Pi (`goober-pi`)
and its user (`admin`).
