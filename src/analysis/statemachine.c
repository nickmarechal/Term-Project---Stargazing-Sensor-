#include "analysis/statemachine.h"

#include <string.h>

/* How good a state is for someone deciding whether to go outside. Only GOOD
 * and MARGINAL can ever be "better" (see better()): getting to them is what
 * needs proof. Everything else, POOR and UNKNOWN included, happens at once. */
static int rank(enum dsm_state s)
{
    switch (s) {
    case DSM_STATE_GOOD:     return 3;
    case DSM_STATE_MARGINAL: return 2;
    case DSM_STATE_POOR:
    case DSM_STATE_UNKNOWN:  return 1;
    default:                 return 0;   /* BOOT, DAYLIGHT, TWILIGHT */
    }
}

static bool better(enum dsm_state to, enum dsm_state from)
{
    return (to == DSM_STATE_GOOD || to == DSM_STATE_MARGINAL) && rank(to) > rank(from);
}

/* The wait applies only to leaving a verdict about the sky. UNKNOWN means a
 * sensor is missing, and BOOT, DAYLIGHT and TWILIGHT aren't opinions at all. */
static bool needs_dwell(enum dsm_state s)
{
    return s == DSM_STATE_POOR || s == DSM_STATE_MARGINAL;
}

const char *sm_state_name(enum dsm_state s)
{
    switch (s) {
    case DSM_STATE_BOOT:     return "BOOT";
    case DSM_STATE_DAYLIGHT: return "DAYLIGHT";
    case DSM_STATE_TWILIGHT: return "TWILIGHT";
    case DSM_STATE_UNKNOWN:  return "UNKNOWN";
    case DSM_STATE_POOR:     return "POOR";
    case DSM_STATE_MARGINAL: return "MARGINAL";
    case DSM_STATE_GOOD:     return "GOOD";
    }
    return "?";
}

void sm_init(struct sm *m)
{
    memset(m, 0, sizeof *m);
    m->state = DSM_STATE_BOOT;
}

static void change(struct sm *m, enum dsm_state to, uint32_t rules, double confidence, uint64_t now,
                   enum dsm_state *from)
{
    if (from != NULL)
        *from = m->state;
    m->state = to;
    m->rules = rules;
    m->confidence = confidence;
    m->entered_ns = now;
    m->pending = 0;
    m->pending_count = 0;
    m->pending_rules = 0;
    m->pending_confidence = 0.0;
}

bool sm_step(struct sm *m, const struct verdict *v, uint64_t now_mono_ns, enum dsm_state *from)
{
    /* CLOCK_MONOTONIC only goes backward across a reboot: start over. */
    if (m->last_ns != 0 && now_mono_ns < m->last_ns)
        sm_init(m);
    if (m->last_ns == 0)
        m->entered_ns = now_mono_ns;    /* BOOT began with the first verdict */
    m->last_ns = now_mono_ns;
    m->synthetic = v->synthetic;

    /* Agrees with the current state: refresh its reasons; any streak is over. */
    if (v->state == m->state) {
        m->rules = v->rules;
        m->confidence = v->confidence;
        m->pending = 0;
        m->pending_count = 0;
        return false;
    }

    /* Worse, sideways, or a fact about the sun: at once. */
    if (!better(v->state, m->state)) {
        change(m, v->state, v->rules, v->confidence, now_mono_ns, from);
        return true;
    }

    /* Better: count the streak, heading for the worst state in it. */
    if (m->pending == 0 || rank(v->state) < rank(m->pending)) {
        m->pending = v->state;
        m->pending_rules = v->rules;
        m->pending_confidence = v->confidence;
    } else if (v->state == m->pending) {
        m->pending_rules = v->rules;
        m->pending_confidence = v->confidence;
    }
    m->pending_count++;

    bool waited = !needs_dwell(m->state) || now_mono_ns - m->entered_ns >= (uint64_t)SM_MIN_DWELL_S * 1000000000ull;
    if (m->pending_count >= SM_PROMOTE_COUNT && waited) {
        change(m, m->pending, m->pending_rules, m->pending_confidence, now_mono_ns, from);
        return true;
    }
    return false;
}
