#include "super/policy.h"

#include <string.h>
#include <sys/wait.h>

#define NS_PER_S 1000000000ull

void policy_init(struct child_policy *p)
{
    memset(p, 0, sizeof *p);
    p->state = CHILD_NEW;
    p->backoff_s = 1;
}

enum exit_kind policy_classify(int wait_status, bool is_sensor, bool shutting_down)
{
    if (shutting_down)
        return EXIT_KIND_STOPPED;          /* we asked for it, whatever it says */
    if (WIFEXITED(wait_status) && WEXITSTATUS(wait_status) == EXIT_SENSOR_ABSENT && is_sensor)
        return EXIT_KIND_ABSENT;
    return EXIT_KIND_CRASH;                /* a signal, any other code, or 0 nobody asked for */
}

void policy_started(struct child_policy *p, uint64_t now_ns)
{
    if (p->state != CHILD_NEW)
        p->run++;
    p->state = CHILD_RUNNING;
    p->started_ns = now_ns;
}

/* Remembers this crash; true if it makes POLICY_STORM_EXITS within the window. */
static bool storm(struct child_policy *p, uint64_t now_ns)
{
    p->crash_ns[p->crash_next] = now_ns;
    p->crash_next = (p->crash_next + 1) % POLICY_STORM_EXITS;
    if (p->crash_count < POLICY_STORM_EXITS)
        p->crash_count++;
    if (p->crash_count < POLICY_STORM_EXITS)
        return false;
    uint64_t oldest = p->crash_ns[p->crash_next];   /* the ring is full: next is the oldest */
    return now_ns - oldest <= (uint64_t)POLICY_STORM_WINDOW_S * NS_PER_S;
}

enum policy_reason policy_exited(struct child_policy *p, enum exit_kind kind, uint64_t now_ns)
{
    switch (kind) {
    case EXIT_KIND_STOPPED:
        p->state = CHILD_STOPPED;
        return REASON_STOPPED;

    case EXIT_KIND_ABSENT:
        /* Not a crash: no backoff, no storm count. Just look again in a minute. */
        p->state = CHILD_DEAD;
        p->next_start_ns = now_ns + (uint64_t)POLICY_RETRY_DEAD_S * NS_PER_S;
        return REASON_ABSENT;

    case EXIT_KIND_CRASH:
        break;
    }

    p->crashes++;
    if (now_ns - p->started_ns >= (uint64_t)POLICY_HEALTHY_S * NS_PER_S)
        p->backoff_s = 1;                  /* it was healthy for a while: start small again */

    if (storm(p, now_ns)) {
        p->state = CHILD_DEAD;
        p->next_start_ns = now_ns + (uint64_t)POLICY_RETRY_DEAD_S * NS_PER_S;
        return REASON_STORM;
    }

    p->state = CHILD_BACKOFF;
    p->next_start_ns = now_ns + (uint64_t)p->backoff_s * NS_PER_S;
    p->backoff_s = p->backoff_s * 2 > POLICY_BACKOFF_MAX_S ? POLICY_BACKOFF_MAX_S : p->backoff_s * 2;
    return REASON_RESTART;
}

bool policy_due(const struct child_policy *p, uint64_t now_ns)
{
    switch (p->state) {
    case CHILD_NEW:
        return true;
    case CHILD_BACKOFF:
    case CHILD_DEAD:
        return now_ns >= p->next_start_ns;
    default:
        return false;
    }
}
