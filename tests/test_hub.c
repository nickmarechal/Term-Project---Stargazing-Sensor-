#include "check.h"
#include "suites.h"
#include "scenes.h"
#include "common/log.h"
#include "fusiond/hub.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S 1000000000ull

/* NOT the real classifier (that's classify() in verdict.h, still to be written).
 * A crude stand-in so these tests can drive the hub: cloud missing = UNKNOWN,
 * d_t under 10 = POOR, otherwise GOOD. It also records what it was given. */
static struct {
    int calls;
    bool clock_synced;
    double sun_alt;
} seen;

static void stand_in(const struct feat_snapshot *f, const struct ephem_pos *sky, const struct site_baseline *base,
                     bool clock_synced, struct verdict *out)
{
    (void)base;
    seen.calls++;
    seen.clock_synced = clock_synced;
    seen.sun_alt = sky->sun_alt_deg;
    out->synthetic = f->synthetic;
    out->confidence = 0.5;
    if (f->health[FEAT_SENSOR_CLOUD].stale || !f->d_t.ok) {
        out->state = DSM_STATE_UNKNOWN;
        out->rules = DSM_RULE_SENSOR_MISSING;
    } else if (f->d_t.value < 10.0) {
        out->state = DSM_STATE_POOR;
        out->rules = DSM_RULE_OVERCAST;
    } else {
        out->state = DSM_STATE_GOOD;
        out->rules = 0;
    }
}

#define MAX_OUT 3000

struct sink {
    struct dsm_record r[MAX_OUT];
    int n;
};

static void collect(const struct dsm_record *r, void *ctx)
{
    struct sink *s = ctx;
    if (s->n < MAX_OUT)
        s->r[s->n] = *r;
    s->n++;
}

static int kept(const struct sink *s)
{
    return s->n < MAX_OUT ? s->n : MAX_OUT;
}

static int count_kind(const struct sink *s, uint16_t kind)
{
    int n = 0;
    for (int i = 0; i < kept(s); i++)
        if (s->r[i].kind == kind)
            n++;
    return n;
}

static const struct dsm_record *last_kind(const struct sink *s, uint16_t kind)
{
    for (int i = kept(s) - 1; i >= 0; i--)
        if (s->r[i].kind == kind)
            return &s->r[i];
    return NULL;
}

/* Every record the hub emits: ours, sealed, numbered 0, 1, 2 ... */
static void check_emitted(const char *what, const struct sink *s)
{
    int bad_source = -1, bad_seal = -1, bad_seq = -1;
    for (int i = 0; i < kept(s); i++) {
        if (s->r[i].source_id != DSM_SRC_FUSIOND && bad_source < 0)
            bad_source = i;
        if (!record_intact(&s->r[i]) && bad_seal < 0)
            bad_seal = i;
        if (s->r[i].seq != (uint32_t)i && bad_seq < 0)
            bad_seq = i;
    }
    CHECK(bad_source < 0, "%s[%d] not from fusiond", what, bad_source);
    CHECK(bad_seal < 0, "%s[%d] not sealed", what, bad_seal);
    CHECK(bad_seq < 0, "%s[%d] seq out of order", what, bad_seq);
}

/* Plays a scene through a hub, ticking every HUB_TICK_S of scene time, the
 * way fusiond would while reading the file. */
struct player {
    struct hub *h;
    uint64_t next_tick;     /* monotonic */
};

/* Monotonic time of the last record the last play() pushed. */
static uint64_t last_data_mono;

static void play_one(const struct dsm_record *r, void *ctx)
{
    struct player *p = ctx;
    if (p->next_tick == 0) {
        hub_start(p->h, 0, r->t_mono_ns, r->t_real_ns);
        p->next_tick = r->t_mono_ns + HUB_TICK_S * S;
    }
    while (r->t_mono_ns >= p->next_tick) {
        uint64_t behind = r->t_mono_ns - p->next_tick;
        hub_tick(p->h, p->next_tick, r->t_real_ns - behind, true);
        p->next_tick += HUB_TICK_S * S;
    }
    hub_push(p->h, r);
    last_data_mono = r->t_mono_ns;
}

static struct hub *play(const char *scene, struct sink *out)
{
    memset(out, 0, sizeof *out);
    struct hub *h = hub_new(stand_in, collect, out);
    CHECK(h != NULL, "hub_new");
    if (h == NULL)
        return NULL;
    struct player p = { h, 0 };
    CHECK(scene_build(scene, play_one, &p) > 0, "scene %s", scene);
    return h;
}

/* State changes in the emitted STATE records, as a string like "UNKNOWN GOOD". */
static void transitions(const struct sink *s, char *buf, size_t cap)
{
    buf[0] = '\0';
    int last = -1;
    for (int i = 0; i < kept(s); i++) {
        if (s->r[i].kind != DSM_KIND_STATE || s->r[i].v[0] == last)
            continue;
        last = s->r[i].v[0];
        size_t len = strlen(buf);
        snprintf(buf + len, cap - len, "%s%s", len ? " " : "", sm_state_name((enum dsm_state)last));
    }
}

static void test_start_record(void)
{
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = hub_new(stand_in, collect, out);
    hub_start(h, 7, 100 * S, 1795078800ull * S);
    CHECK(out->n == 1 && out->r[0].kind == DSM_KIND_START && out->r[0].v[0] == 7 && out->r[0].seq == 0,
          "START: n %d kind %u run %d", out->n, out->r[0].kind, out->r[0].v[0]);
    CHECK(out->r[0].t_mono_ns == 100 * S && out->r[0].t_real_ns == 1795078800ull * S, "START times");
    check_emitted("start", out);
    hub_free(h);
    hub_free(NULL);
    free(out);
}

/* With no data at all, the first tick must already say something honest. */
static void test_first_tick_without_data(void)
{
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = hub_new(stand_in, collect, out);
    hub_start(h, 0, 100 * S, 1795078800ull * S);
    hub_tick(h, 130 * S, 1795078830ull * S, true);
    const struct dsm_record *st = last_kind(out, DSM_KIND_STATE);
    CHECK(st != NULL && st->v[0] == DSM_STATE_UNKNOWN && (uint32_t)st->v[1] == DSM_RULE_SENSOR_MISSING
              && st->v[2] == 500,
          "first STATE: %d rules 0x%x conf %d", st ? st->v[0] : -1, st ? (unsigned)st->v[1] : 0, st ? st->v[2] : -1);
    /* Only the sun and moon are known: 3 features, none from the sensors. */
    CHECK(count_kind(out, DSM_KIND_FEATURE) == 3, "features without data: %d", count_kind(out, DSM_KIND_FEATURE));
    check_emitted("first tick", out);
    hub_free(h);
    free(out);
}

static void test_clear_night(void)
{
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = play("clear-dark", out);
    if (h == NULL) {
        free(out);
        return;
    }
    char path[64];
    transitions(out, path, sizeof path);
    CHECK(strcmp(path, "UNKNOWN GOOD") == 0, "clear night: %s", path);
    CHECK(hub_state(h)->state == DSM_STATE_GOOD, "ends GOOD: %d", hub_state(h)->state);
    check_emitted("clear", out);

    /* Features every 150 s over 2 hours: about 48 batches, each with the sun. */
    int sun_batches = 0, synthetic = 0, dt_batches = 0;
    const struct dsm_record *dt = NULL;
    for (int i = 0; i < kept(out); i++) {
        const struct dsm_record *r = &out->r[i];
        if (r->flags & DSM_FLAG_SYNTHETIC)
            synthetic++;
        if (r->kind != DSM_KIND_FEATURE)
            continue;
        if (r->v[0] == DSM_FEAT_SUN_ALT)
            sun_batches++;
        if (r->v[0] == DSM_FEAT_DT) {
            dt_batches++;
            dt = r;
        }
    }
    CHECK(sun_batches >= 47 && sun_batches <= 49, "feature batches: %d", sun_batches);
    CHECK(dt != NULL && dt->v[1] > 21500 && dt->v[1] < 22500 && dt->v[2] == 60 && dt->v[3] > 0,
          "d_t feature: %d m-degrees, window %d s, n %d", dt ? dt->v[1] : 0, dt ? dt->v[2] : 0, dt ? dt->v[3] : 0);
    CHECK(dt_batches >= 45, "d_t in most batches: %d", dt_batches);
    /* Everything came from a SYNTHETIC scene, so everything says so, except
     * START, which describes fusiond itself, not data. */
    CHECK(synthetic == kept(out) - 1, "SYNTHETIC on %d of %d records", synthetic, kept(out));

    /* At least one STATE every 10 minutes even with no change. */
    CHECK(count_kind(out, DSM_KIND_STATE) >= 7200 / HUB_STATE_S, "STATE records: %d", count_kind(out, DSM_KIND_STATE));
    hub_free(h);
    free(out);
}

static void test_overcast_night(void)
{
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = play("overcast-dark", out);
    if (h == NULL) {
        free(out);
        return;
    }
    char path[64];
    transitions(out, path, sizeof path);
    CHECK(strcmp(path, "UNKNOWN POOR") == 0, "overcast: %s", path);
    const struct dsm_record *st = last_kind(out, DSM_KIND_STATE);
    CHECK(st != NULL && (uint32_t)st->v[1] == DSM_RULE_OVERCAST, "rules 0x%x", st ? (unsigned)st->v[1] : 0);
    hub_free(h);
    free(out);
}

/* The demo-day chain: the IR sensor disappears and comes back. */
/* Where the hub's log lines go during these tests (not the test output). */
static FILE *quiet;

static void test_unplug_and_recover(void)
{
    FILE *log = tmpfile();
    log_init("fusiond", log);
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = play("ir-missing", out);
    if (h == NULL) {
        free(out);
        fclose(log);
        return;
    }
    char path[64];
    transitions(out, path, sizeof path);
    CHECK(strcmp(path, "UNKNOWN GOOD UNKNOWN GOOD") == 0, "unplug and replug: %s", path);

    char text[4096] = "";
    rewind(log);
    size_t got = fread(text, 1, sizeof text - 1, log);
    text[got] = '\0';
    CHECK(strstr(text, "INFO state from=GOOD to=UNKNOWN rules=0x4") != NULL,
          "the log line that proves it noticed:\n%s", text);
    CHECK(strstr(text, "from=UNKNOWN to=GOOD") != NULL, "and the recovery:\n%s", text);
    CHECK(strstr(text, "synthetic=1") != NULL, "a log line from synthetic data must say so");
    log_init("fusiond", quiet);
    fclose(log);
    hub_free(h);
    free(out);
}

static void test_clock_not_synced(void)
{
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = hub_new(stand_in, collect, out);
    hub_start(h, 0, 100 * S, 1795078800ull * S);
    memset(&seen, 0, sizeof seen);
    hub_tick(h, 130 * S, 1795078830ull * S, false);
    CHECK(seen.calls == 1 && !seen.clock_synced, "classify must be told: calls %d synced %d", seen.calls,
          seen.clock_synced);
    int unflagged = 0;
    for (int i = 1; i < kept(out); i++)     /* every record after START */
        if (!(out->r[i].flags & DSM_FLAG_CLOCK_UNSYNC))
            unflagged++;
    CHECK(unflagged == 0, "%d records without CLOCK_UNSYNC", unflagged);
    /* No sun or moon features from a clock we don't trust. */
    int sky = 0;
    for (int i = 0; i < kept(out); i++)
        if (out->r[i].kind == DSM_KIND_FEATURE && out->r[i].v[0] >= DSM_FEAT_SUN_ALT)
            sky++;
    CHECK(sky == 0, "sun/moon features with an unsynced clock: %d", sky);
    hub_free(h);
    free(out);
}

static void test_sun_comes_from_the_tick_time(void)
{
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = hub_new(stand_in, collect, out);
    const struct ephem_site site = EPHEM_SITE_FORT_COLLINS;
    struct ephem_pos want;
    ephem_compute(&site, 1795078830ull * S, &want);
    hub_start(h, 0, 100 * S, 1795078800ull * S);
    hub_tick(h, 130 * S, 1795078830ull * S, true);
    CHECK(seen.sun_alt == want.sun_alt_deg, "classify got sun %f, want %f", seen.sun_alt, want.sun_alt_deg);
    const struct dsm_record *f = NULL;
    for (int i = 0; i < kept(out); i++)
        if (out->r[i].kind == DSM_KIND_FEATURE && out->r[i].v[0] == DSM_FEAT_SUN_ALT)
            f = &out->r[i];
    CHECK(f != NULL && f->v[1] == (int32_t)lround(want.sun_alt_deg * 1000.0) && f->v[2] == 0,
          "SUN_ALT feature %d, want %ld", f ? f->v[1] : 0, lround(want.sun_alt_deg * 1000.0));
    hub_free(h);
    free(out);
}

static void test_reset(void)
{
    struct sink *out = calloc(1, sizeof *out);
    struct hub *h = play("clear-dark", out);
    if (h == NULL) {
        free(out);
        return;
    }
    hub_reset(h);
    CHECK(hub_state(h)->state == DSM_STATE_BOOT, "reset starts the state machine over: %d", hub_state(h)->state);
    int before = out->n;
    /* 1 s after the last sample: old windows would still look fresh here and
     * give GOOD; only a real reset leaves nothing, so UNKNOWN. */
    const struct dsm_record *last = &out->r[kept(out) - 1];
    hub_tick(h, last_data_mono + 1 * S, last->t_real_ns + (last_data_mono + 1 * S - last->t_mono_ns), true);
    const struct dsm_record *st = last_kind(out, DSM_KIND_STATE);
    CHECK(out->n > before && st != NULL && st->v[0] == DSM_STATE_UNKNOWN,
          "after a reset there is no data: %d", st ? st->v[0] : -1);
    CHECK(out->r[kept(out) - 1].seq == (uint32_t)(kept(out) - 1), "seq carries on across a reset");
    hub_free(h);
    free(out);
}

void test_hub(void)
{
    /* The hub logs every state change; keep that out of the test output. */
    quiet = tmpfile();
    log_init("fusiond", quiet);
    test_start_record();
    test_first_tick_without_data();
    test_clear_night();
    test_overcast_night();
    test_unplug_and_recover();
    test_clock_not_synced();
    test_sun_comes_from_the_tick_time();
    test_reset();
    log_init("dsm-test", NULL);
    if (quiet != NULL)
        fclose(quiet);
}
