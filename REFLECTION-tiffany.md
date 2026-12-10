# REFLECTION — Tiffany Chen

## Where the agent was most reliable
Claude was most reliable when recommending/evaluating threshold for me when working on the camera HSV/CVA detection (for me it was what took the most portion of my time on the project). For example, when changing the colors of the stickers due to many errors occuring, when I recommended red, it reprimanded me and suggested to not do so because of the closeness the hue had to the skin. There was also times it could tell what's wrong with the errors based on the pixel reports, helping me adjust those certain threshold so the camera detects the stickers. Adding on, Claude handling the code for detection was very useful and made things more efficient.

## Where it was least reliable
There were times in which everything passed on synthetic frames (the 56.3° test, the 25 checks), but real frames failed in ways the tests couldn't show. Also some of Claude's recommended color and brightness values were confident but wrong several times. For example, on Nov 19, the looser limits made detection worse. On Dec 5, S ≥ 0.15 let skin leak in and gave three false OK readings. Even assuming angles as the code comment said an upright reading is around 50–55°, but your real upright readings were roughly 72–85°. That's why you needed a per-session baseline. Concluding, it's not always best to trust the claude's report unless you've looked into the data yourself first to confirm. Which is why I would say the live view we created did help me see what the detector saw and made the problem findable.

## A bug it introduced that I caught
What it did: On Nov 19 the repo's Claude recommended looser detection
limits as `cam_debug` options: `--ear-hue 90,175 --ear-smin 0.40 --ear-vmin 0.18
--c7-hue 258,312 --c7-smin 0.38 --c7-vmin 0.15 --max-sigma 18` (`583048a7:1304`).
This was a parameter recommendation, not a crash or a code bug; I found no code
bug in my transcripts.
How I noticed: I ran them on the live camera and noticed "seems
like these values made it worse, especially now that the purple box appears in
static and the green box is not even appearing."
What fixed it: Claude agreed ("Those values made it worse, and I recommended
them", `:1317`). Nothing needed undoing since they were command-line
experiments only. The tuned defaults were committed later that evening (`7778258`).


I wouldn't say the project is complete or at it's best state right now, there is definitely more work to be done on the camera that I didn't get to achieve. I just believe all the testing and reports took the most out of our time as we needed a real human to be tracking results and confirming them. Even one session of pure reporting angles, etc. could take 20 minutes. This would lead onto many sessions of angle, color, sticker detection reports. Even user error could be a big part of the project that we didn't really get to look into at first. If I had to start the project over again, I would say that looking into all the factors that could affect the camera would be my first move.
