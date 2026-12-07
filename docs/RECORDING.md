# Recording sessions for the good/bad posture decision

Team decision (2026-12-05, see `DESIGN.md` item 8): there are **two classes, GOOD and BAD, and no
in-between class**. A posture becomes BAD once the neck/back tilt passes a **strict margin** from the
user's own upright baseline, because bad posture happens subconsciously and fast. The margin is not
chosen yet. These recordings give the data to choose it:

- **Session 1, graded head-forward sweep:** how much head-forward movement it takes to drop the angle
  by how many degrees (small steps near upright, because the margin will sit close to upright).
- **Session 2, natural activity:** how often normal sitting and working, which includes some movements
  that may or may not count as bad, falls below each candidate margin. A strict margin has a cost
  here (false alarms), and the design target is a fused false-positive rate under 5%.

## Both devices are recorded, every time

The decision uses **both sensors**, not the camera alone. The camera drops out in about 7-10% of seconds
(sometimes several in a row) and cannot see a back-only tilt; the IMU streams continuously but its pitch
needs the team's complementary filter, which is not written yet. So every session records, with the same
labels and timestamps:

- **the camera angle (CVA)** from `cam_debug`, and
- **the raw IMU readings** (accelerometer in g, gyro in deg/s) printed by `imu_proc`.

Pitch is **not computed here**. It will come later from the team's filter, replayed over the recorded raw
readings (label every replay run as replay). Numbers only: no frames or images are saved (CLAUDE.md
camera-privacy rule).

## Setup (once per day)

1. On the Pi: `cd ~/Documents/GitHub/term-project && git fetch && git checkout posture-data-plan && git pull && make && make camdebug`
   (once this is merged, use `master`).
2. **IMU on the upper back**, just below the neck tag, flat against the back, taped or strapped so it
   cannot shift, with the cable routed so it does not pull. **Write down which way the chip's printed X, Y
   and Z axes point** (for example X up, Z out of the back) and keep the placement the same in every
   session; the later pitch calculation needs it.
3. Check the IMU alone: `./build/imu_proc --sched other` prints one line that updates in place
   (`accel[g] ... gyro[dps] ... temp`). Lean and the numbers should change; at rest the three accelerometer
   values should add up to about 1 g. If it says `IMU ABSENT`, check the wiring and `i2cdetect -y 1` (address
   68). Press Ctrl+C. (`--sched other` avoids needing the real-time privilege.)
4. Two purple tags, taped down, about 100-200 pixels each in the picture, the upper at the ear and the
   lower at the base of the neck, side-on to the camera, with a clear gap between them. Check with
   `./build/cam_debug`: both tags yellow, `good=2`, `OK CVA`. Press `q`.

## Camera setup (reference placement)

The design does not give a camera distance; this is the working reference from the 2026-12-06 bench check
(measured roughly, not with a tape, so re-measure and replace these numbers). It gave steady readings:
both tags 160-230 px, `good=2`, tall-sitting CVA 87-90 degrees with about 1 degree of jitter, tag spacing
dx about 0 and dy about 41 px.

- **Distance:** about 2 feet (60 cm) from the camera to the neck.
- **Height:** the lens at neck level, between the two tags (ear tag above it, neck tag below it).
- **Direction:** looking at your side, square-on, so the two tags are one above the other when sitting tall.
- Mark the camera's feet or tripod position on the desk with tape so the same spot is used each session.

Check before every recording (sit tall in `./build/cam_debug`, then `q`):

1. Both tags yellow, `good=2`, `OK CVA`, with room around them: leaning forward moves the ear tag about
   20 px sideways, so neither tag may sit near the picture edge.
2. Each tag roughly 100-250 px.
3. CVA steady within about 1-2 degrees while you sit still.
4. Write down the tall reading (`EAR at=`, `NECK at=`, CVA) with the session notes. The camera may not
   sit exactly where it did last time; the sit-tall baseline absorbs a small difference, but the tags
   must stay fully in frame, so redo the placement if a tag is cut off or a tag is under 100 px.

The margin is always measured from the same session's sit-tall baseline, so the absolute angle is not
compared between sessions (the same posture read 82 degrees in one session and 88 in another).

## Three terminals

Set the session's file name in each terminal with `F=...` (below: `F=sweep1`; use `sweep2`, `natural1`, ...).
`imu_proc` prints its line only when it thinks it is on a terminal, so the IMU recorder runs it inside
`script`.

**Terminal A, camera recorder:**
```bash
F=sweep1; cd ~/Documents/GitHub/term-project && ./build/cam_debug | while IFS= read -r l; do echo "$(date -u +%FT%T.%3NZ) $l"; done | tee -a ~/$F.txt
```
**Terminal B, IMU recorder** (nothing scrolls; that is normal):
```bash
F=sweep1; cd ~/Documents/GitHub/term-project && script -qf -c "./build/imu_proc --sched other" /dev/null | stdbuf -oL tr '\r' '\n' | sed -u 's/\x1b\[K//; /^[[:space:]]*$/d' | grep --line-buffered '^accel\|^IMU' | while IFS= read -r l; do echo "$(date -u +%FT%T.%3NZ) IMU $l"; done >> ~/${F}_imu.txt
```
**Terminal C, labels** (writes each label to both files):
```bash
F=sweep1; mark() { t="$(date -u +%FT%T.%3NZ)"; echo "$t LABEL $*" >> ~/$F.txt; echo "$t LABEL $*" >> ~/${F}_imu.txt; }
```
Then check both recorders are writing:
```bash
tail -2 ~/$F.txt; tail -2 ~/${F}_imu.txt
```
The camera line should end in `OK CVA=...`. The IMU line should look like
`... IMU accel[g] +0.012 -0.034 +0.998 gyro[dps] ... temp 28.1C`, with the numbers changing as you move.

When the timer prints `>>> DONE`: click the camera picture window and press `q` (stops terminal A), then
press Ctrl+C in terminal B. Find the files with `find ~ -maxdepth 4 -name "$F*"`.

Do not click in the picture window while recording, and keep both tags in view the whole time.

## Session 1: graded head-forward sweep (two people)

The person sits with their **back and shoulders against a plain wall**, the head touching the wall at
0 cm. The helper holds a **ruler horizontally** between the wall and the back of the head, and during each
10-second get-ready tells the sitter when the gap is right. The trunk stays against the wall, the face
stays pointed the same way, and only the head moves forward.

Terminal C, after setting up `mark`:
```bash
for cm in $(shuf -e 0 0 1 2 3 4 5 6 8); do
  mark transition; echo ">>> GET READY: trunk against the wall, head forward until the gap behind it is $cm cm"; sleep 10
  mark fwd_${cm}cm; echo ">>> HOLD fwd_${cm}cm (15 s) - keep still"; sleep 15
done; echo ">>> DONE"
```
The order is shuffled so drift or fatigue does not line up with the distance. The two 0 cm holds show how
steady the baseline is. About 4 minutes.

Analysis of the camera angle, on the Pi:
```bash
python3 tools/posture_summary.py --baseline fwd_0cm --skip 5 --max-hold 16 ~/sweep1.txt
```
The last table shows, for each distance, how often the angle fell more than 3, 5, 8, ... degrees below the
0 cm baseline. Keep `sweep1_imu.txt` unchanged for the later pitch replay.

## Session 2: natural activity (about 17 minutes, one person)

File name `natural1`. Sit as at a real desk (keyboard, mouse, a phone, a drink within reach). The timer
prompts each activity twice, in shuffled order, one minute each, after a 20-second upright baseline at the
start and again at the end. **Do not try to "sit well" or "sit badly"**: do each activity the way you
normally would. Whether each activity counts as GOOD or BAD is decided afterwards, from the data.

Terminal C, after setting up `mark` (with `F=natural1`):
```bash
acts="typing reading phone_down reach_desk drink turn_head lean_back stretch"
mark transition; echo ">>> BASELINE: sit upright, comfortable and still (20 s)"; sleep 5
mark baseline_upright; sleep 20
for a in $(shuf -e $acts $acts); do
  case $a in
    typing)     msg="type on the keyboard as you normally would" ;;
    reading)    msg="read something on the screen, hand resting on the mouse" ;;
    phone_down) msg="hold your phone and look down at it" ;;
    reach_desk) msg="reach for the mouse, a pen or a cup on the desk, then come back" ;;
    drink)      msg="take sips from a cup or bottle" ;;
    turn_head)  msg="look left, then right, then back at the screen, repeatedly" ;;
    lean_back)  msg="lean back in the chair, relaxed" ;;
    stretch)    msg="stretch your arms and neck, then sit back" ;;
  esac
  mark transition; echo ">>> NEXT ($a): $msg"; sleep 5
  mark $a; echo ">>> $a (60 s)"; sleep 60
done
mark transition; echo ">>> BASELINE AGAIN: sit upright, comfortable and still (20 s)"; sleep 5
mark baseline_upright_end; sleep 20
echo ">>> DONE"
```

Analysis of the camera angle, on the Pi:
```bash
python3 tools/posture_summary.py --baseline baseline_upright --skip 5 --max-hold 61 ~/natural1.txt
```
`baseline_upright_end` against `baseline_upright` shows whether the baseline drifted over the session.

## Session 3: natural activity with a deliberate sit-tall baseline (about 19 minutes, one person)

Why: in `natural1` the upright mean drifted from 71.9° (start, "comfortable") to 81.7° (end), and against
one fixed baseline the start hold alone looked 21% "bad" for runs of 3 s or more. The product exists to
turn bad posture into good, so the baseline must be a *deliberate* sit-tall, not whatever the person
started in.

Working definition (Tiffany, pending Maeve and `DESIGN.md`): leaning in while typing or reading counts as
BAD, same as looking down at a phone. Only GOOD and BAD exist; no in-between class.

Sit-tall cue, the same every time: sit back against the chair, ears over shoulders, chin level, shoulders
relaxed, eyes on the screen. Three sit-tall holds (start, halfway, end) measure the drift directly.

File name `natural2`. Terminal C, after setting up `mark` (with `F=natural2`):
```bash
acts="typing reading phone_down reach_desk drink turn_head lean_back stretch"
sit() { mark transition; echo ">>> SIT TALL ($1): back on the chair, ears over shoulders, chin level (20 s)"; sleep 5
        mark $1; sleep 20; }
sit tall_start
n=0
for a in $(shuf -e $acts $acts); do
  case $a in
    typing)     msg="type on the keyboard as you normally would" ;;
    reading)    msg="read something on the screen, hand resting on the mouse" ;;
    phone_down) msg="hold your phone and look down at it" ;;
    reach_desk) msg="reach for the mouse, a pen or a cup on the desk, then come back" ;;
    drink)      msg="take sips from a cup or bottle" ;;
    turn_head)  msg="look left, then right, then back at the screen, repeatedly" ;;
    lean_back)  msg="lean back in the chair, relaxed" ;;
    stretch)    msg="stretch your arms and neck, then sit back" ;;
  esac
  mark transition; echo ">>> NEXT ($a): $msg"; sleep 5
  mark $a; echo ">>> $a (60 s)"; sleep 60
  n=$((n+1)); [ $n -eq 8 ] && sit tall_mid
done
sit tall_end
echo ">>> DONE"
```

Analysis, on the Pi (baseline = the start sit-tall; `tall_mid` and `tall_end` show the drift):
```bash
python3 tools/posture_summary.py --baseline tall_start --dwell 3,5,10 --dwell-margin 10 --skip 5 --max-hold 61 ~/natural2.txt
```
Camera-only again; record the IMU in terminal B as in Session 2 so the raw readings are kept for replay.

## Session 4: GOOD and BAD versions of each activity (about 9 minutes, one person)

Why: in `natural2` every activity was done in whatever posture the person fell into, so a hold flagged
as bad could not be called a false alarm or a correct catch. Here each activity is done twice on
purpose, **GOOD** (sitting tall while doing it) and **BAD** (leaning in or slumping, the way it happens
without noticing). The label says which, so detection and false-alarm rates have a known answer.

Drinking was dropped from this session (team decision, 2026-12-07). `natural3` and `mae1` still contain
`drink_good` and `drink_bad` holds and their results stay as reported; drinking was the main source of false
alarms in both, so a session without it is not directly comparable and does not cover drinking.

File name `natural4` (camera only while the IMU is unavailable; keep the same setup as the camera setup
section above). Take the sit-tall readings first and last, and again halfway.

Terminal C, after setting up `mark` (camera-only version if there is no IMU recorder):
```bash
items="typing_good typing_bad reading_good reading_bad phone_good phone_bad"
sit() { mark transition; echo ">>> SIT TALL ($1): back on the chair, ears over shoulders, chin level (20 s)"; sleep 5
        mark $1; sleep 20; }
sit tall_start
n=0
for it in $(shuf -e $items $items); do
  act=${it%_*}; var=${it##*_}
  case $act in
    typing)  what="typing on the keyboard" ;;
    reading) what="reading something on the screen" ;;
    phone)   what="using your phone" ;;
  esac
  if [ "$var" = good ]; then how="GOOD: stay sitting tall (ears over shoulders, back on the chair); raise the phone or cup to you instead of dropping your head"
  else how="BAD: lean in or slump the way you do when you stop paying attention; head forward, hold it"; fi
  mark transition; echo ">>> NEXT: $what"; echo ">>> $how"; sleep 6
  mark $it; echo ">>> $it (30 s, hold the posture, do not switch halfway)"; sleep 30
  n=$((n+1)); [ $n -eq 6 ] && sit tall_mid
done
sit tall_end
echo ">>> DONE"
```

Analysis, on the Pi (the baseline is the two sit-tall holds at the start and halfway):
```bash
python3 tools/posture_summary.py --baseline tall_start,tall_mid --dwell 3,5,10 --gap 2 --dwell-margin 12 --skip 5 --max-hold 36 --group good=reading_good,typing_good,phone_good --group bad=reading_bad,typing_bad,phone_bad ~/natural4.txt
```
Read each `*_good` row as false alarms (it should stay near 0%) and each `*_bad` row as detection (it
should be high), at each margin and dwell. State the denominators: seconds of settled valid readings, one
person, camera only.

## Both devices at once, aligned in time (IMU for replay)

Use this when the IMU works. Camera labels use wall-clock (UTC) time; `imu_proc --record` uses
CLOCK_MONOTONIC. A second label file, written by `mark` with both clocks, lines them up
(`tools/sync_labels.py`). Camera-only sessions need none of this.

1. Stop the service (only one program may read the sensor): `sudo systemctl stop posture-supervisor`.
2. Terminal A, camera recorder: unchanged (with the session's `F=`, for example `F=natural4`).
3. Terminal B, IMU recording at 100 Hz, long enough for the whole timer (the Session 4 timer takes about
   9 minutes; 900 s is enough):
   ```bash
   cd ~/Documents/GitHub/term-project && ./build/imu_proc --sched other --record rec/natural4.csv --record-secs 900
   ```
4. Terminal C, `mark` writing both files (replaces the camera-only `mark` for this session):
   ```bash
   F=natural4; mark() { t="$(date -u +%FT%T.%3NZ)"; read -r up _ < /proc/uptime
                        echo "$t LABEL $*" >> ~/$F.txt; echo "$t $up LABEL $*" >> ~/${F}_sync.txt; }
   ```
   (`/proc/uptime` counts the same seconds as CLOCK_MONOTONIC on a Pi that never suspends.)
5. Start the recorders (A and B), run the same timer as before in C, and stop both at `>>> DONE`.
6. Copy the labels into the IMU recording (writes a new file, never changes the original):
   ```bash
   python3 tools/sync_labels.py rec/natural4.csv ~/natural4_sync.txt rec/natural4_labeled.csv
   ```
   Then `python3 tools/imu_segments.py rec/natural4_labeled.csv` gives the raw readings per hold, and
   `build/filter_replay` / `tools/posture_eval.py` give the pitch per hold (labeled replay, see
   DESIGN.md, Posture workbench). The hold names match the camera file, so the same hold can be
   compared sensor against sensor.

Check that the labels fell inside the recording: the tool prints any it left out. A tap on the sensor
right after `mark sync` shows as a spike in `|a|` if a timing check is ever wanted; use `--shift`
only with that kind of evidence.

## What these feed

1. Pick the strict margin: the smallest drop that keeps natural-activity false alarms acceptable while still
   catching the small head-forward steps in the sweep.
2. Decide AND versus OR between the camera and the IMU (`DESIGN.md` item 8), then the fusion rule, dwell and
   hysteresis (Maeve). The recordings show how often each sensor alone would be right or wrong, and how
   the IMU fills the seconds the camera loses.
3. Once the complementary filter exists: replay the recorded raw IMU readings through it (labeled as
   replay), then compare IMU-only, camera-only and fused results for the confusion matrices.
4. Repeat with a second person and a second lighting condition.
