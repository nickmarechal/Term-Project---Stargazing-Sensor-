#include "fusiond/hub.h"

#include "common/log.h"

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NS_PER_S 1000000000ull

struct hub {
    struct features *f;
    struct sm sm;
    hub_classify_fn classify;
    hub_emit_fn emit;
    void *ctx;
    struct ephem_site site;
    struct site_baseline base;      /* no baseline yet: nights = 0 (d3-plan.md, decide 2) */
    uint32_t seq;
    bool features_sent;             /* at least one batch since start or reset */
    bool state_sent;
    uint64_t last_features_ns, last_state_ns;
};

struct hub *hub_new(hub_classify_fn classify, hub_emit_fn emit, void *ctx)
{
    struct hub *h = calloc(1, sizeof *h);
    if (h == NULL)
        return NULL;
    h->f = features_new();
    if (h->f == NULL) {
        free(h);
        return NULL;
    }
    const struct ephem_site site = EPHEM_SITE_FORT_COLLINS;
    h->site = site;
    h->classify = classify;
    h->emit = emit;
    h->ctx = ctx;
    sm_init(&h->sm);
    return h;
}

void hub_free(struct hub *h)
{
    if (h == NULL)
        return;
    features_free(h->f);
    free(h);
}

/* Every record goes out the same way: times, our source and seq, seal last. */
static void send(struct hub *h, struct dsm_record *r, uint64_t mono, uint64_t real)
{
    r->t_mono_ns = mono;
    r->t_real_ns = real;
    r->seq = h->seq++;
    record_seal(r);
    h->emit(r, h->ctx);
}

void hub_start(struct hub *h, uint32_t run, uint64_t now_mono_ns, uint64_t now_real_ns)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_START, DSM_SRC_FUSIOND);
    r.v[0] = (int32_t)run;
    send(h, &r, now_mono_ns, now_real_ns);
}

void hub_push(struct hub *h, const struct dsm_record *r)
{
    features_push(h->f, r);
}

void hub_reset(struct hub *h)
{
    struct features *fresh = features_new();
    if (fresh != NULL) {          /* out of memory: keep the old windows rather than none */
        features_free(h->f);
        h->f = fresh;
    }
    sm_init(&h->sm);
    h->features_sent = false;
    h->state_sent = false;
    log_msg(LVL_WARN, "reset", "reason=file_replaced");
}

/* value x 1000 as an int32, clamped so a wild value can't wrap around. */
static int32_t milli(double value)
{
    double m = value * 1000.0;
    if (m >= (double)INT32_MAX)
        return INT32_MAX;
    if (m <= (double)INT32_MIN)
        return INT32_MIN;
    return (int32_t)lround(m);
}

static void send_feature(struct hub *h, uint16_t flags, enum dsm_feature id, double value, int32_t window_s,
                         uint32_t samples, uint64_t mono, uint64_t real)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_FEATURE, DSM_SRC_FUSIOND);
    r.flags = flags;
    r.v[0] = id;
    r.v[1] = milli(value);
    r.v[2] = window_s;
    r.v[3] = samples > INT32_MAX ? INT32_MAX : (int32_t)samples;
    send(h, &r, mono, real);
}

static void send_value(struct hub *h, uint16_t flags, enum dsm_feature id, const struct feat_value *v,
                       int32_t window_s, uint64_t mono, uint64_t real)
{
    if (v->ok)      /* a value we don't have is left out, never sent as 0 */
        send_feature(h, flags, id, v->value, window_s, v->samples, mono, real);
}

static void send_features(struct hub *h, uint16_t flags, const struct feat_snapshot *f, const struct ephem_pos *sky,
                          bool clock_synced, uint64_t mono, uint64_t real)
{
    send_value(h, flags, DSM_FEAT_SKY_REL, &f->sky_rel, FEAT_WIN_LEVEL_S, mono, real);
    send_value(h, flags, DSM_FEAT_SKY_SIGMA, &f->sky_sigma, FEAT_WIN_SIGMA_S, mono, real);
    send_value(h, flags, DSM_FEAT_DT, &f->d_t, FEAT_WIN_LEVEL_S, mono, real);
    send_value(h, flags, DSM_FEAT_DT_CORR, &f->d_t_corr, FEAT_WIN_LEVEL_S, mono, real);
    send_value(h, flags, DSM_FEAT_DT_SIGMA, &f->d_t_sigma, FEAT_WIN_SIGMA_S, mono, real);
    send_value(h, flags, DSM_FEAT_DEW_MARGIN, &f->dew_margin, FEAT_WIN_DEW_S, mono, real);
    send_value(h, flags, DSM_FEAT_PRESS_TREND, &f->press_trend, FEAT_WIN_PRESS_S, mono, real);
    /* Computed, not measured: window 0, samples 0. Not sent at all when the
     * clock can't be trusted, since they would be confidently wrong. */
    if (clock_synced) {
        send_feature(h, flags, DSM_FEAT_SUN_ALT, sky->sun_alt_deg, 0, 0, mono, real);
        send_feature(h, flags, DSM_FEAT_MOON_ALT, sky->moon_alt_deg, 0, 0, mono, real);
        send_feature(h, flags, DSM_FEAT_MOON_ILLUM, sky->moon_illum, 0, 0, mono, real);
    }
}

static void send_state(struct hub *h, uint16_t flags, uint64_t mono, uint64_t real)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_STATE, DSM_SRC_FUSIOND);
    r.flags = flags;
    r.v[0] = h->sm.state;
    r.v[1] = (int32_t)h->sm.rules;
    r.v[2] = milli(h->sm.confidence);
    send(h, &r, mono, real);
}

void hub_tick(struct hub *h, uint64_t now_mono_ns, uint64_t now_real_ns, bool clock_synced)
{
    struct feat_snapshot f;
    struct ephem_pos sky;
    struct verdict v;

    features_get(h->f, now_mono_ns, &f);
    ephem_compute(&h->site, now_real_ns, &sky);
    memset(&v, 0, sizeof v);
    h->classify(&f, &sky, &h->base, clock_synced, &v);

    enum dsm_state from = h->sm.state;
    bool changed = sm_step(&h->sm, &v, now_mono_ns, &from);

    uint16_t flags = (uint16_t)((f.synthetic ? DSM_FLAG_SYNTHETIC : 0) | (clock_synced ? 0 : DSM_FLAG_CLOCK_UNSYNC));

    if (!h->features_sent || now_mono_ns - h->last_features_ns >= (uint64_t)HUB_FEATURE_S * NS_PER_S) {
        send_features(h, flags, &f, &sky, clock_synced, now_mono_ns, now_real_ns);
        h->features_sent = true;
        h->last_features_ns = now_mono_ns;
    }

    if (changed)
        log_msg(LVL_INFO, "state", "from=%s to=%s rules=0x%x confidence=%.3f%s", sm_state_name(from),
                sm_state_name(h->sm.state), h->sm.rules, h->sm.confidence, f.synthetic ? " synthetic=1" : "");
    if (changed || !h->state_sent || now_mono_ns - h->last_state_ns >= (uint64_t)HUB_STATE_S * NS_PER_S) {
        send_state(h, flags, now_mono_ns, now_real_ns);
        h->state_sent = true;
        h->last_state_ns = now_mono_ns;
    }
}

const struct sm *hub_state(const struct hub *h)
{
    return &h->sm;
}
