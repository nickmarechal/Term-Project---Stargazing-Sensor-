#ifndef DSM_ANALYSIS_STATEMACHINE_H
#define DSM_ANALYSIS_STATEMACHINE_H

#include "analysis/verdict.h"

#include <stdbool.h>
#include <stdint.h>

/* Turns classify()'s moment-by-moment opinions into the state the device
 * reports. Pure: the caller passes every verdict and the time. Owner: Nick.
 *
 * Getting worse happens at once. Getting better (to MARGINAL or GOOD) needs
 * SM_PROMOTE_COUNT better verdicts in a row, and goes only as far as the
 * worst of them. Leaving POOR or MARGINAL for something better also needs
 * SM_MIN_DWELL_S in the current state. A false GOOD sends someone outside for
 * nothing; a late GOOD costs a few minutes. That asymmetry is the design.
 * DAYLIGHT and TWILIGHT follow the sun at once: they are facts, not opinions. */

#define SM_PROMOTE_COUNT 5      /* at fusiond's 30 s: 2.5 minutes */
#define SM_MIN_DWELL_S   600

struct sm {
    enum dsm_state state;
    uint32_t rules;          /* from the latest verdict that agreed with state */
    double confidence;       /* same */
    bool synthetic;          /* the latest verdict's inputs were */
    uint64_t entered_ns;     /* when state began (CLOCK_MONOTONIC) */
    uint64_t last_ns;        /* time of the last step; 0 before the first */
    enum dsm_state pending;  /* the state a streak of better verdicts is
                                heading to, or 0 if none */
    int pending_count;       /* how many in a row so far */
    uint32_t pending_rules;  /* reasons from the latest verdict naming pending,
                                so a mixed streak that ends in MARGINAL reports
                                MARGINAL's reasons, not GOOD's */
    double pending_confidence;
};

void sm_init(struct sm *m);

/* "GOOD", "UNKNOWN", and so on; "?" for a number that isn't a state. */
const char *sm_state_name(enum dsm_state s);

/* Feeds one verdict. True if the reported state changed; *from then says
 * what it was (from may be NULL). A time earlier than the last step means a
 * new boot, so the machine starts over from BOOT first. */
bool sm_step(struct sm *m, const struct verdict *v, uint64_t now_mono_ns, enum dsm_state *from);

#endif
