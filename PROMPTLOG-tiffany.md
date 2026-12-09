# PROMPTLOG — Tiffany Chen

## Disclosure

The first version of the HSV marker detector and the CVA formula (E1), and the connected-cluster purple detector (E4), were written by Claude in a separate chat session at my request, from our M2 design, not by the repo's Claude Code agent. I then integrated them into cam_proc and had Claude adjust them after each camera test, including tuning the color ranges so the camera picks up the sticker pixels reliably. The repo agent also wrote the cam_debug plumbing, the purple test fixtures, and the Makefile and doc edits. Later changes to the detector were threshold tuning (`37d1914`, `57f7cfe`). [For the first detector (E1): comparison of `71c1225` against the Nov 4 file still pending.] So much has changed from the first test, including multiple color changes, environment tunes such as brightness/saturation/angle, etc.

When I asked for these, CLAUDE.md §1 said Claude should not write the student-graded algorithms, including HSV detection and CVA. On 2026-12-06, the team changed CLAUDE.md to allow generated code as long as we understand it and can change it by hand.

---

## E1 — First detector and CVA formula (Nov 4)

What I asked: "create a HSV detection: code that finds the colored stickers
in each camera picture" and "CVA computation: a short formula that turns the
two sticker positions into the head-forward angle", and I sent the M2 design
document.

What happened: Claude wrote `posture_detect.c`: one YUYV frame in, HSV
threshold per pixel, one centroid per sticker color, then
`CVA = atan2(c7.y − ear.y, |ear.x − c7.x|)`. It assumed 320×240 YUYV (derived
from the design doc's 770 KB/s at 5 Hz), a side-on camera, green ear marker and
magenta C7 marker. On a synthetic frame it returned 56.3° for a known geometry.
It had never seen a real camera frame.

The synthetic test only proved the math on a made-up frame through the console. It said nothing about the real camera, so I didn't trust the detector yet. To see what the camera actually saw and to visually understand what was happening, we later had the repo's Claude build a live viewer, cam_debug (E3). It shows the camera picture with the pixels the detector counts as each sticker color tinted, and later on the line between the two stickers and the angle.

There were many changes done to the camera detection as I believe it was the most faulty device in our whole project. From the start the marker colors were green/magenta, then green/blue, and finally purple. Stemming from multiple problems. Later we had to change the hue/saturation/value ranges after seeing the real frames and noticing the problems in not only the detection but also our environment could be a factor. Even coming down to the pixel size, distance from camera, angle the stickers were shown were a variable to the errors.

Threshold test: Each pixel is converted to hue, saturation and value (HSV). It counts as a sticker color if the hue is in the color's range, the saturation is high enough, and the value is high enough (not too dark). HSV is used because hue changes less than raw RGB when the lighting gets brighter or dimmer.

Centroid: The sticker's position is the average x and y of all the pixels that passed.

CVA formula: dx is the horizontal distance between the two stickers and dy is how far the ear sticker sits above the neck sticker. Image y grows downward, so it's neck y minus ear y. The angle is atan2(dy, dx), measured at the neck sticker between the horizontal and the line to the ear. When the head moves forward, dx grows, so the angle gets smaller.

## E2 — Revised plan: marker colors (Nov 4)

What I asked: switch to red and blue "as it seems most drastic difference",
or recommend tones that are easier under a camera.

What happened: Claude made the change but warned that red sits next to skin
hue (about 0–25°), so a red ear sticker next to skin is the likeliest false
match, and recommended blue plus neon green. I chose blue and green.

I chose the pushback as it seemed most logical, and red could probably add more errors than we already have. Green and blue are two distinct colors that aren't anywhere near skin tone. Although we haven't tested red, most know skin color is nowhere near the hue of green and blue stickers. However, blue/green isn't the ultimate color choice, as we've swapped through many changes and ended up with purple only.

## E3 — Debugging loop with real hardware: markers not found (Nov 5 – Nov 19)

What I reported: the camera worked and I could see the
colors clearly on screen, but `mk_found` still couldn't find them. I suggested
showing the detected colors live on the camera picture (`583048a7:334`).

What the repo's Claude built: `tools/cam_debug.c` (commits `ff124d8`,
`b09bbf4`): a live window with tinted pixels and a status line each second:
`raw` (pixels matching a color), `kept`, later `found`, `sig` (spread of the
matching pixels, in px; the detector rejects a color above 12 px) and `at`
(centroid). Clicking a pixel prints its H/S/V and whether each range accepts it.

The repo Claude's first reply listed two possible causes: sticker saturation
below the 0.50 floor in indoor light, or the camera's color format/range
differing from what the converter assumes, and said the cause was unconfirmed.
(`583048a7:339`, Nov 5, 4:43 pm)

| When | I pasted | It showed | Claude's conclusion | Change |
|---|---|---|---|---|
| Nov 5, 5:03 pm (`:481`) | 100 status lines | `EAR raw=125 kept=125 \| C7 raw=100 kept=100 \| NO_USER` … `EAR raw=38 … C7 raw=800 …` | pixels were matching both colors, so the ranges weren't missing the stickers | none |
| 5:10 pm (`:536`) | clicks on green | `click (137,140): H=158 S=0.80 V=0.35 … ear range ACCEPTS`; `click (136,147): H=171 S=0.64 V=0.37 … rejects` | green hue sits at the upper edge of 90–165 | none yet (165→172 on Nov 19, `7778258`) |
| 5:14 pm (`:549`) | status lines with `found`, `sig` | `EAR raw=159 kept=159 found=0 sig=156.3` … `C7 raw=612 kept=606 found=0 sig=72.1` | matching pixels were scattered across the frame, so spread was far above 12 px and nothing was ever "found" | I suspected a blue poster in the background; blue → purple on Nov 12 (`c0c91bc`) |
| Nov 19 (`:1229`, `:1313`, `:1326`) | runs with looser limits | e.g. `EAR raw=740 kept=740 found=0 sig=143.4` | the looser values made it worse | reverted; tuned defaults (`7778258`) |

The first paste already had matching pixels (38–125 green and 100–800 blue), so the saturation floor and the camera color format were not the main problem. The cause was stray matching pixels inflating
the spread so no blob counted. That is the same problem the connected-cluster
detector (E4) handles, since strays become tiny clusters that are ignored.

The Nov 19 rows are a bug the agent introduced that I caught. The repo Claude recommended looser limits, and during the live run they made things worse than before. Claude's recommended values were not always correct.

## E4 — New plan: two purple tags, connected clusters (Nov 19)

Context I gave: the repo agent could only support, not write, the detector
(CLAUDE.md §1 at the time), so I asked Claude in a separate chat to write the new
implementation for me to hand over. Options on the table from the repo agent:
connected clusters, split by a vertical gap, or two-group clustering (k = 2).
I chose connected clusters, and said that if two purple squares did not work we
would revert.

What happened: Claude wrote `posture_detect_purple.c`: purple mask → 8-connected
clusters → tiny clusters ignored as strays → a cluster counts as a tag only if
compact, filled and roughly square → frame accepted only with exactly two →
upper cluster = ear, lower = neck → CVA as before. 17 test scenarios (25
checks) passed on synthetic frames, also under ASan/UBSan; it had not seen a real
frame. The header listed every API difference the integrator must handle
(config fields, `g_mask` bit meanings, viewer changes).

What happened on the real tags: I handed the file to the repo's Claude on Nov 19 at 4:40 pm (`583048a7:1613`): "i've gotten a implementation for the purple detector, would you like to look it over and see if there is any issues how tweaks you can make based on past tests". It was committed as `468974e` at 4:51 pm. My first run with two purple tags (`:1875`, 4:57 pm; my note: "there is yellow tints, but it turns red when it doesn't detect") had 77 status lines: 46 `OK` and 31 `NO_USER`. For example, `purple=498 clusters=4 good=2 (496 px) | EAR n=304 sig=10.8 at=(157,79) | NECK n=192 sig=6.4 at=(152,140) | OK CVA=84.6 reject=none` and `purple=439 clusters=7 good=1 (427 px) | … NO_USER CVA=-1.0 reject=not-two-clusters`. The next run (`:1900`, 5:13 pm) had 60 `OK` and 34 `NO_USER`.

Claude then recommended raising `min_pixels` from 12 to 30 (`:1909`): "The smallest real tag it accepted was 39 pixels, so it costs nothing at your size. Without it, a 25-pixel fragment was accepted as the ear (default run), and with the tags removed, strays of 29–37 pixels counted as `good=1` (run 2)." That was committed as `37d1914`. Its message reports 9–37 clusters per frame and 6 of 30 frames with three good clusters under the looser values, versus 2–9 clusters and 80–90 percent OK after tuning (Claude's analysis in the commit message, not raw output). The merge `757adde` has no revert, so the "revert if it doesn't work" plan was not needed.

With the new purple detection happening, it already seemed to be making major improvement from the previous tags used. The color was due to the environment not containing much purple but also the thought given into how often the color would be seen in other environments. The ranges were later tested from different brightness, angle, size of pixel, etc to find a threshold. Though there were many times in which we would start up the project and somehow how the improvements made the previous day no longer seemed to work as well as it did before when finding the pixels.

## E5 — A change I tested and did not adopt: looser purple saturation (Dec 5)

This was a rejected parameter change tried as `cam_debug`
command-line options, not a rejected code diff. No code was written for it,
nothing was committed, and nothing was reverted.

What Claude proposed (`583048a7:2552`, Dec 5, 5:53 pm): `./build/cam_debug
--smin 0.15 --vmin 0.40`, against the committed range `{250,310,0.38,0.40}`. A
fallback (`--smin 0.15 --vmin 0.50`) was never run.

What I saw (`:2562`, 6:03 pm): "this setting is picking up purple really well.
however the only times there were stray pixels were mainly on the skin. as for
worse place to try was when we were our usual spot "normal" lighting".

Result: Claude judged it failed (`5d9a906a:1496`: "it hurt the normal-light
case badly"). Its hand counts: dark about 38 of 51, bright about 15 of 27,
normal about 20 of 85, plus three false `OK` readings at the bottom-left corner.
These are Claude's counts from my pastes, not raw output.

What we did instead: Claude proposed `--hue 248,308 --smin 0.18 --vmin 0.35`
from the clicks I'd pasted (hue 252–303, saturation down to 0.21, value down to
0.38). I tested it (`:1505`): "honestly this test setting might've been best."
It was committed as `57f7cfe` (`{250,310,0.38,0.40}` → `{248,308,0.18,0.35}`),
and the commit message records that the S ≥ 0.15 try failed in the usual spot.

The skin leaking into the mask was a massive problem as we will be testing this on others. And due to differences in skin tone/color, we never know how often the problem could show up during the actual test. This could complicate the posture detector and make the tags unable to be picked up, making us rely solely on the gyro.

## E6 — Peer review of Maeve's work: testing the gyro (Dec 7)

What I reviewed: I did not review Mae's code line by line but I did get to test the gyro posture detection she built by the sessions I sat in (when another tester was needed). I could see from the console when the test ran, the angle it found and recorded based on my movement for that specific position it needed me in. This was our way of finding and reporting the angles for good or bad posture from multiple runs of testing. The testing would last for couple minutes each session matching my camera tests. It showed good progression and once ready we paired it up with the camera and had the console output either good or bad on the console. I especially liked the delay (dwell time) before the output in the fusion logic Maeve owns, since some tasks, for example reaching for a bottle, don't necessarily mean bad posture.
