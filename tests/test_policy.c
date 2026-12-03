#include "check.h"
#include "suites.h"
#include "super/policy.h"

#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#define S 1000000000ull

/* Real wait statuses, made by real children, so the test doesn't depend on
 * how this system encodes them. */
static int status_of_exit(int code)
{
    pid_t pid = fork();
    if (pid == 0)
        _exit(code);
    int st = 0;
    waitpid(pid, &st, 0);
    return st;
}

static int status_of_signal(int sig)
{
    pid_t pid = fork();
    if (pid == 0) {
        signal(sig, SIG_DFL);
        raise(sig);
        _exit(99);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    return st;
}

static void test_classify_exits(void)
{
    int killed = status_of_signal(SIGKILL), segv = status_of_signal(SIGSEGV);
    CHECK(policy_classify(killed, true, false) == EXIT_KIND_CRASH, "kill -9 is a crash");
    CHECK(policy_classify(segv, false, false) == EXIT_KIND_CRASH, "a segfault is a crash");
    CHECK(policy_classify(status_of_exit(3), true, false) == EXIT_KIND_ABSENT, "exit 3 from a sensor: absent");
    CHECK(policy_classify(status_of_exit(3), false, false) == EXIT_KIND_CRASH,
          "exit 3 from stored or fusiond means nothing special: a crash");
    CHECK(policy_classify(status_of_exit(1), true, false) == EXIT_KIND_CRASH, "exit 1: crash");
    CHECK(policy_classify(status_of_exit(2), false, false) == EXIT_KIND_CRASH, "exit 2 (stored write failure): crash");
    CHECK(policy_classify(status_of_exit(0), true, false) == EXIT_KIND_CRASH, "exit 0 nobody asked for: crash");
    CHECK(policy_classify(status_of_exit(0), true, true) == EXIT_KIND_STOPPED, "exit 0 while shutting down: stopped");
    CHECK(policy_classify(killed, true, true) == EXIT_KIND_STOPPED, "anything while shutting down: stopped");
}

static void test_first_start(void)
{
    struct child_policy p;
    policy_init(&p);
    CHECK(p.state == CHILD_NEW && policy_due(&p, 0), "a new child is due at once");
    policy_started(&p, 10 * S);
    CHECK(p.state == CHILD_RUNNING && p.run == 0 && !policy_due(&p, 11 * S), "running: state %d run %u", p.state,
          p.run);
}

static void test_backoff_doubles_to_a_minute(void)
{
    struct child_policy p;
    policy_init(&p);
    uint64_t t = 100 * S;
    int want[] = { 1, 2, 4, 8, 16, 32, 60, 60 };
    /* Crashes spread out so they never make a storm (more than 300 s apart). */
    for (int i = 0; i < 8; i++) {
        policy_started(&p, t);
        CHECK(p.run == (uint32_t)i, "run %u, want %d", p.run, i);
        t += 5 * S;                               /* a short run: no reset */
        CHECK(policy_exited(&p, EXIT_KIND_CRASH, t) == REASON_RESTART, "crash %d restarts", i);
        CHECK(p.state == CHILD_BACKOFF && p.next_start_ns == t + (uint64_t)want[i] * S,
              "crash %d: waits %llu s, want %d", i, (unsigned long long)((p.next_start_ns - t) / S), want[i]);
        CHECK(!policy_due(&p, p.next_start_ns - 1) && policy_due(&p, p.next_start_ns), "due exactly then");
        t += 301 * S;
    }
    CHECK(p.crashes == 8, "crashes %u", p.crashes);
}

static void test_healthy_run_resets_backoff(void)
{
    struct child_policy p;
    policy_init(&p);
    uint64_t t = 100 * S;
    for (int i = 0; i < 3; i++) {                 /* backoff up to 8 s */
        policy_started(&p, t);
        policy_exited(&p, EXIT_KIND_CRASH, t + S);
        t += 400 * S;
    }
    policy_started(&p, t);
    policy_exited(&p, EXIT_KIND_CRASH, t + POLICY_HEALTHY_S * S);    /* ran a full minute */
    CHECK(p.next_start_ns == t + POLICY_HEALTHY_S * S + 1 * S, "back to 1 s after a healthy run: %llu",
          (unsigned long long)((p.next_start_ns - t) / S));
    t += 400 * S;
    policy_started(&p, t);
    policy_exited(&p, EXIT_KIND_CRASH, t + (POLICY_HEALTHY_S - 1) * S);   /* 59 s isn't healthy */
    CHECK(p.next_start_ns == t + (POLICY_HEALTHY_S - 1) * S + 2 * S, "then 2 s: %llu",
          (unsigned long long)((p.next_start_ns - t - (POLICY_HEALTHY_S - 1) * S) / S));
}

static void test_absent_sensor(void)
{
    struct child_policy p;
    policy_init(&p);
    uint64_t t = 100 * S;
    /* Unplugged: every retry exits 3 again. Never a storm, always "absent". */
    for (int i = 0; i < 10; i++) {
        policy_started(&p, t);
        CHECK(policy_exited(&p, EXIT_KIND_ABSENT, t + 2 * S) == REASON_ABSENT, "retry %d must say absent", i);
        CHECK(p.state == CHILD_DEAD && p.next_start_ns == t + 2 * S + POLICY_RETRY_DEAD_S * S,
              "retry %d: dead, again in 60 s", i);
        /* And it really is tried again then: a replugged sensor must come back. */
        CHECK(!policy_due(&p, p.next_start_ns - 1) && policy_due(&p, p.next_start_ns), "retry %d is due at 60 s", i);
        t = p.next_start_ns;
    }
    CHECK(p.crashes == 0, "absent is not a crash: %u", p.crashes);
    /* Plugged back in: it runs. */
    policy_started(&p, t);
    CHECK(p.state == CHILD_RUNNING, "replugged: running");
}

static void test_storm(void)
{
    struct child_policy p;
    policy_init(&p);
    uint64_t t = 100 * S;
    enum policy_reason r = REASON_RESTART;
    for (int i = 0; i < POLICY_STORM_EXITS; i++) {
        policy_started(&p, t);
        t += 2 * S;
        r = policy_exited(&p, EXIT_KIND_CRASH, t);
        if (i < POLICY_STORM_EXITS - 1)
            CHECK(r == REASON_RESTART && p.state == CHILD_BACKOFF, "crash %d is not a storm yet", i);
        t = p.next_start_ns;
    }
    CHECK(r == REASON_STORM && p.state == CHILD_DEAD, "the 5th crash within 300 s is a storm: reason %d", r);

    /* Crashes spread past the window are not a storm. */
    policy_init(&p);
    t = 100 * S;
    for (int i = 0; i < POLICY_STORM_EXITS; i++) {
        policy_started(&p, t);
        r = policy_exited(&p, EXIT_KIND_CRASH, t + S);
        t += 76 * S;                               /* 5 crashes over 304 s */
    }
    CHECK(r == REASON_RESTART, "spread over more than 300 s: no storm, reason %d", r);

    /* Exactly 300 s from the first to the fifth counts as within. */
    policy_init(&p);
    t = 100 * S;
    for (int i = 0; i < POLICY_STORM_EXITS; i++) {
        policy_started(&p, t);
        r = policy_exited(&p, EXIT_KIND_CRASH, t + S);
        t += 75 * S;                               /* crashes at 101, 176, 251, 326, 401: 300 s */
    }
    CHECK(r == REASON_STORM, "exactly 300 s is a storm: reason %d", r);
}

static void test_shutdown(void)
{
    struct child_policy p;
    policy_init(&p);
    policy_started(&p, 100 * S);
    CHECK(policy_exited(&p, EXIT_KIND_STOPPED, 200 * S) == REASON_STOPPED && p.state == CHILD_STOPPED,
          "stopped: state %d", p.state);
    CHECK(!policy_due(&p, 10000 * S), "a stopped child is never due again");
}

void test_policy(void)
{
    test_classify_exits();
    test_first_start();
    test_backoff_doubles_to_a_minute();
    test_healthy_run_resets_backoff();
    test_absent_sensor();
    test_storm();
    test_shutdown();
}
