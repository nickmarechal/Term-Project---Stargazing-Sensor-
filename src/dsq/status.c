#include "dsq/status.h"

#include "analysis/features.h"
#include "analysis/statemachine.h"
#include "store/store.h"

#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>

#define NS_PER_S 1000000000ull

/* Each rule bit in words. Keep in step with enum dsm_rule in verdict.h. */
static const char *const RULE_WORDS[] = {
    "sun is up",                                 /* SUN_UP */
    "twilight",                                  /* TWILIGHT */
    "a sensor is missing",                       /* SENSOR_MISSING */
    "too little data",                           /* LOW_DATA */
    "darkness not rated yet (no site baseline)", /* BASELINE_IMMATURE */
    "clock not synced",                          /* CLOCK_UNSYNC */
    "overcast",                                  /* OVERCAST */
    "likely dew on the IR window",               /* DEW */
    "broken cloud",                              /* BROKEN_CLOUD */
    "brightness unstable",                       /* UNSTABLE_SKY */
    "moon up",                                   /* MOONLIGHT */
    "brighter than this site's good nights",     /* NOT_DARK_ENOUGH */
};
#define N_RULE_WORDS (int)(sizeof RULE_WORDS / sizeof RULE_WORDS[0])

/* snprintf rules, piece by piece: never past cap, len counts what was wanted. */
struct line {
    char *buf;
    size_t cap, len;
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

int status_rules_text(char *buf, size_t cap, uint32_t rules)
{
    struct line l = { buf, cap, 0 };
    if (cap > 0)
        buf[0] = '\0';
    if (rules == 0) {
        add(&l, "none");
        return (int)l.len;
    }
    const char *sep = "";
    for (int bit = 0; bit < 32; bit++) {
        if (!(rules & (1u << bit)))
            continue;
        if (bit < N_RULE_WORDS)
            add(&l, "%s%s", sep, RULE_WORDS[bit]);
        else
            add(&l, "%srule bit %d", sep, bit);    /* shown, never dropped */
        sep = "; ";
    }
    return (int)l.len;
}

/* What one pass over the file found. */
struct found {
    uint64_t records, synthetic;
    uint64_t last_mono, last_real;
    struct { bool have; uint64_t mono; bool valid; } sample[FEAT_SENSOR_COUNT];
    struct { bool have; uint64_t mono; int32_t code, err; } fault[FEAT_SENSOR_COUNT];
    bool hub_any;
    uint64_t hub_mono;              /* newest record of any kind from fusiond */
    bool state_any;
    struct dsm_record state;        /* newest STATE */
    uint64_t since_mono, since_real;
    bool hb_any;
    uint64_t hb_mono;
};

static int sensor_of(uint16_t source)
{
    switch (source) {
    case DSM_SRC_SKYD:   return FEAT_SENSOR_SKY;
    case DSM_SRC_CLOUDD: return FEAT_SENSOR_CLOUD;
    case DSM_SRC_ENVD:   return FEAT_SENSOR_ENV;
    default:             return -1;
    }
}

static void visit(const struct dsm_record *r, void *ctx)
{
    struct found *fd = ctx;
    fd->records++;
    if (r->flags & DSM_FLAG_SYNTHETIC)
        fd->synthetic++;
    fd->last_mono = r->t_mono_ns;
    fd->last_real = r->t_real_ns;

    int s = sensor_of(r->source_id);
    if (s >= 0 && r->kind == DSM_KIND_SAMPLE) {
        fd->sample[s].have = true;
        fd->sample[s].mono = r->t_mono_ns;
        fd->sample[s].valid = (r->flags & DSM_FLAG_VALID) != 0;
    } else if (s >= 0 && r->kind == DSM_KIND_FAULT) {
        fd->fault[s].have = true;
        fd->fault[s].mono = r->t_mono_ns;
        fd->fault[s].code = r->v[0];
        fd->fault[s].err = r->v[1];
    }
    if (r->source_id == DSM_SRC_FUSIOND) {
        fd->hub_any = true;
        fd->hub_mono = r->t_mono_ns;
        if (r->kind == DSM_KIND_STATE) {
            if (!fd->state_any || r->v[0] != fd->state.v[0]) {
                fd->since_mono = r->t_mono_ns;
                fd->since_real = r->t_real_ns;
            }
            fd->state_any = true;
            fd->state = *r;
        }
    }
    if (r->source_id == DSM_SRC_DSKYD && r->kind == DSM_KIND_HEARTBEAT) {
        fd->hb_any = true;
        fd->hb_mono = r->t_mono_ns;
    }
}

/* "12 s", "10 min", "3 h". */
static void age_text(char *buf, size_t cap, uint64_t seconds)
{
    if (seconds < 120)
        snprintf(buf, cap, "%llu s", (unsigned long long)seconds);
    else if (seconds < 120 * 60)
        snprintf(buf, cap, "%llu min", (unsigned long long)(seconds / 60));
    else
        snprintf(buf, cap, "%llu h", (unsigned long long)(seconds / 3600));
}

/* Age of something at time t as of now; false if it isn't in the past at all
 * (from before a reboot, or "now" is wrong), which never counts as fresh. */
static bool age_of(uint64_t now, uint64_t t, uint64_t *seconds)
{
    if (t > now)
        return false;
    *seconds = (now - t) / NS_PER_S;
    return true;
}

static void local_time(char *buf, size_t cap, uint64_t real_ns, const char *fmt)
{
    time_t sec = (time_t)(real_ns / NS_PER_S);
    struct tm tm;
    if (localtime_r(&sec, &tm) == NULL || strftime(buf, cap, fmt, &tm) == 0)
        snprintf(buf, cap, "time-unknown");
}

static const char *fault_words(int32_t code)
{
    switch (code) {
    case DSM_FAULT_READ:    return "read failed";
    case DSM_FAULT_CHIP_ID: return "wrong chip ID";
    default:                return "fault";
    }
}

static void print_sensors(const struct found *fd, uint64_t now, FILE *out)
{
    static const char *const names[FEAT_SENSOR_COUNT] = { "sky", "cloud", "env" };
    char age[32];
    fprintf(out, "sensors:\n");
    for (int i = 0; i < FEAT_SENSOR_COUNT; i++) {
        uint64_t sec = 0;
        uint64_t limit_s = 3ull * (uint64_t)features_period_ms((enum feat_sensor)i) / 1000;
        bool fresh = fd->sample[i].have && age_of(now, fd->sample[i].mono, &sec) && sec <= limit_s;

        fprintf(out, "  %-6s %-5s", names[i], !fd->sample[i].have ? "never" : fresh ? "ok" : "STALE");
        if (fd->sample[i].have && age_of(now, fd->sample[i].mono, &sec)) {
            age_text(age, sizeof age, sec);
            fprintf(out, "  last sample %s ago%s", age, fd->sample[i].valid ? "" : " (not valid)");
        }
        /* A fault newer than the last sample is the current story. */
        if (fd->fault[i].have && (!fd->sample[i].have || fd->fault[i].mono > fd->sample[i].mono)
            && age_of(now, fd->fault[i].mono, &sec)) {
            age_text(age, sizeof age, sec);
            fprintf(out, "; last fault: %s (errno %d) %s ago", fault_words(fd->fault[i].code), (int)fd->fault[i].err,
                    age);
        }
        fprintf(out, "\n");
    }
}

int status_file(const char *path, bool replay, uint64_t now_mono_ns, FILE *out, FILE *err)
{
    struct found fd;
    struct store_recovery rec;
    memset(&fd, 0, sizeof fd);

    enum store_status st = store_scan(path, visit, &fd, &rec);
    if (st == STORE_ERR_FORMAT) {
        fprintf(err, "dsq status: %s: not a store file\n", path);
        return 1;
    }
    if (st != STORE_OK) {
        fprintf(err, "dsq status: %s: %s\n", path, strerror(errno));
        return 1;
    }

    uint64_t now = replay ? fd.last_mono : now_mono_ns;
    uint64_t sec = 0;
    char words[512], when[40], age[32];

    /* Is fusiond still writing? Its FEATUREs come every 150 s. */
    bool hub_ok = fd.hub_any && age_of(now, fd.hub_mono, &sec) && sec <= STATUS_HUB_SILENT_S;

    if (hub_ok && fd.state_any) {
        uint64_t held = 0;
        age_of(now, fd.since_mono, &held);
        local_time(when, sizeof when, fd.since_real, "%H:%M");
        age_text(age, sizeof age, held);
        status_rules_text(words, sizeof words, (uint32_t)fd.state.v[1]);
        fprintf(out, "state: %s  since %s (%s)  confidence %.2f\n", sm_state_name((enum dsm_state)fd.state.v[0]),
                when, age, fd.state.v[2] / 1000.0);
        fprintf(out, "why:   %s\n", words);
    } else {
        fprintf(out, "state: UNKNOWN (hub not reporting)\n");
        if (fd.state_any) {
            uint64_t ago = 0;
            bool past = age_of(now, fd.state.t_mono_ns, &ago);
            age_text(age, sizeof age, ago);
            fprintf(out, "last reported: %s, %s%s\n", sm_state_name((enum dsm_state)fd.state.v[0]),
                    past ? age : "before a reboot", past ? " ago" : "");
        } else {
            fprintf(out, "no state reported in this file\n");
        }
    }

    print_sensors(&fd, now, out);

    if (fd.hb_any && age_of(now, fd.hb_mono, &sec)) {
        age_text(age, sizeof age, sec);
        fprintf(out, "supervisor: last heartbeat %s ago\n", age);
    } else {
        fprintf(out, "supervisor: no heartbeat in this file\n");
    }

    local_time(when, sizeof when, fd.last_real, "%Y-%m-%d %H:%M:%S %z");
    fprintf(out, "as of: %s%s; %llu records\n", replay ? "the file's last record, " : "now; newest record ", when,
            (unsigned long long)fd.records);
    if (replay)
        fprintf(out, "(replay)\n");
    if (fd.synthetic > 0)
        fprintf(out, "WARNING: SYNTHETIC input: %llu of %llu records are made-up or replayed data, not evidence.\n",
                (unsigned long long)fd.synthetic, (unsigned long long)fd.records);
    return hub_ok && fd.state_any ? 0 : 2;
}
