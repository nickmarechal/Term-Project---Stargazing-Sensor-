#include "dsq/analyze.h"

#include "store/store.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

#define NS_PER_MIN 60000000000ull

/* Builds a line piece by piece with snprintf's rules: never writes past cap,
 * and len keeps counting what the whole line would need. */
struct line {
    char *buf;
    size_t cap;
    size_t len;
};

static void add(struct line *l, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t room = l->len < l->cap ? l->cap - l->len : 0;
    int n = vsnprintf(room > 0 ? l->buf + l->len : NULL, room, fmt, ap);
    va_end(ap);
    if (n > 0)
        l->len += (size_t)n;
}

static void add_value(struct line *l, const char *label, const struct feat_value *v, const char *fmt)
{
    add(l, "%s", label);
    if (v->ok)
        add(l, fmt, v->value);
    else
        add(l, "--");
}

int analyze_format_line(char *buf, size_t cap, uint64_t t_real_ns, bool clock_ok,
                        const struct ephem_pos *sky, const struct feat_snapshot *f)
{
    struct line l = { buf, cap, 0 };
    if (cap > 0)
        buf[0] = '\0';

    time_t sec = (time_t)(t_real_ns / 1000000000ull);
    struct tm tm;
    char when[40];
    if (localtime_r(&sec, &tm) == NULL || strftime(when, sizeof when, "%Y-%m-%d %H:%M %z", &tm) == 0)
        snprintf(when, sizeof when, "time-unknown");
    add(&l, "%s", when);

    /* Without a synced clock the sun and moon would be confidently wrong. */
    if (clock_ok)
        add(&l, "  sun %.1f moon %.1f/%ld%%", sky->sun_alt_deg, sky->moon_alt_deg,
            lround(sky->moon_illum * 100.0));
    else
        add(&l, "  sun ? moon ?");

    add_value(&l, "  sky ", &f->sky_rel, "%.2f");
    add_value(&l, " sd ", &f->sky_sigma, "%.2f");
    add_value(&l, "  dT ", &f->d_t, "%.1f");
    add_value(&l, " sd ", &f->d_t_sigma, "%.2f");
    add_value(&l, "  dew ", &f->dew_margin, "%.1f");
    add_value(&l, "  dP ", &f->press_trend, "%+.0f");

    static const char *const names[FEAT_SENSOR_COUNT] = { "sky", "cloud", "env" };
    add(&l, "  stale ");
    const char *sep = "";
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++)
        if (f->health[i].stale) {
            add(&l, "%s%s", sep, names[i]);
            sep = ",";
        }
    if (*sep == '\0')
        add(&l, "-");

    add(&l, "  data %ld/%ld/%ld%%", lround(f->health[0].completeness * 100.0),
        lround(f->health[1].completeness * 100.0), lround(f->health[2].completeness * 100.0));

    if (f->synthetic)
        add(&l, "  SYNTHETIC");
    return (int)l.len;
}

/* First pass: how many records, and how many are SYNTHETIC, so the warning
 * can go at the top before any line is printed. */
struct census {
    uint64_t records, synthetic;
};

static void count_one(const struct dsm_record *r, void *ctx)
{
    struct census *c = ctx;
    c->records++;
    if (r->flags & DSM_FLAG_SYNTHETIC)
        c->synthetic++;
}

struct run {
    struct features *f;
    FILE *out;
    uint64_t every_ns;
    uint64_t next_real;      /* wall-clock time of the next line; 0 before the first record */
    bool unsync;             /* a record since the last line had CLOCK_UNSYNC */
    uint64_t last_mono, last_real;
    uint64_t last_line_real;  /* wall-clock time of the last line printed */
    uint64_t records;
    long lines;
};

static void print_line(struct run *run, uint64_t real_ns, uint64_t mono_ns)
{
    const struct ephem_site site = EPHEM_SITE_FORT_COLLINS;
    struct ephem_pos sky;
    struct feat_snapshot snap;
    char buf[256];

    ephem_compute(&site, real_ns, &sky);
    features_get(run->f, mono_ns, &snap);
    analyze_format_line(buf, sizeof buf, real_ns, !run->unsync, &sky, &snap);
    fprintf(run->out, "%s\n", buf);
    run->unsync = false;
    run->last_line_real = real_ns;
    run->lines++;
}

/* The next whole interval strictly after t. */
static uint64_t after(uint64_t t, uint64_t every)
{
    return (t / every + 1) * every;
}

static void visit(const struct dsm_record *r, void *ctx)
{
    struct run *run = ctx;
    if (run->next_real == 0)
        run->next_real = after(r->t_real_ns, run->every_ns);

    /* Print every interval that ended before this record, using only the
     * records before it. The interval's monotonic time comes from this
     * record's own pairing of the two clocks. */
    while (r->t_real_ns >= run->next_real) {
        uint64_t behind = r->t_real_ns - run->next_real;
        print_line(run, run->next_real, r->t_mono_ns > behind ? r->t_mono_ns - behind : 0);
        run->next_real += run->every_ns;

        /* A long gap (device off, or the clock jumped) gets one note, not
         * hundreds of lines with nothing in them. */
        if (r->t_real_ns >= run->next_real + run->every_ns) {
            fprintf(run->out, "-- no records for %llu min --\n",
                    (unsigned long long)((r->t_real_ns - run->last_real) / NS_PER_MIN));
            run->next_real = after(r->t_real_ns, run->every_ns);
        }
    }

    features_push(run->f, r);
    if (r->flags & DSM_FLAG_CLOCK_UNSYNC)
        run->unsync = true;
    run->last_mono = r->t_mono_ns;
    run->last_real = r->t_real_ns;
    run->records++;
}

static int scan_failed(const char *path, enum store_status st, FILE *err)
{
    if (st == STORE_ERR_FORMAT)
        fprintf(err, "dsq analyze: %s: not a store file\n", path);
    else
        fprintf(err, "dsq analyze: %s: %s\n", path, strerror(errno));
    return 1;
}

int analyze_file(const char *path, unsigned every_min, FILE *out, FILE *err)
{
    if (every_min < 1 || every_min > ANALYZE_MAX_MIN) {
        fprintf(err, "dsq analyze: minutes must be 1 to %d\n", ANALYZE_MAX_MIN);
        return 1;
    }

    struct census census = { 0, 0 };
    struct store_recovery rec;
    enum store_status st = store_scan(path, count_one, &census, &rec);
    if (st != STORE_OK)
        return scan_failed(path, st, err);

    if (census.synthetic > 0)
        fprintf(out, "WARNING: SYNTHETIC input: %llu of %llu records are made-up or replayed data, "
                     "not evidence.\n",
                (unsigned long long)census.synthetic, (unsigned long long)census.records);
    fprintf(out, "dsq analyze %s: one line every %u min, local time; no verdict: the classifier "
                 "isn't written yet.\n",
            path, every_min);

    struct run run;
    memset(&run, 0, sizeof run);
    run.f = features_new();
    if (run.f == NULL) {
        fprintf(err, "dsq analyze: out of memory\n");
        return 1;
    }
    run.out = out;
    run.every_ns = (uint64_t)every_min * NS_PER_MIN;

    st = store_scan(path, visit, &run, &rec);
    if (st != STORE_OK) {
        features_free(run.f);
        return scan_failed(path, st, err);
    }
    /* Where the file ends, unless the last line already shows that moment. */
    if (run.records > 0 && run.last_real > run.last_line_real)
        print_line(&run, run.last_real, run.last_mono);

    fprintf(out, "%llu records, %ld lines; torn tail: %llu bytes (not modified)",
            (unsigned long long)run.records, run.lines, (unsigned long long)rec.cut_bytes);
    if (census.synthetic > 0)
        fprintf(out, "; %llu SYNTHETIC", (unsigned long long)census.synthetic);
    fprintf(out, "\n");
    features_free(run.f);
    return 0;
}
