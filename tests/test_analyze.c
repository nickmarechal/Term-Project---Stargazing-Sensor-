#include "check.h"
#include "suites.h"
#include "scenes.h"
#include "dsq/analyze.h"
#include "store/store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define NS 1000000000ull

static char dir[256];

static void path_in_dir(char *buf, size_t cap, const char *name)
{
    snprintf(buf, cap, "%s/%s", dir, name);
}

/* Runs analyze_file and returns its whole output (caller frees), or NULL. */
static char *run(const char *path, unsigned every, int *rc, char *errbuf, size_t errcap)
{
    FILE *out = tmpfile(), *err = tmpfile();
    if (out == NULL || err == NULL) {
        CHECK(0, "tmpfile failed");
        if (out) fclose(out);
        if (err) fclose(err);
        return NULL;
    }
    *rc = analyze_file(path, every, out, err);

    long n = ftell(out);
    char *text = malloc((size_t)n + 1);
    rewind(out);
    if (text != NULL) {
        size_t got = fread(text, 1, (size_t)n, out);
        text[got] = '\0';
    }
    size_t e = 0;
    if (errcap > 0) {
        rewind(err);
        e = fread(errbuf, 1, errcap - 1, err);
        errbuf[e] = '\0';
    }
    fclose(out);
    fclose(err);
    return text;
}

static int count(const char *text, const char *what)
{
    int n = 0;
    for (const char *p = text; (p = strstr(p, what)) != NULL; p += strlen(what))
        n++;
    return n;
}

/* The last line that starts with a time (not the header or the summary). */
static const char *last_data_line(const char *text, char *buf, size_t cap)
{
    const char *found = NULL;
    for (const char *p = text; *p; ) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > 4 && p[0] == '2' && p[4] == '-')
            found = p;
        p += len + (end ? 1 : 0);
    }
    if (found == NULL)
        return "";
    size_t len = strcspn(found, "\n");
    if (len >= cap)
        len = cap - 1;
    memcpy(buf, found, len);
    buf[len] = '\0';
    return buf;
}

static struct feat_snapshot all_good(void)
{
    struct feat_snapshot f;
    memset(&f, 0, sizeof f);
    f.sky_rel = (struct feat_value){ true, 13.4123, 12 };
    f.sky_sigma = (struct feat_value){ true, 0.0149, 360 };
    f.d_t = (struct feat_value){ true, 22.04, 60 };
    f.d_t_corr = f.d_t;
    f.d_t_sigma = (struct feat_value){ true, 0.031, 1800 };
    f.dew_margin = (struct feat_value){ true, 10.83, 30 };
    f.press_trend = (struct feat_value){ true, 9.6, 1080 };
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++) {
        f.health[i].seen = true;
        f.health[i].completeness = 1.0;
    }
    f.health[FEAT_SENSOR_ENV].completeness = 0.974;
    return f;
}

static void test_line_all_values(void)
{
    struct feat_snapshot f = all_good();
    struct ephem_pos sky = { -45.23, -20.06, 0.123 };
    char buf[256];
    /* 2026-11-19 09:10:00 UTC */
    analyze_format_line(buf, sizeof buf, 1795079400ull * NS, true, &sky, &f);
    const char *want = "2026-11-19 09:10 +0000  sun -45.2 moon -20.1/12%  sky 13.41 sd 0.01"
                       "  dT 22.0 sd 0.03  dew 10.8  dP +10  stale -  data 100/100/97%";
    CHECK(strcmp(buf, want) == 0, "line\n   got: %s\n  want: %s", buf, want);

    f.synthetic = true;
    analyze_format_line(buf, sizeof buf, 1795079400ull * NS, true, &sky, &f);
    CHECK(strstr(buf, "  SYNTHETIC") != NULL && strcmp(buf + strlen(buf) - 9, "SYNTHETIC") == 0,
          "every synthetic line must say so at the end: %s", buf);
}

static void test_line_nothing_known(void)
{
    struct feat_snapshot f;
    memset(&f, 0, sizeof f);
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++)
        f.health[i].stale = true;
    struct ephem_pos sky = { -45.23, -20.06, 0.123 };
    char buf[256];
    analyze_format_line(buf, sizeof buf, 1795079400ull * NS, false, &sky, &f);
    const char *want = "2026-11-19 09:10 +0000  sun ? moon ?  sky -- sd --"
                       "  dT -- sd --  dew --  dP --  stale sky,cloud,env  data 0/0/0%";
    CHECK(strcmp(buf, want) == 0, "line\n   got: %s\n  want: %s", buf, want);
}

static void test_line_negative_trend_and_short_buffer(void)
{
    struct feat_snapshot f = all_good();
    f.press_trend.value = -61.4;
    f.health[FEAT_SENSOR_CLOUD].stale = true;
    struct ephem_pos sky = { -45.23, 3.5, 0.83 };
    char buf[256];
    analyze_format_line(buf, sizeof buf, 1795079400ull * NS, true, &sky, &f);
    CHECK(strstr(buf, "dP -61") != NULL && strstr(buf, "moon 3.5/83%") != NULL
              && strstr(buf, "stale cloud ") != NULL,
          "got: %s", buf);

    char tiny[16];
    int want = analyze_format_line(tiny, sizeof tiny, 1795079400ull * NS, true, &sky, &f);
    CHECK(want > 15 && strlen(tiny) == 15, "like snprintf: wanted %d, kept %zu", want, strlen(tiny));
}

static char *analyze_scene(const char *scene, unsigned every, int *rc)
{
    char path[300];
    path_in_dir(path, sizeof path, "scene.dsm");
    unlink(path);
    if (scene_write(scene, path) < 0) {
        CHECK(0, "scene_write %s: errno %d", scene, errno);
        return NULL;
    }
    char err[256];
    char *text = run(path, every, rc, err, sizeof err);
    unlink(path);
    return text;
}

static void test_scene_output(void)
{
    int rc;
    char line[512];
    char *text = analyze_scene("clear-dark", 10, &rc);
    if (text == NULL)
        return;
    CHECK(rc == 0, "rc %d", rc);
    CHECK(strncmp(text, "WARNING: SYNTHETIC", 18) == 0, "the warning must come first:\n%.200s", text);
    CHECK(strstr(text, "no verdict") != NULL, "it must say there's no verdict yet");
    /* 09:00 to 11:00 UTC every 10 min: 09:10 ... 11:00 is 12 lines. The file
     * ends at exactly 11:00, so no separate end line repeats it. */
    CHECK(count(text, "  sun ") == 12, "lines: %d\n%s", count(text, "  sun "), text);
    CHECK(count(text, "11:00 +0000") == 1, "the last moment printed once:\n%s", text);
    CHECK(count(text, "SYNTHETIC") == 12 + 2, "every line plus the warning and summary: %d",
          count(text, "SYNTHETIC"));
    CHECK(strstr(text, "2026-11-19 09:10 +0000") != NULL, "first line on the wall clock");
    CHECK(strstr(text, "9363 records") != NULL, "summary:\n%s", text);
    last_data_line(text, line, sizeof line);
    CHECK(strstr(line, "dT 22.0") != NULL && strstr(line, "stale -") != NULL, "last line: %s", line);
    free(text);

    text = analyze_scene("overcast-dark", 10, &rc);
    if (text == NULL)
        return;
    last_data_line(text, line, sizeof line);
    CHECK(strstr(line, "dT 3.0") != NULL && strstr(line, "dP -6") != NULL, "overcast: %s", line);
    free(text);

    text = analyze_scene("ir-missing", 10, &rc);
    if (text == NULL)
        return;
    CHECK(strstr(text, "09:55 +0000") == NULL, "every 10 min: no 09:55 line");
    CHECK(strstr(text, "2026-11-19 10:00 +0000") != NULL && strstr(strstr(text, "2026-11-19 10:00 +0000"),
                                                                   "stale cloud ") != NULL,
          "cloud is stale at 10:00 (gone 09:50-10:00):\n%s", text);
    free(text);

    text = analyze_scene("clear-dark", 60, &rc);
    if (text == NULL)
        return;
    CHECK(count(text, "  sun ") == 2, "every 60 min: 10:00, 11:00: %d", count(text, "  sun "));
    free(text);
}

static void write_records(const char *path, const struct dsm_record *r, int n)
{
    struct dsm_store *s;
    unlink(path);
    if (store_open(path, &s) != STORE_OK) {
        CHECK(0, "store_open");
        return;
    }
    for (int i = 0; i < n; i++)
        store_append(s, &r[i]);
    store_close(s);
}

static struct dsm_record cloud(uint64_t mono_s, uint64_t real_s, uint16_t flags, uint32_t seq)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_SAMPLE, DSM_SRC_CLOUDD);
    r.t_mono_ns = mono_s * NS;
    r.t_real_ns = real_s * NS;
    r.flags = DSM_FLAG_VALID | flags;
    r.v[0] = 5000;
    r.v[1] = 20000;
    r.seq = seq;
    record_seal(&r);
    return r;
}

/* A long gap must print one note, not hundreds of empty lines. */
static void test_gap_is_one_line(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "gap.dsm");
    struct dsm_record r[2] = {
        cloud(100, 1795079400, 0, 1),
        cloud(100 + 3 * 86400, 1795079400 + 3 * 86400, 0, 2),   /* three days later */
    };
    write_records(path, r, 2);
    int rc;
    char err[256];
    char *text = run(path, 10, &rc, err, sizeof err);
    if (text != NULL) {
        CHECK(rc == 0, "rc %d", rc);
        CHECK(count(text, "  sun ") <= 3, "lines: %d\n%s", count(text, "  sun "), text);
        CHECK(strstr(text, "no records for") != NULL, "the gap must be named:\n%s", text);
        CHECK(strstr(text, "WARNING: SYNTHETIC") == NULL, "real records: no warning");
    }
    free(text);
    unlink(path);
}

static void test_unsynced_clock_hides_the_sky(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "unsync.dsm");
    struct dsm_record r[3] = {
        cloud(100, 1795079400, DSM_FLAG_CLOCK_UNSYNC, 1),
        cloud(101, 1795079401, DSM_FLAG_CLOCK_UNSYNC, 2),
        cloud(800, 1795080100, 0, 3),    /* synced by now */
    };
    write_records(path, r, 3);
    int rc;
    char err[256];
    char *text = run(path, 10, &rc, err, sizeof err);
    if (text != NULL) {
        CHECK(strstr(text, "09:20 +0000  sun ? moon ?") != NULL, "unsynced interval:\n%s", text);
        CHECK(strstr(text, "09:21 +0000  sun -") != NULL, "synced at the end:\n%s", text);
    }
    free(text);
    unlink(path);
}

/* A line shows the moment it is labeled with, from records before it. Here a
 * sensor goes quiet for 9 minutes, then a record lands exactly on 09:20:00.
 * The 09:20 line must still call the sensor stale. */
static void test_line_uses_only_earlier_records(void)
{
    char path[300];
    path_in_dir(path, sizeof path, "edge.dsm");
    struct dsm_record r[61];
    for (int i = 0; i < 60; i++)
        r[i] = cloud(100 + (uint64_t)i, 1795079400 + (uint64_t)i, 0, (uint32_t)i + 1);   /* 09:10:00-09:10:59 */
    r[60] = cloud(100 + 600, 1795079400 + 600, 0, 61);                                     /* 09:20:00 */
    write_records(path, r, 61);
    int rc;
    char err[256];
    char *text = run(path, 10, &rc, err, sizeof err);
    if (text != NULL) {
        const char *line = strstr(text, "09:20 +0000");
        /* Only cloudd sent anything, so all three are stale at 09:20. With the
         * 09:20:00 record counted, cloud would wrongly look fresh: "sky,env". */
        CHECK(line != NULL && strstr(line, "stale sky,cloud,env") != NULL
                  && strstr(line, "stale sky,cloud,env") < strchr(line, '\n'),
              "the 09:20 line must not include the 09:20:00 record:\n%s", text);
    }
    free(text);
    unlink(path);
}

static void test_refusals(void)
{
    int rc;
    char err[256], path[300];
    char *text;

    path_in_dir(path, sizeof path, "missing.dsm");
    unlink(path);
    text = run(path, 10, &rc, err, sizeof err);
    CHECK(rc == 1 && strstr(err, "missing.dsm") != NULL, "missing file: rc %d err %s", rc, err);
    free(text);

    path_in_dir(path, sizeof path, "foreign.dsm");
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        fputs("this is not a store file at all, just text\n", f);
        fclose(f);
    }
    text = run(path, 10, &rc, err, sizeof err);
    CHECK(rc == 1 && strstr(err, "not a store file") != NULL, "foreign file: rc %d err %s", rc, err);
    free(text);
    unlink(path);

    /* On a good file, so the minutes check itself is what refuses. */
    path_in_dir(path, sizeof path, "good.dsm");
    struct dsm_record one = cloud(100, 1795079400, 0, 1);
    write_records(path, &one, 1);
    text = run(path, 0, &rc, err, sizeof err);
    CHECK(rc == 1 && strstr(err, "minutes") != NULL, "0 minutes must be refused: rc %d err %s", rc, err);
    free(text);
    text = run(path, ANALYZE_MAX_MIN + 1, &rc, err, sizeof err);
    CHECK(rc == 1 && strstr(err, "minutes") != NULL, "more than a day must be refused: rc %d err %s", rc, err);
    free(text);
    text = run(path, ANALYZE_MAX_MIN, &rc, err, sizeof err);
    CHECK(rc == 0, "a day is allowed: rc %d err %s", rc, err);
    free(text);
    unlink(path);
}

void test_analyze(void)
{
    const char *tmp = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/dsm-analyze-%ld", tmp != NULL && *tmp ? tmp : "/tmp", (long)getpid());
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
        CHECK(0, "mkdir(%s) failed", dir);
        return;
    }

    /* Times print in local time; pin it so the expected lines hold anywhere. */
    const char *old = getenv("TZ");
    char saved[64] = "";
    if (old != NULL)
        snprintf(saved, sizeof saved, "%s", old);
    setenv("TZ", "UTC0", 1);
    tzset();

    test_line_all_values();
    test_line_nothing_known();
    test_line_negative_trend_and_short_buffer();
    test_scene_output();
    test_gap_is_one_line();
    test_unsynced_clock_hides_the_sky();
    test_line_uses_only_earlier_records();
    test_refusals();

    if (old != NULL)
        setenv("TZ", saved, 1);
    else
        unsetenv("TZ");
    tzset();
    rmdir(dir);
}
