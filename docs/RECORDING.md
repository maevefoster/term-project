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

All numbers only: no frames or images are saved (CLAUDE.md camera-privacy rule). These sessions use the
camera angle only. Repeat them with IMU pitch once the complementary filter exists.

## Common setup (both sessions)

1. On the Pi: `cd ~/Documents/GitHub/term-project && git checkout master && git pull && make camdebug`
2. Two purple tags, taped down, about 100-200 pixels each in the picture, the upper at the ear and the
   lower at the base of the neck, side-on to the camera, with a clear gap between them.
3. Check first with `./build/cam_debug`: both tags tinted yellow, status `good=2`, `OK CVA`. Press `q`.
4. Terminal A (recorder). Change the file name per session:
   ```bash
   cd ~/Documents/GitHub/term-project && ./build/cam_debug | while IFS= read -r l; do echo "$(date -u +%FT%T.%3NZ) $l"; done | tee -a ~/FILE.txt
   ```
5. Terminal B, once (same file name):
   ```bash
   mark() { echo "$(date -u +%FT%T.%3NZ) LABEL $*" >> ~/FILE.txt; }
   ```
   then `tail -3 ~/FILE.txt` should show lines ending in `OK CVA=...`.
6. When the timer prints `>>> DONE`: click the picture window and press `q`. Find the file with
   `find ~ -maxdepth 4 -name 'FILE*'`.

Do not click in the picture window while recording, and keep both tags in view the whole time.

## Session 1: graded head-forward sweep (two people)

File name `sweep1` (use `sweep2`, ... for repeats). The person sits with their **back and shoulders against a
plain wall**, the head touching the wall at 0 cm. The helper holds a **ruler horizontally** between the wall
and the back of the head, and during each 10-second get-ready tells the sitter when the gap is right. The
trunk stays against the wall, the face stays pointed the same way, and only the head moves forward.

Terminal B, after setting up `mark`:
```bash
for cm in $(shuf -e 0 0 1 2 3 4 5 6 8); do
  mark transition; echo ">>> GET READY: trunk against the wall, head forward until the gap behind it is $cm cm"; sleep 10
  mark fwd_${cm}cm; echo ">>> HOLD fwd_${cm}cm (15 s) - keep still"; sleep 15
done; echo ">>> DONE"
```
The order is shuffled so drift or fatigue does not line up with the distance. The two 0 cm holds show how
steady the baseline is. About 4 minutes.

Analysis, on the Pi:
```bash
python3 tools/posture_summary.py --baseline fwd_0cm --skip 5 --max-hold 16 ~/sweep1.txt
```
The last table shows, for each distance, how often the angle fell more than 3, 5, 8, ... degrees below the
0 cm baseline.

## Session 2: natural activity (about 17 minutes, one person)

File name `natural1`. Sit as at a real desk (keyboard, mouse, a phone, a drink within reach). The timer
prompts each activity twice, in shuffled order, one minute each, after a 20-second upright baseline at the
start and again at the end. **Do not try to "sit well" or "sit badly"**: do each activity the way you
normally would. Whether each activity counts as GOOD or BAD is decided afterwards, from the data.

Terminal B, after setting up `mark`:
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

Analysis, on the Pi:
```bash
python3 tools/posture_summary.py --baseline baseline_upright --skip 5 --max-hold 61 ~/natural1.txt
```
`baseline_upright_end` against `baseline_upright` shows whether the baseline drifted over the session.

## What these feed

1. Pick the strict margin: the smallest drop that keeps natural-activity false alarms acceptable while still
   catching the small head-forward steps in the sweep.
2. Decide AND versus OR between the camera and the IMU (`DESIGN.md` item 8), then the fusion rule, dwell and
   hysteresis (Maeve).
3. Once `imu_proc` sends real pitch: repeat the four-posture run, a graded trunk lean, and these sessions
   with pitch logged next to the angle, for the IMU-only, camera-only and fused confusion matrices.
4. Repeat with a second person and a second lighting condition.
