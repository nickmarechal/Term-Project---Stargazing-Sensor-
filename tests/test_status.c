#include "check.h"
#include "suites.h"
#include "scenes.h"
#include "common/log.h"
#include "dsq/status.h"
#include "fusiond/hub.h"
#include "store/store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define S 1000000000ull
#define SCENE_MONO0 1000ull     /* scenes start at monotonic 1000 s */

static char dir[256];

static void path_in_dir(char *buf, size_t cap, const char *name)
{
    snprintf(buf, cap, "%s/%s", dir, name);
}

/* Writes a scene into a store file the way the real device would: sensor
 * records, with fusiond (the hub, real classify()) ticking every 30 s and its
 * records stored in between. Only the first until_s seconds of the scene. */
struct writer {
    struct dsm_store *store;
    struct hub *hub;
    uint64_t next_tick, until_mono;
    bool hub_on;
    uint64_t heartbeat_mono;    /* if not 0: a dskyd HEARTBEAT goes in at this time */
};

static void heartbeat(struct writer *w, uint64_t mono, uint64_t real)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_HEARTBEAT, DSM_SRC_DSKYD);
    r.t_mono_ns = mono;
    r.t_real_ns = real;
    r.v[0] = DSM_SRC_CLOUDD;
    r.v[1] = 812;
    r.flags = DSM_FLAG_SYNTHETIC;
    record_seal(&r);
    store_append(w->store, &r);
    w->heartbeat_mono = 0;
}

static void store_it(const struct dsm_record *r, void *ctx)
{
    store_append(((struct writer *)ctx)->store, r);
}

static void write_one(const struct dsm_record *r, void *ctx)
{
    struct writer *w = ctx;
    if (r->t_mono_ns > w->until_mono)
        return;
    if (w->heartbeat_mono != 0 && r->t_mono_ns >= w->heartbeat_mono)
        heartbeat(w, w->heartbeat_mono, r->t_real_ns - (r->t_mono_ns - w->heartbeat_mono));
    if (w->hub_on) {
        if (w->next_tick == 0) {
            hub_start(w->hub, 0, r->t_mono_ns, r->t_real_ns);
            w->next_tick = r->t_mono_ns + HUB_TICK_S * S;
        }
        while (r->t_mono_ns >= w->next_tick) {
            uint64_t behind = r->t_mono_ns - w->next_tick;
            hub_tick(w->hub, w->next_tick, r->t_real_ns - behind, true);
            w->next_tick += HUB_TICK_S * S;
        }
        hub_push(w->hub, r);
    }
    store_append(w->store, r);
}

static void write_scene_hb(const char *scene, uint64_t until_s, bool with_hub, uint64_t heartbeat_s,
                           const char *path)
{
    struct writer w;
    memset(&w, 0, sizeof w);
    if (heartbeat_s != 0)
        w.heartbeat_mono = (SCENE_MONO0 + heartbeat_s) * S;
    unlink(path);
    if (store_open(path, &w.store) != STORE_OK) {
        CHECK(0, "store_open %s", path);
        return;
    }
    w.until_mono = (SCENE_MONO0 + until_s) * S;
    w.hub_on = with_hub;
    if (with_hub)
        w.hub = hub_new(classify, store_it, &w);
    scene_build(scene, write_one, &w);
    hub_free(w.hub);
    store_close(w.store);
}

static void write_scene(const char *scene, uint64_t until_s, bool with_hub, const char *path)
{
    write_scene_hb(scene, until_s, with_hub, 0, path);
}

/* fusiond's newest record in a file, in seconds of monotonic time. */
static void newest_hub(const struct dsm_record *r, void *ctx)
{
    if (r->source_id == DSM_SRC_FUSIOND)
        *(uint64_t *)ctx = r->t_mono_ns / S;
}

static uint64_t last_hub_s(const char *path)
{
    uint64_t t = 0;
    struct store_recovery rec;
    store_scan(path, newest_hub, &t, &rec);
    return t;
}

/* Runs status_file and returns its output (caller frees). */
static char *status(const char *path, bool replay, uint64_t now_s, int *rc)
{
    FILE *out = tmpfile(), *err = tmpfile();
    if (out == NULL || err == NULL) {
        CHECK(0, "tmpfile");
        if (out) fclose(out);
        if (err) fclose(err);
        return NULL;
    }
    *rc = status_file(path, replay, now_s * S, out, err);
    long n = ftell(out), e = ftell(err);
    char *text = malloc((size_t)(n + e) + 2);
    if (text != NULL) {
        rewind(out);
        size_t got = fread(text, 1, (size_t)n, out);
        rewind(err);
        got += fread(text + got, 1, (size_t)e, err);
        text[got] = '\0';
    }
    fclose(out);
    fclose(err);
    return text;
}

static void test_rules_in_words(void)
{
    char buf[512];
    status_rules_text(buf, sizeof buf, 0);
    CHECK(strcmp(buf, "none") == 0, "no rules: %s", buf);
    status_rules_text(buf, sizeof buf, DSM_RULE_OVERCAST | DSM_RULE_MOONLIGHT);
    CHECK(strcmp(buf, "overcast; moon up") == 0, "two rules: %s", buf);
    status_rules_text(buf, sizeof buf, DSM_RULE_BASELINE_IMMATURE);
    CHECK(strcmp(buf, "darkness not rated yet (no site baseline)") == 0, "baseline: %s", buf);
    status_rules_text(buf, sizeof buf, 1u << 20);
    CHECK(strcmp(buf, "rule bit 20") == 0, "an unknown bit is shown, never dropped: %s", buf);
    /* Every defined bit has words. */
    for (int bit = 0; bit <= 11; bit++) {
        status_rules_text(buf, sizeof buf, 1u << bit);
        CHECK(strncmp(buf, "rule bit", 8) != 0 && strcmp(buf, "none") != 0, "bit %d has no words: %s", bit, buf);
    }
    char tiny[8];
    int want = status_rules_text(tiny, sizeof tiny, DSM_RULE_OVERCAST | DSM_RULE_MOONLIGHT);
    CHECK(want == (int)strlen("overcast; moon up") && strlen(tiny) == 7, "like snprintf: %d %zu", want, strlen(tiny));
}

static void test_clear_night(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "clear.dsm");
    write_scene("clear-dark", SCENE_SECONDS, true, path);
    int rc;
    char *text = status(path, true, 0, &rc);
    if (text == NULL)
        return;
    CHECK(rc == 0, "rc %d:\n%s", rc, text);
    CHECK(strncmp(text, "state: GOOD", 11) == 0, "first line:\n%s", text);
    CHECK(strstr(text, "darkness not rated yet") != NULL, "why:\n%s", text);
    CHECK(strstr(text, "sky    ok") != NULL && strstr(text, "cloud  ok") != NULL && strstr(text, "env    ok") != NULL,
          "sensors:\n%s", text);
    CHECK(strstr(text, "supervisor: no heartbeat in this file") != NULL, "no dskyd yet:\n%s", text);
    CHECK(strstr(text, "SYNTHETIC") != NULL, "made-up data must say so:\n%s", text);
    CHECK(strstr(text, "(replay)") != NULL, "a replay must say it is one:\n%s", text);
    free(text);
    unlink(path);
}

/* The demo-day case: the IR sensor is unplugged. */
static void test_ir_unplugged(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "unplug.dsm");
    write_scene("ir-missing", 3300, true, path);      /* the IR is gone from 3000 s */
    int rc;
    char *text = status(path, true, 0, &rc);
    if (text == NULL)
        return;
    CHECK(rc == 0, "the hub is reporting, so 0: %d", rc);
    CHECK(strncmp(text, "state: UNKNOWN", 14) == 0, "first line:\n%s", text);
    CHECK(strstr(text, "a sensor is missing") != NULL, "why:\n%s", text);
    CHECK(strstr(text, "cloud  STALE") != NULL, "cloud:\n%s", text);
    CHECK(strstr(text, "last fault: read failed (errno 121)") != NULL, "the fault:\n%s", text);
    CHECK(strstr(text, "sky    ok") != NULL, "the others keep going:\n%s", text);
    free(text);
    unlink(path);
}

static void test_overcast_reasons(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "overcast.dsm");
    write_scene("overcast-dark", SCENE_SECONDS, true, path);
    int rc;
    char *text = status(path, true, 0, &rc);
    if (text != NULL) {
        CHECK(strncmp(text, "state: POOR", 11) == 0 && strstr(text, "why:   overcast") != NULL, "overcast:\n%s", text);
        CHECK(strstr(text, "since ") != NULL && strstr(text, "confidence ") != NULL, "since and confidence:\n%s",
              text);
    }
    free(text);
    unlink(path);
}

/* No fusiond at all: never guess a state. */
static void test_hub_never_ran(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "nohub.dsm");
    write_scene("clear-dark", 600, false, path);
    int rc;
    char *text = status(path, true, 0, &rc);
    if (text != NULL) {
        CHECK(rc == 2, "rc %d", rc);
        CHECK(strncmp(text, "state: UNKNOWN (hub not reporting)", 34) == 0, "first line:\n%s", text);
        CHECK(strstr(text, "no state reported in this file") != NULL, "nothing to fall back on:\n%s", text);
    }
    free(text);
    unlink(path);
}

/* fusiond went quiet: say so, and what it said last. */
static void test_hub_went_silent(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "silent.dsm");
    write_scene("clear-dark", 3600, true, path);
    int rc;
    /* Live mode: "now" is 10 minutes after fusiond last wrote. */
    uint64_t hub_s = last_hub_s(path);
    CHECK(hub_s > SCENE_MONO0, "the file has fusiond records: %llu", (unsigned long long)hub_s);
    char *text = status(path, false, hub_s + 600, &rc);
    if (text != NULL) {
        CHECK(rc == 2, "rc %d", rc);
        CHECK(strncmp(text, "state: UNKNOWN (hub not reporting)", 34) == 0, "first line:\n%s", text);
        CHECK(strstr(text, "last reported: GOOD") != NULL, "what it last said:\n%s", text);
        CHECK(strstr(text, "(replay)") == NULL, "live mode is not a replay:\n%s", text);
    }
    free(text);

    /* 4 minutes after fusiond last wrote: still within the 5-minute allowance. */
    text = status(path, false, hub_s + 240, &rc);
    if (text != NULL)
        CHECK(rc == 0 && strncmp(text, "state: GOOD", 11) == 0, "4 min is fine: rc %d\n%s", rc, text);
    free(text);

    /* "Now" earlier than the records: they are from before a reboot. */
    text = status(path, false, 10, &rc);
    if (text != NULL)
        CHECK(rc == 2, "records from a previous boot can't be current: rc %d", rc);
    free(text);
    unlink(path);
}

static void test_heartbeat_shown(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "hb.dsm");
    write_scene_hb("clear-dark", 1800, true, 1200, path);    /* a heartbeat at 1200 s, the file ends at 1800 s */
    int rc;
    char *text = status(path, true, 0, &rc);
    if (text != NULL)
        CHECK(strstr(text, "supervisor: last heartbeat 10 min ago") != NULL, "heartbeat:\n%s", text);
    free(text);
    unlink(path);
}

static struct dsm_record rec(uint16_t source, uint16_t kind, uint64_t at_s, int32_t v0, int32_t v1, int32_t v2)
{
    struct dsm_record r;
    record_init(&r, kind, source);
    r.t_mono_ns = (SCENE_MONO0 + at_s) * S;
    r.t_real_ns = (1795078800ull + at_s) * S;     /* 09:00 UTC + at_s */
    r.flags = kind == DSM_KIND_SAMPLE ? DSM_FLAG_VALID : 0;
    r.v[0] = v0;
    r.v[1] = v1;
    r.v[2] = v2;
    record_seal(&r);
    return r;
}

/* A file built by hand to pin three rules:
 * - fusiond counts as reporting while it writes FEATUREs, even with its last
 *   STATE 6 minutes old (STATE comes only on a change or every 10 minutes);
 * - "since" is when the state last changed, not when it was last written;
 * - a sensor is stale after 3 of its periods, seconds not minutes. */
static void test_handmade(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "hand.dsm");
    unlink(path);
    struct dsm_store *s;
    if (store_open(path, &s) != STORE_OK) {
        CHECK(0, "store_open");
        return;
    }
    struct dsm_record r[] = {
        rec(DSM_SRC_FUSIOND, DSM_KIND_STATE, 0, DSM_STATE_GOOD, 0, 900),
        rec(DSM_SRC_FUSIOND, DSM_KIND_STATE, 100, DSM_STATE_POOR, DSM_RULE_OVERCAST, 800),     /* 09:01:40 */
        rec(DSM_SRC_FUSIOND, DSM_KIND_STATE, 700, DSM_STATE_POOR, DSM_RULE_OVERCAST, 800),
        rec(DSM_SRC_FUSIOND, DSM_KIND_FEATURE, 1000, DSM_FEAT_DT, 5000, 60),
        rec(DSM_SRC_CLOUDD, DSM_KIND_SAMPLE, 1040, 15000, 20000, 0),
    };
    for (size_t i = 0; i < sizeof r / sizeof r[0]; i++)
        store_append(s, &r[i]);
    store_close(s);

    int rc;
    char *text = status(path, false, SCENE_MONO0 + 1050, &rc);    /* live, 10 s after the last record */
    if (text != NULL) {
        CHECK(rc == 0, "writing features = reporting: rc %d\n%s", rc, text);
        CHECK(strncmp(text, "state: POOR  since 09:01 (15 min)  confidence 0.80", 50) == 0, "first line:\n%s", text);
        CHECK(strstr(text, "cloud  STALE") != NULL, "cloud silent 10 s, more than 3 x 1 s:\n%s", text);
        CHECK(strstr(text, "sky    never") != NULL, "a sensor with no samples at all:\n%s", text);
        CHECK(strstr(text, "WARNING: SYNTHETIC") == NULL, "no synthetic records, no warning:\n%s", text);
    }
    free(text);
    unlink(path);
}

static void test_refusals(void)
{
    char path[300];
    int rc;
    path_in_dir(path, sizeof path, "missing.dsm");
    unlink(path);
    char *text = status(path, true, 0, &rc);
    CHECK(rc == 1 && text != NULL && strstr(text, "missing.dsm") != NULL, "missing: rc %d", rc);
    free(text);

    path_in_dir(path, sizeof path, "foreign.dsm");
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        fputs("not a store file, but long enough to have a header in it\n", f);
        fclose(f);
    }
    text = status(path, true, 0, &rc);
    CHECK(rc == 1 && text != NULL && strstr(text, "not a store file") != NULL, "foreign: rc %d", rc);
    free(text);
    unlink(path);
}

void test_status(void)
{
    const char *tmp = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/dsm-status-%ld", tmp != NULL && *tmp ? tmp : "/tmp", (long)getpid());
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
        CHECK(0, "mkdir(%s) failed", dir);
        return;
    }
    const char *old = getenv("TZ");
    char saved[64] = "";
    if (old != NULL)
        snprintf(saved, sizeof saved, "%s", old);
    setenv("TZ", "UTC0", 1);
    tzset();
    FILE *quiet = tmpfile();       /* the hub logs its state changes */
    log_init("fusiond", quiet);

    test_rules_in_words();
    test_clear_night();
    test_ir_unplugged();
    test_overcast_reasons();
    test_hub_never_ran();
    test_hub_went_silent();
    test_heartbeat_shown();
    test_handmade();
    test_refusals();

    log_init("dsm-test", NULL);
    if (quiet != NULL)
        fclose(quiet);
    if (old != NULL)
        setenv("TZ", saved, 1);
    else
        unsetenv("TZ");
    tzset();
    rmdir(dir);
}
