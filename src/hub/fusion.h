/* Seam for the student-written fusion state machine (owner: Maeve).
 * Per CLAUDE.md section 1 the posture decision is written by the team, not
 * generated; this file only fixes where it plugs in and what it is given.
 *
 * hub calls fusion_step() once per second (the 1 Hz tick) with the latest
 * sensor values and the current tolerance settings, and logs the posture it
 * returns whenever it changes. The same fusion.c runs offline in
 * build/fusion_replay, so a rule can be tried on recordings first.
 *
 * What hub guarantees about the input:
 *  - imu_usable / cam_usable: the sensor is connected, its last message is
 *    at most 2 s old and it reported OK (camera: with a valid CVA). When a
 *    flag is 0 the matching values are stale or missing: don't use them.
 *  - pitch_deg is only meaningful when pitch_valid (the filter's own flag);
 *    cva_deg / cva_confidence only when cam_usable.
 *  - mode is hub's sensor mode (OK, DEGRADED(cam-only), DEGRADED(imu-only),
 *    NO_SENSORS) from the same flags.
 *  - params is the settings file as currently loaded; a value may be unset
 *    (check with posture_param_set()). It can change between two calls when
 *    the file is edited; params_version then differs from the last call.
 *  - Calls are 1 s apart (now_ns), except after hub restarts, when
 *    fusion_init() runs again first.
 *
 * Return POSTURE_UNKNOWN whenever no decision can be made (not calibrated,
 * settings missing, no usable sensor). Write a short reason into out->note
 * (it goes into the log with each change), e.g. "calibrating 3/10 s".
 */
#ifndef POSTURE_FUSION_H
#define POSTURE_FUSION_H

#include <stdint.h>

#include "hub_state.h"
#include "posture_params.h"

enum posture_state {
    POSTURE_UNKNOWN = 0, /* no decision (yet) */
    POSTURE_GOOD,
    POSTURE_SLOUCH,
    POSTURE_AWAY,
};

struct fusion_input {
    int64_t now_ns;          /* CLOCK_MONOTONIC of this tick */
    enum hub_mode mode;

    int imu_usable;
    int pitch_valid;
    float pitch_deg;

    int cam_usable;
    float cva_deg;
    float cva_confidence;    /* 0..1 */

    const struct posture_params *params;
    unsigned params_version; /* increments on every successful reload */
};

#define FUSION_NOTE_MAX 96

struct fusion_output {
    enum posture_state state;
    char note[FUSION_NOTE_MAX]; /* optional short reason, logged with changes */
};

/* Everything the fusion code remembers between ticks (baseline, timers,
 * current state, ...). Add fields as needed; hub only stores it. */
struct fusion_state {
    enum posture_state state;
    /* Your fields here. */
};

void fusion_init(struct fusion_state *s);
void fusion_step(struct fusion_state *s, const struct fusion_input *in, struct fusion_output *out);

static inline const char *posture_state_name(enum posture_state p)
{
    switch (p) {
    case POSTURE_UNKNOWN: return "UNKNOWN";
    case POSTURE_GOOD:    return "GOOD";
    case POSTURE_SLOUCH:  return "SLOUCH";
    case POSTURE_AWAY:    return "AWAY";
    }
    return "INVALID";
}

#endif
