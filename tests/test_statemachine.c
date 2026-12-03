#include "check.h"
#include "suites.h"
#include "analysis/statemachine.h"

#define S 1000000000ull
#define TICK 30   /* seconds between verdicts, as fusiond runs */

static struct verdict v(enum dsm_state state, uint32_t rules, double confidence)
{
    struct verdict out = { state, rules, confidence, false };
    return out;
}

/* Feeds n identical verdicts TICK seconds apart starting at *t_s; returns how
 * many of them changed the state. */
static int feed(struct sm *m, uint64_t *t_s, int n, enum dsm_state state)
{
    int changes = 0;
    struct verdict in = v(state, 0, 0.8);
    for (int i = 0; i < n; i++) {
        if (sm_step(m, &in, *t_s * S, NULL))
            changes++;
        *t_s += TICK;
    }
    return changes;
}

static void test_starts_in_boot(void)
{
    struct sm m;
    sm_init(&m);
    CHECK(m.state == DSM_STATE_BOOT, "state %d", m.state);
    CHECK(m.pending == 0 && m.pending_count == 0, "nothing pending");
}

static void test_bad_news_is_immediate(void)
{
    struct sm m;
    enum dsm_state from = 0;
    sm_init(&m);
    struct verdict poor = v(DSM_STATE_POOR, DSM_RULE_OVERCAST, 0.9);
    CHECK(sm_step(&m, &poor, 100 * S, &from), "BOOT -> POOR must change at once");
    CHECK(m.state == DSM_STATE_POOR && from == DSM_STATE_BOOT, "state %d from %d", m.state, from);
    CHECK(m.rules == DSM_RULE_OVERCAST && m.confidence == 0.9, "rules 0x%x conf %f", m.rules, m.confidence);
    CHECK(m.entered_ns == 100 * S, "entered %llu", (unsigned long long)m.entered_ns);
}

static void test_good_news_needs_a_streak(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    CHECK(feed(&m, &t, SM_PROMOTE_COUNT - 1, DSM_STATE_GOOD) == 0 && m.state == DSM_STATE_BOOT,
          "4 GOODs are not enough: state %d", m.state);
    CHECK(m.pending == DSM_STATE_GOOD && m.pending_count == SM_PROMOTE_COUNT - 1,
          "pending %d x%d", m.pending, m.pending_count);
    enum dsm_state from = 0;
    struct verdict good = v(DSM_STATE_GOOD, 0, 0.8);
    CHECK(sm_step(&m, &good, t * S, &from) && m.state == DSM_STATE_GOOD && from == DSM_STATE_BOOT,
          "the 5th GOOD promotes: state %d", m.state);
    CHECK(m.pending == 0 && m.pending_count == 0, "nothing pending after a change");
}

static void test_good_to_worse_is_immediate(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    feed(&m, &t, SM_PROMOTE_COUNT, DSM_STATE_GOOD);
    CHECK(feed(&m, &t, 1, DSM_STATE_MARGINAL) == 1 && m.state == DSM_STATE_MARGINAL, "GOOD -> MARGINAL: %d",
          m.state);
    CHECK(feed(&m, &t, 1, DSM_STATE_POOR) == 1 && m.state == DSM_STATE_POOR, "MARGINAL -> POOR: %d", m.state);
}

/* Leaving POOR for better needs the streak AND 10 minutes in POOR. */
static void test_dwell_after_poor(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    feed(&m, &t, 1, DSM_STATE_POOR);                       /* POOR from 100 s */
    feed(&m, &t, SM_PROMOTE_COUNT + 2, DSM_STATE_GOOD);    /* 7 GOODs, up to 310 s */
    CHECK(m.state == DSM_STATE_POOR, "the streak alone isn't enough before 10 minutes: %d", m.state);
    CHECK(m.pending == DSM_STATE_GOOD, "but it is still pending: %d", m.pending);

    /* Keep sending GOOD until 10 minutes after entering POOR. */
    while (t < 100 + SM_MIN_DWELL_S) {
        CHECK(feed(&m, &t, 1, DSM_STATE_GOOD) == 0, "changed early at %llu s", (unsigned long long)t);
    }
    CHECK(feed(&m, &t, 1, DSM_STATE_GOOD) == 1 && m.state == DSM_STATE_GOOD, "at 10 minutes: %d", m.state);
}

/* Upgrade only as far as every check in the streak agrees. */
static void test_streak_goes_to_its_worst(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    feed(&m, &t, 1, DSM_STATE_UNKNOWN);
    feed(&m, &t, 2, DSM_STATE_GOOD);
    feed(&m, &t, 1, DSM_STATE_MARGINAL);
    CHECK(feed(&m, &t, 2, DSM_STATE_GOOD) == 1 && m.state == DSM_STATE_MARGINAL,
          "GOOD GOOD MARGINAL GOOD GOOD must give MARGINAL: %d", m.state);
}

/* A worse-or-equal verdict breaks the streak. */
/* After a mixed streak, the reasons reported are MARGINAL's, not GOOD's.
 * Two machines side by side must not share anything. */
static void test_mixed_streak_reports_marginal_reasons(void)
{
    struct sm a, b;
    sm_init(&a);
    sm_init(&b);
    struct verdict unknown = v(DSM_STATE_UNKNOWN, DSM_RULE_SENSOR_MISSING, 0.2);
    struct verdict good = v(DSM_STATE_GOOD, 0, 0.9);
    struct verdict moon = v(DSM_STATE_MARGINAL, DSM_RULE_MOONLIGHT, 0.6);
    struct verdict cloudy = v(DSM_STATE_MARGINAL, DSM_RULE_BROKEN_CLOUD, 0.5);
    uint64_t t = 100;
    sm_step(&a, &unknown, t * S, NULL);
    sm_step(&b, &unknown, t * S, NULL);
    t += TICK;
    sm_step(&a, &moon, t * S, NULL);
    sm_step(&b, &cloudy, t * S, NULL);    /* b's streak must not leak into a */
    for (int i = 0; i < SM_PROMOTE_COUNT - 1; i++) {
        t += TICK;
        sm_step(&a, &good, t * S, NULL);
    }
    CHECK(a.state == DSM_STATE_MARGINAL && a.rules == DSM_RULE_MOONLIGHT && a.confidence == 0.6,
          "a: state %d rules 0x%x conf %f", a.state, a.rules, a.confidence);
}

static void test_streak_resets(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    feed(&m, &t, 1, DSM_STATE_UNKNOWN);
    feed(&m, &t, SM_PROMOTE_COUNT - 1, DSM_STATE_GOOD);
    feed(&m, &t, 1, DSM_STATE_UNKNOWN);    /* same as current: streak over */
    CHECK(m.pending == 0 && m.pending_count == 0, "pending %d x%d", m.pending, m.pending_count);
    CHECK(feed(&m, &t, SM_PROMOTE_COUNT - 1, DSM_STATE_GOOD) == 0 && m.state == DSM_STATE_UNKNOWN,
          "the count starts over: %d", m.state);
    CHECK(feed(&m, &t, 1, DSM_STATE_GOOD) == 1 && m.state == DSM_STATE_GOOD, "then 5 in a row: %d", m.state);
}

/* UNKNOWN means a sensor is missing, not a verdict on the sky: a replugged
 * sensor recovers after the streak alone, without the 10-minute wait. */
static void test_unknown_recovers_without_dwell(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    feed(&m, &t, SM_PROMOTE_COUNT, DSM_STATE_GOOD);
    CHECK(feed(&m, &t, 1, DSM_STATE_UNKNOWN) == 1 && m.state == DSM_STATE_UNKNOWN, "unplug: %d", m.state);
    uint64_t unplugged = t - TICK;
    feed(&m, &t, SM_PROMOTE_COUNT, DSM_STATE_GOOD);
    CHECK(m.state == DSM_STATE_GOOD, "replug: GOOD after the streak: %d", m.state);
    CHECK(t - unplugged < SM_MIN_DWELL_S, "and well before 10 minutes (%llu s)",
          (unsigned long long)(t - unplugged));
}

static void test_unknown_and_poor_switch_at_once(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    feed(&m, &t, 1, DSM_STATE_POOR);
    CHECK(feed(&m, &t, 1, DSM_STATE_UNKNOWN) == 1 && m.state == DSM_STATE_UNKNOWN, "POOR -> UNKNOWN: %d", m.state);
    CHECK(feed(&m, &t, 1, DSM_STATE_POOR) == 1 && m.state == DSM_STATE_POOR, "UNKNOWN -> POOR: %d", m.state);
}

static void test_sun_is_a_fact(void)
{
    struct sm m;
    uint64_t t = 100;
    sm_init(&m);
    feed(&m, &t, SM_PROMOTE_COUNT, DSM_STATE_GOOD);
    CHECK(feed(&m, &t, 1, DSM_STATE_TWILIGHT) == 1 && m.state == DSM_STATE_TWILIGHT, "dawn: %d", m.state);
    CHECK(feed(&m, &t, 1, DSM_STATE_DAYLIGHT) == 1 && m.state == DSM_STATE_DAYLIGHT, "day: %d", m.state);
    CHECK(feed(&m, &t, 1, DSM_STATE_TWILIGHT) == 1 && m.state == DSM_STATE_TWILIGHT, "dusk: %d", m.state);
    /* Night starts with an opinion, so GOOD still needs the streak, but no wait. */
    CHECK(feed(&m, &t, SM_PROMOTE_COUNT - 1, DSM_STATE_GOOD) == 0, "dusk -> GOOD needs the streak");
    CHECK(feed(&m, &t, 1, DSM_STATE_GOOD) == 1 && m.state == DSM_STATE_GOOD, "then GOOD: %d", m.state);
    CHECK(feed(&m, &t, 1, DSM_STATE_POOR) == 1 && feed(&m, &t, 1, DSM_STATE_TWILIGHT) == 1,
          "twilight overrides POOR at once");
}

/* While a state holds, its rules and confidence track the verdicts that
 * agree with it, not the ones it's ignoring. */
static void test_rules_follow_agreeing_verdicts(void)
{
    struct sm m;
    sm_init(&m);
    struct verdict a = v(DSM_STATE_POOR, DSM_RULE_OVERCAST, 0.9);
    struct verdict b = v(DSM_STATE_POOR, DSM_RULE_OVERCAST | DSM_RULE_DEW, 0.7);
    struct verdict g = { DSM_STATE_GOOD, 0, 0.95, true };
    sm_step(&m, &a, 100 * S, NULL);
    CHECK(!sm_step(&m, &b, 130 * S, NULL), "same state is not a change");
    CHECK(m.rules == (DSM_RULE_OVERCAST | DSM_RULE_DEW) && m.confidence == 0.7, "updated: 0x%x %f", m.rules,
          m.confidence);
    sm_step(&m, &g, 160 * S, NULL);
    CHECK(m.state == DSM_STATE_POOR && m.rules == (DSM_RULE_OVERCAST | DSM_RULE_DEW) && m.confidence == 0.7,
          "a GOOD it is still waiting on must not change POOR's reasons: 0x%x %f", m.rules, m.confidence);
    CHECK(m.synthetic, "synthetic follows the latest verdict");
}

static void test_reboot_starts_over(void)
{
    struct sm m;
    uint64_t t = 100000;
    sm_init(&m);
    feed(&m, &t, SM_PROMOTE_COUNT, DSM_STATE_GOOD);
    CHECK(m.state == DSM_STATE_GOOD, "GOOD before: %d", m.state);
    enum dsm_state from = 0;
    struct verdict good = v(DSM_STATE_GOOD, 0, 0.8);
    /* The clock is lower: a new boot. One GOOD is not enough to say GOOD. */
    CHECK(!sm_step(&m, &good, 50 * S, &from) && m.state == DSM_STATE_BOOT, "after a reboot: %d", m.state);
    CHECK(m.pending == DSM_STATE_GOOD && m.pending_count == 1, "the streak starts at 1: %d x%d", m.pending,
          m.pending_count);
}

void test_statemachine(void)
{
    test_starts_in_boot();
    test_bad_news_is_immediate();
    test_good_news_needs_a_streak();
    test_good_to_worse_is_immediate();
    test_dwell_after_poor();
    test_streak_goes_to_its_worst();
    test_mixed_streak_reports_marginal_reasons();
    test_streak_resets();
    test_unknown_recovers_without_dwell();
    test_unknown_and_poor_switch_at_once();
    test_sun_is_a_fact();
    test_rules_follow_agreeing_verdicts();
    test_reboot_starts_over();
}
