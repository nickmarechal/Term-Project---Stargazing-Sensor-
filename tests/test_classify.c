#include "check.h"
#include "suites.h"
#include "scenes.h"
#include "analysis/verdict.h"

#include <math.h>
#include <string.h>

#define S 1000000000ull
#define TINY 1e-9

static struct feat_value val(double x)
{
    struct feat_value v = { true, x, 60 };
    return v;
}

/* A clear, dark, moonless night with every sensor fresh and complete. */
static struct feat_snapshot clear_night(void)
{
    struct feat_snapshot f;
    memset(&f, 0, sizeof f);
    f.sky_rel = val(7.8);
    f.sky_sigma = val(0.01);
    f.d_t = val(22.0);
    f.d_t_corr = val(22.0);
    f.d_t_sigma = val(0.05);
    f.dew_margin = val(10.0);
    f.press_trend = val(5.0);
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++) {
        f.health[i].seen = true;
        f.health[i].completeness = 1.0;
    }
    return f;
}

static const struct ephem_pos DARK = { -40.0, -20.0, 0.1 };
static const struct site_baseline NO_BASELINE = { 0, 0.0 };

static struct verdict run(const struct feat_snapshot *f, const struct ephem_pos *sky,
                          const struct site_baseline *base, bool clock)
{
    struct verdict v;
    memset(&v, 0xAB, sizeof v);     /* classify must set every field */
    classify(f, sky, base, clock, &v);
    return v;
}

static void test_clear_dark_is_good(void)
{
    struct feat_snapshot f = clear_night();
    struct verdict v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_GOOD, "state %d", v.state);
    CHECK(v.rules == DSM_RULE_BASELINE_IMMATURE, "no baseline yet must be said: 0x%x", v.rules);
    CHECK(!v.synthetic, "synthetic %d", v.synthetic);
    f.synthetic = true;
    CHECK(run(&f, &DARK, &NO_BASELINE, true).synthetic, "SYNTHETIC in, SYNTHETIC out");
}

/* With a bad clock the sun's position is a guess: the clock comes first. */
static void test_clock_before_sun(void)
{
    struct feat_snapshot f = clear_night();
    struct ephem_pos noon = { 30.0, 10.0, 0.5 };
    struct verdict v = run(&f, &noon, &NO_BASELINE, false);
    CHECK(v.state == DSM_STATE_UNKNOWN && v.rules == DSM_RULE_CLOCK_UNSYNC && v.confidence == 0.0,
          "unsynced clock: state %d rules 0x%x conf %f", v.state, v.rules, v.confidence);
}

static void test_sun(void)
{
    struct feat_snapshot f = clear_night();
    struct ephem_pos sky = DARK;
    struct verdict v;

    sky.sun_alt_deg = 10.0;
    v = run(&f, &sky, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_DAYLIGHT && v.rules == DSM_RULE_SUN_UP && v.confidence == 1.0, "day: %d 0x%x",
          v.state, v.rules);
    sky.sun_alt_deg = -0.83;
    CHECK(run(&f, &sky, &NO_BASELINE, true).state == DSM_STATE_TWILIGHT, "-0.83 exactly is twilight");
    sky.sun_alt_deg = -10.0;
    v = run(&f, &sky, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_TWILIGHT && v.rules == DSM_RULE_TWILIGHT && v.confidence == 1.0, "dusk: %d 0x%x",
          v.state, v.rules);
    sky.sun_alt_deg = -18.0;
    CHECK(run(&f, &sky, &NO_BASELINE, true).state == DSM_STATE_GOOD, "-18 exactly is night");

    /* Day is day even with every sensor gone: it's a fact, not a reading. */
    struct feat_snapshot none;
    memset(&none, 0, sizeof none);
    sky.sun_alt_deg = 10.0;
    CHECK(run(&none, &sky, &NO_BASELINE, true).state == DSM_STATE_DAYLIGHT, "day without sensors");
}

/* Without the IR channel a dark overcast sky looks like a great night. Never guess. */
static void test_ir_missing_is_unknown(void)
{
    struct feat_snapshot f = clear_night();
    f.health[FEAT_SENSOR_CLOUD].stale = true;
    struct verdict v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_UNKNOWN && v.rules == DSM_RULE_SENSOR_MISSING && v.confidence == 0.0,
          "cloudd stale: %d 0x%x %f", v.state, v.rules, v.confidence);

    f = clear_night();
    f.health[FEAT_SENSOR_CLOUD].seen = false;
    CHECK(run(&f, &DARK, &NO_BASELINE, true).state == DSM_STATE_UNKNOWN, "cloudd never seen");

    f = clear_night();
    f.health[FEAT_SENSOR_CLOUD].completeness = 0.49;
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_UNKNOWN && v.rules == DSM_RULE_LOW_DATA, "49%% of the data: %d 0x%x", v.state, v.rules);
    f.health[FEAT_SENSOR_CLOUD].completeness = 0.5;
    CHECK(run(&f, &DARK, &NO_BASELINE, true).state == DSM_STATE_GOOD, "50%% is enough");

    f = clear_night();
    f.d_t_corr.ok = false;
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_UNKNOWN && v.rules == DSM_RULE_LOW_DATA, "no d_t value yet: %d 0x%x", v.state, v.rules);
}

static void test_cloud_thresholds(void)
{
    struct feat_snapshot f = clear_night();
    struct verdict v;

    f.d_t_corr = val(9.99);
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_POOR && (v.rules & DSM_RULE_OVERCAST), "9.99: %d 0x%x", v.state, v.rules);
    f.d_t_corr = val(10.0);
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_MARGINAL && (v.rules & DSM_RULE_BROKEN_CLOUD) && !(v.rules & DSM_RULE_OVERCAST),
          "10.0: %d 0x%x", v.state, v.rules);
    f.d_t_corr = val(17.99);
    CHECK(run(&f, &DARK, &NO_BASELINE, true).state == DSM_STATE_MARGINAL, "17.99 is broken cloud");
    f.d_t_corr = val(18.0);
    CHECK(run(&f, &DARK, &NO_BASELINE, true).state == DSM_STATE_GOOD, "18.0 is clear");

    /* A clear average can hide clouds passing: the spread catches them. */
    f = clear_night();
    f.d_t_sigma = val(1.51);
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_MARGINAL && (v.rules & DSM_RULE_BROKEN_CLOUD), "spread: %d 0x%x", v.state, v.rules);
    f.d_t_sigma = val(1.5);
    CHECK(run(&f, &DARK, &NO_BASELINE, true).state == DSM_STATE_GOOD, "1.5 exactly is steady");
    f.d_t_sigma = val(5.0);
    f.d_t_sigma.ok = false;     /* a big number, but not a real value yet */
    CHECK(run(&f, &DARK, &NO_BASELINE, true).state == DSM_STATE_GOOD, "no spread value yet doesn't fire");
}

/* d_t uses the corrected value. Today they are equal; the classifier must
 * still read the corrected one, so a fitted correction changes the verdict. */
static void test_uses_corrected_d_t(void)
{
    struct feat_snapshot f = clear_night();
    f.d_t = val(5.0);           /* raw says cloudy */
    f.d_t_corr = val(22.0);     /* a humidity correction says clear */
    CHECK(run(&f, &DARK, &NO_BASELINE, true).state == DSM_STATE_GOOD, "must use d_t_corr");
}

static void test_dew(void)
{
    struct feat_snapshot f = clear_night();
    struct verdict v;
    f.d_t = val(9.0);
    f.d_t_corr = val(9.0);
    f.dew_margin = val(0.5);
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_POOR && (v.rules & DSM_RULE_DEW) && (v.rules & DSM_RULE_OVERCAST),
          "dew and collapse: %d 0x%x", v.state, v.rules);
    f.dew_margin = val(1.0);
    CHECK(!(run(&f, &DARK, &NO_BASELINE, true).rules & DSM_RULE_DEW), "1.0 exactly is not dew");
    f.dew_margin = val(0.5);
    f.dew_margin.ok = false;
    CHECK(!(run(&f, &DARK, &NO_BASELINE, true).rules & DSM_RULE_DEW), "unknown dew margin doesn't fire");
    /* Humid but clear: no collapse, so no dew warning. */
    f = clear_night();
    f.dew_margin = val(0.5);
    CHECK(!(run(&f, &DARK, &NO_BASELINE, true).rules & DSM_RULE_DEW), "near dew point but clear");
}

static void test_sky_and_moon(void)
{
    struct feat_snapshot f = clear_night();
    struct ephem_pos sky = DARK;
    struct verdict v;

    f.sky_sigma = val(0.21);
    v = run(&f, &sky, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_MARGINAL && (v.rules & DSM_RULE_UNSTABLE_SKY), "unstable: %d 0x%x", v.state, v.rules);
    f.sky_sigma = val(0.2);
    CHECK(run(&f, &sky, &NO_BASELINE, true).state == DSM_STATE_GOOD, "0.2 exactly is stable");

    f = clear_night();
    sky.moon_alt_deg = 5.0;
    sky.moon_illum = 0.8;
    v = run(&f, &sky, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_MARGINAL && (v.rules & DSM_RULE_MOONLIGHT), "moon: %d 0x%x", v.state, v.rules);
    sky.moon_illum = 0.5;
    CHECK(run(&f, &sky, &NO_BASELINE, true).state == DSM_STATE_GOOD, "half lit is not enough");
    sky.moon_illum = 0.8;
    sky.moon_alt_deg = 0.0;
    CHECK(run(&f, &sky, &NO_BASELINE, true).state == DSM_STATE_GOOD, "moon on the horizon is down");

    /* Every rule that fires is reported: POOR because overcast, and the moon is up. */
    f.d_t_corr = val(5.0);
    sky.moon_alt_deg = 5.0;
    v = run(&f, &sky, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_POOR && (v.rules & DSM_RULE_OVERCAST) && (v.rules & DSM_RULE_MOONLIGHT),
          "all reasons: %d 0x%x", v.state, v.rules);
}

/* Brightness unknown: the IR still says clear, but GOOD can't be promised. */
static void test_sky_sensor_missing(void)
{
    struct feat_snapshot f = clear_night();
    f.health[FEAT_SENSOR_SKY].stale = true;
    struct verdict v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_MARGINAL && (v.rules & DSM_RULE_SENSOR_MISSING), "skyd stale: %d 0x%x", v.state,
          v.rules);
    f.d_t_corr = val(5.0);
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_POOR && (v.rules & DSM_RULE_SENSOR_MISSING), "still POOR when overcast: %d", v.state);
}

static void test_baseline(void)
{
    struct feat_snapshot f = clear_night();
    struct site_baseline base = { 14, 7.5 };    /* sky_rel 7.5 or more is the site's top band */
    struct verdict v = run(&f, &DARK, &base, true);
    CHECK(v.state == DSM_STATE_GOOD && v.rules == 0, "dark enough: %d 0x%x", v.state, v.rules);
    f.sky_rel = val(7.0);
    v = run(&f, &DARK, &base, true);
    CHECK(v.state == DSM_STATE_MARGINAL && v.rules == DSM_RULE_NOT_DARK_ENOUGH, "too bright: %d 0x%x", v.state,
          v.rules);
    /* No baseline never blocks POOR. */
    f = clear_night();
    f.d_t_corr = val(5.0);
    v = run(&f, &DARK, &NO_BASELINE, true);
    CHECK(v.state == DSM_STATE_POOR && v.rules == DSM_RULE_OVERCAST, "POOR without a baseline: %d 0x%x", v.state,
          v.rules);
}

/* The published formula: 0.4 completeness + 0.2 all fresh + 0.3 distance from
 * the nearest d_t threshold (degrees / 5, at most 1) + 0.1 baseline maturity
 * (nights / 14, at most 1). */
static void test_confidence(void)
{
    struct feat_snapshot f = clear_night();
    struct site_baseline base = { 14, 7.5 };
    f.d_t_corr = val(23.0);                         /* 5 degrees from 18: the full 0.3 */
    CHECK(fabs(run(&f, &DARK, &base, true).confidence - 1.0) < TINY, "everything perfect: %f",
          run(&f, &DARK, &base, true).confidence);
    CHECK(fabs(run(&f, &DARK, &NO_BASELINE, true).confidence - 0.9) < TINY, "no baseline: %f",
          run(&f, &DARK, &NO_BASELINE, true).confidence);
    f.d_t_corr = val(30.0);                         /* 12 degrees away: still at most the full 0.3 */
    CHECK(fabs(run(&f, &DARK, &base, true).confidence - 1.0) < TINY, "the score never goes over 1: %f",
          run(&f, &DARK, &base, true).confidence);

    f.d_t_corr = val(19.0);                         /* 1 degree from 18: 0.3 * 0.2 */
    f.health[FEAT_SENSOR_SKY].completeness = 0.8;   /* lowest used: 0.4 * 0.8 */
    base.nights = 7;                                /* 0.1 * 0.5 */
    double want = 0.4 * 0.8 + 0.2 + 0.3 * 0.2 + 0.1 * 0.5;
    double got = run(&f, &DARK, &base, true).confidence;
    CHECK(fabs(got - want) < TINY, "mixed: %f want %f", got, want);

    f.health[FEAT_SENSOR_ENV].stale = true;         /* not every sensor fresh */
    got = run(&f, &DARK, &base, true).confidence;
    CHECK(fabs(got - (want - 0.2)) < TINY, "a stale sensor costs 0.2: %f", got);
}

/* The rules on the synthetic scenes, end of each 2 h. Made-up data: this shows
 * the rules do what they say, not that they are right about real skies. */
struct feed {
    struct features *f;
};

static void push(const struct dsm_record *r, void *ctx)
{
    features_push(((struct feed *)ctx)->f, r);
}

/* The verdict at the end of a scene, after all of it went through the features. */
static struct verdict at_end_of(const char *name)
{
    struct feed feed = { features_new() };
    struct verdict v;
    memset(&v, 0, sizeof v);
    if (feed.f == NULL)
        return v;
    scene_build(name, push, &feed);
    struct feat_snapshot snap;
    features_get(feed.f, (1000 + SCENE_SECONDS) * S, &snap);   /* scenes start at monotonic 1000 s */
    features_free(feed.f);

    const struct ephem_site site = EPHEM_SITE_FORT_COLLINS;
    struct ephem_pos sky;
    long long start = strcmp(name, "moonrise") == 0 ? 1795831200ll : 1795078800ll;
    ephem_compute(&site, (uint64_t)(start + SCENE_SECONDS) * S, &sky);
    classify(&snap, &sky, &NO_BASELINE, true, &v);
    return v;
}

static void test_on_scenes(void)
{
    struct verdict v = at_end_of("clear-dark");
    CHECK(v.state == DSM_STATE_GOOD && v.synthetic, "clear-dark: %d 0x%x", v.state, v.rules);
    v = at_end_of("overcast-dark");
    CHECK(v.state == DSM_STATE_POOR && (v.rules & DSM_RULE_OVERCAST), "overcast-dark: %d 0x%x", v.state, v.rules);
    v = at_end_of("moonrise");
    CHECK(v.state == DSM_STATE_MARGINAL && (v.rules & DSM_RULE_MOONLIGHT), "moonrise: %d 0x%x", v.state, v.rules);
    v = at_end_of("passing-cloud");
    CHECK(v.state == DSM_STATE_MARGINAL && (v.rules & DSM_RULE_BROKEN_CLOUD), "passing-cloud: %d 0x%x", v.state,
          v.rules);
}

void test_classify(void)
{
    test_clear_dark_is_good();
    test_clock_before_sun();
    test_sun();
    test_ir_missing_is_unknown();
    test_cloud_thresholds();
    test_uses_corrected_d_t();
    test_dew();
    test_sky_and_moon();
    test_sky_sensor_missing();
    test_baseline();
    test_confidence();
    test_on_scenes();
}
