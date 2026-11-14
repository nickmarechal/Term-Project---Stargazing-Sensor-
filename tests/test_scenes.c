#include "check.h"
#include "suites.h"
#include "scenes.h"
#include "analysis/ephemeris.h"
#include "analysis/features.h"
#include "store/store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NS 1000000000ull
#define MAX_RECORDS 12000

static const char *const NAMES[] = {
    "clear-dark", "overcast-dark", "moonrise", "passing-cloud", "ir-missing",
};
#define N_NAMES (int)(sizeof NAMES / sizeof NAMES[0])

struct list {
    struct dsm_record *r;
    long n;
};

static void collect(const struct dsm_record *r, void *ctx)
{
    struct list *l = ctx;
    if (l->n < MAX_RECORDS)
        l->r[l->n] = *r;
    l->n++;
}

/* Builds a scene into memory. NULL if it doesn't exist or is too big. */
static struct list *build(const char *name)
{
    struct list *l = malloc(sizeof *l);
    if (l == NULL)
        return NULL;
    l->r = malloc(MAX_RECORDS * sizeof *l->r);
    l->n = 0;
    long got = l->r != NULL ? scene_build(name, collect, l) : -1;
    CHECK(got >= 0 && got == l->n && l->n <= MAX_RECORDS, "%s: built %ld, emitted %ld", name, got, l->n);
    if (got < 0 || got != l->n || l->n > MAX_RECORDS) {
        free(l->r);
        free(l);
        return NULL;
    }
    return l;
}

static void drop(struct list *l)
{
    if (l != NULL)
        free(l->r);
    free(l);
}

/* Seconds into the scene, from the first record's monotonic time. */
static uint64_t start_mono(const struct list *l)
{
    return l->r[0].t_mono_ns;
}

/* Features after feeding every record up to `second` into the scene. */
static struct feat_snapshot at(const struct list *l, uint64_t second)
{
    struct feat_snapshot s;
    struct features *f = features_new();
    uint64_t now = start_mono(l) + second * NS;
    for (long i = 0; i < l->n && l->r[i].t_mono_ns <= now; i++)
        features_push(f, &l->r[i]);
    features_get(f, now, &s);
    features_free(f);
    return s;
}

static struct ephem_pos sky_at(const struct list *l, uint64_t second)
{
    const struct ephem_site site = EPHEM_SITE_FORT_COLLINS;
    struct ephem_pos p;
    ephem_compute(&site, l->r[0].t_real_ns + second * NS, &p);
    return p;
}

static void test_names(void)
{
    CHECK(scene_count() == N_NAMES, "scene_count %d, want %d", scene_count(), N_NAMES);
    for (int i = 0; i < N_NAMES; i++) {
        CHECK(scene_name(i) != NULL && strcmp(scene_name(i), NAMES[i]) == 0, "scene %d is %s, want %s", i,
              scene_name(i) ? scene_name(i) : "(null)", NAMES[i]);
        CHECK(scene_about(i) != NULL && *scene_about(i), "scene %d has no description", i);
    }
    CHECK(scene_name(-1) == NULL && scene_name(N_NAMES) == NULL, "out of range must be NULL");
    CHECK(scene_build("no-such-scene", collect, NULL) == -1, "unknown scene must be -1");
}

/* What every scene must be, whatever it shows: honestly labeled, sealed, and
 * shaped like a real store file the sensor programs would have made. One check
 * per rule per scene, naming the first record that breaks it, so thousands of
 * records don't drown out the rest of the suite. */
struct first_bad {
    long at;      /* first record that broke the rule, or -1 */
};

static void note(struct first_bad *b, long i)
{
    if (b->at < 0)
        b->at = i;
}

static void check_shape(const char *name, const struct list *l)
{
    uint64_t last_t[4] = { 0, 0, 0, 0 };
    uint32_t next_seq[4] = { 0, 0, 0, 0 };
    bool started[4] = { false, false, false, false };
    long samples[4] = { 0, 0, 0, 0 };
    struct first_bad unsealed = { -1 }, unlabeled = { -1 }, stranger = { -1 }, backward = { -1 },
                     orphan = { -1 }, bad_seq = { -1 }, invalid = { -1 }, odd_kind = { -1 };

    for (long i = 0; i < l->n; i++) {
        const struct dsm_record *r = &l->r[i];
        int s = r->source_id;
        if (!record_intact(r))
            note(&unsealed, i);
        if (!(r->flags & DSM_FLAG_SYNTHETIC))
            note(&unlabeled, i);
        if (s < DSM_SRC_SKYD || s > DSM_SRC_ENVD) {
            note(&stranger, i);
            continue;
        }
        if (started[s] && r->t_mono_ns <= last_t[s])
            note(&backward, i);
        last_t[s] = r->t_mono_ns;
        if (r->kind == DSM_KIND_START) {
            if (r->seq != 0)
                note(&bad_seq, i);
            started[s] = true;
            next_seq[s] = 1;
            continue;
        }
        if (!started[s])
            note(&orphan, i);
        if (r->seq != next_seq[s])
            note(&bad_seq, i);
        next_seq[s] = r->seq + 1;
        if (r->kind == DSM_KIND_SAMPLE) {
            if (!(r->flags & DSM_FLAG_VALID))
                note(&invalid, i);
            samples[s]++;
        } else if (r->kind != DSM_KIND_FAULT) {
            note(&odd_kind, i);
        }
    }
    CHECK(unsealed.at < 0, "%s[%ld] not sealed", name, unsealed.at);
    CHECK(unlabeled.at < 0, "%s[%ld] not marked SYNTHETIC", name, unlabeled.at);
    CHECK(stranger.at < 0, "%s[%ld] source isn't a sensor", name, stranger.at);
    CHECK(backward.at < 0, "%s[%ld] time went backward", name, backward.at);
    CHECK(orphan.at < 0, "%s[%ld] record before its START", name, orphan.at);
    CHECK(bad_seq.at < 0, "%s[%ld] seq out of order", name, bad_seq.at);
    CHECK(invalid.at < 0, "%s[%ld] sample not VALID", name, invalid.at);
    CHECK(odd_kind.at < 0, "%s[%ld] unexpected kind", name, odd_kind.at);

    /* Close to one per period over two hours; ir-missing loses 10 minutes of cloudd. */
    CHECK(samples[DSM_SRC_SKYD] >= 1430, "%s sky samples %ld", name, samples[DSM_SRC_SKYD]);
    CHECK(samples[DSM_SRC_CLOUDD] >= 6500, "%s cloud samples %ld", name, samples[DSM_SRC_CLOUDD]);
    CHECK(samples[DSM_SRC_ENVD] >= 710, "%s env samples %ld", name, samples[DSM_SRC_ENVD]);

    /* Real astronomical darkness the whole time, or the classifier would be
     * right to refuse a verdict, and the scene would show nothing. */
    double worst_sun = -90.0;
    for (uint64_t sec = 0; sec <= SCENE_SECONDS; sec += 600)
        if (sky_at(l, sec).sun_alt_deg > worst_sun)
            worst_sun = sky_at(l, sec).sun_alt_deg;
    CHECK(worst_sun < -18.0, "%s: sun reaches %.1f deg", name, worst_sun);
}

static void test_every_scene_is_well_formed(void)
{
    for (int i = 0; i < N_NAMES; i++) {
        struct list *l = build(NAMES[i]);
        if (l == NULL)
            continue;
        check_shape(NAMES[i], l);

        struct list *again = build(NAMES[i]);
        CHECK(again != NULL && again->n == l->n
                  && memcmp(again->r, l->r, (size_t)l->n * sizeof *l->r) == 0,
              "%s: building twice must give the same bytes", NAMES[i]);
        drop(again);
        drop(l);
    }
}

/* The core fusion case: overcast at a dark site reads DARKER than clear. A
 * brightness sensor alone would call it the better night; d_t shows the truth. */
static void test_overcast_is_darker_but_warmer(void)
{
    struct list *clear = build("clear-dark"), *over = build("overcast-dark");
    if (clear == NULL || over == NULL) {
        drop(clear);
        drop(over);
        return;
    }
    struct feat_snapshot c = at(clear, SCENE_SECONDS), o = at(over, SCENE_SECONDS);
    CHECK(c.sky_rel.ok && o.sky_rel.ok && o.sky_rel.value > c.sky_rel.value + 0.3,
          "overcast must read darker: clear %.2f, overcast %.2f", c.sky_rel.value, o.sky_rel.value);
    CHECK(c.d_t.ok && o.d_t.ok && c.d_t.value > 18.0 && o.d_t.value < 5.0, "d_t clear %.1f, overcast %.1f",
          c.d_t.value, o.d_t.value);
    CHECK(c.d_t_sigma.ok && c.d_t_sigma.value < 0.5, "a clear sky is steady: %.2f", c.d_t_sigma.value);
    CHECK(c.dew_margin.ok && o.dew_margin.ok && o.dew_margin.value < c.dew_margin.value - 5.0,
          "overcast is more humid: dew margin clear %.1f, overcast %.1f", c.dew_margin.value,
          o.dew_margin.value);
    CHECK(sky_at(clear, 0).moon_alt_deg < -5.0 && sky_at(clear, SCENE_SECONDS).moon_alt_deg < -5.0,
          "no moon in the dark scenes");
    CHECK(c.synthetic && o.synthetic, "features must carry SYNTHETIC through");
    drop(clear);
    drop(over);
}

static void test_moonrise_brightens_with_the_real_moon(void)
{
    struct list *l = build("moonrise");
    if (l == NULL)
        return;
    struct ephem_pos start = sky_at(l, 0), end = sky_at(l, SCENE_SECONDS);
    CHECK(start.moon_alt_deg < -5.0 && end.moon_alt_deg > 5.0, "moon %.1f -> %.1f", start.moon_alt_deg,
          end.moon_alt_deg);
    CHECK(start.moon_illum > 0.5, "a bright moon: lit %.2f", start.moon_illum);

    struct feat_snapshot early = at(l, 1200), late = at(l, SCENE_SECONDS);
    CHECK(early.sky_rel.ok && late.sky_rel.ok && late.sky_rel.value < early.sky_rel.value - 1.0,
          "at least 1 mag brighter after moonrise: %.2f -> %.2f", early.sky_rel.value, late.sky_rel.value);
    CHECK(late.d_t.ok && late.d_t.value > 18.0, "still clear: d_t %.1f", late.d_t.value);
    drop(l);
}

static void test_passing_cloud_shows_as_spread(void)
{
    struct list *l = build("passing-cloud");
    if (l == NULL)
        return;
    struct feat_snapshot s = at(l, SCENE_SECONDS);
    CHECK(s.d_t_sigma.ok && s.d_t_sigma.value > 2.0, "d_t_sigma %.2f", s.d_t_sigma.value);
    CHECK(s.sky_sigma.ok && s.sky_sigma.value > 0.05, "sky_sigma %.3f", s.sky_sigma.value);
    drop(l);
}

static void test_ir_missing_looks_like_a_real_unplug(void)
{
    struct list *l = build("ir-missing");
    if (l == NULL)
        return;
    int faults = 0, starts = 0;
    for (long i = 0; i < l->n; i++)
        if (l->r[i].source_id == DSM_SRC_CLOUDD) {
            if (l->r[i].kind == DSM_KIND_FAULT)
                faults++;
            if (l->r[i].kind == DSM_KIND_START)
                starts++;
        }
    CHECK(faults == 3, "3 failed reads, then the program exits: %d", faults);
    CHECK(starts == 2, "restarted once: %d STARTs", starts);

    struct feat_snapshot gap = at(l, 3300), after = at(l, SCENE_SECONDS);
    CHECK(gap.health[FEAT_SENSOR_CLOUD].stale, "cloud must be stale in the gap");
    CHECK(!gap.health[FEAT_SENSOR_SKY].stale && !gap.health[FEAT_SENSOR_ENV].stale,
          "the other sensors keep going");
    CHECK(!after.health[FEAT_SENSOR_CLOUD].stale, "fresh again after the restart");
    drop(l);
}

static void test_write_file(void)
{
    char dir[256], path[300];
    const char *tmp = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/dsm-scene-%ld", tmp != NULL && *tmp ? tmp : "/tmp", (long)getpid());
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
        CHECK(0, "mkdir(%s) failed", dir);
        return;
    }
    snprintf(path, sizeof path, "%s/scene.dsm", dir);
    unlink(path);

    long wrote = scene_write("clear-dark", path);
    struct store_recovery got = { 0, 0 };
    CHECK(wrote > 0, "scene_write: %ld errno %d", wrote, errno);
    CHECK(store_scan(path, NULL, NULL, &got) == STORE_OK && (long)got.kept == wrote && got.cut_bytes == 0,
          "file holds %llu records, wrote %ld", (unsigned long long)got.kept, wrote);

    /* Never onto an existing file: synthetic data must not mix with real data. */
    struct stat before, after;
    stat(path, &before);
    errno = 0;
    CHECK(scene_write("overcast-dark", path) == -1 && errno == EEXIST, "existing file: errno %d", errno);
    stat(path, &after);
    CHECK(before.st_size == after.st_size, "the existing file was changed");

    unlink(path);
    errno = 0;
    CHECK(scene_write("no-such-scene", path) == -1 && errno == ENOENT, "unknown scene: errno %d", errno);
    CHECK(access(path, F_OK) != 0, "an unknown scene must not leave a file behind");
    rmdir(dir);
}

void test_scenes(void)
{
    test_names();
    test_every_scene_is_well_formed();
    test_overcast_is_darker_but_warmer();
    test_moonrise_brightens_with_the_real_moon();
    test_passing_cloud_shows_as_spread();
    test_ir_missing_looks_like_a_real_unplug();
    test_write_file();
}
