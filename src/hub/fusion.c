/* Student-written fusion state machine (owner: Maeve). See fusion.h for
 * what hub passes in and DESIGN.md "Posture tolerance settings" for the
 * settings. Empty until written: it never decides anything, so hub logs
 * POSTURE_UNKNOWN and nothing alerts. */
#include "fusion.h"

#include <stdio.h>
#include <string.h>

void fusion_init(struct fusion_state *s)
{
    memset(s, 0, sizeof *s);
    s->state = POSTURE_UNKNOWN;
}

void fusion_step(struct fusion_state *s, const struct fusion_input *in, struct fusion_output *out)
{
    (void)in;
    s->state = POSTURE_UNKNOWN;
    out->state = s->state;
    snprintf(out->note, sizeof out->note, "fusion not written yet");
}
