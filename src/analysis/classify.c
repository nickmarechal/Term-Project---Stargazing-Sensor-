#include "analysis/verdict.h"

#include <math.h>
#include <string.h>

/* The veto rules: one snapshot of the sky in, one verdict out, with every
 * rule that fired named in out->rules, so a verdict can always be explained.
 * Owner: Nick (written 2026-12-03; the plan had it as Liam's, see d3-plan.md).
 *
 * PLACEHOLDER THRESHOLDS. These come from general cloud-sensor practice, not
 * from our own nights. Real observations replace them; until then every
 * report that uses them says they are not fitted. */
#define SUN_DAY_DEG         (-0.83)   /* sun's upper edge on the horizon */
#define SUN_DARK_DEG        (-18.0)   /* astronomical darkness */
#define MIN_COMPLETENESS    0.5       /* of cloudd's expected samples */
#define DT_OVERCAST_C       10.0      /* d_t_corr below this: overcast */
#define DT_CLEAR_C          18.0      /* at or above this: clear */
#define DT_SPREAD_C         1.5       /* d_t_sigma above this: cloud passing */
#define DEW_MARGIN_C        1.0       /* air within this of its dew point */
#define SKY_SPREAD_MAG      0.2       /* sky_sigma above this: unstable */
#define MOON_LIT_FRACTION   0.5       /* more than half lit counts as moonlight */

/* Confidence: a score with a published formula, not a probability.
 * 0.4 completeness + 0.2 all sensors fresh + 0.3 distance from the nearest
 * d_t threshold + 0.1 baseline maturity. */
#define W_COMPLETE  0.4
#define W_FRESH     0.2
#define W_DISTANCE  0.3
#define W_BASELINE  0.1
#define DISTANCE_FULL_C  5.0          /* this far from a threshold counts as sure */
#define BASELINE_FULL_NIGHTS 14.0

static bool fresh(const struct feat_snapshot *f, int sensor)
{
    return f->health[sensor].seen && !f->health[sensor].stale;
}

static double at_most_1(double x)
{
    return x > 1.0 ? 1.0 : x;
}

static double confidence(const struct feat_snapshot *f, const struct site_baseline *base)
{
    double complete = f->health[FEAT_SENSOR_CLOUD].completeness;
    if (f->health[FEAT_SENSOR_SKY].completeness < complete)
        complete = f->health[FEAT_SENSOR_SKY].completeness;

    bool all_fresh = true;
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++)
        if (!fresh(f, i))
            all_fresh = false;

    double dt = f->d_t_corr.value;
    double distance = fmin(fabs(dt - DT_OVERCAST_C), fabs(dt - DT_CLEAR_C));

    return W_COMPLETE * complete + W_FRESH * (all_fresh ? 1.0 : 0.0)
           + W_DISTANCE * at_most_1(distance / DISTANCE_FULL_C)
           + W_BASELINE * at_most_1(base->nights / BASELINE_FULL_NIGHTS);
}

/* Worse wins: POOR over MARGINAL over GOOD. */
static enum dsm_state worst(enum dsm_state a, enum dsm_state b)
{
    if (a == DSM_STATE_POOR || b == DSM_STATE_POOR)
        return DSM_STATE_POOR;
    if (a == DSM_STATE_MARGINAL || b == DSM_STATE_MARGINAL)
        return DSM_STATE_MARGINAL;
    return DSM_STATE_GOOD;
}

static void decide(struct verdict *out, enum dsm_state state, uint32_t rules, double conf)
{
    out->state = state;
    out->rules = rules;
    out->confidence = conf;
}

void classify(const struct feat_snapshot *f, const struct ephem_pos *sky, const struct site_baseline *base,
              bool clock_synced, struct verdict *out)
{
    memset(out, 0, sizeof *out);
    out->synthetic = f->synthetic;

    /* 1. Without a synced clock the sun's position is a guess, so this comes
     * before the sun: a wrong clock must not say DAYLIGHT at midnight. */
    if (!clock_synced)
        return decide(out, DSM_STATE_UNKNOWN, DSM_RULE_CLOCK_UNSYNC, 0.0);

    /* 2-3. The sun: facts, not readings, so they need no sensor. */
    if (sky->sun_alt_deg > SUN_DAY_DEG)
        return decide(out, DSM_STATE_DAYLIGHT, DSM_RULE_SUN_UP, 1.0);
    if (sky->sun_alt_deg > SUN_DARK_DEG)
        return decide(out, DSM_STATE_TWILIGHT, DSM_RULE_TWILIGHT, 1.0);

    /* 4-5. No IR, no verdict: at a dark site an overcast sky reads darker
     * than a clear one, so brightness alone would say GOOD on the worst night. */
    if (!fresh(f, FEAT_SENSOR_CLOUD))
        return decide(out, DSM_STATE_UNKNOWN, DSM_RULE_SENSOR_MISSING, 0.0);
    if (f->health[FEAT_SENSOR_CLOUD].completeness < MIN_COMPLETENESS || !f->d_t_corr.ok)
        return decide(out, DSM_STATE_UNKNOWN, DSM_RULE_LOW_DATA, 0.0);

    /* 6-12. Every remaining rule is checked; the state is the worst that fired. */
    enum dsm_state state = DSM_STATE_GOOD;
    uint32_t rules = 0;
    double dt = f->d_t_corr.value;

    if (dt < DT_OVERCAST_C) {
        state = worst(state, DSM_STATE_POOR);
        rules |= DSM_RULE_OVERCAST;
    }
    if (f->dew_margin.ok && f->dew_margin.value < DEW_MARGIN_C && dt < DT_OVERCAST_C) {
        state = worst(state, DSM_STATE_POOR);   /* likely dew on our own window, not sky */
        rules |= DSM_RULE_DEW;
    }
    if ((dt >= DT_OVERCAST_C && dt < DT_CLEAR_C) || (f->d_t_sigma.ok && f->d_t_sigma.value > DT_SPREAD_C)) {
        state = worst(state, DSM_STATE_MARGINAL);
        rules |= DSM_RULE_BROKEN_CLOUD;
    }
    if (f->sky_sigma.ok && f->sky_sigma.value > SKY_SPREAD_MAG) {
        state = worst(state, DSM_STATE_MARGINAL);
        rules |= DSM_RULE_UNSTABLE_SKY;
    }
    if (sky->moon_alt_deg > 0.0 && sky->moon_illum > MOON_LIT_FRACTION) {
        state = worst(state, DSM_STATE_MARGINAL);
        rules |= DSM_RULE_MOONLIGHT;
    }
    /* Brightness unknown: the IR can still say POOR, but GOOD can't be promised. */
    if (!fresh(f, FEAT_SENSOR_SKY)) {
        state = worst(state, DSM_STATE_MARGINAL);
        rules |= DSM_RULE_SENSOR_MISSING;
    }

    /* Darkness against the site's own past nights. With no baseline yet, GOOD
     * is still allowed but says so (d3-plan.md, decide 2); it never blocks POOR. */
    if (state == DSM_STATE_GOOD) {
        if (base->nights == 0) {
            rules |= DSM_RULE_BASELINE_IMMATURE;
        } else if (!f->sky_rel.ok || f->sky_rel.value < base->good_sky_rel) {
            state = DSM_STATE_MARGINAL;
            rules |= DSM_RULE_NOT_DARK_ENOUGH;
        }
    }

    decide(out, state, rules, confidence(f, base));
}
