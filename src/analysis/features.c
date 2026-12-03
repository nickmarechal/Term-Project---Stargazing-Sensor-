#include "analysis/features.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Each sensor keeps one summary per minute in a fixed ring, not every sample.
 * Thirty minutes of cloudd alone would be 1800 samples, and these slow sky
 * values gain nothing from them, so memory stays the same over any uptime. */

#define NS_PER_S    1000000000ull
#define NS_PER_MIN  (60ull * NS_PER_S)

/* 180 finished minutes for the pressure trend, plus the one in progress. */
#define RING_MINUTES (FEAT_WIN_PRESS_S / 60 + 1)

#define NO_MINUTE UINT64_MAX

/* Fewest usable minutes for a value to mean anything. */
#define MIN_MINUTES_DEW    3    /* of 5 */
#define MIN_MINUTES_SIGMA  10   /* of 30 */
#define MIN_MINUTES_PRESS  60   /* of 180: under an hour isn't a trend */

#define STALE_PERIODS 3

/* Magnus formula for the dew point (Sonntag's constants). */
#define MAGNUS_A 17.62
#define MAGNUS_B 243.12

/* Sample periods; these must match the sensor_ops table in sensors/chips.c,
 * which can't be included here because it only builds on Linux. */
static const int period_ms[FEAT_SENSOR_COUNT] = {
    [FEAT_SENSOR_SKY]   = 5000,
    [FEAT_SENSOR_CLOUD] = 1000,
    [FEAT_SENSOR_ENV]   = 10000,
};

/* One minute of one sensor. What a and b hold depends on the sensor:
 * sky: a = sky_rel. cloud: a = d_t. env: a = dew margin, b = pressure. */
struct minute {
    uint64_t tag;      /* which minute this is, or NO_MINUTE */
    uint32_t n;        /* usable samples */
    bool synthetic;    /* any SAMPLE this minute was SYNTHETIC, usable or not */
    double a, b;       /* sums over the n samples */
};

enum field { FIELD_A, FIELD_B };

struct sensor {
    bool seen;
    uint64_t last_ns;        /* time of the last SAMPLE, usable or not */
    bool has_valid;
    uint64_t last_valid_ns;
    uint64_t accepted, rejected;
    struct minute ring[RING_MINUTES];
};

struct features {
    struct sensor sensors[FEAT_SENSOR_COUNT];
};

int features_period_ms(enum feat_sensor s)
{
    return s >= 0 && s < FEAT_SENSOR_COUNT ? period_ms[s] : 0;
}

static void clear_ring(struct sensor *st)
{
    for (size_t i = 0; i < RING_MINUTES; i++)
        st->ring[i].tag = NO_MINUTE;
}

struct features *features_new(void)
{
    struct features *f = calloc(1, sizeof *f);
    if (f == NULL)
        return NULL;
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++)
        clear_ring(&f->sensors[i]);
    return f;
}

void features_free(struct features *f)
{
    free(f);
}

static double dew_margin_c(double temp_c, double rh_pct)
{
    double g = log(rh_pct / 100.0) + MAGNUS_A * temp_c / (MAGNUS_B + temp_c);
    return temp_c - MAGNUS_B * g / (MAGNUS_A - g);
}

/* Turns a VALID sample's payload into the numbers we keep. False if the math
 * can't use it. Anything that would make a NaN stops here: a NaN compares false
 * to everything, so it could slip past every veto rule in the classifier. */
static bool usable_values(int sensor, const struct dsm_record *r, double *a, double *b)
{
    *b = 0.0;
    switch (sensor) {
    case FEAT_SENSOR_SKY:
        /* Counts per unit of gain and time, so a settings change doesn't look
         * like the sky changing. -2.5 log10 is the magnitude scale. */
        if (r->v[0] <= 0 || r->v[2] <= 0 || r->v[3] <= 0)
            return false;
        *a = -2.5 * log10((double)r->v[0] / ((double)r->v[2] * (double)r->v[3]));
        break;
    case FEAT_SENSOR_CLOUD:
        *a = ((double)r->v[1] - (double)r->v[0]) / 1000.0;
        break;
    default: /* FEAT_SENSOR_ENV */
        if (r->v[1] <= 0)
            return false;
        *a = dew_margin_c((double)r->v[0] / 1000.0, (double)r->v[1] / 1000.0);
        *b = (double)r->v[2];
        break;
    }
    return isfinite(*a);
}

static int sensor_of(uint16_t source)
{
    switch (source) {
    case DSM_SRC_SKYD:   return FEAT_SENSOR_SKY;
    case DSM_SRC_CLOUDD: return FEAT_SENSOR_CLOUD;
    case DSM_SRC_ENVD:   return FEAT_SENSOR_ENV;
    default:             return -1;
    }
}

void features_push(struct features *f, const struct dsm_record *r)
{
    int sensor = sensor_of(r->source_id);
    if (r->kind != DSM_KIND_SAMPLE || sensor < 0)
        return;
    struct sensor *st = &f->sensors[sensor];

    /* CLOCK_MONOTONIC only goes backward across a reboot. Checked per sensor,
     * because records from different sensors can arrive slightly out of order. */
    if (st->seen && r->t_mono_ns < st->last_ns) {
        clear_ring(st);
        st->has_valid = false;
    }
    st->seen = true;
    st->last_ns = r->t_mono_ns;

    uint64_t tag = r->t_mono_ns / NS_PER_MIN;
    struct minute *m = &st->ring[tag % RING_MINUTES];
    if (m->tag != tag) {
        memset(m, 0, sizeof *m);
        m->tag = tag;
    }
    if (r->flags & DSM_FLAG_SYNTHETIC)
        m->synthetic = true;

    double a, b;
    if (!(r->flags & DSM_FLAG_VALID) || !usable_values(sensor, r, &a, &b)) {
        st->rejected++;
        return;
    }
    st->accepted++;
    st->has_valid = true;
    st->last_valid_ns = r->t_mono_ns;
    m->n++;
    m->a += a;
    m->b += b;
}

/* The summary of the minute `back` before now_min (0 = the one in progress),
 * or NULL if the ring has nothing for it. */
static const struct minute *minute_at(const struct sensor *st, uint64_t now_min, unsigned back)
{
    if (back > now_min)
        return NULL;
    uint64_t tag = now_min - back;
    const struct minute *m = &st->ring[tag % RING_MINUTES];
    return m->tag == tag ? m : NULL;
}

/* Same, for a finished minute with enough samples to trust; NULL otherwise. */
static const struct minute *usable_minute(const struct sensor *st, int sensor, uint64_t now_min,
                                          unsigned back)
{
    const struct minute *m = minute_at(st, now_min, back);
    uint32_t expected = (uint32_t)(60000 / period_ms[sensor]);
    return m != NULL && m->n >= expected / 2 ? m : NULL;
}

static double field_sum(const struct minute *m, enum field field)
{
    return field == FIELD_A ? m->a : m->b;
}

/* The average of every sample in the last `minutes` finished minutes. */
static struct feat_value mean_over(const struct sensor *st, int sensor, uint64_t now_min,
                                   unsigned minutes, unsigned min_minutes, enum field field)
{
    struct feat_value out = { false, 0.0, 0 };
    double sum = 0.0;
    unsigned used = 0;
    for (unsigned back = 1; back <= minutes; back++) {
        const struct minute *m = usable_minute(st, sensor, now_min, back);
        if (m == NULL)
            continue;
        sum += field_sum(m, field);
        out.samples += m->n;
        used++;
    }
    if (used >= min_minutes) {
        out.ok = true;
        out.value = sum / out.samples;
    }
    return out;
}

/* Sample standard deviation of the per-minute averages. This sees changes
 * from one minute to the next, such as passing cloud, and not the sensor's
 * second-to-second noise, which the averaging smooths out. */
static struct feat_value spread_over(const struct sensor *st, int sensor, uint64_t now_min,
                                     unsigned minutes, unsigned min_minutes)
{
    struct feat_value out = { false, 0.0, 0 };
    double sum = 0.0;
    unsigned used = 0;
    for (unsigned back = 1; back <= minutes; back++) {
        const struct minute *m = usable_minute(st, sensor, now_min, back);
        if (m == NULL)
            continue;
        sum += m->a / m->n;
        out.samples += m->n;
        used++;
    }
    if (used < min_minutes)
        return out;

    double mean = sum / used, squares = 0.0;
    for (unsigned back = 1; back <= minutes; back++) {
        const struct minute *m = usable_minute(st, sensor, now_min, back);
        if (m == NULL)
            continue;
        double d = m->a / m->n - mean;
        squares += d * d;
    }
    out.ok = true;
    out.value = sqrt(squares / (used - 1));
    return out;
}

/* Least-squares slope of the per-minute pressure, in Pa per hour. A line through
 * every minute instead of "last minus first", so one odd reading at either end
 * can't set the answer; x is real time, so gaps don't bend it. */
static struct feat_value pressure_trend(const struct sensor *st, uint64_t now_min)
{
    unsigned minutes = FEAT_WIN_PRESS_S / 60;
    struct feat_value out = { false, 0.0, 0 };
    double sum_x = 0.0, sum_y = 0.0;
    unsigned used = 0;
    for (unsigned back = 1; back <= minutes; back++) {
        const struct minute *m = usable_minute(st, FEAT_SENSOR_ENV, now_min, back);
        if (m == NULL)
            continue;
        sum_x += -(double)back;
        sum_y += m->b / m->n;
        out.samples += m->n;
        used++;
    }
    if (used < MIN_MINUTES_PRESS)
        return out;

    double mean_x = sum_x / used, mean_y = sum_y / used, top = 0.0, bottom = 0.0;
    for (unsigned back = 1; back <= minutes; back++) {
        const struct minute *m = usable_minute(st, FEAT_SENSOR_ENV, now_min, back);
        if (m == NULL)
            continue;
        double dx = -(double)back - mean_x;
        top += dx * (m->b / m->n - mean_y);
        bottom += dx * dx;
    }
    out.ok = true;
    out.value = top / bottom * 60.0;
    return out;
}

static struct feat_health health_of(const struct sensor *st, int sensor, uint64_t now_ns,
                                    uint64_t now_min)
{
    struct feat_health h;
    h.seen = st->seen;
    h.accepted = st->accepted;
    h.rejected = st->rejected;

    /* A last sample later than now is from before a reboot, so it isn't fresh. */
    uint64_t limit = (uint64_t)(STALE_PERIODS * period_ms[sensor]) * 1000000ull;
    h.stale = !st->has_valid || st->last_valid_ns > now_ns || now_ns - st->last_valid_ns > limit;

    /* Unlike the values, this counts every finished minute, thin ones too. */
    uint64_t got = 0;
    unsigned minutes = FEAT_WIN_SIGMA_S / 60;
    for (unsigned back = 1; back <= minutes; back++) {
        const struct minute *m = minute_at(st, now_min, back);
        if (m != NULL)
            got += m->n;
    }
    double expected = (double)FEAT_WIN_SIGMA_S * 1000.0 / period_ms[sensor];
    h.completeness = (double)got / expected;
    if (h.completeness > 1.0)     /* timing jitter can fit in an extra sample */
        h.completeness = 1.0;
    return h;
}

/* Any SYNTHETIC input in any window, including the minute in progress. */
static bool any_synthetic(const struct features *f, uint64_t now_min)
{
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++)
        for (unsigned back = 0; back < RING_MINUTES; back++) {
            const struct minute *m = minute_at(&f->sensors[i], now_min, back);
            if (m != NULL && m->synthetic)
                return true;
        }
    return false;
}

void features_get(const struct features *f, uint64_t now_mono_ns, struct feat_snapshot *out)
{
    uint64_t now_min = now_mono_ns / NS_PER_MIN;
    const struct sensor *sky = &f->sensors[FEAT_SENSOR_SKY];
    const struct sensor *cloud = &f->sensors[FEAT_SENSOR_CLOUD];
    const struct sensor *env = &f->sensors[FEAT_SENSOR_ENV];
    unsigned level = FEAT_WIN_LEVEL_S / 60, sigma = FEAT_WIN_SIGMA_S / 60;

    memset(out, 0, sizeof *out);
    out->sky_rel = mean_over(sky, FEAT_SENSOR_SKY, now_min, level, 1, FIELD_A);
    out->sky_sigma = spread_over(sky, FEAT_SENSOR_SKY, now_min, sigma, MIN_MINUTES_SIGMA);
    out->d_t = mean_over(cloud, FEAT_SENSOR_CLOUD, now_min, level, 1, FIELD_A);
    out->d_t_sigma = spread_over(cloud, FEAT_SENSOR_CLOUD, now_min, sigma, MIN_MINUTES_SIGMA);
    out->dew_margin = mean_over(env, FEAT_SENSOR_ENV, now_min, FEAT_WIN_DEW_S / 60, MIN_MINUTES_DEW,
                                FIELD_A);
    out->press_trend = pressure_trend(env, now_min);

    /* No humidity fit exists yet: it has to come from real clear nights, humid
     * and dry. Until then this is d_t, and d_t_corr_fitted says so. */
    out->d_t_corr = out->d_t;
    out->d_t_corr_fitted = false;

    out->synthetic = any_synthetic(f, now_min);
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++)
        out->health[i] = health_of(&f->sensors[i], i, now_mono_ns, now_min);
}
