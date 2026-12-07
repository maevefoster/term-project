/* imu_proc: MPU-6050 sampling for posture-coach (mechanism C).
 *
 * Two threads:
 * - The sampler (sampler.c), SCHED_FIFO priority 80: reads the sensor every
 *   10 ms on a fixed CLOCK_MONOTONIC grid, owns the device and its
 *   absent/retry handling, and pushes timestamped records into a lock-free
 *   ring. It never logs, prints, allocates or sends.
 * - This main thread, default scheduler: every 20 ms it drains the ring,
 *   feeds each sample to the complementary filter (imu_filter.c) with the
 *   measured dt,
 *   turns status records into EVENTs for hub, sends IMU_DATA at 10 Hz, keeps
 *   the timing statistics for IMU_SUMMARY, and sends the supervisor's
 *   heartbeat only while the sampler is still making progress.
 *
 * Benchmark mode (--bench FILE) also records every wake-up's timestamps in
 * a buffer allocated up front and writes them as CSV at exit, separate from
 * the application log (tools/jitter_stats.py, make jitterbench).
 *
 * Recording mode (--record FILE) writes every sample's time and raw counts
 * for the filter workbench (build/filter_replay); lines typed on the
 * terminal while recording are stored as labels. Run it by hand with the
 * service stopped.
 *
 * A missing sensor is reported ABSENT and retried with a backoff; the
 * process never exits for a missing sensor or a missing hub.
 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include "heartbeat.h"
#include "imu_filter.h"
#include "imu_replay.h"
#include "imu_ring.h"
#include "ipc_client.h"
#include "mpu6050.h"
#include "msg.h"
#include "posture_params.h"
#include "procstat.h"
#include "rt_stats.h"
#include "sampler.h"
#include "timeutil.h"

#define IMU_DEFAULT_DEV "/dev/i2c-1"
#define IMU_DRAIN_NS    (20 * NS_PER_MS)  /* main thread wake-up */
#define IMU_REPORT_NS   (100 * NS_PER_MS) /* console + IMU_DATA: 10 Hz */
#define IMU_HEALTH_S    3600
#define IMU_FILTER_LOG_S 60              /* IMU_FILTER status record */
#define IMU_CONFIG_CHECK_NS NS_PER_S     /* settings file checked for edits */

/* Placeholder until the team decides (CLAUDE.md section 8). */
#ifndef IMU_SUMMARY_S
#define IMU_SUMMARY_S 10
#endif

struct bench_rec {
    int64_t deadline_ns, wake_ns, done_ns;
    uint32_t missed;
    uint8_t ok;
};

struct bench {
    const char *path;  /* NULL: not benchmarking */
    const char *label;
    int64_t secs;      /* stop after this long; 0 = until signalled */
    struct bench_rec *recs;
    size_t n, cap;
    uint64_t overflow;
};

/* Filter workbench recording (format: imu_replay.h). */
struct recording {
    const char *path;  /* NULL: not recording */
    const char *label;
    int64_t secs;      /* stop after this long; 0 = until signalled */
    FILE *f;
    int failed;        /* a write failed; recording stopped */
    uint64_t samples;
    int stdin_labels;  /* stdin is a terminal: typed lines become labels */
    int stdin_flags;   /* to restore O_NONBLOCK on exit */
    char line[IMU_REPLAY_LABEL_MAX];
    size_t len;
};

struct imu_ctx {
    struct ipc_client ipc;
    struct sampler *smp;
    const char *dev_path;
    enum sensor_status status;
    int fatal;

    uint64_t open_failures;  /* since the sensor went absent */
    uint64_t absent_events;

    struct mpu_reading last; /* valid only while have_last is set */
    int64_t last_sample_ns;  /* CLOCK_MONOTONIC of the latest sample (read finished) */
    int have_last;
    int64_t prev_sample_ns;  /* for the filter's dt; -1 after (re)connect */
    struct imu_filter filter;

    /* posture.conf: the filter settings (axes, tau, ...), reloaded when saved. */
    const char *config_path;
    struct posture_params params;
    unsigned params_version;
    struct posture_file_id cfg_id;
    char filter_why_logged[24]; /* filter state in the last IMU_FILTER record */
    double motion_peak;         /* largest motion_dps since the last IMU_DATA */

    /* Current summary window. */
    int64_t window_start_ns;
    uint64_t window_samples;
    uint64_t window_errors;
    struct rt_stats rt;

    uint64_t samples_total;
    uint64_t errors_total;
    uint64_t missed_total;

    struct bench bench;
    struct recording rec;
};

static volatile sig_atomic_t g_stop;

static void rec_check(struct recording *rec)
{
    if (!rec->failed && ferror(rec->f)) {
        fprintf(stderr, "imu_proc: writing %s failed; recording stopped\n", rec->path);
        rec->failed = 1;
    }
}

static int rec_open(struct recording *rec, const char *dev)
{
    time_t now = time(NULL);
    struct tm tm;
    char utc[32];

    rec->f = fopen(rec->path, "w");
    if (!rec->f)
        return -1;
    if (!gmtime_r(&now, &tm) || !strftime(utc, sizeof utc, "%Y-%m-%dT%H:%M:%SZ", &tm))
        snprintf(utc, sizeof utc, "unknown");
    fprintf(rec->f, "# imu_proc recording: label=%s dev=%s accel_lsb_per_g=16384 "
                    "gyro_lsb_per_dps=131 temp=raw/340+36.53 start_utc=%s\n",
            rec->label ? rec->label : "none", dev, utc);
    fprintf(rec->f, "# t_ns: CLOCK_MONOTONIC when the read finished; then raw MPU-6050 counts\n");
    fprintf(rec->f, "t_ns,ax,ay,az,temp,gx,gy,gz\n");

    rec->stdin_labels = isatty(STDIN_FILENO);
    if (rec->stdin_labels) {
        rec->stdin_flags = fcntl(STDIN_FILENO, F_GETFL);
        if (rec->stdin_flags < 0 ||
            fcntl(STDIN_FILENO, F_SETFL, rec->stdin_flags | O_NONBLOCK) < 0)
            rec->stdin_labels = 0;
        else
            fprintf(stderr, "imu_proc: recording to %s; type a label and press Enter "
                            "to mark the recording\n", rec->path);
    }
    rec_check(rec);
    return 0;
}

static void rec_sample(struct recording *rec, const struct imu_rec *r)
{
    if (!rec->f || rec->failed)
        return;
    fprintf(rec->f, "%lld,%d,%d,%d,%d,%d,%d,%d\n", (long long)r->done_ns, r->raw.ax, r->raw.ay,
            r->raw.az, r->raw.temp, r->raw.gx, r->raw.gy, r->raw.gz);
    rec->samples++;
}

/* "# open" / "# absent": replay restarts dt at 0 after these. */
static void rec_event(struct recording *rec, const char *what)
{
    int64_t t = mono_ns();

    if (!rec->f || rec->failed)
        return;
    fprintf(rec->f, "# %s mono=%lld.%09lld\n", what, (long long)(t / NS_PER_S),
            (long long)(t % NS_PER_S));
}

/* Reads whatever was typed; each complete line becomes a label. */
static void rec_poll_labels(struct recording *rec)
{
    char buf[64];
    ssize_t n;

    if (!rec->f || rec->failed || !rec->stdin_labels)
        return;
    while ((n = read(STDIN_FILENO, buf, sizeof buf)) > 0) {
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] == '\n' || buf[i] == '\r') {
                if (rec->len > 0) {
                    int64_t t = mono_ns();

                    rec->line[rec->len] = '\0';
                    fprintf(rec->f, "# label mono=%lld.%09lld %s\n", (long long)(t / NS_PER_S),
                            (long long)(t % NS_PER_S), rec->line);
                    fprintf(stderr, "\nimu_proc: label recorded: %s\n", rec->line);
                    rec->len = 0;
                }
            } else if (rec->len + 1 < sizeof rec->line) {
                rec->line[rec->len++] = buf[i];
            }
        }
    }
    fflush(rec->f);
    rec_check(rec);
}

static void rec_close(struct recording *rec)
{
    if (!rec->f)
        return;
    if (rec->stdin_labels)
        (void)fcntl(STDIN_FILENO, F_SETFL, rec->stdin_flags);
    if (fclose(rec->f) != 0 && !rec->failed)
        fprintf(stderr, "imu_proc: closing %s: %s\n", rec->path, strerror(errno));
    else
        fprintf(stderr, "imu_proc: recorded %llu samples to %s\n",
                (unsigned long long)rec->samples, rec->path);
    rec->f = NULL;
}

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int install_signals(void)
{
    struct sigaction sa;

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal; /* no SA_RESTART: clock_nanosleep returns EINTR */
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGINT, &sa, NULL) < 0 || sigaction(SIGTERM, &sa, NULL) < 0)
        return -1;
    return 0;
}

static void bench_add(struct bench *b, const struct imu_rec *r, int ok)
{
    if (!b->path)
        return;
    if (b->n == b->cap) {
        b->overflow++;
        return;
    }
    b->recs[b->n++] = (struct bench_rec){ r->deadline_ns, r->wake_ns, r->done_ns, r->missed,
                                          (uint8_t)ok };
}

static void handle_rec(struct imu_ctx *c, const struct imu_rec *r)
{
    switch (r->kind) {
    case IMU_REC_SAMPLE:
        rt_stats_add(&c->rt, r->deadline_ns, r->wake_ns, r->missed);
        c->missed_total += r->missed;
        bench_add(&c->bench, r, 1);
        rec_sample(&c->rec, r);
        mpu_scale(&r->raw, &c->last);
        imu_filter_update(&c->filter, &c->last,
                          c->prev_sample_ns >= 0
                              ? (double)(r->done_ns - c->prev_sample_ns) / (double)NS_PER_S
                              : 0.0);
        if (c->filter.motion_dps > c->motion_peak)
            c->motion_peak = c->filter.motion_dps;
        c->prev_sample_ns = r->done_ns;
        c->last_sample_ns = r->done_ns;
        c->have_last = 1;
        c->window_samples++;
        c->samples_total++;
        break;
    case IMU_REC_READ_ERR:
        rt_stats_add(&c->rt, r->deadline_ns, r->wake_ns, r->missed);
        c->missed_total += r->missed;
        bench_add(&c->bench, r, 0);
        c->window_errors++;
        c->errors_total++;
        break;
    case IMU_REC_ABSENT:
        c->status = SENSOR_ABSENT;
        c->have_last = 0; /* never show or send a stale reading as current */
        c->prev_sample_ns = -1;
        c->absent_events++;
        c->open_failures = 0;
        rt_stats_new_stream(&c->rt);
        rec_event(&c->rec, "absent");
        ipc_event(&c->ipc, "IMU_ABSENT", "dev=%s i2c_err=%u op=%s errno=%d who_am_i=0x%02x",
                  c->dev_path, r->err_streak, r->op ? r->op : "none", r->err,
                  (unsigned)r->who_am_i);
        break;
    case IMU_REC_OPEN_FAIL:
        c->open_failures++;
        break;
    case IMU_REC_OPEN:
        if (r->down_ns >= 0)
            ipc_event(&c->ipc, "IMU_RECONNECTED", "dev=%s down_ms=%lld open_failures=%llu",
                      c->dev_path, (long long)(r->down_ns / NS_PER_MS),
                      (unsigned long long)c->open_failures);
        ipc_event(&c->ipc, "IMU_OPEN",
                  "dev=%s addr=0x%02x who_am_i=0x%02x accel_fs_g=%d gyro_fs_dps=%d",
                  c->dev_path, (unsigned)MPU_DEFAULT_ADDR, (unsigned)r->who_am_i,
                  MPU_ACCEL_FS_G, MPU_GYRO_FS_DPS);
        c->status = SENSOR_OK;
        c->prev_sample_ns = -1;
        rt_stats_new_stream(&c->rt);
        rec_event(&c->rec, "open");
        break;
    case IMU_REC_FATAL:
        ipc_event(&c->ipc, "IMU_FATAL", "dev=%s op=%s errno=%d", c->dev_path,
                  r->op ? r->op : "none", r->err);
        fprintf(stderr, "imu_proc: %s: %s failed: %s\n", c->dev_path, r->op ? r->op : "?",
                strerror(r->err));
        c->fatal = 1;
        break;
    default:
        break;
    }
}

static void drain(struct imu_ctx *c)
{
    struct imu_rec r;

    while (imu_ring_pop(&c->smp->ring, &r))
        handle_rec(c, &r);
}

static void send_data(struct imu_ctx *c)
{
    struct msg_imu_data m;

    memset(&m, 0, sizeof m);
    msg_init_hdr(&m.h, MSG_IMU_DATA, c->status);
    if (c->status == SENSOR_OK && c->filter.valid) {
        m.pitch_valid = 1;
        m.pitch_deg = c->filter.pitch_deg;
    }
    m.motion_dps = (float)c->motion_peak;
    c->motion_peak = 0.0;
    ipc_send(&c->ipc, &m.h, sizeof m);
}

/* One line, rewritten in place. Terminal only: under systemd stdout is the
 * journal, where 10 lines a second would be about 860,000 lines a day. */
static void show_console(const struct imu_ctx *c)
{
    const char *end = "\033[K\r";

    if (c->have_last && c->filter.valid)
        printf("pitch %+6.1f deg  ", (double)c->filter.pitch_deg);
    else if (c->have_last)
        printf("pitch (%s)  ", c->filter.why);
    if (c->have_last)
        printf("accel[g] %+7.3f %+7.3f %+7.3f  gyro[dps] %+8.2f %+8.2f %+8.2f  temp %5.1fC%s",
               c->last.ax_g, c->last.ay_g, c->last.az_g,
               c->last.gx_dps, c->last.gy_dps, c->last.gz_dps, c->last.temp_c, end);
    else
        printf("IMU %s: no current reading%s", sensor_status_name(c->status), end);
    fflush(stdout);
}

static void axis_text(double code, char *out, size_t cap)
{
    if (!posture_param_set(code))
        snprintf(out, cap, "unset");
    else
        snprintf(out, cap, "%c%c", code < 0 ? '-' : '+', "xyz"[posture_axis_index(code)]);
}

/* (Re)reads posture.conf and passes the filter settings on. A missing or
 * invalid file keeps the settings in force (built-in defaults at first). */
static void load_config(struct imu_ctx *c, const char *why)
{
    struct posture_params np;
    struct imu_filter_cfg cfg;
    char err[POSTURE_ERR_MAX], up[8], fwd[8];
    int rc = posture_params_load(c->config_path, &np, err, sizeof err);
    int err_no = errno;
    const char *keeping = c->params_version ? "previous" : "defaults";

    posture_file_id_read(c->config_path, &c->cfg_id);
    if (rc == -1 && err_no == ENOENT) {
        ipc_event(&c->ipc, "IMU_CONFIG", "result=missing path=%s why=%s keeping=%s",
                  c->config_path, why, keeping);
        return;
    }
    if (rc < 0) {
        ipc_event(&c->ipc, "IMU_CONFIG", "result=rejected path=%s why=%s keeping=%s reason=%s",
                  c->config_path, why, keeping, err);
        return;
    }
    c->params = np;
    c->params_version++;
    imu_filter_cfg_from_params(&cfg, &c->params);
    imu_filter_configure(&c->filter, &cfg);
    axis_text(cfg.up_code, up, sizeof up);
    axis_text(cfg.fwd_code, fwd, sizeof fwd);
    ipc_event(&c->ipc, "IMU_CONFIG",
              "result=loaded path=%s why=%s version=%u up_axis=%s forward_axis=%s tau_s=%g "
              "accel_reject_g=%g gyro_bias_s=%g", c->config_path, why, c->params_version, up,
              fwd, cfg.tau_s, cfg.reject_g, cfg.bias_s);
}

/* Filter status: on every change of state and once a minute. */
static void log_filter(struct imu_ctx *c)
{
    const struct imu_filter *f = &c->filter;
    char pitch[16], tilt[16];

    if (f->valid)
        snprintf(pitch, sizeof pitch, "%.1f", (double)f->pitch_deg);
    else
        snprintf(pitch, sizeof pitch, "none");
    if (isnan(f->accel_tilt_deg))
        snprintf(tilt, sizeof tilt, "none");
    else
        snprintf(tilt, sizeof tilt, "%.1f", f->accel_tilt_deg);
    ipc_event(&c->ipc, "IMU_FILTER",
              "state=%s pitch_deg=%s accel_tilt_deg=%s bias_ready=%d bias_dps=%.2f,%.2f,%.2f "
              "bias_updates=%u config_version=%u", f->why, pitch, tilt, f->bias_ready,
              f->bias[0], f->bias[1], f->bias[2], f->bias_updates, c->params_version);
    snprintf(c->filter_why_logged, sizeof c->filter_why_logged, "%s", f->why);
}

static double ns_ms(int64_t ns)
{
    return ns < 0 ? -1.0 : (double)ns / (double)NS_PER_MS;
}

static void log_summary(struct imu_ctx *c, int64_t now)
{
    long long window_ms = (now - c->window_start_ns) / NS_PER_MS;
    unsigned drops = atomic_load_explicit(&c->smp->ring.dropped, memory_order_relaxed);
    struct rt_summary t;
    char timing[200];

    rt_stats_summary(&c->rt, &t);
    snprintf(timing, sizeof timing,
             "iv_p50_ms=%.2f iv_p99_ms=%.2f iv_max_ms=%.2f jit_p99_ms=%.2f lat_max_ms=%.2f "
             "late=%llu missed=%llu ring_drops=%u",
             ns_ms(t.iv_p50_ns), ns_ms(t.iv_p99_ns), ns_ms(t.iv_max_ns), ns_ms(t.jit_p99_ns),
             ns_ms(t.lat_max_ns), (unsigned long long)t.late, (unsigned long long)t.missed,
             drops);

    if (c->have_last && c->window_samples > 0)
        ipc_event(&c->ipc, "IMU_SUMMARY",
                  "status=%s window_ms=%lld samples=%llu i2c_errors=%llu "
                  "open_failures=%llu age_ms=%lld ax_g=%.3f ay_g=%.3f az_g=%.3f "
                  "gx_dps=%.2f gy_dps=%.2f gz_dps=%.2f temp_c=%.1f %s",
                  sensor_status_name(c->status), window_ms,
                  (unsigned long long)c->window_samples,
                  (unsigned long long)c->window_errors,
                  (unsigned long long)c->open_failures,
                  (long long)((now - c->last_sample_ns) / NS_PER_MS),
                  c->last.ax_g, c->last.ay_g, c->last.az_g,
                  c->last.gx_dps, c->last.gy_dps, c->last.gz_dps, c->last.temp_c, timing);
    else
        ipc_event(&c->ipc, "IMU_SUMMARY",
                  "status=%s window_ms=%lld samples=%llu i2c_errors=%llu open_failures=%llu %s",
                  sensor_status_name(c->status), window_ms,
                  (unsigned long long)c->window_samples,
                  (unsigned long long)c->window_errors,
                  (unsigned long long)c->open_failures, timing);
    c->window_start_ns = now;
    c->window_samples = 0;
    c->window_errors = 0;
    rt_stats_window(&c->rt);
}

static void log_health(struct imu_ctx *c, int64_t uptime_ns)
{
    ipc_event(&c->ipc, "HEALTH",
              "uptime_s=%lld rss_kb=%ld status=%s samples_total=%llu i2c_errors_total=%llu "
              "missed_total=%llu absent_events=%llu ipc_dropped=%llu",
              (long long)(uptime_ns / NS_PER_S), proc_rss_kb(), sensor_status_name(c->status),
              (unsigned long long)c->samples_total, (unsigned long long)c->errors_total,
              (unsigned long long)c->missed_total, (unsigned long long)c->absent_events,
              (unsigned long long)c->ipc.dropped);
}

static int64_t next_deadline(int64_t deadline, int64_t now, int64_t period)
{
    deadline += period;
    return deadline > now ? deadline : now + period;
}

static void sleep_ns(int64_t ns)
{
    struct timespec ts = { .tv_sec = (time_t)(ns / NS_PER_S), .tv_nsec = (long)(ns % NS_PER_S) };

    (void)nanosleep(&ts, NULL); /* EINTR is fine: the loop rechecks g_stop */
}

/* Writes the benchmark recording. Lines starting with '#' describe the run. */
static int bench_write(const struct imu_ctx *c, const char *sched)
{
    const struct bench *b = &c->bench;
    FILE *f = fopen(b->path, "w");

    if (!f)
        return -1;
    fprintf(f, "# imu_proc benchmark: sched=%s label=%s period_ns=%lld secs=%lld "
               "records=%zu overflow=%llu ring_drops=%u\n",
            sched, b->label ? b->label : "none", (long long)RT_PERIOD_NS, (long long)b->secs,
            b->n, (unsigned long long)b->overflow,
            atomic_load_explicit(&c->smp->ring.dropped, memory_order_relaxed));
    fprintf(f, "deadline_ns,wake_ns,done_ns,missed,ok\n");
    for (size_t i = 0; i < b->n; i++)
        fprintf(f, "%lld,%lld,%lld,%u,%u\n", (long long)b->recs[i].deadline_ns,
                (long long)b->recs[i].wake_ns, (long long)b->recs[i].done_ns,
                (unsigned)b->recs[i].missed, (unsigned)b->recs[i].ok);
    return fclose(f);
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--dev PATH] [--run-dir DIR] [--sched fifo|other]\n"
            "          [--bench FILE [--bench-secs N] [--bench-label TEXT]]\n"
            "          [--record FILE [--record-secs N] [--record-label TEXT]] [--config PATH]\n"
            "  --dev PATH         I2C bus device (default %s)\n"
            "  --run-dir DIR        hub socket directory (default %s)\n"
            "  --sched fifo|other   sampler scheduling (default fifo, priority %d)\n"
            "  --bench FILE         record every wake-up's timestamps, written as CSV at exit\n"
            "  --bench-secs N       stop after N seconds (benchmark runs)\n"
            "  --bench-label TEXT   label stored in the CSV header (e.g. idle_fifo)\n"
            "  --record FILE        write every sample (time, raw counts) for filter_replay;\n"
            "                       lines typed on the terminal are stored as labels\n"
            "  --record-secs N      stop recording (and exit) after N seconds\n"
            "  --record-label TEXT  label stored in the recording's header\n"
            "  --config PATH        filter settings (axes, filter_tau_s, ...), reloaded when\n"
            "                       saved (default " POSTURE_CONFIG_DEFAULT ")\n",
            argv0, IMU_DEFAULT_DEV, IPC_DEFAULT_RUN_DIR, SAMPLER_RT_PRIORITY);
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "dev", required_argument, NULL, 'd' },
        { "run-dir", required_argument, NULL, 'r' },
        { "sched", required_argument, NULL, 's' },
        { "bench", required_argument, NULL, 'b' },
        { "bench-secs", required_argument, NULL, 'n' },
        { "bench-label", required_argument, NULL, 'L' },
        { "record", required_argument, NULL, 'o' },
        { "record-secs", required_argument, NULL, 'e' },
        { "record-label", required_argument, NULL, 'm' },
        { "config", required_argument, NULL, 'c' },
        { "help", no_argument, NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    static struct sampler smp; /* the ring is large; keep it off the stack */
    static struct imu_ctx c;
    struct heartbeat hb;
    const char *run_dir = IPC_DEFAULT_RUN_DIR;
    int want_fifo = 1;
    int64_t start, next_report, next_summary, next_health, next_filter_log, next_config_check;
    uint64_t hb_loops = 0;
    char sched[32];
    int mlock_errno = 0;
    int exit_code = 0;
    int tty = isatty(STDOUT_FILENO);
    int opt;

    c.dev_path = IMU_DEFAULT_DEV;
    c.status = SENSOR_ABSENT;
    c.prev_sample_ns = -1;
    c.config_path = POSTURE_CONFIG_DEFAULT;
    posture_params_clear(&c.params);
    {
        struct imu_filter_cfg cfg; /* defaults until posture.conf is read */

        imu_filter_cfg_from_params(&cfg, &c.params);
        imu_filter_init(&c.filter, &cfg);
    }
    rt_stats_window(&c.rt);

    while ((opt = getopt_long(argc, argv, "d:r:s:b:n:L:o:e:m:c:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'd':
            c.dev_path = optarg;
            break;
        case 'r':
            run_dir = optarg;
            break;
        case 's':
            if (strcmp(optarg, "fifo") == 0) {
                want_fifo = 1;
            } else if (strcmp(optarg, "other") == 0) {
                want_fifo = 0;
            } else {
                usage(argv[0]);
                return 2;
            }
            break;
        case 'b':
            c.bench.path = optarg;
            break;
        case 'n':
            c.bench.secs = strtoll(optarg, NULL, 10);
            if (c.bench.secs <= 0) {
                usage(argv[0]);
                return 2;
            }
            break;
        case 'L':
            c.bench.label = optarg;
            break;
        case 'o':
            c.rec.path = optarg;
            break;
        case 'e':
            c.rec.secs = strtoll(optarg, NULL, 10);
            if (c.rec.secs <= 0) {
                usage(argv[0]);
                return 2;
            }
            break;
        case 'm':
            c.rec.label = optarg;
            break;
        case 'c':
            c.config_path = optarg;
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
        perror("imu_proc: sigaction");
        return 1;
    }
    if (ipc_client_init(&c.ipc, run_dir, "imu.sock", "imu_proc") < 0) {
        fprintf(stderr, "imu_proc: bad --run-dir %s: %s\n", run_dir, strerror(errno));
        return 1;
    }
    if (c.bench.path) {
        /* Room for the whole run (or an hour) plus 1 %, allocated before
         * memory is locked so nothing is allocated while sampling. */
        int64_t secs = c.bench.secs > 0 ? c.bench.secs : 3600;

        c.bench.cap = (size_t)(secs * (NS_PER_S / RT_PERIOD_NS) * 101 / 100 + 100);
        c.bench.recs = calloc(c.bench.cap, sizeof c.bench.recs[0]);
        if (!c.bench.recs) {
            fprintf(stderr, "imu_proc: cannot allocate %zu benchmark records\n", c.bench.cap);
            return 1;
        }
    }
    /* Opened before the sampler starts, so its first "# open" is recorded. */
    if (c.rec.path && rec_open(&c.rec, c.dev_path) < 0) {
        fprintf(stderr, "imu_proc: cannot create %s: %s\n", c.rec.path, strerror(errno));
        free(c.bench.recs);
        return 1;
    }
    /* Keep memory resident so the sampler never waits on a page fault. Not
     * fatal: without permission sampling still works, with more risk. */
    if (mlockall(MCL_CURRENT | MCL_FUTURE) < 0)
        mlock_errno = errno;

    heartbeat_init(&hb, "imu_proc");
    sampler_init(&smp, c.dev_path, want_fifo);
    c.smp = &smp;
    if (sampler_start(&smp) < 0 && mlock_errno == 0) {
        /* With MCL_FUTURE the thread's stack can push locked memory past
         * RLIMIT_MEMLOCK (EAGAIN); run unlocked rather than not at all. */
        mlock_errno = errno;
        (void)munlockall();
        sampler_init(&smp, c.dev_path, want_fifo);
        (void)sampler_start(&smp);
    }
    if (!smp.started) {
        int err = errno;

        fprintf(stderr, "imu_proc: cannot start sampler thread: %s\n", strerror(err));
        ipc_event(&c.ipc, "IMU_FATAL", "dev=%s op=pthread_create errno=%d", c.dev_path, err);
        return 1;
    }
    if (smp.policy == SCHED_FIFO)
        snprintf(sched, sizeof sched, "fifo:%d", SAMPLER_RT_PRIORITY);
    else
        snprintf(sched, sizeof sched, "other");

    start = mono_ns();
    c.window_start_ns = start;
    next_report = start + IMU_REPORT_NS;
    next_summary = start + IMU_SUMMARY_S * NS_PER_S;
    next_health = start + IMU_HEALTH_S * NS_PER_S;
    ipc_event(&c.ipc, "IMU_START",
              "ver=%d pid=%ld dev=%s addr=0x%02x rate_hz=%lld summary_s=%d heartbeat=%s "
              "sched=%s rt_errno=%d mlock_errno=%d bench=%s record=%s",
              MSG_VERSION, (long)getpid(), c.dev_path, (unsigned)MPU_DEFAULT_ADDR,
              (long long)(NS_PER_S / RT_PERIOD_NS), IMU_SUMMARY_S, hb.fd >= 0 ? "on" : "off",
              sched, smp.rt_errno, mlock_errno, c.bench.path ? "on" : "off",
              c.rec.path ? "on" : "off");
    if (want_fifo && smp.policy != SCHED_FIFO)
        ipc_event(&c.ipc, "IMU_RT_FALLBACK", "wanted=fifo:%d got=other errno=%d",
                  SAMPLER_RT_PRIORITY, smp.rt_errno);
    load_config(&c, "start");
    log_filter(&c);
    next_filter_log = start + IMU_FILTER_LOG_S * NS_PER_S;
    next_config_check = start + IMU_CONFIG_CHECK_NS;

    while (!g_stop && !c.fatal) {
        int64_t now;
        uint64_t loops;

        sleep_ns(IMU_DRAIN_NS);
        drain(&c);
        now = mono_ns();

        if (now >= next_config_check) {
            struct posture_file_id id;

            posture_file_id_read(c.config_path, &id);
            if (!posture_file_id_same(&id, &c.cfg_id))
                load_config(&c, "file_changed");
            next_config_check = next_deadline(next_config_check, now, IMU_CONFIG_CHECK_NS);
        }
        /* Every change of filter state (e.g. measuring_bias -> ok), and
         * once a minute. */
        if (strcmp(c.filter.why, c.filter_why_logged) != 0 || now >= next_filter_log) {
            log_filter(&c);
            next_filter_log = now + IMU_FILTER_LOG_S * NS_PER_S;
        }

        if (now >= next_report) {
            send_data(&c);
            if (tty)
                show_console(&c);
            next_report = next_deadline(next_report, now, IMU_REPORT_NS);
        }
        if (now >= next_summary) {
            log_summary(&c, now);
            next_summary = next_deadline(next_summary, now, IMU_SUMMARY_S * NS_PER_S);
        }
        if (now >= next_health) {
            log_health(&c, now - start);
            next_health = next_deadline(next_health, now, IMU_HEALTH_S * NS_PER_S);
        }

        /* Heartbeat only while the sampler is still waking up: a sampler
         * stuck in an I2C call stops it, and the supervisor restarts us. An
         * ABSENT sampler keeps waking every 10 ms, so it keeps beating. */
        loops = atomic_load_explicit(&smp.loops, memory_order_relaxed);
        if (loops != hb_loops) {
            uint64_t before = hb.sent;

            heartbeat_beat(&hb, now);
            if (hb.sent != before || hb.fd < 0)
                hb_loops = loops;
        }

        rec_poll_labels(&c.rec);
        if (c.bench.path && c.bench.secs > 0 && now - start >= c.bench.secs * NS_PER_S)
            break;
        if (c.rec.path && c.rec.secs > 0 && now - start >= c.rec.secs * NS_PER_S)
            break;
    }
    if (c.fatal)
        exit_code = 1;

    sampler_stop(&smp);
    drain(&c);
    rec_close(&c.rec);
    if (tty)
        putchar('\n');
    if (c.bench.path) {
        if (bench_write(&c, sched) != 0) {
            fprintf(stderr, "imu_proc: cannot write %s: %s\n", c.bench.path, strerror(errno));
            exit_code = 1;
        } else {
            fprintf(stderr, "imu_proc: wrote %zu records to %s\n", c.bench.n, c.bench.path);
        }
        free(c.bench.recs);
    }
    ipc_event(&c.ipc, "IMU_STOP",
              "reason=%s samples_total=%llu i2c_errors_total=%llu missed_total=%llu "
              "absent_events=%llu ipc_sent=%llu ipc_dropped=%llu",
              exit_code ? "fatal" : "signal", (unsigned long long)c.samples_total,
              (unsigned long long)c.errors_total, (unsigned long long)c.missed_total,
              (unsigned long long)c.absent_events, (unsigned long long)c.ipc.sent,
              (unsigned long long)c.ipc.dropped);
    ipc_client_close(&c.ipc);
    return exit_code;
}
