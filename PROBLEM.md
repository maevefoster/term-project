# The Problem Memo (M1)

Our submitted D1 problem memo, copied from `CS370 -TP-D1 Problem Memo.docx`. Each heading is the memo's prompt
(in italics); the text under it is our answer as submitted, unchanged. What changed later is listed at the end.

## The user

*A person or place, named or nameable, whom you could actually put this device in front of.*

- Students in general and office workers.

## The problem

*Observable and costly: what goes wrong, how often, what it costs in money, worry, or ruined sourdough.*

- Our users have posture problems, notably, the hunch back. Issues with posture lead to chronic back pain. Different health issues.

## Why a device

*The 3 a.m. test: why must something be physically present and always awake? And why doesn’t a phone app already solve this?*

- To make sure the device meets the requirements and is fully operational. An app on a phone would have to be running constantly with the phone positioned correctly for it to be effective. Having a standalone product allows both to be accomplished.

## The sensors

*Which two (or more) and how they cooperate rather than coexist.*

- The first sensor would be a camera fixed to our device. It’s purpose would be to track body positions to allow for a “posture calculation” to be done based on the curve of the back.
- Our second sensor is an MPU6050; its purpose is to act as a motion detector and rotation sensor.
- Both will be used to detect posture changes. If one doesn’t catch the bad posture, the other will. Thus, it will prevent false positives as both sensors must work together to detect a user's posture.
- While not a sensor, we plan to use a speaker to play a harsh noise to alert the user to correct their posture.

## The mechanisms

*Your first guess at which two menu items (Section 3.2) the problem demands, in one sentence each. This guess may change by M2. Guessing is still required.*

- Mechanism E will work to have the functions of the Camera and MPU6050 separated, ensuring both of their simultaneous functions.
- Mechanism C will keep the detection at a lower latency, as if the detection timing isn’t accurate then the user won’t be sure what’s being corrected.

## The risk

*Stated plainly this is the single thing most likely to sink this project. Section 5 is, among other things, a catalog of the usual suspects. Teams that can name their risk in Week 5 rarely meet it in Week 14.*

- Biggest risk is our lack of experience with hardware. Claude can build the code and software but not knowing how to piece things together wouldn’t create the object itself.

---

## Since M1

Added 2026-12-10; not part of the submitted memo. The details and reasons are in [DESIGN.md](DESIGN.md), "Changes
from the M2 design", and the results in [EVALUATION.md](EVALUATION.md).

- **Mechanisms:** E (multi-process architecture and supervisor) and C (`SCHED_FIFO` IMU sampling) stayed as guessed.
- **Camera:** it does not measure the curve of the back. It sits to the user's side and finds two purple tags (ear and neck) to measure the neck angle (CVA). The MPU-6050 at the base of the neck measures how far the upper back leans forward.
- **How the sensors combine:** the memo describes both ideas, "if one doesn’t catch the bad posture, the other will" and "both sensors must work together". M2 chose the second (pitch AND CVA); after session F1 the team switched to the first (`fusion_rule = or`), because the camera cannot see a back-only slouch.
- **Alert:** the speaker is deferred. The alert is the change to SLOUCH shown on the console and logged as a `POSTURE` record.
- **Risk:** the hardware risk did appear (our first MPU-6050 boards were defective, DESIGN.md), and the project continued camera-only until the IMU worked.
