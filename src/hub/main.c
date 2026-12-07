/* hub (Step 1, minimal): receives IMU_DATA, CAM_DATA and EVENT messages from
 * imu_proc and cam_proc, decides once per second which sensors are usable,
 * and is the only process that writes the application log.
 *
 * One SOCK_SEQPACKET listening socket per source (<run_dir>/imu.sock,
 * cam.sock, and sup.sock for the supervisor's EVENTs); the socket a message
 * arrives on identifies its sender. A new connection from a source replaces
 * the old one, so a restarted process simply reconnects. Each tick also
 * reloads the posture settings file if it was saved (or on SIGHUP) and runs
 * the fusion state machine (fusion.c), logging posture changes.
 */
#define _GNU_SOURCE /* accept4 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "applog.h"
#include "cam_gate.h"
#include "hub_trace.h"
#include "fusion.h"
#include "heartbeat.h"
#include "hub_checks.h"
#include "hub_state.h"
#include "ipc_client.h"
#include "msg.h"
#include "posture_params.h"
#include "procstat.h"
#include "timeutil.h"

#define HUB_DEFAULT_LOG  "posture.log"
#define HUB_SUMMARY_S    60   /* design: 1/min summary */
#define HUB_HEALTH_S     3600 /* design: hourly heartbeat */
#define HUB_SYNC_S       10   /* batched fdatasync period (team decision) */
#define HUB_MAX_EVENTS   8
#define HUB_RECV_BATCH   64   /* messages per wakeup per client, so one can't starve the rest */
#define HUB_NLINKS       3    /* imu, cam, supervisor; indexed by enum msg_source */

enum {
    TAG_LISTEN = 0x100, /* | link index */
    TAG_CONN = 0x200,   /* | link index */
    TAG_TIMER = 0x300,
    TAG_SIGNAL = 0x400,
};
#define TAG_KIND(t)  ((t) & 0xff00u)
#define TAG_INDEX(t) ((t) & 0x00ffu)

struct hub_link {
    const char *sock_name;
    const char *proc;  /* sender's name in the log */
    const char *label; /* short name in hub records */
    enum msg_source src;
    char path[IPC_PATH_MAX];
    int listen_fd;
    int fd;
    int reject_logged; /* first reject on this connection already logged */
    struct hub_source st;
    struct msg_imu_data last_imu; /* latest data, passed to fusion each tick */
    struct msg_cam_data last_cam;
};

struct hub {
    struct applog log;
    struct heartbeat hb;
    int epfd, tfd, sfd;
    int lock_fd; /* <run_dir>/hub.lock, held while running */
    struct hub_link links[HUB_NLINKS];
    enum hub_mode mode;
    uint64_t mode_changes;

    /* Periodic checks (Step 5): disk, temperature, hourly HEALTH. */
    int64_t health_s;
    int64_t next_sync_ns;      /* next batched fdatasync of the log */
    double disk_warn_pct, thermal_warn_c;
    char log_dir[APPLOG_PATH_MAX];
    int summaries_suspended;   /* low disk: optional summaries not written */
    uint64_t events_1h, absent_1h, restarts_1h, watchdog_1h, suppressed_1h;

    /* Posture settings (posture.conf), reloaded when the file changes or
     * on SIGHUP. */
    const char *config_path;
    struct posture_params params;
    unsigned params_version;   /* successful loads so far */
    struct posture_file_id cfg_seen; /* file identity at the last load attempt */

    /* Fusion state machine (fusion.c), run on the 1 Hz tick. */
    struct fusion_state fus;
    struct cam_gate cam_gate;  /* when the camera counts (cam_gate.h) */
    struct hub_trace trace;    /* SIGUSR2: record IMU_DATA/CAM_DATA (hub_trace.h) */
    enum posture_state posture;
    int64_t posture_since_ns;  /* when the current posture began */
    uint64_t posture_s[4];     /* seconds in each posture since start */
    int fusion_bad_logged;     /* an invalid state from fusion was logged */
    int calib_request;         /* SIGUSR1 or an axis change: recalibrate next tick */
    char calib_path[APPLOG_PATH_MAX + 16];  /* saved baseline, next to the log */
    char status_path[IPC_PATH_MAX + 16];    /* <run_dir>/status, for posture_watch */
    char status_tmp[IPC_PATH_MAX + 24];
    int status_failed_logged;
};

static int epoll_add(int epfd, int fd, uint32_t tag)
{
    struct epoll_event ev;

    memset(&ev, 0, sizeof ev);
    ev.events = EPOLLIN;
    ev.data.u32 = tag;
    return epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev);
}

/* Only one hub may own the sockets: a second hub would remove the first
 * one's socket files and silently split the processes between two logs.
 * An flock on <run_dir>/hub.lock is released by the kernel when its holder
 * dies, even by SIGKILL, and checking it doesn't disturb the running hub.
 * Returns the lock fd (kept open for the hub's lifetime) or -1. */
static int take_hub_lock(const char *run_dir, char *path, size_t cap)
{
    int n = snprintf(path, cap, "%s/hub.lock", run_dir);
    int fd, saved;

    if (n < 0 || (size_t)n >= cap) {
        errno = ENAMETOOLONG;
        return -1;
    }
    fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0640);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
        saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

/* Binds <run_dir>/<sock_name>, removing a leftover socket from an earlier
 * run but never any other kind of file. Call only while holding hub.lock. */
static int listen_on(struct hub_link *l, const char *run_dir)
{
    struct sockaddr_un addr;
    struct stat st;
    int n, fd, saved;

    n = snprintf(l->path, sizeof l->path, "%s/%s", run_dir, l->sock_name);
    if (n < 0 || (size_t)n >= sizeof l->path) {
        errno = ENAMETOOLONG;
        return -1;
    }
    if (lstat(l->path, &st) == 0) {
        if (!S_ISSOCK(st.st_mode)) {
            errno = EEXIST;
            return -1;
        }
        if (unlink(l->path) < 0)
            return -1;
    }

    fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return -1;
    memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, l->path, sizeof l->path);
    if (bind(fd, (const struct sockaddr *)&addr, sizeof addr) < 0 || listen(fd, 4) < 0)
        goto fail;
    l->listen_fd = fd;
    return 0;

fail:
    saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

static void drop_conn(struct hub *h, int i, const char *reason)
{
    struct hub_link *l = &h->links[i];

    if (l->fd < 0)
        return;
    (void)epoll_ctl(h->epfd, EPOLL_CTL_DEL, l->fd, NULL);
    if (close(l->fd) < 0)
        applog_write(&h->log, "HUB_ERROR", "op=close source=%s errno=%d", l->label, errno);
    l->fd = -1;
    hub_source_disconnect(&l->st);
    applog_write(&h->log, "HUB_CLIENT", "source=%s state=disconnected reason=%s",
                 l->label, reason);
}

static void accept_conn(struct hub *h, int i)
{
    struct hub_link *l = &h->links[i];
    int fd = accept4(l->listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);

    if (fd < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR &&
            errno != ECONNABORTED)
            applog_write(&h->log, "HUB_ERROR", "op=accept source=%s errno=%d",
                         l->label, errno);
        return;
    }
    drop_conn(h, i, "replaced");
    if (epoll_add(h->epfd, fd, TAG_CONN | (uint32_t)i) < 0) {
        applog_write(&h->log, "HUB_ERROR", "op=epoll_add source=%s errno=%d",
                     l->label, errno);
        close(fd);
        return;
    }
    l->fd = fd;
    l->reject_logged = 0;
    hub_source_connect(&l->st);
    applog_write(&h->log, "HUB_CLIENT", "source=%s state=connected", l->label);
}

static void handle_msg(struct hub *h, struct hub_link *l, const void *buf, size_t len,
                       int64_t now)
{
    const char *why = len > MSG_MAX_SIZE ? "length" : msg_validate(buf, len, l->src);
    struct msg_hdr hdr;

    if (why) {
        l->st.rejects++;
        if (!l->reject_logged) {
            /* Once per connection; later rejects are only counted. */
            applog_write(&h->log, "HUB_REJECT", "source=%s reason=%s len=%zu",
                         l->label, why, len);
            l->reject_logged = 1;
        }
        return;
    }
    memcpy(&hdr, buf, sizeof hdr);
    hub_source_note_seq(&l->st, hdr.seq);
    l->st.msgs++;

    switch (hdr.type) {
    case MSG_IMU_DATA:
        memcpy(&l->last_imu, buf, sizeof l->last_imu);
        hub_trace_imu(&h->trace, now, &l->last_imu);
        /* pitch_valid isn't required until the filter exists. */
        hub_source_data(&l->st, now, (enum sensor_status)hdr.status,
                        hdr.status == SENSOR_OK);
        break;
    case MSG_CAM_DATA:
        memcpy(&l->last_cam, buf, sizeof l->last_cam);
        hub_trace_cam(&h->trace, now, &l->last_cam);
        hub_source_data(&l->st, now, (enum sensor_status)hdr.status,
                        hdr.status == SENSOR_OK && l->last_cam.cva_valid);
        break;
    case MSG_EVENT: {
        struct msg_event e;
        int urgent = 0;

        memcpy(&e, buf, sizeof e);
        h->events_1h++;
        switch (hub_classify_event(e.name)) {
        case HUB_EV_ABSENT:
            h->absent_1h++;
            break;
        case HUB_EV_RESTART:
            h->restarts_1h++;
            urgent = 1;
            break;
        case HUB_EV_WATCHDOG:
            h->watchdog_1h++;
            urgent = 1;
            break;
        case HUB_EV_OTHER:
            break;
        }
        if (h->summaries_suspended && hub_is_optional_summary(e.name)) {
            h->suppressed_1h++; /* low disk: optional summaries are not written */
            break;
        }
        applog_write_as(&h->log, l->proc, e.name, "%s", e.body);
        if (urgent)
            (void)applog_sync(&h->log); /* restarts reach the disk at once */
        break;
    }
    default:
        break; /* unreachable: msg_validate checked the type */
    }
}

static void read_conn(struct hub *h, int i)
{
    struct hub_link *l = &h->links[i];
    union {
        struct msg_event ev; /* largest message; also sets alignment */
        unsigned char raw[MSG_MAX_SIZE];
    } buf;

    for (int k = 0; k < HUB_RECV_BATCH && l->fd >= 0; k++) {
        /* MSG_TRUNC: returns the real length, so an oversized message is
         * seen as oversized rather than silently cut. */
        ssize_t n = recv(l->fd, &buf, sizeof buf, MSG_DONTWAIT | MSG_TRUNC);

        if (n == 0) {
            drop_conn(h, i, "eof");
            return;
        }
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                drop_conn(h, i, "recv_error");
            return;
        }
        handle_msg(h, l, &buf, (size_t)n, mono_ns());
    }
}

static int64_t next_period(int64_t deadline, int64_t now, int64_t period_s)
{
    deadline += period_s * NS_PER_S;
    return deadline > now ? deadline : now + period_s * NS_PER_S;
}

/* Disk and temperature checks (at start-up and hourly), and with_health the
 * hourly HEALTH record, which then starts a new hour of event counts. */
static void run_checks(struct hub *h, int64_t now, int64_t start, int with_health)
{
    struct hub_link *imu = &h->links[MSG_SRC_IMU];
    struct hub_link *cam = &h->links[MSG_SRC_CAM];
    struct hub_link *sup = &h->links[MSG_SRC_SUP];
    double free_pct = -1.0, temp_c = 0.0;
    uint64_t free_mb = 0;
    unsigned long throttled = 0;
    int have_temp, have_thr;
    char thr[24], temp[16];

    if (hub_disk_free(h->log_dir, &free_pct, &free_mb) < 0) {
        applog_write(&h->log, "HUB_ERROR", "op=statvfs dir=%s errno=%d", h->log_dir, errno);
        free_pct = -1.0;
    } else {
        switch (hub_disk_decide(free_pct, h->summaries_suspended, h->disk_warn_pct,
                                HUB_DISK_RESUME_PCT)) {
        case HUB_DISK_WARN: {
            /* Only hub's own rotated log is ever deleted. */
            const char *deleted = "none";

            if (unlink(h->log.rot_path) == 0)
                deleted = h->log.rot_path;
            else if (errno != ENOENT)
                applog_write(&h->log, "HUB_ERROR", "op=unlink path=%s errno=%d",
                             h->log.rot_path, errno);
            h->summaries_suspended = 1;
            applog_write(&h->log, "DISK_WARN",
                         "dir=%s free_pct=%.1f free_mb=%llu warn_pct=%.1f deleted=%s "
                         "summaries=suspended", h->log_dir, free_pct,
                         (unsigned long long)free_mb, h->disk_warn_pct, deleted);
            (void)applog_sync(&h->log);
            break;
        }
        case HUB_DISK_RESUME:
            h->summaries_suspended = 0;
            applog_write(&h->log, "DISK_OK", "dir=%s free_pct=%.1f free_mb=%llu summaries=resumed",
                         h->log_dir, free_pct, (unsigned long long)free_mb);
            break;
        case HUB_DISK_NONE:
            break;
        }
    }

    have_temp = hub_read_temp_c(HUB_THERMAL_PATH, &temp_c) == 0;
    have_thr = hub_read_throttled(HUB_THROTTLED_PATH, &throttled) == 0;
    if (have_temp)
        snprintf(temp, sizeof temp, "%.1f", temp_c);
    else
        snprintf(temp, sizeof temp, "unknown");
    if (have_thr)
        snprintf(thr, sizeof thr, "0x%lx", throttled);
    else
        snprintf(thr, sizeof thr, "unknown");
    if (have_temp && hub_thermal_warn(temp_c, h->thermal_warn_c)) {
        applog_write(&h->log, "THERMAL_WARN", "temp_c=%s warn_c=%.1f throttled=%s", temp,
                     h->thermal_warn_c, thr);
        (void)applog_sync(&h->log);
    }

    if (!with_health)
        return;
    applog_write(&h->log, "HEALTH",
                 "uptime_s=%lld rss_kb=%ld mode=%s mode_changes=%llu imu=%s cam=%s sup=%s "
                 "disk_free_pct=%.1f temp_c=%s throttled=%s summaries=%s events_1h=%llu "
                 "absent_1h=%llu restarts_1h=%llu watchdog_1h=%llu suppressed_1h=%llu "
                 "rejects=%llu gaps=%llu log_failures=%lu sync_failures=%lu",
                 (long long)((now - start) / NS_PER_S), proc_rss_kb(), hub_mode_name(h->mode),
                 (unsigned long long)h->mode_changes, hub_source_why(&imu->st, now),
                 hub_source_why(&cam->st, now), sup->fd >= 0 ? "connected" : "disconnected",
                 free_pct, temp, thr, h->summaries_suspended ? "suspended" : "on",
                 (unsigned long long)h->events_1h, (unsigned long long)h->absent_1h,
                 (unsigned long long)h->restarts_1h, (unsigned long long)h->watchdog_1h,
                 (unsigned long long)h->suppressed_1h,
                 (unsigned long long)(imu->st.rejects + cam->st.rejects + sup->st.rejects),
                 (unsigned long long)(imu->st.seq_gaps + cam->st.seq_gaps + sup->st.seq_gaps),
                 h->log.write_failures, h->log.sync_failures);
    h->events_1h = h->absent_1h = h->restarts_1h = h->watchdog_1h = h->suppressed_1h = 0;
}

static int same_value(double a, double b)
{
    return (isnan(a) && isnan(b)) || a == b;
}

/* Logs every setting, split over as many CONFIG_VALUES records as needed. */
static void log_config_values(struct hub *h)
{
    size_t next = 0;
    int part = 1;

    while (next < posture_param_count) {
        char buf[360];

        if (posture_params_format(&h->params, &next, buf, sizeof buf) == 0)
            break; /* a single setting longer than buf: can't happen with these names */
        applog_write(&h->log, "CONFIG_VALUES", "version=%u part=%d %s", h->params_version, part++,
                     buf);
    }
}

/* (Re)reads the settings file. A missing or invalid file never replaces
 * settings already loaded; the reason is logged once per file version. */
static void load_config(struct hub *h, const char *why)
{
    struct posture_params np;
    char err[POSTURE_ERR_MAX];
    int rc = posture_params_load(h->config_path, &np, err, sizeof err);
    int err_no = errno;
    const char *keeping = h->params_version ? "previous" : "none";

    posture_file_id_read(h->config_path, &h->cfg_seen);
    /* A new axis convention changes what the pitch means: the old
     * baseline no longer applies. */
    if (rc == 0 && h->params_version > 0 &&
        (!same_value(np.imu_up_axis, h->params.imu_up_axis) ||
         !same_value(np.imu_forward_axis, h->params.imu_forward_axis)))
        h->calib_request = 1;
    if (rc == -1 && err_no == ENOENT) {
        applog_write(&h->log, "CONFIG_MISSING", "path=%s why=%s keeping=%s", h->config_path, why,
                     keeping);
    } else if (rc < 0) {
        applog_write(&h->log, "CONFIG_REJECTED", "path=%s why=%s keeping=%s reason=%s",
                     h->config_path, why, keeping, err);
    } else if (h->params_version == 0) {
        h->params = np;
        h->params_version = 1;
        applog_write(&h->log, "CONFIG_LOADED", "path=%s why=%s version=%u set=%zu of=%zu",
                     h->config_path, why, h->params_version, posture_params_count_set(&np),
                     posture_param_count);
        log_config_values(h);
    } else {
        char diff[280]; /* keeps the record under APPLOG_LINE_MAX; changed= gives the full count */
        size_t changed = posture_params_diff(&h->params, &np, diff, sizeof diff);

        h->params = np;
        h->params_version++;
        applog_write(&h->log, "CONFIG_CHANGED", "path=%s why=%s version=%u changed=%zu %s",
                     h->config_path, why, h->params_version, changed, diff);
    }
    (void)applog_sync(&h->log);
}

/* Reloads when the file was saved since the last attempt (checked on the
 * 1 Hz tick, so an edit takes effect within about a second). */
static void check_config(struct hub *h)
{
    struct posture_file_id now;

    posture_file_id_read(h->config_path, &now);
    if (!posture_file_id_same(&now, &h->cfg_seen))
        load_config(h, "file_changed");
}

/* Ends the trace, if one is running, and logs why. */
static void trace_stop(struct hub *h, const char *reason)
{
    if (!h->trace.f)
        return;
    if (hub_trace_stop(&h->trace) < 0)
        applog_write(&h->log, "HUB_ERROR", "op=trace_close path=%s errno=%d", h->trace.path,
                     errno);
    applog_write(&h->log, "TRACE_STOP", "path=%s rows=%llu bytes=%lld reason=%s",
                 h->trace.path, h->trace.rows, h->trace.bytes, reason);
}

/* SIGUSR2: start a trace next to the log, or stop the running one. */
static void trace_toggle(struct hub *h)
{
    time_t now = time(NULL);
    struct tm tm;
    char stamp[32], utc[32];

    if (h->trace.f) {
        trace_stop(h, "signal");
        return;
    }
    if (!gmtime_r(&now, &tm) || !strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm) ||
        !strftime(utc, sizeof utc, "%Y-%m-%dT%H:%M:%SZ", &tm)) {
        snprintf(stamp, sizeof stamp, "%lld", (long long)now);
        snprintf(utc, sizeof utc, "unknown");
    }
    if (hub_trace_start(&h->trace, h->log_dir, stamp, utc) < 0) {
        applog_write(&h->log, "HUB_ERROR", "op=trace_start dir=%s errno=%d", h->log_dir, errno);
        return;
    }
    applog_write(&h->log, "TRACE_START", "path=%s cap_bytes=%lld", h->trace.path,
                 (long long)HUB_TRACE_CAP);
}

/* The saved baseline (<log dir>/calibration), so a hub restart doesn't
 * need a new calibration. Written atomically (temp file, fsync, rename). */
static void save_calibration(struct hub *h)
{
    char tmp[sizeof h->calib_path + 8];
    FILE *f;
    int ok;

    snprintf(tmp, sizeof tmp, "%s.tmp", h->calib_path);
    f = fopen(tmp, "w");
    if (!f) {
        applog_write(&h->log, "HUB_ERROR", "op=calibration_save path=%s errno=%d", tmp, errno);
        return;
    }
    fprintf(f, "pitch_base_deg=%.6f\n", h->fus.base_pitch);
    if (isnan(h->fus.base_cva))
        fprintf(f, "cva_base_deg=none\n");
    else
        fprintf(f, "cva_base_deg=%.6f\n", h->fus.base_cva);
    fprintf(f, "imu_up_axis=%g\nimu_forward_axis=%g\n", h->params.imu_up_axis,
            h->params.imu_forward_axis);
    ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (!ok || rename(tmp, h->calib_path) < 0) {
        applog_write(&h->log, "HUB_ERROR", "op=calibration_save path=%s errno=%d", h->calib_path,
                     errno);
        (void)unlink(tmp);
    }
}

/* Restores the saved baseline if it was taken with the current axes. */
static void load_calibration(struct hub *h)
{
    FILE *f = fopen(h->calib_path, "r");
    double pitch = NAN, cva = NAN, up = NAN, fwd = NAN;
    char line[128];

    if (!f) {
        if (errno != ENOENT)
            applog_write(&h->log, "HUB_ERROR", "op=calibration_load path=%s errno=%d",
                         h->calib_path, errno);
        return;
    }
    while (fgets(line, sizeof line, f)) {
        double v;

        if (sscanf(line, "pitch_base_deg=%lf", &v) == 1)
            pitch = v;
        else if (sscanf(line, "cva_base_deg=%lf", &v) == 1)
            cva = v;
        else if (sscanf(line, "imu_up_axis=%lf", &v) == 1)
            up = v;
        else if (sscanf(line, "imu_forward_axis=%lf", &v) == 1)
            fwd = v;
    }
    fclose(f);
    if (!isfinite(pitch) || !same_value(up, h->params.imu_up_axis) ||
        !same_value(fwd, h->params.imu_forward_axis)) {
        applog_write(&h->log, "CALIBRATION_IGNORED", "path=%s reason=%s", h->calib_path,
                     !isfinite(pitch) ? "unreadable" : "axes_changed");
        return;
    }
    fusion_restore(&h->fus, pitch, cva);
    if (isnan(cva))
        applog_write(&h->log, "CALIBRATION_RESTORED", "pitch_base_deg=%.2f cva_base_deg=none",
                     pitch);
    else
        applog_write(&h->log, "CALIBRATION_RESTORED", "pitch_base_deg=%.2f cva_base_deg=%.2f",
                     pitch, cva);
}

static void fmt_num(char *out, size_t cap, double v)
{
    if (isnan(v))
        snprintf(out, cap, "none");
    else
        snprintf(out, cap, "%.2f", v);
}

/* <run_dir>/status, rewritten every tick for tools/posture_watch.py. It is
 * in RAM (/run) and replaced whole, so it is never a growing log. */
static void write_status(struct hub *h, int64_t now, enum hub_mode mode,
                         const struct fusion_input *in, const struct fusion_output *out)
{
    char pd[24], cd[24], on[24], off[24], con[24], coff[24], pitch[24], cva[24];
    FILE *f = fopen(h->status_tmp, "w");

    if (!f) {
        if (!h->status_failed_logged)
            applog_write(&h->log, "HUB_ERROR", "op=status_write path=%s errno=%d",
                         h->status_tmp, errno);
        h->status_failed_logged = 1;
        return;
    }
    fmt_num(pd, sizeof pd, out->pitch_dev);
    fmt_num(cd, sizeof cd, out->cva_dev);
    fmt_num(on, sizeof on, out->pitch_on);
    fmt_num(off, sizeof off, out->pitch_off);
    fmt_num(con, sizeof con, out->cva_on);
    fmt_num(coff, sizeof coff, out->cva_off);
    fmt_num(pitch, sizeof pitch, in->imu_usable && in->pitch_valid ? in->pitch_deg : NAN);
    fmt_num(cva, sizeof cva, in->cam_usable ? in->cva_deg : NAN);
    fprintf(f, "hub_pid=%ld\nmono_s=%.3f\nstate=%s\nsince_s=%lld\nmode=%s\nrule=%s\n"
               "pitch_deg=%s\npitch_dev=%s\npitch_on=%s\npitch_off=%s\n"
               "cva_deg=%s\ncva_dev=%s\ncva_on=%s\ncva_off=%s\nmotion_dps=%.1f\n"
               "calibrated=%d\ncalibrating=%d\ncalib_done_s=%d\ncalib_total_s=%d\n"
               "config_version=%u\nimu=%s\ncam=%s\ncam_counts=%d\ntrace=%s\nnote=%s\n",
            (long)getpid(), (double)now / NS_PER_S, posture_state_name(h->posture),
            (long long)((now - h->posture_since_ns) / NS_PER_S), hub_mode_name(mode), out->rule,
            pitch, pd, on, off, cva, cd, con, coff, (double)in->motion_dps,
            h->fus.calibrated, out->calibrating, out->calib_done_s, out->calib_total_s,
            h->params_version, hub_source_why(&h->links[MSG_SRC_IMU].st, now),
            hub_source_why(&h->links[MSG_SRC_CAM].st, now), h->cam_gate.counting,
            h->trace.f ? h->trace.path : "none", out->note);
    if (fclose(f) != 0 || rename(h->status_tmp, h->status_path) < 0) {
        if (!h->status_failed_logged)
            applog_write(&h->log, "HUB_ERROR", "op=status_write path=%s errno=%d",
                         h->status_path, errno);
        h->status_failed_logged = 1;
    }
}

/* Runs the fusion state machine for this tick and logs posture changes. */
static void run_fusion(struct hub *h, int64_t now, enum hub_mode mode)
{
    struct hub_link *imu = &h->links[MSG_SRC_IMU];
    struct hub_link *cam = &h->links[MSG_SRC_CAM];
    struct fusion_input in;
    struct fusion_output out;
    enum posture_state p;

    memset(&in, 0, sizeof in);
    in.now_ns = now;
    in.mode = mode;
    in.imu_usable = hub_source_fresh(&imu->st, now);
    if (in.imu_usable) {
        in.pitch_valid = imu->last_imu.pitch_valid != 0;
        in.pitch_deg = imu->last_imu.pitch_deg;
        in.motion_dps = imu->last_imu.motion_dps;
    }
    /* Only while the gate says the camera counts: this tick's CVA, or with
     * cam_hold_s set the last valid one up to cam_hold_s old; a longer gap
     * is flagged so camera-only fusion pauses (cam_gate.h). on_tick() has
     * already stepped the gate this tick. */
    {
        int valid = hub_source_fresh(&cam->st, now);
        struct cam_reading r = cam_gate_reading(&h->cam_gate, now, valid, cam->last_cam.cva_deg,
                                                cam->last_cam.confidence, h->params.cam_hold_s);

        in.cam_usable = r.usable;
        in.cam_gap = r.gap;
        if (r.usable) {
            in.cva_deg = r.cva;
            in.cva_confidence = r.conf;
        }
    }
    in.cam_no_markers = cam->st.connected && cam->st.have_msg &&
                        now - cam->st.last_rx_ns <= HUB_STALE_NS &&
                        cam->st.status == SENSOR_NO_MARKERS;
    in.calibrate_request = h->calib_request;
    h->calib_request = 0;
    in.params = &h->params;
    in.params_version = h->params_version;

    fusion_step(&h->fus, &in, &out);
    out.note[sizeof out.note - 1] = '\0';
    out.event_name[sizeof out.event_name - 1] = '\0';
    out.event[sizeof out.event - 1] = '\0';
    if (in.calibrate_request)
        applog_write(&h->log, "CALIBRATION_START", "why=request");
    if (out.event_name[0]) {
        applog_write(&h->log, out.event_name, "%s", out.event);
        (void)applog_sync(&h->log);
    }
    if (out.calib_changed)
        save_calibration(h);
    p = out.state;
    if (p != POSTURE_UNKNOWN && p != POSTURE_GOOD && p != POSTURE_SLOUCH && p != POSTURE_AWAY) {
        if (!h->fusion_bad_logged)
            applog_write(&h->log, "FUSION_ERROR", "invalid_state=%d treated_as=UNKNOWN", (int)p);
        h->fusion_bad_logged = 1;
        p = POSTURE_UNKNOWN;
    }
    h->posture_s[h->posture]++;
    if (p != h->posture) {
        char pitch[16], cva[16];

        if (in.imu_usable && in.pitch_valid)
            snprintf(pitch, sizeof pitch, "%.1f", (double)in.pitch_deg);
        else
            snprintf(pitch, sizeof pitch, "none");
        if (in.cam_usable)
            snprintf(cva, sizeof cva, "%.1f", (double)in.cva_deg);
        else
            snprintf(cva, sizeof cva, "none");
        applog_write(&h->log, "POSTURE", "from=%s to=%s mode=%s pitch_deg=%s cva_deg=%s "
                     "config_version=%u note=%s", posture_state_name(h->posture),
                     posture_state_name(p), hub_mode_name(mode), pitch, cva, h->params_version,
                     out.note[0] ? out.note : "-");
        h->posture = p;
        h->posture_since_ns = now;
        (void)applog_sync(&h->log); /* posture changes reach the disk at once */
    }
    write_status(h, now, mode, &in, &out);
}

static void on_tick(struct hub *h, int64_t now, int64_t start, int64_t *next_summary,
                    int64_t *next_health)
{
    struct hub_link *imu = &h->links[MSG_SRC_IMU];
    struct hub_link *cam = &h->links[MSG_SRC_CAM];
    struct hub_link *sup = &h->links[MSG_SRC_SUP];
    /* The camera is present when it sends fresh, non-ABSENT messages (with
     * or without markers); the gate turns that and this tick's CVA into
     * "counts" with the cam_acquire_s / cam_lost_s delays. */
    int cam_present = cam->st.connected && cam->st.have_msg &&
                      now - cam->st.last_rx_ns <= HUB_STALE_NS &&
                      cam->st.status != SENSOR_ABSENT;
    enum hub_mode m;

    (void)cam_gate_step(&h->cam_gate, now, cam_present, hub_source_fresh(&cam->st, now),
                        h->params.cam_acquire_s, h->params.cam_lost_s);
    m = hub_mode_eval(hub_source_fresh(&imu->st, now), h->cam_gate.counting);

    /* From the 1 Hz tick, so a stuck event loop stops the heartbeats. */
    heartbeat_beat(&h->hb, now);
    if (m != h->mode) {
        applog_write(&h->log, "HUB_MODE", "from=%s to=%s imu=%s cam=%s",
                     hub_mode_name(h->mode), hub_mode_name(m),
                     hub_source_why(&imu->st, now), hub_source_why(&cam->st, now));
        h->mode = m;
        h->mode_changes++;
        (void)applog_sync(&h->log); /* mode changes reach the disk at once */
    }
    check_config(h);
    switch (hub_trace_tick(&h->trace)) {
    case 1:
        trace_stop(h, "cap");
        break;
    case -1:
        trace_stop(h, "write_error");
        break;
    default:
        break;
    }
    run_fusion(h, now, m);
    if (now >= *next_summary && h->summaries_suspended) {
        h->suppressed_1h++;
        *next_summary = next_period(*next_summary, now, HUB_SUMMARY_S);
    } else if (now >= *next_summary) {
        applog_write(&h->log, "HUB_SUMMARY",
                     "mode=%s imu=%s imu_msgs=%llu imu_rejects=%llu imu_gaps=%llu "
                     "cam=%s cam_msgs=%llu cam_rejects=%llu cam_gaps=%llu "
                     "sup=%s sup_msgs=%llu sup_rejects=%llu posture=%s good_s=%llu "
                     "slouch_s=%llu away_s=%llu unknown_s=%llu",
                     hub_mode_name(h->mode), hub_source_why(&imu->st, now),
                     (unsigned long long)imu->st.msgs, (unsigned long long)imu->st.rejects,
                     (unsigned long long)imu->st.seq_gaps, hub_source_why(&cam->st, now),
                     (unsigned long long)cam->st.msgs, (unsigned long long)cam->st.rejects,
                     (unsigned long long)cam->st.seq_gaps,
                     sup->fd >= 0 ? "connected" : "disconnected",
                     (unsigned long long)sup->st.msgs, (unsigned long long)sup->st.rejects,
                     posture_state_name(h->posture),
                     (unsigned long long)h->posture_s[POSTURE_GOOD],
                     (unsigned long long)h->posture_s[POSTURE_SLOUCH],
                     (unsigned long long)h->posture_s[POSTURE_AWAY],
                     (unsigned long long)h->posture_s[POSTURE_UNKNOWN]);
        *next_summary = next_period(*next_summary, now, HUB_SUMMARY_S);
    }
    if (now >= *next_health) {
        run_checks(h, now, start, 1);
        *next_health = next_period(*next_health, now, h->health_s);
    }
    /* M2: "fsync batched". Everything else reaches the disk within
     * HUB_SYNC_S; important records are synced as they are written. */
    if (now >= h->next_sync_ns) {
        (void)applog_sync(&h->log);
        h->next_sync_ns = now + HUB_SYNC_S * NS_PER_S;
    }
}

static int setup_timer_and_signals(struct hub *h)
{
    struct itimerspec its;
    sigset_t mask;

    memset(&its, 0, sizeof its);
    its.it_value.tv_sec = 1;
    its.it_interval.tv_sec = 1;
    h->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);
    if (h->tfd < 0 || timerfd_settime(h->tfd, 0, &its, NULL) < 0)
        return -1;

    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGHUP);  /* reload the settings file */
    sigaddset(&mask, SIGUSR1); /* recalibrate (tools/posture_watch.py, key c) */
    sigaddset(&mask, SIGUSR2); /* trace on/off (tools/posture_cue.py --trace) */
    if (sigprocmask(SIG_BLOCK, &mask, NULL) < 0)
        return -1;
    h->sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
    if (h->sfd < 0)
        return -1;

    if (epoll_add(h->epfd, h->tfd, TAG_TIMER) < 0 || epoll_add(h->epfd, h->sfd, TAG_SIGNAL) < 0)
        return -1;
    return 0;
}

static void close_all(struct hub *h)
{
    for (int i = 0; i < HUB_NLINKS; i++) {
        struct hub_link *l = &h->links[i];

        if (l->fd >= 0)
            close(l->fd);
        if (l->listen_fd >= 0) {
            close(l->listen_fd);
            if (unlink(l->path) < 0 && errno != ENOENT)
                fprintf(stderr, "hub: unlink %s: %s\n", l->path, strerror(errno));
        }
        l->fd = l->listen_fd = -1;
    }
    if (h->status_path[0] && unlink(h->status_path) < 0 && errno != ENOENT)
        fprintf(stderr, "hub: unlink %s: %s\n", h->status_path, strerror(errno));
    if (h->sfd >= 0)
        close(h->sfd);
    if (h->tfd >= 0)
        close(h->tfd);
    if (h->epfd >= 0)
        close(h->epfd);
    if (h->lock_fd >= 0)
        close(h->lock_fd); /* releases hub.lock (after the sockets are gone) */
    h->sfd = h->tfd = h->epfd = h->lock_fd = -1;
}

static void usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [--run-dir DIR] [--log PATH] [--config PATH]\n"
                    "  --run-dir DIR       socket directory (default %s)\n"
                    "  --log PATH          application log (default ./%s)\n"
                    "  --config PATH       posture tolerance settings, reloaded when saved\n"
                    "                      (default " POSTURE_CONFIG_DEFAULT ")\n"
                    "testing only (the service uses the defaults):\n"
                    "  --health-s N        disk/thermal check and HEALTH period (default %d)\n"
                    "  --disk-warn-pct P   free-disk warning level (default %.0f)\n"
                    "  --thermal-warn-c C  temperature warning level (default %.0f)\n",
            argv0, IPC_DEFAULT_RUN_DIR, HUB_DEFAULT_LOG, HUB_HEALTH_S, HUB_DISK_WARN_PCT,
            HUB_THERMAL_WARN_C);
}

int main(int argc, char **argv)
{
    static const struct option opts[] = {
        { "run-dir", required_argument, NULL, 'r' },
        { "log", required_argument, NULL, 'l' },
        { "config", required_argument, NULL, 'c' },
        { "health-s", required_argument, NULL, 'H' },
        { "disk-warn-pct", required_argument, NULL, 'D' },
        { "thermal-warn-c", required_argument, NULL, 'T' },
        { "help", no_argument, NULL, 'h' },
        { NULL, 0, NULL, 0 },
    };
    struct hub h;
    const char *run_dir = IPC_DEFAULT_RUN_DIR;
    const char *log_path = HUB_DEFAULT_LOG;
    int64_t start, next_summary, next_health;
    int stop = 0, exit_code = 0;
    int opt;

    memset(&h, 0, sizeof h);
    h.epfd = h.tfd = h.sfd = h.lock_fd = -1;
    h.mode = HUB_MODE_NO_SENSORS;
    h.health_s = HUB_HEALTH_S;
    h.disk_warn_pct = HUB_DISK_WARN_PCT;
    h.thermal_warn_c = HUB_THERMAL_WARN_C;
    h.config_path = POSTURE_CONFIG_DEFAULT;
    posture_params_clear(&h.params);
    fusion_init(&h.fus);
    cam_gate_init(&h.cam_gate);
    hub_trace_init(&h.trace);
    h.posture = POSTURE_UNKNOWN;
    h.links[MSG_SRC_IMU] = (struct hub_link){ .sock_name = "imu.sock", .proc = "imu_proc",
                                              .label = "imu", .src = MSG_SRC_IMU,
                                              .listen_fd = -1, .fd = -1 };
    h.links[MSG_SRC_CAM] = (struct hub_link){ .sock_name = "cam.sock", .proc = "cam_proc",
                                              .label = "cam", .src = MSG_SRC_CAM,
                                              .listen_fd = -1, .fd = -1 };
    /* Supervisor: EVENTs only (msg_validate rejects data types here). Its
     * events carry their own mono= time, since they may arrive queued. */
    h.links[MSG_SRC_SUP] = (struct hub_link){ .sock_name = "sup.sock", .proc = "supervisor",
                                              .label = "sup", .src = MSG_SRC_SUP,
                                              .listen_fd = -1, .fd = -1 };

    while ((opt = getopt_long(argc, argv, "r:l:c:H:D:T:h", opts, NULL)) != -1) {
        switch (opt) {
        case 'r':
            run_dir = optarg;
            break;
        case 'c':
            h.config_path = optarg;
            break;
        case 'l':
            log_path = optarg;
            break;
        case 'H':
            h.health_s = strtoll(optarg, NULL, 10);
            if (h.health_s <= 0) {
                usage(argv[0]);
                return 2;
            }
            break;
        case 'D':
            h.disk_warn_pct = strtod(optarg, NULL);
            break;
        case 'T':
            h.thermal_warn_c = strtod(optarg, NULL);
            break;
        case 'h':
            usage(argv[0]);
            return 0;
        default:
            usage(argv[0]);
            return 2;
        }
    }

    if (applog_open(&h.log, log_path, "hub", APPLOG_CAP) < 0) {
        fprintf(stderr, "hub: cannot open log %s: %s\n", log_path, strerror(errno));
        return 1;
    }
    if (mkdir(run_dir, 0750) < 0 && errno != EEXIST) {
        fprintf(stderr, "hub: cannot create %s: %s\n"
                        "  for a run started by hand: sudo mkdir -p %s && sudo chown $USER %s\n",
                run_dir, strerror(errno), run_dir, run_dir);
        applog_write(&h.log, "HUB_FATAL", "op=mkdir run_dir=%s errno=%d", run_dir, errno);
        applog_close(&h.log);
        return 1;
    }
    {
        char lock_path[IPC_PATH_MAX + 16];

        h.lock_fd = take_hub_lock(run_dir, lock_path, sizeof lock_path);
        if (h.lock_fd < 0) {
            int err = errno;

            if (err == EWOULDBLOCK)
                fprintf(stderr, "hub: another hub is already running (it holds %s); "
                                "not starting\n", lock_path);
            else
                fprintf(stderr, "hub: cannot lock %s: %s\n", lock_path, strerror(err));
            applog_write(&h.log, "HUB_FATAL", "op=lock path=%s errno=%d reason=%s", lock_path,
                         err, err == EWOULDBLOCK ? "another_hub_running" : "lock_failed");
            applog_close(&h.log);
            return 1;
        }
    }

    {
        /* The disk check looks at the filesystem holding the log. */
        char *slash;

        memcpy(h.log_dir, h.log.path, sizeof h.log_dir);
        slash = strrchr(h.log_dir, '/');
        if (!slash)
            snprintf(h.log_dir, sizeof h.log_dir, ".");
        else if (slash == h.log_dir)
            slash[1] = '\0';
        else
            *slash = '\0';
    }
    snprintf(h.calib_path, sizeof h.calib_path, "%s/calibration", h.log_dir);
    snprintf(h.status_path, sizeof h.status_path, "%s/status", run_dir);
    snprintf(h.status_tmp, sizeof h.status_tmp, "%s/status.tmp", run_dir);

    h.epfd = epoll_create1(EPOLL_CLOEXEC);
    if (h.epfd < 0 || setup_timer_and_signals(&h) < 0) {
        applog_write(&h.log, "HUB_FATAL", "op=setup errno=%d", errno);
        exit_code = 1;
        goto out;
    }
    for (int i = 0; i < HUB_NLINKS; i++) {
        struct hub_link *l = &h.links[i];

        if (listen_on(l, run_dir) < 0 ||
            epoll_add(h.epfd, l->listen_fd, TAG_LISTEN | (uint32_t)i) < 0) {
            fprintf(stderr, "hub: cannot listen on %s: %s\n", l->path, strerror(errno));
            applog_write(&h.log, "HUB_FATAL", "op=listen path=%s errno=%d", l->path, errno);
            exit_code = 1;
            goto out;
        }
    }

    heartbeat_init(&h.hb, "hub");
    start = mono_ns();
    next_summary = start + HUB_SUMMARY_S * NS_PER_S;
    next_health = start + h.health_s * NS_PER_S;
    applog_write(&h.log, "HUB_START",
                 "ver=%d pid=%ld run_dir=%s stale_ms=%lld mode=%s log_cap=%lld heartbeat=%s "
                 "health_s=%lld disk_warn_pct=%.1f thermal_warn_c=%.1f config=%s",
                 MSG_VERSION, (long)getpid(), run_dir, (long long)(HUB_STALE_NS / NS_PER_MS),
                 hub_mode_name(h.mode), (long long)h.log.cap, h.hb.fd >= 0 ? "on" : "off",
                 (long long)h.health_s, h.disk_warn_pct, h.thermal_warn_c, h.config_path);
    run_checks(&h, start, start, 0); /* a full disk or hot board shows up at boot */
    load_config(&h, "start");
    load_calibration(&h);
    h.posture_since_ns = start;

    while (!stop) {
        struct epoll_event evs[HUB_MAX_EVENTS];
        int n = epoll_wait(h.epfd, evs, HUB_MAX_EVENTS, -1);

        if (n < 0) {
            if (errno == EINTR)
                continue;
            applog_write(&h.log, "HUB_FATAL", "op=epoll_wait errno=%d", errno);
            exit_code = 1;
            break;
        }
        for (int k = 0; k < n; k++) {
            uint32_t tag = evs[k].data.u32;
            int i = (int)TAG_INDEX(tag);

            switch (TAG_KIND(tag)) {
            case TAG_LISTEN:
                accept_conn(&h, i);
                break;
            case TAG_CONN:
                read_conn(&h, i);
                break;
            case TAG_TIMER: {
                uint64_t expirations;

                if (read(h.tfd, &expirations, sizeof expirations) < 0 && errno != EAGAIN)
                    applog_write(&h.log, "HUB_ERROR", "op=timerfd_read errno=%d", errno);
                on_tick(&h, mono_ns(), start, &next_summary, &next_health);
                break;
            }
            case TAG_SIGNAL: {
                struct signalfd_siginfo si;

                if (read(h.sfd, &si, sizeof si) != (ssize_t)sizeof si)
                    break;
                if (si.ssi_signo == SIGHUP)
                    load_config(&h, "sighup");
                else if (si.ssi_signo == SIGUSR1)
                    h.calib_request = 1;
                else if (si.ssi_signo == SIGUSR2)
                    trace_toggle(&h);
                else
                    stop = 1;
                break;
            }
            default:
                break;
            }
        }
    }

    /* Log whatever is still queued (the supervisor sends SUP_STOP just
     * before stopping hub) before writing the last record. */
    for (int i = 0; i < HUB_NLINKS; i++)
        if (h.links[i].fd >= 0)
            read_conn(&h, i);
    trace_stop(&h, "hub_stop");
    applog_write(&h.log, "HUB_STOP", "reason=%s mode=%s mode_changes=%llu posture=%s "
                 "log_failures=%lu", exit_code ? "fatal" : "signal", hub_mode_name(h.mode),
                 (unsigned long long)h.mode_changes, posture_state_name(h.posture),
                 h.log.write_failures);
out:
    close_all(&h);
    applog_close(&h.log);
    return exit_code;
}
