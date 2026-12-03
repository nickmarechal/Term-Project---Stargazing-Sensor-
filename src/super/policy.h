#ifndef DSM_SUPER_POLICY_H
#define DSM_SUPER_POLICY_H

#include <stdbool.h>
#include <stdint.h>

/* dskyd's restart rules for one child, with no clock and no processes of its
 * own: dskyd tells it what happened and when, and it says what to do next.
 * Portable, so it's tested on a Mac. docs/d3-plan.md, "The supervisor".
 *
 *   exit 3 from a sensor program   sensor absent: DEAD, try again every 60 s
 *   a signal, 1, 2, or 0 unasked   a crash: restart after 1, 2, 4 ... 60 s;
 *                                  a run of 60 s or more resets it to 1 s
 *   5 crashes within 300 s         a storm: DEAD, try again every 60 s
 *   anything while shutting down   STOPPED, never restarted
 *
 * Absent exits don't count toward a storm: an unplugged sensor is retried
 * every 60 s and exits each time, and the log must say "absent", not "storm". */

#define POLICY_BACKOFF_MAX_S  60
#define POLICY_HEALTHY_S      60     /* a run this long resets the backoff */
#define POLICY_RETRY_DEAD_S   60
#define POLICY_STORM_EXITS    5
#define POLICY_STORM_WINDOW_S 300

#define EXIT_SENSOR_ABSENT 3         /* sensors/daemon.c */

enum child_state {
    CHILD_NEW,        /* never started */
    CHILD_RUNNING,
    CHILD_BACKOFF,    /* crashed; waiting to restart */
    CHILD_DEAD,       /* absent or a storm; trying again every 60 s */
    CHILD_STOPPED,    /* shut down on purpose */
};

enum exit_kind {
    EXIT_KIND_CRASH,
    EXIT_KIND_ABSENT,
    EXIT_KIND_STOPPED,
};

/* What policy_exited decided, for the log line. */
enum policy_reason {
    REASON_RESTART,     /* crash: restart after the backoff */
    REASON_ABSENT,      /* sensor absent */
    REASON_STORM,       /* too many crashes */
    REASON_STOPPED,     /* shutting down */
};

struct child_policy {
    enum child_state state;
    uint32_t run;             /* starts so far, before this one: 0, 1, 2 ... */
    uint32_t crashes;         /* all-time count, for the heartbeat */
    uint64_t started_ns;      /* when the current run began */
    uint64_t next_start_ns;   /* when to start again (BACKOFF, DEAD) */
    int backoff_s;            /* the delay the next crash will get */
    uint64_t crash_ns[POLICY_STORM_EXITS];   /* the latest crash times, a ring */
    int crash_count;          /* how many of crash_ns are filled */
    int crash_next;           /* where the next goes */
};

void policy_init(struct child_policy *p);

/* From a waitpid() status. is_sensor: a sensor program (only those can say
 * "absent"). shutting_down: dskyd is stopping everything on purpose. */
enum exit_kind policy_classify(int wait_status, bool is_sensor, bool shutting_down);

/* The child was just started. Its run number for the START record is p->run. */
void policy_started(struct child_policy *p, uint64_t now_ns);

/* The child exited. Sets the state and, if it should start again, when. */
enum policy_reason policy_exited(struct child_policy *p, enum exit_kind kind, uint64_t now_ns);

/* True if the child should be started now (NEW, or BACKOFF/DEAD and its time came). */
bool policy_due(const struct child_policy *p, uint64_t now_ns);

#endif
