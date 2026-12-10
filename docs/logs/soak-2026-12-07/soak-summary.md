# 48-hour soak 20261207-005205

**Live run on the Pi, live sensors, not replay.** Started 2026-12-07T00:52:05-07:00, ended 2026-12-09T00:52:25-07:00.
CLOCK_MONOTONIC 73.210 to 172873.524; planned 2880 min; fault rounds done:
3 (planned at minute(s) 120 1440 2400); systemd restarts of the supervisor: 0.

| Step | Status |
|---|---|
| setup | ok |
| live sensors | ok (imu=ok cam=NO_MARKERS) |
| result | NOT MET: see the checks below |

## Checks

**Checks: 4 missed.**
- MISSED: the supervisor itself restarted
- MISSED: 49 child stop(s) inside the window (the service was stopped)
- MISSED: cam unplug at 556: 15 restart(s) while absent
- MISSED: imu unplug at 111660: DEGRADED not within 5 s

Window: CLOCK_MONOTONIC 73.210 to 172873.524 (48.00 h), 57445 log records.

### Process deaths

| mono | child | pid | how | cause | kind | restarted after (s) |
|---|---|---|---|---|---|---|
| 379.800 | imu_proc | 777 | signal 9 | watchdog | watchdog | 1.100 |
| 390.100 | cam_proc | 778 | signal 9 | watchdog | watchdog | 1.100 |
| 510.997 | imu_proc | 804 | exit 0 | stop | stop | 1.109 |
| 511.331 | cam_proc | 805 | exit 0 | stop | stop | 0.775 |
| 567.560 | imu_proc | 1852 | exit 0 | stop | stop | 25.304 |
| 567.924 | cam_proc | 1853 | exit 0 | stop | stop | - |
| 591.764 | imu_proc | 1877 | signal 9 | watchdog | watchdog | 1.100 |
| 611.665 | hub | 1876 | signal 9 | watchdog | watchdog | 1.099 |
| 2633.657 | cam_proc | 2125 | exit 0 | stop | stop | 40.705 |
| 2633.657 | imu_proc | 2124 | exit 0 | stop | stop | 40.704 |
| 2711.962 | hub | 2306 | signal 9 | watchdog | watchdog | 1.099 |
| 2844.530 | imu_proc | 2307 | exit 0 | stop | stop | - |
| 2844.530 | cam_proc | 2308 | exit 0 | stop | stop | - |
| 7351.048 | imu_proc | 1908 | signal 9 | exit | injected | 1.022 |
| 7433.642 | hub | 1907 | signal 9 | exit | injected | 1.028 |
| 7514.077 | cam_proc | 1909 | signal 9 | exit | injected | 1.093 |
| 31463.314 | imu_proc | 8435 | exit 0 | stop | stop | - |
| 31463.625 | cam_proc | 8436 | exit 0 | stop | stop | - |
| 33296.342 | imu_proc | 8526 | exit 0 | stop | stop | 1.093 |
| 33296.692 | cam_proc | 8527 | exit 0 | stop | stop | 0.743 |
| 33413.939 | hub | 8850 | signal 9 | exit | unexpected | 1.096 |
| 33509.053 | cam_proc | 8852 | signal 9 | exit | unexpected | 1.083 |
| 33586.526 | imu_proc | 8851 | signal 9 | exit | unexpected | 1.010 |
| 33606.760 | imu_proc | 8892 | exit 0 | stop | stop | - |
| 33607.095 | cam_proc | 8891 | exit 0 | stop | stop | - |
| 34239.098 | imu_proc | 8975 | exit 0 | stop | stop | 1.181 |
| 34239.422 | cam_proc | 8976 | exit 0 | stop | stop | 0.858 |
| 34355.617 | imu_proc | 9236 | exit 0 | stop | stop | 1.134 |
| 34355.964 | cam_proc | 9237 | exit 0 | stop | stop | 0.787 |
| 34468.071 | hub | 9510 | signal 9 | exit | unexpected | 1.080 |
| 34558.407 | cam_proc | 9512 | signal 9 | exit | unexpected | 1.044 |
| 34649.842 | imu_proc | 9511 | signal 9 | exit | unexpected | 1.010 |
| 34724.351 | cam_proc | 9530 | signal 9 | exit | unexpected | 1.100 |
| 34794.816 | cam_proc | 9534 | signal 9 | exit | unexpected | 1.035 |
| 34870.769 | imu_proc | 9531 | signal 9 | exit | unexpected | 1.083 |
| 34953.180 | cam_proc | 9536 | signal 9 | exit | unexpected | 1.071 |
| 35046.628 | cam_proc | 9541 | signal 9 | exit | unexpected | 1.023 |
| 35132.681 | hub | 9527 | signal 9 | exit | unexpected | 1.070 |
| 35209.819 | hub | 9544 | signal 9 | exit | unexpected | 1.032 |
| 35292.621 | imu_proc | 9538 | signal 9 | exit | unexpected | 1.030 |
| 35363.232 | hub | 9546 | signal 9 | exit | unexpected | 1.019 |
| 35456.916 | cam_proc | 9542 | signal 9 | exit | unexpected | 1.035 |
| 35546.343 | cam_proc | 9554 | signal 9 | exit | unexpected | 1.008 |
| 35619.610 | hub | 9551 | signal 9 | exit | unexpected | 1.042 |
| 35690.692 | hub | 9556 | signal 9 | exit | unexpected | 1.059 |
| 35775.484 | imu_proc | 9548 | signal 9 | exit | unexpected | 1.067 |
| 35861.096 | hub | 9558 | signal 9 | exit | unexpected | 1.055 |
| 35930.743 | imu_proc | 9560 | signal 9 | exit | unexpected | 1.009 |
| 36004.577 | hub | 9562 | signal 9 | exit | unexpected | 1.074 |
| 36076.458 | imu_proc | 9564 | signal 9 | exit | unexpected | 1.093 |
| 36141.808 | cam_proc | 9555 | signal 9 | exit | unexpected | 1.044 |
| 36215.404 | cam_proc | 9572 | signal 9 | exit | unexpected | 1.048 |
| 36286.209 | imu_proc | 9570 | signal 9 | exit | unexpected | 1.043 |
| 36356.720 | imu_proc | 9575 | signal 9 | exit | unexpected | 1.031 |
| 36425.216 | imu_proc | 9578 | signal 9 | exit | unexpected | 1.035 |
| 36507.767 | cam_proc | 9573 | signal 9 | exit | unexpected | 1.084 |
| 36575.724 | hub | 9567 | signal 9 | exit | unexpected | 1.028 |
| 36667.471 | hub | 9593 | signal 9 | exit | unexpected | 1.080 |
| 36758.438 | imu_proc | 9582 | signal 9 | exit | unexpected | 1.013 |
| 36778.736 | imu_proc | 9603 | exit 0 | stop | stop | - |
| 36779.048 | cam_proc | 9591 | exit 0 | stop | stop | - |
| 84515.915 | imu_proc | 9758 | exit 0 | stop | stop | - |
| 84516.216 | cam_proc | 9759 | exit 0 | stop | stop | - |
| 86555.788 | imu_proc | 2755 | signal 9 | exit | injected | 1.083 |
| 86633.359 | hub | 2759 | signal 9 | exit | injected | 1.011 |
| 86722.343 | cam_proc | 2761 | signal 9 | exit | injected | 1.027 |
| 90714.643 | imu_proc | 11490 | exit 0 | stop | stop | - |
| 90714.939 | cam_proc | 11491 | exit 0 | stop | stop | - |
| 94726.498 | imu_proc | 13564 | exit 0 | stop | stop | 1.168 |
| 94726.796 | cam_proc | 13565 | exit 0 | stop | stop | 0.870 |
| 95121.335 | imu_proc | 13610 | exit 0 | stop | stop | - |
| 95121.586 | cam_proc | 13611 | exit 0 | stop | stop | - |
| 96977.061 | imu_proc | 13685 | exit 0 | stop | stop | - |
| 96977.398 | cam_proc | 13686 | exit 0 | stop | stop | - |
| 101547.048 | imu_proc | 14001 | exit 0 | stop | stop | 1.143 |
| 101547.376 | cam_proc | 14002 | exit 0 | stop | stop | 0.814 |
| 101762.697 | cam_proc | 14380 | signal 9 | exit | unexpected | 1.093 |
| 101827.818 | imu_proc | 14379 | signal 9 | exit | unexpected | 1.073 |
| 101893.185 | hub | 14377 | signal 9 | exit | unexpected | 1.005 |
| 102396.126 | imu_proc | 14424 | exit 0 | stop | stop | 1.242 |
| 102396.501 | cam_proc | 14423 | exit 0 | stop | stop | 0.868 |
| 102610.480 | cam_proc | 14771 | signal 9 | exit | unexpected | 1.089 |
| 102682.329 | imu_proc | 14770 | signal 9 | exit | unexpected | 1.039 |
| 102771.980 | hub | 14769 | signal 9 | exit | unexpected | 1.089 |
| 104097.521 | imu_proc | 14812 | exit 0 | stop | stop | - |
| 104097.812 | cam_proc | 14808 | exit 0 | stop | stop | - |
| 106593.014 | imu_proc | 15051 | exit 0 | stop | stop | 1.167 |
| 106593.369 | cam_proc | 15052 | exit 0 | stop | stop | 0.812 |
| 106986.440 | imu_proc | 15606 | exit 0 | stop | stop | 1.207 |
| 106986.806 | cam_proc | 15607 | exit 0 | stop | stop | 0.841 |
| 107033.906 | imu_proc | 15908 | exit 0 | stop | stop | - |
| 107034.198 | cam_proc | 15909 | exit 0 | stop | stop | - |
| 107468.133 | imu_proc | 15956 | exit 0 | stop | stop | - |
| 107468.403 | cam_proc | 15957 | exit 0 | stop | stop | - |
| 109872.843 | imu_proc | 16007 | exit 0 | stop | stop | - |
| 109873.178 | cam_proc | 16008 | exit 0 | stop | stop | - |
| 111548.211 | imu_proc | 16703 | exit 0 | stop | stop | 1.068 |
| 111548.595 | cam_proc | 16704 | exit 0 | stop | stop | 0.685 |
| 111756.843 | hub | 16993 | signal 9 | exit | unexpected | 1.036 |
| 129708.213 | cam_proc | 5351 | exit 0 | stop | stop | - |
| 144153.758 | hub | 11955 | signal 9 | exit | injected | 1.012 |
| 144226.869 | cam_proc | 11956 | signal 9 | exit | injected | 1.001 |
| 144305.826 | imu_proc | 11951 | signal 9 | exit | injected | 1.044 |

- Unhandled deaths (no restart within 60 s): 0
- Not injected (crash or watchdog), all restarted unless listed above: 45
- Supervisor restarts: SUP_START in window 27, systemd restarts 0

### Injected faults

9 kill(s) in the kill list: imu_proc pid 1908 at 7351.047, hub pid 1907 at 7433.641, cam_proc pid 1909 at 7513.714, imu_proc pid 2755 at 86555.786, hub pid 2759 at 86633.358, cam_proc pid 2761 at 86722.003, hub pid 11955 at 144153.757, cam_proc pid 11956 at 144226.504, imu_proc pid 11951 at 144305.821
Detection and recovery times per kill: see the kill-trial analysis section.

### Sensor unplug periods

| sensor | ABSENT at | length (s) | to DEGRADED (s) | recover (s) | restarts while absent | marks | note |
|---|---|---|---|---|---|---|---|
| cam | 556.066 | 111195 | 0.50 | 8.02 | 15 | -/- |  |
| imu | 103949.650 | 62 | 0.42 | 0.28 | 0 | -/- |  |
| imu | 111659.816 | 47 | 8.13 | 0.79 | 0 | unplug/- |  |
| cam | 129525.524 | 13662 | 0.50 | 2.43 | 0 | -/replug | mode unchanged; reconnect time |
| imu | 141836.371 | 683 | 2.60 | 5.61 | 0 | unplug/replug |  |

Times start at the physical unplug/replug when a mark exists (marks column), else at the ABSENT/RECONNECTED record, which leaves out the detection delay.

### Hourly records and health

Expected about 48 HEALTH record(s) per process (each restart starts that process's hour again).

| process | HEALTH records | restarts |
|---|---|---|
| supervisor | 59 | 0 |
| hub | 56 | 19 |
| imu_proc | 58 | 42 |
| cam_proc | 57 | 42 |

- Hub temperature max 52.6 C (target < 80 C); THERMAL_WARN 0
- Last hub HEALTH: disk_free_pct=89.1 throttled=unknown log_failures=0 sync_failures=0 rejects=0
- DISK_WARN 0, LOG_ROTATED 0, LOG_TORN_REPAIRED 0
- Note: `throttled=unknown`: hub could not read the throttle flag, so throttling is not shown.

### Activity

- HUB_MODE changes: to DEGRADED(cam-only) 2, to DEGRADED(imu-only) 827, to NO_SENSORS 30, to OK 765
- POSTURE changes: to GOOD 53, to SLOUCH 37, to UNKNOWN 15

## Kill-trial analysis (injected faults)

```
== kills-1.csv
# kill_trials seed=1796637139 trials=1 targets=imu_proc,cam_proc,hub gap_s=65-95 supervisor_pid=1896
trial target    pid    detect_s recover_s  ok   note
    1 imu_proc   1908   0.001     1.150  DR   
    2 hub        1907   0.001     2.032  DR    (HUB_START 1.032 s, mode DEGRADED(imu-only))
    3 cam_proc   1909   0.364     1.774  DR   

per process: detect <= 3 s, recover <= 5 s; target: at least 90 % of trials each
  imu_proc detect 1/1 (median 0.001 s, max 0.001 s)  recover 1/1 (median 1.150 s, max 1.150 s)  -> met (need 1)
  hub      detect 1/1 (median 0.001 s, max 0.001 s)  recover 1/1 (median 2.032 s, max 2.032 s)  -> met (need 1)
  cam_proc detect 1/1 (median 0.364 s, max 0.364 s)  recover 1/1 (median 1.774 s, max 1.774 s)  -> met (need 1)
== kills-2.csv
# kill_trials seed=1796716347 trials=1 targets=imu_proc,cam_proc,hub gap_s=65-95 supervisor_pid=1896
trial target    pid    detect_s recover_s  ok   note
    1 imu_proc   2755   0.001     1.210  DR   
    2 hub        2759   0.001     2.015  DR    (HUB_START 1.015 s, mode DEGRADED(imu-only))
    3 cam_proc   2761   0.340     1.685  DR   

per process: detect <= 3 s, recover <= 5 s; target: at least 90 % of trials each
  imu_proc detect 1/1 (median 0.001 s, max 0.001 s)  recover 1/1 (median 1.210 s, max 1.210 s)  -> met (need 1)
  hub      detect 1/1 (median 0.001 s, max 0.001 s)  recover 1/1 (median 2.015 s, max 2.015 s)  -> met (need 1)
  cam_proc detect 1/1 (median 0.340 s, max 0.340 s)  recover 1/1 (median 1.685 s, max 1.685 s)  -> met (need 1)
== kills-3.csv
# kill_trials seed=1796773942 trials=1 targets=imu_proc,cam_proc,hub gap_s=65-95 supervisor_pid=1896
trial target    pid    detect_s recover_s  ok   note
    1 hub       11955   0.001     2.016  DR    (HUB_START 1.016 s, mode DEGRADED(imu-only))
    2 cam_proc  11956   0.366     1.717  DR   
    3 imu_proc  11951   0.005     1.175  DR   

per process: detect <= 3 s, recover <= 5 s; target: at least 90 % of trials each
  hub      detect 1/1 (median 0.001 s, max 0.001 s)  recover 1/1 (median 2.016 s, max 2.016 s)  -> met (need 1)
  cam_proc detect 1/1 (median 0.366 s, max 0.366 s)  recover 1/1 (median 1.717 s, max 1.717 s)  -> met (need 1)
  imu_proc detect 1/1 (median 0.005 s, max 0.005 s)  recover 1/1 (median 1.175 s, max 1.175 s)  -> met (need 1)
```

## Resources

```
resource run: 48.00 h; RSS growth target < 5 % after 2 h; temperature target < 80 C
process     samples restarts  cpu mean/max %   rss base -> end kB     growth %  verdict
supervisor     2878        0    0.04 /   0.07        1440 ->      1516      5.28  NOT met
hub            2878        3    0.10 /   0.13        1676 ->      1676      0.00  met  (growth from the latest pid only)
imu_proc       2878        3    0.48 /   0.58        3128 ->      3128      0.00  met  (growth from the latest pid only)
cam_proc       2878        3    5.29 /   7.35        2324 ->      2392      2.93  met  (growth from the latest pid only)
temperature: max 52.6 C, mean 48.9 C -> met
```

## Unplug/replug marks

```
2026-12-07T07:00:33.688Z 111652.651 MARK imu unplug
2026-12-07T07:01:29.215Z 111708.178 MARK imu replug
2026-12-07T07:01:57.749Z 111736.712 MARK cam unplug
2026-12-07T07:02:15.017Z 111753.980 MARK cam replug
2026-12-08T23:14:56.243Z 141834.770 MARK imu unplug
2026-12-08T23:26:15.232Z 142513.759 MARK imu replug
2026-12-08T23:27:02.088Z 142560.614 MARK cam unplug
2026-12-08T23:37:26.311Z 143184.838 MARK cam replug
```

## Environment

```
== mode soak: 2880 min, faults at minute(s) 120 1440 2400
== commit
0e176f6 M3: record short unplug rehearsal (IMU DEGRADED check missed from an early mark; log shows 0.96 s from first failed read)
== system
Linux goober-pi 6.18.50+rpt-rpi-v8 #1 SMP PREEMPT Debian 1:6.18.50-1+rpt1 (2026-09-11) aarch64 GNU/Linux
 00:52:05 up 1 min,  2 users,  load average: 1.67, 0.51, 0.18
== service enabled at boot: enabled
== temperature
36024
== disk
Filesystem      Size  Used Avail Use% Mounted on
/dev/mmcblk0p2  117G  7.9G  105G   8% /
/dev/mmcblk0p2  117G  7.9G  105G   8% /
== memory
               total        used        free      shared  buff/cache   available
Mem:            1844         431         731          33         784        1413
Swap:           1843           0        1843
== camera devices
/dev/video0
/dev/video1
/dev/video10
/dev/video11
/dev/video12
/dev/video13
/dev/video14
/dev/video15
/dev/video16
/dev/video18
/dev/video19
/dev/video20
/dev/video21
/dev/video22
/dev/video23
/dev/video31
== i2c
/dev/i2c-1
/dev/i2c-20
/dev/i2c-21
```

Full outputs in this folder: posture-excerpt.log, journal.txt, resources.csv, kills-*.csv,
build.txt, test.txt.
