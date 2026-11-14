#include "scenes.h"

#include "analysis/ephemeris.h"
#include "store/store.h"

#include <errno.h>
#include <math.h>
#include <string.h>
#include <unistd.h>

/* Every number below is invented to look like the situation the scene names.
 * Nothing here was measured. */

#define NS 1000000000ull
#define PI 3.14159265358979323846   /* M_PI is hidden by _POSIX_C_SOURCE on Linux */
#define MONO_START_S 1000ull     /* as if the device had been up 1000 s */

/* Real nights at Fort Collins, found with the ephemeris (see test_scenes.c):
 * 2026-11-19 02:00 MST: sun below -32 deg, moon below -9.9 deg throughout.
 * 2026-11-27 19:00 MST: sun below -27 deg, moon rises mid-scene, 83% lit. */
#define DARK_NIGHT_UNIX 1795078800ll
#define MOONRISE_UNIX   1795831200ll

/* Sky payload settings: high gain and long integration, as a night setting
 * would need. The current skyd uses 25x / 100 ms; this is not that. */
#define SKY_GAIN     428
#define SKY_ATIME_MS 600

#define EREMOTEIO_LINUX 121   /* what a failed I2C read returns on the Pi */

enum shape { CLEAR, OVERCAST, MOONRISE, PASSING, IR_MISSING };

struct scene {
    const char *name;
    const char *about;
    enum shape shape;
    long long start_unix;
};

static const struct scene SCENES[] = {
    { "clear-dark", "clear, moonless, dark site: d_t large and steady", CLEAR, DARK_NIGHT_UNIX },
    { "overcast-dark", "overcast at a dark site: DARKER than clear, but d_t small",
      OVERCAST, DARK_NIGHT_UNIX },
    { "moonrise", "clear; the real moon rises mid-scene and the sky brightens", MOONRISE, MOONRISE_UNIX },
    { "passing-cloud", "clouds pass every 20 min: d_t and brightness swing", PASSING, DARK_NIGHT_UNIX },
    { "ir-missing", "clear; cloudd fails 3 reads at 50 min, is gone 10 min, restarts",
      IR_MISSING, DARK_NIGHT_UNIX },
};
#define N_SCENES (int)(sizeof SCENES / sizeof SCENES[0])

int scene_count(void)
{
    return N_SCENES;
}

const char *scene_name(int i)
{
    return i >= 0 && i < N_SCENES ? SCENES[i].name : NULL;
}

const char *scene_about(int i)
{
    return i >= 0 && i < N_SCENES ? SCENES[i].about : NULL;
}

static const struct scene *find(const char *name)
{
    for (int i = 0; i < N_SCENES; i++)
        if (strcmp(SCENES[i].name, name) == 0)
            return &SCENES[i];
    return NULL;
}

/* xorshift32: a tiny random generator of our own, so a scene comes out
 * byte for byte the same on macOS and Linux (rand() differs between them). */
static double noise(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return (double)x / 2147483648.0 - 1.0;   /* -1 to 1 */
}

struct gen {
    const struct scene *sc;
    scene_emit_fn emit;
    void *ctx;
    uint32_t rng;
    uint32_t seq[DSM_SRC_ENVD + 1];
    long count;
};

static void send(struct gen *g, struct dsm_record *r, long second)
{
    r->t_mono_ns = (MONO_START_S + (uint64_t)second) * NS;
    r->t_real_ns = (uint64_t)(g->sc->start_unix + second) * NS;
    r->flags |= DSM_FLAG_SYNTHETIC;
    r->seq = g->seq[r->source_id]++;
    record_seal(r);
    g->emit(r, g->ctx);
    g->count++;
}

static void start(struct gen *g, uint16_t source, int32_t run, long second)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_START, source);
    r.v[0] = run;
    g->seq[source] = 0;
    send(g, &r, second);
}

static void sample(struct gen *g, uint16_t source, long second, int32_t a, int32_t b, int32_t c, int32_t d)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_SAMPLE, source);
    r.flags = DSM_FLAG_VALID;
    r.v[0] = a;
    r.v[1] = b;
    r.v[2] = c;
    r.v[3] = d;
    send(g, &r, second);
}

static bool cloud_overhead(const struct gen *g, long second)
{
    return g->sc->shape == OVERCAST || (g->sc->shape == PASSING && second % 1200 < 480);
}

static void sky_sample(struct gen *g, long second)
{
    double ch0 = 200.0;
    if (g->sc->shape == OVERCAST)
        ch0 = 120.0;      /* no light to reflect at a dark site: darker than clear */
    else if (cloud_overhead(g, second))
        ch0 = 165.0;
    if (g->sc->shape == MOONRISE) {
        const struct ephem_site site = EPHEM_SITE_FORT_COLLINS;
        struct ephem_pos p;
        ephem_compute(&site, (uint64_t)(g->sc->start_unix + second) * NS, &p);
        if (p.moon_alt_deg > 0.0)
            ch0 *= 1.0 + 30.0 * sin(p.moon_alt_deg * PI / 180.0) * p.moon_illum;
    }
    ch0 *= 1.0 + 0.03 * noise(&g->rng);
    int32_t counts = (int32_t)lround(ch0);
    sample(g, DSM_SRC_SKYD, second, counts, counts / 4, SKY_GAIN, SKY_ATIME_MS);
}

static void cloud_sample(struct gen *g, long second)
{
    int32_t die = 2000 + (int32_t)lround(50.0 * noise(&g->rng));
    int32_t below = g->sc->shape == OVERCAST ? 3000 : cloud_overhead(g, second) ? 8000 : 22000;
    int32_t sky = die - below + (int32_t)lround(150.0 * noise(&g->rng));
    sample(g, DSM_SRC_CLOUDD, second, sky, die, 0, 0);
}

static void env_sample(struct gen *g, long second)
{
    bool humid = g->sc->shape == OVERCAST;
    double trend_pa_h = humid ? -60.0 : 10.0;
    int32_t temp = 1500 + (int32_t)lround(50.0 * noise(&g->rng));
    int32_t rh = (humid ? 88000 : 45000) + (int32_t)lround(500.0 * noise(&g->rng));
    int32_t pa = (int32_t)lround(84200.0 + trend_pa_h * second / 3600.0 + 3.0 * noise(&g->rng));
    sample(g, DSM_SRC_ENVD, second, temp, rh, pa, 0);
}

/* ir-missing: what a real unplug of the MLX90614 looks like in the file. */
#define IR_FAIL_AT    3000
#define IR_RESTART_AT 3600

static void cloud_second(struct gen *g, long second)
{
    if (g->sc->shape != IR_MISSING || second < IR_FAIL_AT || second > IR_RESTART_AT) {
        cloud_sample(g, second);
        return;
    }
    if (second < IR_FAIL_AT + 3) {           /* 3 failed reads, then the program exits */
        struct dsm_record r;
        record_init(&r, DSM_KIND_FAULT, DSM_SRC_CLOUDD);
        r.v[0] = DSM_FAULT_READ;
        r.v[1] = EREMOTEIO_LINUX;
        r.v[2] = (int32_t)(second - IR_FAIL_AT + 1);
        send(g, &r, second);
    } else if (second == IR_RESTART_AT) {    /* restarted as run 1 */
        start(g, DSM_SRC_CLOUDD, 1, second);
    }
}

long scene_build(const char *name, scene_emit_fn emit, void *ctx)
{
    const struct scene *sc = find(name);
    if (sc == NULL)
        return -1;
    struct gen g;
    memset(&g, 0, sizeof g);
    g.sc = sc;
    g.emit = emit;
    g.ctx = ctx;
    g.rng = 2463534242u + (uint32_t)sc->shape;

    /* Each program announces itself, then samples one period later. */
    start(&g, DSM_SRC_CLOUDD, 0, 0);
    start(&g, DSM_SRC_SKYD, 0, 0);
    start(&g, DSM_SRC_ENVD, 0, 0);
    for (long s = 1; s <= SCENE_SECONDS; s++) {
        cloud_second(&g, s);
        if (s % 5 == 0)
            sky_sample(&g, s);
        if (s % 10 == 0)
            env_sample(&g, s);
    }
    return g.count;
}

struct writer {
    struct dsm_store *store;
    enum store_status status;
};

static void append(const struct dsm_record *r, void *ctx)
{
    struct writer *w = ctx;
    if (w->status == STORE_OK)
        w->status = store_append(w->store, r);
}

long scene_write(const char *name, const char *path)
{
    if (find(name) == NULL) {
        errno = ENOENT;
        return -1;
    }
    if (access(path, F_OK) == 0) {
        errno = EEXIST;
        return -1;
    }
    errno = 0;    /* access() just set ENOENT, which would read as "no such scene" */
    struct writer w = { NULL, STORE_OK };
    if (store_open(path, &w.store) != STORE_OK)
        return -1;
    long n = scene_build(name, append, &w);
    enum store_status closed = store_close(w.store);
    if (w.status != STORE_OK || closed != STORE_OK) {
        if (errno == 0)
            errno = EIO;
        return -1;
    }
    return n;
}
