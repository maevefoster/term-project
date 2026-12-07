/* cam_proc: V4L2 capture with marker detection, reporting to hub.
 *
 * Asks for 320x240 YUYV at 5 fps and runs at whatever rate the driver
 * grants, keeping frames in RAM only. Sends the latest observation to hub as
 * CAM_DATA at 5 Hz, and status and summaries as EVENTs (hub writes the log;
 * each event is also printed to stderr). An unplugged camera is reported as
 * ABSENT and retried every 5 s; the process never exits for a missing device
 * or a missing hub.
 */
#include <errno.h>
#include <getopt.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <linux/videodev2.h>

#include "frame_stats.h"
#include "heartbeat.h"
#include "ipc_client.h"
#include "markers.h"
#include "msg.h"
#include "procstat.h"
#include "timeutil.h"
#include "v4l2_cap.h"

#define CAM_DEFAULT_DEV  "/dev/video0"
#define CAM_WIDTH        320
#define CAM_HEIGHT       240
#define CAM_FPS          5
#define CAM_POLL_MS      1000           /* one dequeue wait; a timeout is a stall */
#define CAM_STALL_LIMIT  5              /* consecutive stalls before reopening */
#define CAM_RETRY_NS     (5 * NS_PER_S) /* ABSENT retry period (CLAUDE.md section 3) */
#define CAM_IDLE_MS      250            /* sleep slice while waiting to retry */
#define CAM_HEALTH_S     3600
#define CAM_NICE         5    /* M2 architecture diagram */
#define CAM_DATA_NS      (200 * NS_PER_MS) /* CAM_DATA to hub at 5 Hz (design) */
#define CAM_OBS_MAX_AGE_NS NS_PER_S        /* older observations are not sent as valid */

/* Placeholder until the team decides (CLAUDE.md section 8). */
#ifndef CAM_SUMMARY_S
#define CAM_SUMMARY_S 10
#endif

struct cam_ctx {
    struct ipc_client ipc;
    struct cam_dev cam;
    struct frame_stats stats;
    const char *dev_path;
    enum sensor_status status;
    int64_t absent_since_ns; /* -1 while not absent */
    unsigned stall_streak;
    uint64_t open_failures;  /* since the device went absent */
    uint64_t frames_total;
    uint64_t absent_events;
    int64_t obs_frame_ns;    /* time of the last frame given to markers; -1 if none */
};

static volatile sig_atomic_t g_stop;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int install_signals(void)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal; /* no SA_RESTART: poll/nanosleep return EINTR */
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) < 0 || sigaction(SIGTERM, &sa, NULL) < 0)
        return -1;
    return 0;
}

static void fourcc_str(uint32_t f, char out[5])
{
    for (int i = 0; i < 4; i++) {
        char c = (char)((f >> (8 * i)) & 0xff);

        out[i] = (c >= 0x20 && c < 0x7f && c != ' ') ? c : '?';
    }
    out[4] = '\0';
}

static double ns_to_ms(int64_t ns)
{
    return ns < 0 ? -1.0 : (double)ns / (double)NS_PER_MS;
}

static void on_frame(const struct cam_frame *f, void *arg)
{
    struct cam_ctx *c = arg;
    int bad = (f->flags & V4L2_BUF_FLAG_ERROR) || f->bytesused < c->cam.sizeimage;

    fstats_frame(&c->stats, f->sequence, ts_ns(&f->mono), bad);
    c->frames_total++;
    c->stall_streak = 0;
    if (!bad) {
        markers_on_frame(f->data, f->bytesused, c->cam.width, c->cam.height,
                         c->cam.bytesperline);
        c->obs_frame_ns = ts_ns(&f->mono);
    }
}

static void mark_absent(struct cam_ctx *c, int64_t now)
{
    c->status = SENSOR_ABSENT;
    if (c->absent_since_ns >= 0)
        return; /* already reported; retries are counted, not logged */
    c->absent_since_ns = now;
    c->absent_events++;
    c->open_failures = 0;
    ipc_event(&c->ipc, "CAM_ABSENT", "dev=%s op=%s errno=%d",
              c->dev_path, c->cam.last_op, c->cam.last_errno);
}

/* Returns 0 when streaming, 1 when absent (retry later), -1 when fatal. */
static int try_open(struct cam_ctx *c)
{
    enum cam_result r = cam_open(&c->cam, c->dev_path, CAM_WIDTH, CAM_HEIGHT, CAM_FPS);
    int64_t now = mono_ns();
    char fcc[5];

    if (r == CAM_GONE) {
        mark_absent(c, now);
        c->open_failures++;
        return 1;
    }
    if (r != CAM_OK) {
        ipc_event(&c->ipc, "CAM_FATAL", "dev=%s op=%s errno=%d",
                  c->dev_path, c->cam.last_op, c->cam.last_errno);
        return -1;
    }

    if (c->absent_since_ns >= 0)
        ipc_event(&c->ipc, "CAM_RECONNECTED", "dev=%s down_ms=%lld open_failures=%llu",
                  c->dev_path, (long long)((now - c->absent_since_ns) / NS_PER_MS),
                  (unsigned long long)c->open_failures);
    fourcc_str(c->cam.pixfmt, fcc);
    ipc_event(&c->ipc, "CAM_OPEN",
              "dev=%s fmt=%s w=%u h=%u bpl=%u sizeimage=%u tpf=%u/%u nbufs=%u",
              c->dev_path, fcc, (unsigned)c->cam.width, (unsigned)c->cam.height,
              (unsigned)c->cam.bytesperline, (unsigned)c->cam.sizeimage,
              (unsigned)c->cam.tpf_num, (unsigned)c->cam.tpf_den, c->cam.n_bufs);
    if (c->cam.width != CAM_WIDTH || c->cam.height != CAM_HEIGHT)
        ipc_event(&c->ipc, "CAM_FORMAT_MISMATCH", "want=%ux%u got=%ux%u",
                  (unsigned)CAM_WIDTH, (unsigned)CAM_HEIGHT,
                  (unsigned)c->cam.width, (unsigned)c->cam.height);

    c->status = SENSOR_OK;
    c->absent_since_ns = -1;
    c->stall_streak = 0;
    c->obs_frame_ns = -1; /* nothing from the new stream yet */
    fstats_new_stream(&c->stats);
    return 0;
}

/* Sends the latest observation. Status is ABSENT while the device is gone,
 * NO_MARKERS when the latest recent frame had no valid markers, otherwise
 * OK. The CVA is only marked valid if its frame is at most 1 s old. */
static void send_data(struct cam_ctx *c, int64_t now)
{
    struct msg_cam_data m;
    struct marker_obs o;
    enum sensor_status st = c->status;
    int recent = c->obs_frame_ns >= 0 && now - c->obs_frame_ns <= CAM_OBS_MAX_AGE_NS;

    markers_last_obs(&o);
    if (st == SENSOR_OK && recent && o.ran && !o.found)
        st = SENSOR_NO_MARKERS;

    memset(&m, 0, sizeof m);
    msg_init_hdr(&m.h, MSG_CAM_DATA, st);
    if (st == SENSOR_OK && recent && o.found) {
        m.cva_valid = 1;
        m.cva_deg = o.cva_deg;
        m.confidence = o.conf;
        m.obs_mono_ns = c->obs_frame_ns;
    }
    ipc_send(&c->ipc, &m.h, sizeof m);
}

static void log_summary(struct cam_ctx *c, int64_t now)
{
    struct frame_summary s;
    struct marker_stats m;

    fstats_summary(&c->stats, now, &s);
    markers_take_stats(&m);
    /* cva_deg/cva_conf are the last valid observation (-1 if none yet);
     * derived numbers only, never pixel data. */
    ipc_event(&c->ipc, "CAM_SUMMARY",
              "status=%s window_ms=%lld frames=%llu fps=%.2f iv_min_ms=%.1f "
              "iv_p50_ms=%.1f iv_max_ms=%.1f dropped=%llu stalls=%llu bad=%llu "
              "open_failures=%llu mk_frames=%llu mk_found=%llu mk_none=%llu "
              "mk_skip=%llu cva_deg=%.1f cva_conf=%.2f",
              sensor_status_name(c->status), (long long)(s.window_ns / NS_PER_MS),
              (unsigned long long)s.frames, s.fps, ns_to_ms(s.iv_min_ns),
              ns_to_ms(s.iv_p50_ns), ns_to_ms(s.iv_max_ns),
              (unsigned long long)s.dropped, (unsigned long long)s.stalls,
              (unsigned long long)s.bad_frames, (unsigned long long)c->open_failures,
              (unsigned long long)m.frames, (unsigned long long)m.found,
              (unsigned long long)m.no_user, (unsigned long long)m.skipped,
              m.have_last ? (double)m.last_cva_deg : -1.0,
              m.have_last ? (double)m.last_conf : -1.0);
}

static void log_health(struct cam_ctx *c, int64_t uptime_ns)
{
    ipc_event(&c->ipc, "HEALTH",
              "uptime_s=%lld rss_kb=%ld status=%s frames_total=%llu "
              "absent_events=%llu ipc_dropped=%llu",
              (long long)(uptime_ns / NS_PER_S), proc_rss_kb(), sensor_status_name(c->status),
              (unsigned long long)c->frames_total, (unsigned long long)c->absent_events,
              (unsigned long long)c->ipc.dropped);
}

static int64_t next_deadline(int64_t deadline, int64_t now, int64_t period)
{
    deadline += period;
    return deadline > now ? deadline : now + period;
}

static void sleep_ms(long ms)
{
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * NS_PER_MS };

    (void)nanosleep(&ts, NULL); /* EINTR is fine: the loop rechecks g_stop */
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [--dev PATH] [--run-dir DIR]\n"
                    "  --dev PATH     V4L2 capture device (default %s)\n"
                    "  --run-dir DIR  hub socket directory (default %s)\n",
            argv0, CAM_DEFAULT_DEV, IPC_DEFAULT_RUN_DIR);
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "dev", required_argument, NULL, 'd' },
        { "run-dir", required_argument, NULL, 'r' },
        { "help", no_argument, NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    struct cam_ctx c;
    struct heartbeat hb;
    const char *run_dir = IPC_DEFAULT_RUN_DIR;
    int64_t start, next_summary, next_health, next_data, next_retry = 0;
    int nice_errno = 0, nice_now;
    char nice_str[16];
    int exit_code = 0;
    int opt;

    memset(&c, 0, sizeof c);
    c.dev_path = CAM_DEFAULT_DEV;
    c.status = SENSOR_ABSENT;
    c.absent_since_ns = -1;
    c.obs_frame_ns = -1;
    cam_init(&c.cam);

    while ((opt = getopt_long(argc, argv, "d:r:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'd':
            c.dev_path = optarg;
            break;
        case 'r':
            run_dir = optarg;
            break;
        case 'h':
            usage(argv[0]);
            return 0;
        default:
            usage(argv[0]);
            return 2;
        }
    }

    if (install_signals() < 0) {
        perror("cam_proc: sigaction");
        return 1;
    }
    if (ipc_client_init(&c.ipc, run_dir, "cam.sock", "cam_proc") < 0) {
        fprintf(stderr, "cam_proc: bad --run-dir %s: %s\n", run_dir, strerror(errno));
        return 1;
    }

    /* M2 diagram: SCHED_OTHER at nice 5, so image work gives way to hub and
     * imu_proc under load. Lowering priority needs no privilege; if it
     * fails anyway, the camera still runs. */
    if (setpriority(PRIO_PROCESS, 0, CAM_NICE) < 0)
        nice_errno = errno;
    errno = 0;
    nice_now = getpriority(PRIO_PROCESS, 0);
    if (nice_now == -1 && errno != 0)
        snprintf(nice_str, sizeof nice_str, "unknown");
    else
        snprintf(nice_str, sizeof nice_str, "%d", nice_now);

    start = mono_ns();
    fstats_new_window(&c.stats, start);
    next_summary = start + CAM_SUMMARY_S * NS_PER_S;
    next_health = start + CAM_HEALTH_S * NS_PER_S;
    next_data = start;
    heartbeat_init(&hb, "cam_proc");
    ipc_event(&c.ipc, "CAM_START",
              "ver=%d pid=%ld dev=%s want=%ux%u@%u summary_s=%d heartbeat=%s nice=%s",
              MSG_VERSION, (long)getpid(), c.dev_path, (unsigned)CAM_WIDTH,
              (unsigned)CAM_HEIGHT, (unsigned)CAM_FPS, CAM_SUMMARY_S,
              hb.fd >= 0 ? "on" : "off", nice_str);
    if (nice_errno)
        ipc_event(&c.ipc, "CAM_NICE_FAILED", "wanted=%d errno=%d", CAM_NICE, nice_errno);

    while (!g_stop) {
        int64_t now = mono_ns();

        if (c.cam.fd < 0) {
            if (now >= next_retry) {
                int r = try_open(&c);

                if (r < 0) {
                    exit_code = 1;
                    break;
                }
                if (r > 0)
                    next_retry = now + CAM_RETRY_NS;
            } else {
                /* Wake for the next CAM_DATA or retry, whichever is first,
                 * so ABSENT status still goes out at 5 Hz. */
                int64_t wake = next_retry < next_data ? next_retry : next_data;
                int64_t ms = (wake - now) / NS_PER_MS;

                sleep_ms(ms < 1 ? 1 : ms > CAM_IDLE_MS ? CAM_IDLE_MS : (long)ms);
            }
        } else {
            switch (cam_next_frame(&c.cam, CAM_POLL_MS, on_frame, &c)) {
            case CAM_OK:
            case CAM_AGAIN:
                break;
            case CAM_TIMEOUT:
                fstats_stall(&c.stats);
                if (++c.stall_streak == 1)
                    ipc_event(&c.ipc, "CAM_STALL", "dev=%s timeout_ms=%d",
                              c.dev_path, CAM_POLL_MS);
                if (c.stall_streak >= CAM_STALL_LIMIT) {
                    /* Open but silent: report ABSENT and reopen right away. */
                    cam_close(&c.cam);
                    c.cam.last_op = "stall";
                    c.cam.last_errno = 0;
                    mark_absent(&c, mono_ns());
                    next_retry = 0;
                }
                break;
            case CAM_GONE:
            case CAM_FATAL:
                mark_absent(&c, mono_ns());
                next_retry = mono_ns() + CAM_RETRY_NS;
                break;
            }
        }

        now = mono_ns();
        /* Only reached when the open/dequeue above returned (each waits at
         * most CAM_POLL_MS), so a V4L2 call that never returns stops the
         * heartbeats. */
        heartbeat_beat(&hb, now);
        if (now >= next_data) {
            send_data(&c, now);
            next_data = next_deadline(next_data, now, CAM_DATA_NS);
        }
        if (now >= next_summary) {
            log_summary(&c, now);
            fstats_new_window(&c.stats, now);
            next_summary = next_deadline(next_summary, now, CAM_SUMMARY_S * NS_PER_S);
        }
        if (now >= next_health) {
            log_health(&c, now - start);
            next_health = next_deadline(next_health, now, CAM_HEALTH_S * NS_PER_S);
        }
    }

    cam_close(&c.cam);
    ipc_event(&c.ipc, "CAM_STOP",
              "reason=%s frames_total=%llu absent_events=%llu ipc_sent=%llu ipc_dropped=%llu",
              exit_code ? "fatal" : "signal", (unsigned long long)c.frames_total,
              (unsigned long long)c.absent_events, (unsigned long long)c.ipc.sent,
              (unsigned long long)c.ipc.dropped);
    ipc_client_close(&c.ipc);
    return exit_code;
}
