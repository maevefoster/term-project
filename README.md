# posture-coach

A posture coach for a Raspberry Pi 4. An MPU-6050 at the base of the neck measures how far the upper back leans
forward; a side-on USB webcam finds two purple tags (ear and neck) and measures the neck angle (CVA). A hub process
combines both and shows GOOD or SLOUCH on the console. Four processes (`supervisor`, `hub`, `imu_proc`,
`cam_proc`) run under systemd; the supervisor restarts any that die or hang. Everything runs offline: no network,
no cloud, no pretrained models, and camera frames never leave RAM.

Course project for CS 370 by Maeve Foster and Tiffany Chen. Design: [DESIGN.md](DESIGN.md). Measured results:
[EVALUATION.md](EVALUATION.md) (summary table at the top: the jitter, kill-recovery, unplug and 48-hour soak targets
were met; fused slouch detection (80.8 % on the second session, target 85 %) and supervisor RSS growth (5.28 %,
target 5 %) were not; alert latency was measured by replay only). Rules the code follows: [CLAUDE.md](CLAUDE.md). AI use:
[PROMPTLOG_MAEVE.md](PROMPTLOG_MAEVE.md), [REFLECTION_MAEVE.md](REFLECTION_MAEVE.md), Tiffany's
[PROMPTLOG-tiffany.md](PROMPTLOG-tiffany.md) and [REFLECTION-tiffany.md](REFLECTION-tiffany.md), raw transcripts in `transcripts/`.

This README takes you from a blank SD card to the running system. Allow about an hour, most of it the OS install
and the build. Commands are run on the Pi unless a step says otherwise.

---

## 1. What you need

- Raspberry Pi 4 (we used the 2 GB model), its USB-C power supply, a microSD card (16 GB or more).
- MPU-6050 breakout board (GY-521 or similar, labeled VCC, GND, SCL, SDA) and four female-to-female jumper
  wires. We used about 1 m of twisted-pair cable between the Pi and the sensor.
- A USB webcam that can stream YUYV at 320x240 (most UVC webcams can).
- Two small purple sticky-note tags (step 8 says how big they should look to the camera), and medical tape or
  similar to hold the sensor.
- A chair, a desk, and something to hold the camera at neck height about 60 cm to your side.
- For setup: a keyboard, mouse and monitor on the Pi, or another computer that can SSH into it.

## 2. Install the operating system

1. On another computer, install **Raspberry Pi Imager** (raspberrypi.com/software).
2. Choose device **Raspberry Pi 4**, OS **Raspberry Pi OS (64-bit)** (the desktop version, needed only for the
   optional camera viewer in step 9), and your microSD card.
3. In the Imager's settings, set a user name and password (any normal user; ours was `admin`), Wi-Fi if you
   need it for the download in step 4, and enable SSH if you'll work from another computer.
4. Write the card, put it in the Pi, power it on and log in.

We ran Raspberry Pi OS 64-bit with kernel 6.18 (`uname -a` in the soak record, EVALUATION.md).

## 3. Wire the sensor and plug in the camera

Power the Pi **off** before wiring. The Pi's 40-pin header is numbered with pin 1 at the end nearest the SD card
slot, odd pins on the row toward the middle of the board, even pins on the edge row.

| MPU-6050 pin | Pi header pin | Pi signal |
|---|---|---|
| VCC | pin 1 | 3.3 V |
| SDA | pin 3 | GPIO2 (I2C1 SDA) |
| SCL | pin 5 | GPIO3 (I2C1 SCL) |
| GND | pin 6 | Ground |

Leave the sensor's other pins (XDA, XCL, AD0, INT) unconnected: AD0 left open gives I2C address `0x68`, which is
what the software expects, and the INT pin is not used. (Our wiring followed a reference diagram drawn for an
MPU-92/65 board with the same VCC/GND/SCL/SDA labels.)

Plug the webcam into any USB port. Plug it in **before** the service starts, so it becomes `/dev/video0` (the
Pi's own video devices use higher numbers).

## 4. Prepare the OS

Update, and install the build tools and the two hardware-check tools:

```bash
sudo apt update && sudo apt install -y git build-essential i2c-tools v4l-utils python3
```

Turn on I2C (the sensor's bus) and give your user access to the sensor and the camera:

```bash
sudo raspi-config nonint do_i2c 0
sudo usermod -aG i2c,video "$USER"
sudo reboot
```

The design runs the bus at 100 kHz, which is the Pi's default. Check that nothing changes it: this should print
nothing, or `dtparam=i2c_arm_baudrate=100000`:

```bash
grep i2c_arm_baudrate /boot/firmware/config.txt
```

## 5. Check the hardware

After the reboot, log in again.

```bash
i2cdetect -y 1
```

The grid must show **`68`** (the MPU-6050). If the grid is empty, recheck the wiring in step 3.

```bash
v4l2-ctl --list-devices
```

Your webcam must be listed with **`/dev/video0`** under it. If it shows a different number, unplug and replug
it, or reboot with it plugged in.

## 6. Get and build the code

```bash
cd ~
git clone https://github.com/maevefoster/term-project.git
cd term-project
make
make test
```

`make` builds as your normal user (not with `sudo`); the compiler flags are `-std=c17 -Wall -Wextra -Werror`, so
it stops on any warning. `make test` runs the unit tests and tool self-tests; every block should end with
`all checks passed`, `self-test passed`, `0 failed` or `PASS`, and the command must finish without `Error`
(`echo $?` prints `0`). Some tests print warnings on purpose while they check error handling (for example
`Broken pipe` or `heartbeats off`); those are expected.

## 7. Install and start the service

```bash
sudo make install
sudo systemctl enable --now posture-supervisor
```

`make install` copies the four programs to `/usr/local/lib/posture-coach/`, installs the systemd unit
`posture-supervisor.service` for your user, and writes the settings file `/etc/posture/posture.conf`.
`enable --now` starts it now and at every boot.

Check it is running:

```bash
systemctl status posture-supervisor --no-pager
```

It should say `active (running)` and list four processes: `supervisor`, `hub`, `imu_proc`, `cam_proc`.

## 8. Put on the sensor and tags, and use it

1. **IMU:** tape the sensor at the base of the neck, centered on the bony bump at the bottom of the neck (C7),
   just under the collar line, with the chip side toward the neck and the X arrow printed on the board pointing
   up toward the head. That matches the axis settings `imu_up_axis = +x` and `imu_forward_axis = +z` in
   `/etc/posture/posture.conf`; a board mounted another way needs those two settings changed (DESIGN.md, "Axis
   convention"). Route the cable down the back with some slack so turning the head doesn't pull on it.
2. **Tags:** one purple tag on the side of the head at the ear, one on the side of the neck at the same level as
   the sensor, on the side facing the camera.
3. **Camera:** about 60 cm (2 feet) to your side, lens at neck height, looking square at your side, so the two
   tags are one above the other when you sit tall. Keep both tags well inside the picture; each should cover
   roughly 100-250 pixels (`cam_debug` in step 9 shows this). More on placement: [docs/RECORDING.md](docs/RECORDING.md).
4. **Watch the posture:**

   ```bash
   python3 ~/term-project/tools/posture_watch.py
   ```

5. **Calibrate:** sit upright and still. The first time (no saved baseline) hub calibrates on its own; at any
   time press **`c`** to recalibrate. Hold still for about 5 s until the screen shows **GOOD**.
6. **Try it:** slouch (round the back, head forward). About 5 s later it shows **SLOUCH**. Sit up again and
   after about 3 s it shows **GOOD**. A back-only slouch with the head level also counts (the rule is
   back-angle OR neck-angle, `fusion_rule = or`). Press **`q`** to quit the display; the service keeps running.

The mode line shows which sensors are in use: `OK` (both), `DEGRADED(imu-only)` (no tags seen for 10 s, or no
camera), `DEGRADED(cam-only)` (no IMU), `NO_SENSORS` (neither sensor usable: no coaching or alerts). There is no
AWAY mode in this version (it is turned off in the settings), so if you get up and walk away the display shows
`DEGRADED(imu-only)` once the camera loses the tags. The display only reads hub's status file; closing it changes
nothing.

## 9. Optional checks

- **See what the camera sees** (Pi desktop only; it needs the camera to itself, so the service is stopped while it
  runs):

  ```bash
  sudo apt install -y pkg-config libsdl2-dev && make camdebug
  sudo systemctl stop posture-supervisor
  ./build/cam_debug
  sudo systemctl start posture-supervisor
  ```

  Both tags should get white boxes with a white line between them; press `q` to close.
- **Restart on a crash (mechanism E):** kill a child and watch the supervisor restart it within about 2 s:

  ```bash
  sudo kill -9 $(pgrep -x imu_proc)
  sudo grep -E "SUP_CHILD_EXIT|SUP_RESTART|SUP_CHILD_START" /var/lib/posture/posture.log | tail -3
  ```

  The same works for `cam_proc` and `hub`. `make killtrials` runs the full 10-trial evaluation.
- **Unplug a sensor:** pull the camera's USB cable or the sensor's cable. The mode drops to DEGRADED within a few
  seconds and nothing restarts; plug it back in and it recovers by itself.
- **SCHED_FIFO sampling (mechanism C):** confirm the IMU sampler got its real-time priority. This should print
  nothing (no `IMU_RT_FALLBACK` record):

  ```bash
  sudo grep IMU_RT_FALLBACK /var/lib/posture/posture.log
  ```

  `make jitterbench` runs the scheduler comparison: stop the service first, and install the load generator with
  `sudo apt install -y stress-ng`. It takes 2 hours by default (four 30-minute runs).
- **Offline:** unplug the network cable / turn off Wi-Fi; nothing changes.

## 10. Where things are

| What | Where |
|---|---|
| Application log (only hub writes it, capped at 64 MiB) | `/var/lib/posture/posture.log` |
| Saved calibration | `/var/lib/posture/calibration` |
| Live status (rewritten every second, in RAM) | `/run/posture/status` |
| Service messages | `journalctl -u posture-supervisor` |
| Settings (thresholds, timings) | `/etc/posture/posture.conf`; hub reloads it when saved (`sudo nano`) |
| Installed programs | `/usr/local/lib/posture-coach/` |

## 11. If something is wrong

| Symptom | Check |
|---|---|
| `make` stops with an error | The message names the file and line. Run `make` as your normal user, not with `sudo`. |
| `i2cdetect` shows no `68` | Wiring (step 3), I2C turned on (step 4), the sensor's power LED is on. |
| Display shows `imu=ABSENT` | Same as above; `imu_proc` keeps retrying, so fixing the cable is enough. |
| Display shows `cam=ABSENT` or `disconnected` | `v4l2-ctl --list-devices` must show the webcam at `/dev/video0` (step 5). |
| Mode stays `DEGRADED(imu-only)` | The camera doesn't see both tags. Check placement (step 8) or use `cam_debug` (step 9). |
| Mode shows `NO_SENSORS` | Neither sensor is usable: check both rows above (`imu=ABSENT`, `cam=ABSENT`). |
| Posture stays `UNKNOWN` | Not calibrated yet: sit still and press `c`. The display's note line says what it is waiting for. |
| Service not running | `journalctl -u posture-supervisor -n 50 --no-pager` shows why. |

## 12. Remove

```bash
cd ~/term-project && sudo make uninstall
```

This stops and disables the service and removes the programs and the unit. It keeps the log in
`/var/lib/posture/` and the settings in `/etc/posture/`.
