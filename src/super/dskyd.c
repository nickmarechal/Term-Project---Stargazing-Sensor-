/* dskyd: the supervisor (mechanism E). Starts every other program, restarts
 * the ones that die by the rules in policy.h, writes an hourly heartbeat, and
 * stops everything in order on SIGTERM.
 *
 *   dskyd [--bin DIR] [--data DIR] [--run DIR] [--hb-first S] [--hb-every S]
 *
 * --bin: where stored, skyd, cloudd, envd and fusiond are (default: dskyd's
 * own directory). --data / --run: the store file and the socket (default
 * ~/dsm/data and ~/dsm/run). --hb-*: heartbeat timing, for tests.
 * Every child's stderr is dskyd's, so one log file tells the whole story.
 *
 * Portable except PR_SET_PDEATHSIG and /proc, which are Linux only. Started
 * by Nick (docs/d3-plan.md); mechanism E was Liam's on paper. */
#define _DEFAULT_SOURCE   /* sys/prctl.h, statvfs on some systems */

#include "common/log.h"
#include "common/record.h"
#include "store/store_client.h"
#include "super/policy.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#define NS_PER_S        1000000000ull
#define STORED_WAIT_S   5      /* for stored's socket at start */
#define STOP_WAIT_S     5      /* for children to exit after SIGTERM */
#define PATH_LEN        512

enum { C_STORED, C_SKYD, C_CLOUDD, C_ENVD, C_FUSIOND, N_CHILDREN };

struct child {
    const char *name;
    uint16_t source;           /* for the HEARTBEAT record's subject */
    bool is_sensor;
    pid_t pid;                 /* 0 when not running */
    struct child_policy policy;
};

static struct child children[N_CHILDREN] = {
    [C_STORED]  = { "stored",  DSM_SRC_STORED,  false, 0, { 0 } },
    [C_SKYD]    = { "skyd",    DSM_SRC_SKYD,    true,  0, { 0 } },
    [C_CLOUDD]  = { "cloudd",  DSM_SRC_CLOUDD,  true,  0, { 0 } },
    [C_ENVD]    = { "envd",    DSM_SRC_ENVD,    true,  0, { 0 } },
    [C_FUSIOND] = { "fusiond", DSM_SRC_FUSIOND, false, 0, { 0 } },
};

static char bin_dir[PATH_LEN], data_dir[PATH_LEN], run_dir[PATH_LEN];
static char store_path[PATH_LEN], sock_path[PATH_LEN];

/* Signals only set a flag and poke the self-pipe; the loop does the work. */
static volatile sig_atomic_t stop;
static int wake[2] = { -1, -1 };

static void poke(void)
{
    int saved = errno;
    char b = 1;
    ssize_t n = write(wake[1], &b, 1);   /* full pipe: already woken, fine */
    (void)n;
    errno = saved;
}

static void on_stop(int sig)
{
    (void)sig;
    stop = 1;
    poke();
}

static void on_child(int sig)
{
    (void)sig;
    poke();
}

static uint64_t now_ns(clockid_t clk)
{
    struct timespec ts;
    if (clock_gettime(clk, &ts) != 0)
        return 0;
    return (uint64_t)ts.tv_sec * NS_PER_S + (uint64_t)ts.tv_nsec;
}

static uint64_t mono(void)
{
    return now_ns(CLOCK_MONOTONIC);
}

static int set_flags(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    return fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 ? -1 : 0;
}

/* --- starting a child ---------------------------------------------------- */

static void spawn(struct child *c)
{
    /* Room for the folder, "/", and the longest name ("fusiond"). A cut-off
     * path would start the wrong program or none, so it is checked anyway. */
    char path[PATH_LEN + 16], run[16];
    int n = snprintf(path, sizeof path, "%s/%s", bin_dir, c->name);
    if (n < 0 || (size_t)n >= sizeof path) {
        log_msg(LVL_ERROR, "path_too_long", "name=%s bin=%s", c->name, bin_dir);
        policy_started(&c->policy, mono());
        policy_exited(&c->policy, EXIT_KIND_CRASH, mono());     /* logged, retried, ends as a storm */
        return;
    }
    snprintf(run, sizeof run, "%u", c->policy.state == CHILD_NEW ? 0u : c->policy.run + 1);

    char *argv[5] = { path, NULL, NULL, NULL, NULL };
    if (c == &children[C_STORED]) {
        argv[1] = store_path;
        argv[2] = sock_path;
    } else if (c == &children[C_FUSIOND]) {
        argv[1] = store_path;
        argv[2] = sock_path;
        argv[3] = run;
    } else {
        argv[1] = sock_path;
        argv[2] = run;
    }

    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        log_msg(LVL_ERROR, "fork_fail", "name=%s errno=%d", c->name, errno);
        policy_started(&c->policy, mono());
        policy_exited(&c->policy, EXIT_KIND_CRASH, mono());     /* try again after the backoff */
        return;
    }
    if (pid == 0) {
#ifdef __linux__
        /* If dskyd dies, the kernel sends us SIGTERM, so a restarted dskyd
         * starts a clean tree. If it died before this line ran, the parent is
         * already gone and no signal will ever come: leave now. */
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent)
            _exit(1);
#else
        (void)parent;
#endif
        /* "Ignored" survives exec; the child must get the normal SIGPIPE. */
        signal(SIGPIPE, SIG_DFL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        execv(path, argv);
        fprintf(stderr, "dskyd: exec %s: %s\n", path, strerror(errno));
        _exit(127);
    }
    c->pid = pid;
    policy_started(&c->policy, mono());
    log_msg(LVL_INFO, "started", "name=%s pid=%ld run=%u", c->name, (long)pid, c->policy.run);
}

static bool socket_ready(void)
{
    struct stat st;
    return stat(sock_path, &st) == 0 && S_ISSOCK(st.st_mode);
}

/* --- a child exited -------------------------------------------------------- */

static struct child *by_pid(pid_t pid)
{
    for (int i = 0; i < N_CHILDREN; i++)
        if (children[i].pid == pid)
            return &children[i];
    return NULL;
}

static void how(int status, char *buf, size_t cap)
{
    if (WIFSIGNALED(status))
        snprintf(buf, cap, "sig=%d", WTERMSIG(status));
    else if (WIFEXITED(status))
        snprintf(buf, cap, "code=%d", WEXITSTATUS(status));
    else
        snprintf(buf, cap, "status=%d", status);
}

static void reap(bool shutting_down)
{
    int status;
    pid_t pid;
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        struct child *c = by_pid(pid);
        if (c == NULL)
            continue;
        c->pid = 0;
        char why[32];
        how(status, why, sizeof why);
        uint64_t now = mono();
        enum policy_reason r = policy_exited(&c->policy, policy_classify(status, c->is_sensor, shutting_down), now);
        switch (r) {
        case REASON_RESTART:
            log_msg(LVL_WARN, "died", "name=%s pid=%ld %s run=%u restart_in_s=%llu", c->name, (long)pid, why,
                    c->policy.run, (unsigned long long)((c->policy.next_start_ns - now) / NS_PER_S));
            break;
        case REASON_ABSENT:
            log_msg(LVL_ERROR, "absent", "name=%s pid=%ld action=reprobe_%ds", c->name, (long)pid,
                    POLICY_RETRY_DEAD_S);
            break;
        case REASON_STORM:
            log_msg(LVL_ERROR, "storm", "name=%s pid=%ld %s state=DEAD action=reprobe_%ds", c->name, (long)pid, why,
                    POLICY_RETRY_DEAD_S);
            break;
        case REASON_STOPPED:
            log_msg(LVL_INFO, "exited", "name=%s pid=%ld %s", c->name, (long)pid, why);
            break;
        }
    }
}

/* --- heartbeat ------------------------------------------------------------- */

static const char *state_name(enum child_state s)
{
    switch (s) {
    case CHILD_NEW:     return "NEW";
    case CHILD_RUNNING: return "RUNNING";
    case CHILD_BACKOFF: return "BACKOFF";
    case CHILD_DEAD:    return "DEAD";
    case CHILD_STOPPED: return "STOPPED";
    }
    return "?";
}

/* Resident memory in KiB and CPU time in ms, from /proc. -1 where unknown
 * (not running, or not Linux). */
static void usage_of(pid_t pid, long *rss_kib, long *cpu_ms)
{
    *rss_kib = -1;
    *cpu_ms = -1;
#ifdef __linux__
    char path[64];
    FILE *f;
    long pages_total, pages_res;
    snprintf(path, sizeof path, "/proc/%ld/statm", (long)pid);
    if ((f = fopen(path, "r")) != NULL) {
        if (fscanf(f, "%ld %ld", &pages_total, &pages_res) == 2)
            *rss_kib = pages_res * (sysconf(_SC_PAGESIZE) / 1024);
        fclose(f);
    }
    /* Fields 14 and 15 (utime, stime) come after the name in parentheses,
     * which may itself contain spaces: start after the last ')'. */
    char line[1024];
    snprintf(path, sizeof path, "/proc/%ld/stat", (long)pid);
    if ((f = fopen(path, "r")) != NULL) {
        if (fgets(line, sizeof line, f) != NULL) {
            char *p = strrchr(line, ')');
            unsigned long utime, stime;
            if (p != NULL && sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &utime, &stime) == 2)
                *cpu_ms = (long)((utime + stime) * 1000 / (unsigned long)sysconf(_SC_CLK_TCK));
        }
        fclose(f);
    }
#else
    (void)pid;
#endif
}

static void heartbeat_record(struct store_client *sc, uint32_t *seq, uint16_t subject, long rss, long cpu,
                             uint32_t events)
{
    struct dsm_record r;
    record_init(&r, DSM_KIND_HEARTBEAT, DSM_SRC_DSKYD);
    r.t_mono_ns = mono();
    r.t_real_ns = now_ns(CLOCK_REALTIME);
    r.v[0] = subject;
    r.v[1] = (int32_t)(rss > INT_MAX ? INT_MAX : rss);
    r.v[2] = (int32_t)(cpu > INT_MAX ? INT_MAX : cpu);
    r.v[3] = (int32_t)events;
    r.seq = (*seq)++;
    record_seal(&r);
    store_client_send(sc, &r);     /* dropped if stored is down: the log line still has it */
}

static void heartbeat(struct store_client *sc, uint32_t *seq, uint64_t started)
{
    long rss, cpu;
    for (int i = 0; i < N_CHILDREN; i++) {
        struct child *c = &children[i];
        usage_of(c->pid, &rss, &cpu);
        if (c->pid == 0)
            rss = cpu = -1;
        log_msg(LVL_INFO, "hb", "name=%s state=%s pid=%ld run=%u rss_kib=%ld cpu_ms=%ld crashes=%u", c->name,
                state_name(c->policy.state), (long)c->pid, c->policy.run, rss, cpu, c->policy.crashes);
        heartbeat_record(sc, seq, c->source, rss, cpu, c->policy.crashes);
    }
    usage_of(getpid(), &rss, &cpu);
    struct statvfs fs;
    long free_mib = statvfs(data_dir, &fs) == 0 ? (long)((unsigned long long)fs.f_bavail * fs.f_frsize / (1024 * 1024)) : -1;
    struct stat st;
    long long store_bytes = stat(store_path, &st) == 0 ? (long long)st.st_size : -1;
    log_msg(LVL_INFO, "hb", "name=dskyd uptime_s=%llu rss_kib=%ld cpu_ms=%ld free_mib=%ld store_bytes=%lld",
            (unsigned long long)((mono() - started) / NS_PER_S), rss, cpu, free_mib, store_bytes);
    heartbeat_record(sc, seq, DSM_SRC_DSKYD, rss, cpu, 0);
}

/* --- stopping ---------------------------------------------------------------- */

static void wait_for(int first, int last, uint64_t deadline)
{
    for (;;) {
        reap(true);
        bool any = false;
        for (int i = first; i <= last; i++)
            if (children[i].pid != 0)
                any = true;
        if (!any || mono() >= deadline)
            return;
        struct pollfd p = { wake[0], POLLIN, 0 };
        if (poll(&p, 1, 100) > 0) {
            char buf[64];
            while (read(wake[0], buf, sizeof buf) > 0)
                ;
        }
    }
}

static void stop_group(int first, int last)
{
    for (int i = first; i <= last; i++)
        if (children[i].pid != 0)
            kill(children[i].pid, SIGTERM);
    wait_for(first, last, mono() + (uint64_t)STOP_WAIT_S * NS_PER_S);
    for (int i = first; i <= last; i++)
        if (children[i].pid != 0) {
            log_msg(LVL_WARN, "kill", "name=%s pid=%ld reason=no_exit_after_%ds", children[i].name,
                    (long)children[i].pid, STOP_WAIT_S);
            kill(children[i].pid, SIGKILL);
        }
    wait_for(first, last, mono() + (uint64_t)STOP_WAIT_S * NS_PER_S);
}

/* --- main ------------------------------------------------------------------ */

static int usage(void)
{
    log_msg(LVL_ERROR, "usage",
            "args=\"[--bin DIR] [--data DIR] [--run DIR] [--hb-first S] [--hb-every S]\"");
    return 1;
}

static int set_path(char *dst, const char *fmt, const char *a, const char *b)
{
    int n = snprintf(dst, PATH_LEN, fmt, a, b);
    return n > 0 && n < PATH_LEN ? 0 : -1;
}

int main(int argc, char **argv)
{
    log_init("dskyd", stderr);
    uint64_t started = mono();
    unsigned long hb_first = 30, hb_every = 3600;
    const char *home = getenv("HOME") != NULL ? getenv("HOME") : ".";

    /* Defaults: the binaries next to dskyd, the data under ~/dsm. */
    const char *slash = strrchr(argv[0], '/');
    if (slash != NULL)
        snprintf(bin_dir, sizeof bin_dir, "%.*s", (int)(slash - argv[0]), argv[0]);
    else
        snprintf(bin_dir, sizeof bin_dir, ".");
    set_path(data_dir, "%s/%s", home, "dsm/data");
    set_path(run_dir, "%s/%s", home, "dsm/run");

    for (int i = 1; i < argc; i++) {
        bool has = i + 1 < argc;
        if (strcmp(argv[i], "--bin") == 0 && has)
            snprintf(bin_dir, sizeof bin_dir, "%s", argv[++i]);
        else if (strcmp(argv[i], "--data") == 0 && has)
            snprintf(data_dir, sizeof data_dir, "%s", argv[++i]);
        else if (strcmp(argv[i], "--run") == 0 && has)
            snprintf(run_dir, sizeof run_dir, "%s", argv[++i]);
        else if (strcmp(argv[i], "--hb-first") == 0 && has)
            hb_first = strtoul(argv[++i], NULL, 10);
        else if (strcmp(argv[i], "--hb-every") == 0 && has)
            hb_every = strtoul(argv[++i], NULL, 10);
        else
            return usage();
    }
    if (hb_every == 0 || set_path(store_path, "%s/%s", data_dir, "seg-000001.dsm") != 0
        || set_path(sock_path, "%s/%s", run_dir, "stored.sock") != 0)
        return usage();
    mkdir(data_dir, 0755);      /* already there is fine; stored reports a real problem */
    mkdir(run_dir, 0755);

    if (pipe(wake) != 0 || set_flags(wake[0]) != 0 || set_flags(wake[1]) != 0) {
        log_msg(LVL_ERROR, "pipe_fail", "errno=%d", errno);
        return 1;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_stop;              /* no SA_RESTART: poll wakes up */
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = on_child;
    sa.sa_flags = SA_NOCLDSTOP;
    sigaction(SIGCHLD, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    for (int i = 0; i < N_CHILDREN; i++)
        policy_init(&children[i].policy);
    struct store_client *sc = store_client_new(sock_path);
    if (sc == NULL) {
        log_msg(LVL_ERROR, "client_fail", "errno=%d", errno);
        return 1;
    }
    uint32_t hb_seq = 0;
    log_msg(LVL_INFO, "start", "bin=%s store=%s socket=%s hb_first_s=%lu hb_every_s=%lu", bin_dir, store_path,
            sock_path, hb_first, hb_every);

    /* stored first, and its socket up, so the others have somewhere to send. */
    spawn(&children[C_STORED]);
    uint64_t deadline = mono() + (uint64_t)STORED_WAIT_S * NS_PER_S;
    while (!socket_ready() && mono() < deadline && !stop) {
        reap(false);
        struct timespec pause = { 0, 50000000 };    /* 50 ms */
        nanosleep(&pause, NULL);
    }
    if (!socket_ready())
        log_msg(LVL_WARN, "stored_slow", "waited_s=%d action=start_others_anyway", STORED_WAIT_S);

    uint64_t next_hb = started + (uint64_t)hb_first * NS_PER_S;
    while (!stop) {
        uint64_t now = mono();
        for (int i = 0; i < N_CHILDREN; i++)
            if (children[i].pid == 0 && policy_due(&children[i].policy, now))
                spawn(&children[i]);
        if (now >= next_hb) {
            heartbeat(sc, &hb_seq, started);
            next_hb = now + (uint64_t)hb_every * NS_PER_S;
        }

        struct pollfd p = { wake[0], POLLIN, 0 };
        if (poll(&p, 1, 1000) > 0) {
            char buf[64];
            while (read(wake[0], buf, sizeof buf) > 0)
                ;
        }
        reap(false);
    }

    /* Orderly stop: the producers first, stored last so it syncs everything. */
    log_msg(LVL_INFO, "stopping", NULL);
    stop_group(C_SKYD, C_FUSIOND);
    heartbeat(sc, &hb_seq, started);      /* the final numbers, while stored can still keep them */
    stop_group(C_STORED, C_STORED);
    store_client_free(sc);
    log_msg(LVL_INFO, "stop", "uptime_s=%llu", (unsigned long long)((mono() - started) / NS_PER_S));
    return 0;
}
