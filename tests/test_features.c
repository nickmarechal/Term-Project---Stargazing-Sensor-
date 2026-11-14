#include "check.h"
#include "suites.h"
#include "analysis/features.h"

#include <math.h>
#include <stddef.h>

#define S 1000000000ull   /* nanoseconds in a second */
#define TINY 1e-6

static int near(double a, double b, double tol)
{
    return fabs(a - b) <= tol;
}

static struct dsm_record sample(uint16_t source, uint64_t t_ns, uint16_t flags,
                                int32_t a, int32_t b, int32_t c, int32_t d)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_SAMPLE, source);
    r.t_mono_ns = t_ns;
    r.flags = flags;
    r.v[0] = a;
    r.v[1] = b;
    r.v[2] = c;
    r.v[3] = d;
    return r;
}

/* n cloudd samples, 1 s apart, starting at start_s. d_t = die - sky. */
static void push_cloud(struct features *f, uint64_t start_s, int n, int32_t sky_mc, int32_t die_mc)
{
    for (int i = 0; i < n; i++) {
        struct dsm_record r = sample(DSM_SRC_CLOUDD, (start_s + (uint64_t)i) * S, DSM_FLAG_VALID,
                                     sky_mc, die_mc, 0, 0);
        features_push(f, &r);
    }
}

/* n skyd samples, 5 s apart. */
static void push_sky(struct features *f, uint64_t start_s, int n, int32_t ch0, int32_t gain,
                     int32_t atime_ms)
{
    for (int i = 0; i < n; i++) {
        struct dsm_record r = sample(DSM_SRC_SKYD, (start_s + 5 * (uint64_t)i) * S, DSM_FLAG_VALID,
                                     ch0, 0, gain, atime_ms);
        features_push(f, &r);
    }
}

/* n envd samples, 10 s apart. */
static void push_env(struct features *f, uint64_t start_s, int n, int32_t temp_mc, int32_t rh_milli,
                     int32_t pa)
{
    for (int i = 0; i < n; i++) {
        struct dsm_record r = sample(DSM_SRC_ENVD, (start_s + 10 * (uint64_t)i) * S, DSM_FLAG_VALID,
                                     temp_mc, rh_milli, pa, 0);
        features_push(f, &r);
    }
}

static void test_empty(void)
{
    struct features *f = features_new();
    CHECK(f != NULL, "features_new");
    struct feat_snapshot s;
    features_get(f, 3600 * S, &s);
    CHECK(!s.sky_rel.ok && !s.sky_sigma.ok && !s.d_t.ok && !s.d_t_corr.ok && !s.d_t_sigma.ok
          && !s.dew_margin.ok && !s.press_trend.ok, "no data must mean no values");
    CHECK(!s.synthetic && !s.d_t_corr_fitted, "synthetic %d fitted %d", s.synthetic, s.d_t_corr_fitted);
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++) {
        CHECK(!s.health[i].seen && s.health[i].stale, "sensor %d seen %d stale %d", i,
              s.health[i].seen, s.health[i].stale);
        CHECK(s.health[i].completeness == 0.0, "sensor %d completeness %f", i,
              s.health[i].completeness);
    }
    features_free(f);
    features_free(NULL);   /* NULL-safe, like free() */
}

/* A caller can pass everything it reads, so anything else must change nothing. */
static void test_ignores_everything_but_sensor_samples(void)
{
    struct features *f = features_new();
    struct dsm_record r;
    record_init(&r, DSM_KIND_START, DSM_SRC_CLOUDD);
    r.t_mono_ns = 600 * S;
    features_push(f, &r);
    record_init(&r, DSM_KIND_FAULT, DSM_SRC_CLOUDD);
    r.t_mono_ns = 601 * S;
    features_push(f, &r);
    r = sample(DSM_SRC_FUSIOND, 602 * S, DSM_FLAG_VALID, 1, 2, 3, 4);
    features_push(f, &r);
    r = sample(42, 603 * S, DSM_FLAG_VALID | DSM_FLAG_SYNTHETIC, 1, 2, 3, 4);
    features_push(f, &r);

    struct feat_snapshot s;
    features_get(f, 660 * S, &s);
    CHECK(!s.health[FEAT_SENSOR_CLOUD].seen, "a START or FAULT is not a sample");
    CHECK(s.health[FEAT_SENSOR_CLOUD].accepted == 0, "accepted %llu",
          (unsigned long long)s.health[FEAT_SENSOR_CLOUD].accepted);
    CHECK(!s.synthetic, "another source's SYNTHETIC record isn't an input");
    features_free(f);
}

static void test_d_t_over_a_finished_minute(void)
{
    struct features *f = features_new();
    push_cloud(f, 600, 60, 5000, 20000);   /* minute 10: sky 5 C, die 20 C */

    struct feat_snapshot s;
    features_get(f, 650 * S, &s);
    CHECK(!s.d_t.ok, "minute 10 is still in progress at 650 s");
    features_get(f, 660 * S, &s);
    CHECK(s.d_t.ok && near(s.d_t.value, 15.0, TINY), "d_t ok=%d %f", s.d_t.ok, s.d_t.value);
    CHECK(s.d_t.samples == 60, "samples %u", s.d_t.samples);
    CHECK(s.d_t_corr.ok && near(s.d_t_corr.value, 15.0, TINY), "not fitted, so equal to d_t: %f",
          s.d_t_corr.value);
    CHECK(!s.d_t_corr_fitted, "no fit exists yet and it must say so");
    features_get(f, 720 * S, &s);
    CHECK(!s.d_t.ok, "minute 11 had no samples, so there is no current value");
    features_free(f);
}

/* Sky warmer than the die is a real reading (a heater, a warm cover). */
static void test_d_t_can_be_negative(void)
{
    struct features *f = features_new();
    push_cloud(f, 600, 60, 25000, 20000);
    struct feat_snapshot s;
    features_get(f, 660 * S, &s);
    CHECK(s.d_t.ok && near(s.d_t.value, -5.0, TINY), "d_t %f", s.d_t.value);
    features_free(f);
}

static void test_half_a_minute_is_the_minimum(void)
{
    struct features *f = features_new();
    push_cloud(f, 600, 29, 5000, 20000);
    struct feat_snapshot s;
    features_get(f, 660 * S, &s);
    CHECK(!s.d_t.ok, "29 of 60 samples is too few");
    features_free(f);

    f = features_new();
    push_cloud(f, 600, 30, 5000, 20000);
    features_get(f, 660 * S, &s);
    CHECK(s.d_t.ok && s.d_t.samples == 30, "30 of 60 is enough: ok=%d n=%u", s.d_t.ok, s.d_t.samples);
    features_free(f);

    f = features_new();
    push_sky(f, 600, 5, 100, 25, 100);
    features_get(f, 660 * S, &s);
    CHECK(!s.sky_rel.ok, "5 of 12 sky samples is too few");
    features_free(f);

    f = features_new();
    push_sky(f, 600, 6, 100, 25, 100);
    features_get(f, 660 * S, &s);
    CHECK(s.sky_rel.ok, "6 of 12 sky samples is enough");
    features_free(f);
}

static double sky_rel_of(int32_t ch0, int32_t gain, int32_t atime_ms)
{
    struct features *f = features_new();
    push_sky(f, 600, 12, ch0, gain, atime_ms);
    struct feat_snapshot s;
    features_get(f, 660 * S, &s);
    CHECK(s.sky_rel.ok, "sky_rel not ok for ch0=%d", ch0);
    features_free(f);
    return s.sky_rel.value;
}

static void test_sky_brightness(void)
{
    double base = sky_rel_of(1000, 25, 100);

    /* 10x fewer counts is exactly 2.5 magnitudes darker, and larger = darker. */
    CHECK(near(sky_rel_of(100, 25, 100) - base, 2.5, TINY), "10x fewer: %f",
          sky_rel_of(100, 25, 100) - base);

    /* A gain or integration change must not look like the sky changing. */
    CHECK(near(sky_rel_of(4000, 100, 100), base, TINY), "4x gain, 4x counts: %f vs %f",
          sky_rel_of(4000, 100, 100), base);
    CHECK(near(sky_rel_of(6000, 25, 600), base, TINY), "6x time, 6x counts: %f vs %f",
          sky_rel_of(6000, 25, 600), base);
}

static void test_bad_samples_are_counted_not_used(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;

    /* A cloudd sample without VALID (the MLX error bit). */
    for (int i = 0; i < 60; i++) {
        struct dsm_record r = sample(DSM_SRC_CLOUDD, (600 + (uint64_t)i) * S, 0, 99000, -99000, 0, 0);
        features_push(f, &r);
    }
    /* A saturated sky sample has no VALID; 0 counts has no logarithm. */
    for (int i = 0; i < 12; i++) {
        struct dsm_record r = sample(DSM_SRC_SKYD, (600 + 5 * (uint64_t)i) * S, 0, 65535, 0, 25, 100);
        features_push(f, &r);
    }
    push_sky(f, 660, 12, 0, 25, 100);
    push_sky(f, 720, 12, 100, 0, 100);    /* gain 0 would divide by 0 */
    push_sky(f, 780, 12, 100, 25, 0);     /* atime 0 likewise */
    /* 0 %RH has no dew point, and must not turn into a NaN. */
    push_env(f, 600, 6, 20000, 0, 84000);

    features_get(f, 660 * S, &s);
    CHECK(!s.d_t.ok, "invalid samples must not produce d_t");
    CHECK(!s.sky_rel.ok, "invalid samples must not produce sky_rel");
    CHECK(!s.dew_margin.ok, "0 %%RH must not produce dew_margin");
    features_get(f, 840 * S, &s);
    CHECK(!s.sky_rel.ok, "unusable sky samples must not produce sky_rel");
    CHECK(s.health[FEAT_SENSOR_CLOUD].seen, "seen, even with nothing usable");
    CHECK(s.health[FEAT_SENSOR_CLOUD].rejected == 60 && s.health[FEAT_SENSOR_CLOUD].accepted == 0,
          "cloud rejected %llu accepted %llu",
          (unsigned long long)s.health[FEAT_SENSOR_CLOUD].rejected,
          (unsigned long long)s.health[FEAT_SENSOR_CLOUD].accepted);
    CHECK(s.health[FEAT_SENSOR_SKY].rejected == 48 && s.health[FEAT_SENSOR_SKY].accepted == 0,
          "sky rejected %llu accepted %llu",
          (unsigned long long)s.health[FEAT_SENSOR_SKY].rejected,
          (unsigned long long)s.health[FEAT_SENSOR_SKY].accepted);
    CHECK(s.health[FEAT_SENSOR_ENV].rejected == 6, "env rejected %llu",
          (unsigned long long)s.health[FEAT_SENSOR_ENV].rejected);
    CHECK(s.health[FEAT_SENSOR_CLOUD].stale, "a bad sample must not count as fresh data");
    features_free(f);
}

/* One bad sample inside a good minute must not change the value. */
static void test_bad_sample_mixed_with_good(void)
{
    struct features *f = features_new();
    push_cloud(f, 600, 30, 5000, 20000);
    struct dsm_record r = sample(DSM_SRC_CLOUDD, 630 * S, 0, 99000, -99000, 0, 0);
    features_push(f, &r);
    struct feat_snapshot s;
    features_get(f, 660 * S, &s);
    CHECK(s.d_t.ok && near(s.d_t.value, 15.0, TINY) && s.d_t.samples == 30, "d_t %f n=%u",
          s.d_t.value, s.d_t.samples);
    features_free(f);
}

static void test_sigma(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;

    /* d_t alternates 10 and 14 for 30 minutes: mean 12, every deviation 2,
     * so the sample standard deviation is sqrt(30 * 4 / 29). */
    for (int m = 0; m < 30; m++)
        push_cloud(f, 600 + 60 * (uint64_t)m, 60, m % 2 ? 6000 : 10000, 20000);
    features_get(f, (600 + 30 * 60) * S, &s);
    CHECK(s.d_t_sigma.ok && near(s.d_t_sigma.value, sqrt(120.0 / 29.0), TINY), "d_t_sigma ok=%d %f",
          s.d_t_sigma.ok, s.d_t_sigma.value);
    CHECK(s.d_t_sigma.samples == 30 * 60, "samples %u", s.d_t_sigma.samples);
    features_free(f);

    /* A steady sky has no spread. */
    f = features_new();
    for (int m = 0; m < 30; m++)
        push_sky(f, 600 + 60 * (uint64_t)m, 12, 100, 25, 100);
    features_get(f, (600 + 30 * 60) * S, &s);
    CHECK(s.sky_sigma.ok && near(s.sky_sigma.value, 0.0, TINY), "sky_sigma %f", s.sky_sigma.value);
    features_free(f);

    /* Too few minutes: 9 isn't enough to call it a spread, 10 is. */
    f = features_new();
    for (int m = 0; m < 9; m++)
        push_cloud(f, 600 + 60 * (uint64_t)m, 60, 5000, 20000);
    features_get(f, (600 + 9 * 60) * S, &s);
    CHECK(!s.d_t_sigma.ok, "9 minutes is too few");
    push_cloud(f, 600 + 9 * 60, 60, 5000, 20000);
    features_get(f, (600 + 10 * 60) * S, &s);
    CHECK(s.d_t_sigma.ok, "10 minutes is enough");
    features_free(f);

    /* Only the last 30 minutes count: a wild minute 31 back is gone. */
    f = features_new();
    push_cloud(f, 600, 60, -40000, 20000);
    for (int m = 1; m <= 30; m++)
        push_cloud(f, 600 + 60 * (uint64_t)m, 60, 5000, 20000);
    features_get(f, (600 + 31 * 60) * S, &s);
    CHECK(s.d_t_sigma.ok && near(s.d_t_sigma.value, 0.0, TINY), "old minute leaked in: %f",
          s.d_t_sigma.value);
    features_free(f);
}

static void test_dew_margin(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;

    /* Saturated air: the dew point is the air temperature. */
    for (int m = 0; m < 5; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, 15000, 100000, 84000);
    features_get(f, (600 + 5 * 60) * S, &s);
    CHECK(s.dew_margin.ok && near(s.dew_margin.value, 0.0, 0.001), "100%% RH: %f", s.dew_margin.value);
    CHECK(s.dew_margin.samples == 30, "samples %u", s.dew_margin.samples);
    features_free(f);

    /* Standard table value: 20 C at 50 %RH has a dew point of about 9.3 C. */
    f = features_new();
    for (int m = 0; m < 5; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, 20000, 50000, 84000);
    features_get(f, (600 + 5 * 60) * S, &s);
    CHECK(s.dew_margin.ok && near(s.dew_margin.value, 10.7, 0.1), "20 C 50%% RH: %f", s.dew_margin.value);
    features_free(f);

    /* Below freezing works too: -5 C at 80 %RH has a dew point of about -7.9 C. */
    f = features_new();
    for (int m = 0; m < 5; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, -5000, 80000, 84000);
    features_get(f, (600 + 5 * 60) * S, &s);
    CHECK(s.dew_margin.ok && near(s.dew_margin.value, 2.9, 0.2), "-5 C 80%% RH: %f", s.dew_margin.value);
    features_free(f);

    /* An impossible temperature would make a NaN. It must be rejected, because
     * a NaN compares false to everything and could slip past every veto rule. */
    f = features_new();
    for (int m = 0; m < 5; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, -243120, 50000, 84000);
    features_get(f, (600 + 5 * 60) * S, &s);
    CHECK(!s.dew_margin.ok, "impossible temperature: ok=%d %f", s.dew_margin.ok, s.dew_margin.value);
    CHECK(s.health[FEAT_SENSOR_ENV].rejected == 30, "rejected %llu",
          (unsigned long long)s.health[FEAT_SENSOR_ENV].rejected);
    features_free(f);

    /* 2 of 5 minutes isn't enough; 3 is. */
    f = features_new();
    for (int m = 0; m < 2; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, 20000, 50000, 84000);
    features_get(f, (600 + 5 * 60) * S, &s);
    CHECK(!s.dew_margin.ok, "2 of 5 minutes is too few");
    features_free(f);

    f = features_new();
    for (int m = 0; m < 3; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, 20000, 50000, 84000);
    features_get(f, (600 + 5 * 60) * S, &s);
    CHECK(s.dew_margin.ok, "3 of 5 minutes is enough");
    features_free(f);
}

/* Pressure in one minute, as a straight line through time. */
static int32_t line_pa(int minute, double pa_per_hour)
{
    return (int32_t)lround(84000.0 + pa_per_hour * minute / 60.0);
}

static void test_pressure_trend(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;

    for (int m = 0; m < 120; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, 20000, 50000, line_pa(m, 100.0));
    features_get(f, (600 + 120 * 60) * S, &s);
    CHECK(s.press_trend.ok && near(s.press_trend.value, 100.0, 1.0), "rising: %f", s.press_trend.value);
    features_free(f);

    f = features_new();
    for (int m = 0; m < 120; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, 20000, 50000, line_pa(m, -250.0));
    features_get(f, (600 + 120 * 60) * S, &s);
    CHECK(s.press_trend.ok && near(s.press_trend.value, -250.0, 1.0), "falling: %f", s.press_trend.value);
    features_free(f);

    /* Under an hour isn't a trend. */
    f = features_new();
    for (int m = 0; m < 59; m++)
        push_env(f, 600 + 60 * (uint64_t)m, 6, 20000, 50000, 84000);
    features_get(f, (600 + 59 * 60) * S, &s);
    CHECK(!s.press_trend.ok, "59 minutes is too few");
    push_env(f, 600 + 59 * 60, 6, 20000, 50000, 84000);
    features_get(f, (600 + 60 * 60) * S, &s);
    CHECK(s.press_trend.ok && near(s.press_trend.value, 0.0, TINY), "steady: ok=%d %f",
          s.press_trend.ok, s.press_trend.value);
    features_free(f);

    /* Gaps must not fool it: it fits against real time, not minute count. */
    f = features_new();
    for (int m = 0; m < 180; m++)
        if (m < 40 || m >= 140)    /* 100 minutes missing in the middle */
            push_env(f, 600 + 60 * (uint64_t)m, 6, 20000, 50000, line_pa(m, 100.0));
    features_get(f, (600 + 180 * 60) * S, &s);
    CHECK(s.press_trend.ok && near(s.press_trend.value, 100.0, 1.0), "with a gap: %f", s.press_trend.value);
    features_free(f);
}

static void test_stale(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;
    push_cloud(f, 100, 1, 5000, 20000);
    push_sky(f, 100, 1, 100, 25, 100);
    push_env(f, 100, 1, 20000, 50000, 84000);

    features_get(f, 103 * S, &s);
    CHECK(!s.health[FEAT_SENSOR_CLOUD].stale, "cloud at exactly 3 periods");
    features_get(f, 103 * S + 1, &s);
    CHECK(s.health[FEAT_SENSOR_CLOUD].stale, "cloud just past 3 periods (1 s each)");
    CHECK(!s.health[FEAT_SENSOR_SKY].stale, "sky has longer");

    features_get(f, 115 * S, &s);
    CHECK(!s.health[FEAT_SENSOR_SKY].stale, "sky at exactly 3 periods");
    features_get(f, 115 * S + 1, &s);
    CHECK(s.health[FEAT_SENSOR_SKY].stale, "sky just past 3 periods (5 s each)");
    CHECK(!s.health[FEAT_SENSOR_ENV].stale, "env has longer");

    features_get(f, 130 * S, &s);
    CHECK(!s.health[FEAT_SENSOR_ENV].stale, "env at exactly 3 periods");
    features_get(f, 130 * S + 1, &s);
    CHECK(s.health[FEAT_SENSOR_ENV].stale, "env just past 3 periods (10 s each)");

    /* An invalid sample proves the program runs, not that the reading is good. */
    struct dsm_record r = sample(DSM_SRC_CLOUDD, 200 * S, 0, 0, 0, 0, 0);
    features_push(f, &r);
    features_get(f, 200 * S, &s);
    CHECK(s.health[FEAT_SENSOR_CLOUD].stale, "an invalid sample must not refresh it");
    features_free(f);
}

static void test_completeness(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;

    for (int m = 0; m < 30; m++)
        push_cloud(f, 600 + 60 * (uint64_t)m, 60, 5000, 20000);
    features_get(f, (600 + 30 * 60) * S, &s);
    CHECK(near(s.health[FEAT_SENSOR_CLOUD].completeness, 1.0, TINY), "full: %f",
          s.health[FEAT_SENSOR_CLOUD].completeness);
    features_free(f);

    /* Half the time: the fraction, even though the minutes in use are all full. */
    f = features_new();
    for (int m = 0; m < 15; m++)
        push_cloud(f, 600 + 60 * (uint64_t)m, 60, 5000, 20000);
    features_get(f, (600 + 30 * 60) * S, &s);
    CHECK(near(s.health[FEAT_SENSOR_CLOUD].completeness, 0.5, TINY), "half: %f",
          s.health[FEAT_SENSOR_CLOUD].completeness);
    features_free(f);

    /* Timing jitter can squeeze in extra samples; it is a fraction, never over 1. */
    f = features_new();
    for (int m = 0; m < 30; m++)
        for (int i = 0; i < 90; i++) {
            struct dsm_record r = sample(DSM_SRC_CLOUDD, (600 + 60 * (uint64_t)m) * S + (uint64_t)i * (S / 2),
                                         DSM_FLAG_VALID, 5000, 20000, 0, 0);
            features_push(f, &r);
        }
    features_get(f, (600 + 30 * 60) * S, &s);
    CHECK(near(s.health[FEAT_SENSOR_CLOUD].completeness, 1.0, TINY), "over-full: %f",
          s.health[FEAT_SENSOR_CLOUD].completeness);
    features_free(f);

    /* Bad samples are not data. */
    f = features_new();
    for (int m = 0; m < 30; m++)
        for (int i = 0; i < 60; i++) {
            struct dsm_record r = sample(DSM_SRC_CLOUDD, (600 + 60 * (uint64_t)m + (uint64_t)i) * S, 0, 0, 0, 0, 0);
            features_push(f, &r);
        }
    features_get(f, (600 + 30 * 60) * S, &s);
    CHECK(s.health[FEAT_SENSOR_CLOUD].completeness == 0.0, "invalid only: %f",
          s.health[FEAT_SENSOR_CLOUD].completeness);
    features_free(f);
}

static void test_synthetic_is_carried(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;
    push_cloud(f, 600, 60, 5000, 20000);
    features_get(f, 660 * S, &s);
    CHECK(!s.synthetic, "live data is not synthetic");

    struct dsm_record r = sample(DSM_SRC_ENVD, 660 * S, DSM_FLAG_VALID | DSM_FLAG_SYNTHETIC, 20000, 50000, 84000, 0);
    features_push(f, &r);
    features_get(f, 661 * S, &s);
    CHECK(s.synthetic, "one synthetic sample anywhere must mark the snapshot, even mid-minute");

    /* It lasts as long as that minute can affect any value, then clears. */
    features_get(f, (660 + 180 * 60) * S, &s);
    CHECK(s.synthetic, "still inside the 3-hour window");
    features_get(f, (660 + 181 * 60) * S, &s);
    CHECK(!s.synthetic, "out of every window now");
    features_free(f);

    /* Rejected or not, it was still an input. */
    f = features_new();
    r = sample(DSM_SRC_CLOUDD, 600 * S, DSM_FLAG_SYNTHETIC, 0, 0, 0, 0);
    features_push(f, &r);
    features_get(f, 660 * S, &s);
    CHECK(s.synthetic, "a rejected synthetic sample still counts");
    features_free(f);
}

static void test_reboot_starts_over(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;

    push_cloud(f, 100000, 60, 5000, 20000);
    /* The clock restarted: this record's time is lower than the last one. */
    push_cloud(f, 60, 60, 15000, 20000);

    features_get(f, 120 * S, &s);
    CHECK(s.d_t.ok && near(s.d_t.value, 5.0, TINY) && s.d_t.samples == 60, "new boot only: %f n=%u",
          s.d_t.value, s.d_t.samples);
    CHECK(!s.health[FEAT_SENSOR_CLOUD].stale, "fresh after the reboot");
    CHECK(s.health[FEAT_SENSOR_CLOUD].accepted == 120, "counts carry on: %llu",
          (unsigned long long)s.health[FEAT_SENSOR_CLOUD].accepted);
    features_free(f);

    /* A sensor from before the reboot that hasn't spoken yet can't look fresh. */
    f = features_new();
    push_sky(f, 100000, 12, 100, 25, 100);
    push_cloud(f, 100000, 60, 5000, 20000);
    push_cloud(f, 60, 60, 5000, 20000);
    features_get(f, 120 * S, &s);
    CHECK(s.health[FEAT_SENSOR_SKY].stale, "sky's last sample is from before the reboot");
    CHECK(!s.sky_rel.ok, "sky's old minutes must not appear as current");
    features_free(f);
}

/* A short first boot, then a reboot that lands on the same minute numbers. The
 * old minutes must not merge into the new ones or stand in for them. */
static void test_reboot_onto_the_same_minutes(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;

    for (int m = 0; m < 30; m++)
        push_cloud(f, 6000 + 60 * (uint64_t)m, 60, 5000, 20000);   /* d_t 15 */

    /* New boot, at the minute numbers the old boot used. */
    push_cloud(f, 6060, 60, 15000, 20000);                         /* d_t 5 */
    features_get(f, 6120 * S, &s);
    CHECK(s.d_t.ok && near(s.d_t.value, 5.0, TINY) && s.d_t.samples == 60, "merged with the old boot: %f n=%u",
          s.d_t.value, s.d_t.samples);

    /* A later minute the new boot hasn't reached in data must not show old values. */
    features_get(f, 6300 * S, &s);
    CHECK(!s.d_t.ok, "minute 104 belongs to the old boot: ok=%d %f", s.d_t.ok, s.d_t.value);
    features_free(f);

    /* The first record after the reboot is unusable, and the old last-good time
     * is still ahead of the new clock: it must not count as fresh once passed. */
    f = features_new();
    push_cloud(f, 100, 1, 5000, 20000);
    struct dsm_record r = sample(DSM_SRC_CLOUDD, 50 * S, 0, 0, 0, 0, 0);
    features_push(f, &r);
    features_get(f, 101 * S, &s);
    CHECK(s.health[FEAT_SENSOR_CLOUD].stale, "nothing good has arrived since the reboot");
    features_free(f);
}

/* Records from different sensors can arrive slightly out of order. That is
 * normal, and must not look like a reboot. */
static void test_interleaving_is_not_a_reboot(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;
    push_cloud(f, 600, 60, 5000, 20000);        /* cloud is up to 659 s */
    push_sky(f, 600, 12, 100, 25, 100);         /* sky then starts back at 600 s */
    push_env(f, 600, 6, 20000, 50000, 84000);
    features_get(f, 660 * S, &s);
    CHECK(s.d_t.ok && s.d_t.samples == 60, "cloud must survive: ok=%d n=%u", s.d_t.ok, s.d_t.samples);
    CHECK(s.sky_rel.ok && s.sky_rel.samples == 12, "sky: ok=%d n=%u", s.sky_rel.ok, s.sky_rel.samples);
    features_free(f);
}

/* Far more minutes than the window holds, from far into a long uptime: the
 * ring wraps, and only recent minutes count. Under asan this also proves it
 * stays inside its memory. */
static void test_long_run_wraps(void)
{
    struct features *f = features_new();
    struct feat_snapshot s;
    uint64_t start = 30ull * 86400;    /* 30 days of uptime */

    for (int m = 0; m < 1000; m++) {
        /* Pressure rises until minute 800, then falls. Only the fall is in the window. */
        int32_t pa = m < 800 ? line_pa(m, 100.0) : line_pa(800, 100.0) - (m - 800) * 2;
        int32_t sky_mc = m < 900 ? 19000 : 5000;
        push_env(f, start + 60 * (uint64_t)m, 6, 20000, 50000, pa);
        push_cloud(f, start + 60 * (uint64_t)m, 60, sky_mc, 20000);
    }
    features_get(f, (start + 1000 * 60) * S, &s);
    CHECK(s.press_trend.ok && near(s.press_trend.value, -120.0, 1.0), "only the last 3 h: %f", s.press_trend.value);
    CHECK(s.d_t.ok && near(s.d_t.value, 15.0, TINY), "d_t %f", s.d_t.value);
    CHECK(s.d_t_sigma.ok && near(s.d_t_sigma.value, 0.0, TINY), "sigma: minute 900 is 100 minutes ago: %f",
          s.d_t_sigma.value);
    CHECK(s.press_trend.samples == 180 * 6, "samples %u", s.press_trend.samples);
    features_free(f);
}

void test_features(void)
{
    test_empty();
    test_ignores_everything_but_sensor_samples();
    test_d_t_over_a_finished_minute();
    test_d_t_can_be_negative();
    test_half_a_minute_is_the_minimum();
    test_sky_brightness();
    test_bad_samples_are_counted_not_used();
    test_bad_sample_mixed_with_good();
    test_sigma();
    test_dew_margin();
    test_pressure_trend();
    test_stale();
    test_completeness();
    test_synthetic_is_carried();
    test_reboot_starts_over();
    test_reboot_onto_the_same_minutes();
    test_interleaving_is_not_a_reboot();
    test_long_run_wraps();
}
