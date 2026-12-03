/* fusiond: turns what's in the store file into the night's verdict.
 *
 *   fusiond <store-file> <stored-socket> [run]
 *
 * Every HUB_TICK_S seconds: read the records added since last time (read-only,
 * safe while stored writes), run the hub (features, ephemeris, classify(),
 * state machine), and send its FEATURE and STATE records to stored. A state
 * change is logged. SIGTERM or SIGINT: exit 0. Linux only (the socket to
 * stored). Owner: Nick (docs/d3-plan.md). */
#define _DEFAULT_SOURCE   /* ntp_adjtime() in <sys/timex.h> */

#include "common/log.h"
#include "fusiond/hub.h"
#include "fusiond/tail.h"
#include "store/store_client.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/timex.h>
#include <time.h>

static volatile sig_atomic_t stop;

static void on_signal(int sig)
{
    (void)sig;
    stop = 1;
}

static uint64_t now_ns(clockid_t clk)
{
    struct timespec ts;
    if (clock_gettime(clk, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* Whether the kernel's clock is synced (by NTP, or later the RTC). Without it,
 * the wall-clock time and so the sun and moon can't be trusted. */
static bool clock_synced(void)
{
    struct timex tx;
    memset(&tx, 0, sizeof tx);       /* modes = 0: only read */
    int st = ntp_adjtime(&tx);
    return st != -1 && st != TIME_ERROR && !(tx.status & STA_UNSYNC);
}

/* Sends what the hub emits. Logs only when stored goes away or comes back. */
struct out {
    struct store_client *client;
    bool up;
};

static void send_record(const struct dsm_record *r, void *ctx)
{
    struct out *o = ctx;
    bool sent = store_client_send(o->client, r) == 0;
    if (sent != o->up) {
        if (sent)
            log_msg(LVL_INFO, "stored_up", NULL);
        else
            log_msg(LVL_WARN, "stored_down", "dropped=%llu",
                    (unsigned long long)store_client_dropped(o->client));
        o->up = sent;
    }
}

static void push_record(const struct dsm_record *r, void *ctx)
{
    hub_push(ctx, r);
}

/* Reads everything new into the hub. Logs only when the file becomes
 * unreadable or readable again. */
static void read_new(struct tail *t, struct hub *h, bool *readable)
{
    for (int tries = 0; tries < 2; tries++) {
        enum tail_result res = tail_read(t, push_record, h, NULL);
        if (res == TAIL_RESTARTED) {
            hub_reset(h);           /* logs why; then read it from the start */
            continue;
        }
        bool ok = res == TAIL_OK;
        if (ok != *readable) {
            if (ok)
                log_msg(LVL_INFO, "store_readable", "file=%s", t->path);
            else
                log_msg(LVL_WARN, "store_unreadable", "file=%s errno=%d", t->path, errno);
            *readable = ok;
        }
        return;
    }
}

int main(int argc, char **argv)
{
    log_init("fusiond", stderr);
    if (argc < 3 || argc > 4) {
        log_msg(LVL_ERROR, "usage", "args=\"<store-file> <stored-socket> [run]\"");
        return 1;
    }
    uint32_t run = argc == 4 ? (uint32_t)strtoul(argv[3], NULL, 10) : 0;

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;           /* no SA_RESTART: the sleep wakes up */
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    struct tail tail;
    if (tail_init(&tail, argv[1]) != 0) {
        log_msg(LVL_ERROR, "path_too_long", "file=%s", argv[1]);
        return 1;
    }
    struct out out = { store_client_new(argv[2]), true };
    if (out.client == NULL) {
        log_msg(LVL_ERROR, "client_fail", "errno=%d", errno);
        return 1;
    }
    struct hub *hub = hub_new(classify, send_record, &out);
    if (hub == NULL) {
        log_msg(LVL_ERROR, "out_of_memory", NULL);
        store_client_free(out.client);
        return 1;
    }

    hub_start(hub, run, now_ns(CLOCK_MONOTONIC), now_ns(CLOCK_REALTIME));
    log_msg(LVL_INFO, "start", "run=%u file=%s tick_s=%d", run, tail.path, HUB_TICK_S);

    bool readable = true, synced = true;
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    while (!stop) {
        next.tv_sec += HUB_TICK_S;      /* absolute deadlines: no drift */
        if (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL) != 0)
            continue;                   /* a signal: the loop test sees stop */

        read_new(&tail, hub, &readable);
        bool now_synced = clock_synced();
        if (now_synced != synced) {
            if (now_synced)
                log_msg(LVL_INFO, "clock_synced", NULL);
            else
                log_msg(LVL_WARN, "clock_unsync", NULL);
            synced = now_synced;
        }
        hub_tick(hub, now_ns(CLOCK_MONOTONIC), now_ns(CLOCK_REALTIME), synced);
    }

    log_msg(LVL_INFO, "stop", "state=%s records_read=%llu dropped=%llu", sm_state_name(hub_state(hub)->state),
            (unsigned long long)tail.next, (unsigned long long)store_client_dropped(out.client));
    hub_free(hub);
    store_client_free(out.client);
    return 0;
}
