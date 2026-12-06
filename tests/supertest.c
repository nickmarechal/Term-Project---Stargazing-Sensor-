/* supertest: runs the real dskyd against fake children (tests/fake_child.c)
 * and checks what it does with real processes: start order and arguments,
 * heartbeats, restart after kill -9, sensor absent, backoff, orderly stop,
 * and (Linux only) children leaving when dskyd is killed.
 *
 *   supertest <dskyd> <fake-bin-dir>        (make supertest)
 *
 * Takes about 20 s: it waits for real restarts. */
#define _DEFAULT_SOURCE

#include "check.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int check_count;
int check_failures;

static const char *dskyd_path, *fake_dir;
static char ctl[256];
static const char *const NAMES[] = { "stored", "skyd", "cloudd", "envd", "fusiond" };

static void sleep_ms(long ms)
{
    struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
    nanosleep(&t, NULL);
}

/* The whole of <ctl>/<file>, or "" (caller frees). */
static char *slurp(const char *file)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", ctl, file);
    FILE *f = fopen(path, "r");
    char *text = calloc(1, 65536);
    if (f != NULL && text != NULL) {
        size_t n = fread(text, 1, 65535, f);
        text[n] = '\0';
    }
    if (f != NULL)
        fclose(f);
    return text;
}

static int count_in(const char *file, const char *what)
{
    char *text = slurp(file);
    int n = 0;
    for (const char *p = text; p && (p = strstr(p, what)) != NULL; p += strlen(what))
        n++;
    free(text);
    return n;
}

static int starts(const char *name)
{
    char file[64];
    snprintf(file, sizeof file, "%s.log", name);
    return count_in(file, "start pid=");
}

/* Waits up to ms for count_in(file, what) >= n. */
static bool wait_for(const char *file, const char *what, int n, long ms)
{
    for (long t = 0; t < ms; t += 50) {
        if (count_in(file, what) >= n)
            return true;
        sleep_ms(50);
    }
    return count_in(file, what) >= n;
}

static void set_mode(const char *name, const char *mode)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s.mode", ctl, name);
    FILE *f = fopen(path, "w");
    if (f != NULL) {
        fprintf(f, "%s\n", mode);
        fclose(f);
    }
}

/* Every fake child a scenario started that is still alive, SIGKILLed by the
 * PID it logged: a broken dskyd must not leave orphans behind (on macOS there
 * is no PR_SET_PDEATHSIG to take them down). */
static void kill_leftovers(void)
{
    for (int i = 0; i < 5; i++) {
        char file[64];
        snprintf(file, sizeof file, "%s.log", NAMES[i]);
        char *text = slurp(file);
        for (const char *p = text; p && (p = strstr(p, "start pid=")) != NULL; p += 10) {
            pid_t pid = (pid_t)atol(p + 10);
            /* A child told to stop may still be on its way out: give it a second. */
            for (int t = 0; t < 20 && pid > 0 && kill(pid, 0) == 0; t++)
                sleep_ms(50);
            if (pid > 0 && kill(pid, 0) == 0) {
                kill(pid, SIGKILL);
                fprintf(stderr, "supertest: killed leftover %s (pid %ld)\n", NAMES[i], (long)pid);
            }
        }
        free(text);
    }
}

/* A fresh control folder for one scenario. */
static void fresh(void)
{
    kill_leftovers();
    char cmd[1024];    /* three folder names */
    snprintf(cmd, sizeof cmd, "rm -rf '%s' && mkdir -p '%s/data' '%s/run'", ctl, ctl, ctl);
    if (system(cmd) != 0)
        CHECK(0, "could not make %s", ctl);
}

static pid_t start_dskyd(void)
{
    char data[300], run[300], log[300];
    snprintf(data, sizeof data, "%s/data", ctl);
    snprintf(run, sizeof run, "%s/run", ctl);
    snprintf(log, sizeof log, "%s/dskyd.log", ctl);
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open(log, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            dup2(fd, 2);
            close(fd);
        }
        setenv("FAKE_CTL", ctl, 1);
        execl(dskyd_path, dskyd_path, "--bin", fake_dir, "--data", data, "--run", run, "--hb-first", "1",
              "--hb-every", "2", (char *)NULL);
        _exit(127);
    }
    return pid;
}

/* SIGTERM dskyd; its exit status, or -1 if it didn't exit within ms. */
static int stop_dskyd(pid_t pid, long ms)
{
    kill(pid, SIGTERM);
    for (long t = 0; t < ms; t += 50) {
        int st;
        if (waitpid(pid, &st, WNOHANG) == pid)
            return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
        sleep_ms(50);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
    return -1;
}

/* The pid in the last "start pid=" line of a fake's log. */
static pid_t last_pid(const char *name)
{
    char file[64];
    snprintf(file, sizeof file, "%s.log", name);
    char *text = slurp(file);
    const char *p = text, *last = NULL;
    while (p && (p = strstr(p, "start pid=")) != NULL) {
        last = p;
        p += 10;
    }
    pid_t pid = last ? (pid_t)atol(last + 10) : 0;
    free(text);
    return pid;
}

static void test_normal_run(void)
{
    fresh();
    pid_t d = start_dskyd();
    bool all = true;
    for (int i = 0; i < 5; i++) {
        char file[64];
        snprintf(file, sizeof file, "%s.log", NAMES[i]);
        all = wait_for(file, "start pid=", 1, 3000) && all;
    }
    CHECK(all, "every child started");

    char *log = slurp("dskyd.log");
    const char *s_stored = strstr(log, "started name=stored"), *s_skyd = strstr(log, "started name=skyd");
    CHECK(s_stored != NULL && s_skyd != NULL && s_stored < s_skyd, "stored first:\n%s", log);
    free(log);

    char want[1024];   /* two folder names of up to 255 bytes, plus the rest */
    snprintf(want, sizeof want, "args=%s/run/stored.sock 0", ctl);
    CHECK(count_in("cloudd.log", want) == 1, "cloudd's arguments: <socket> 0");
    snprintf(want, sizeof want, "args=%s/data/seg-000001.dsm %s/run/stored.sock\n", ctl, ctl);
    CHECK(count_in("stored.log", want) == 1, "stored's arguments: <file> <socket>");
    snprintf(want, sizeof want, "args=%s/data/seg-000001.dsm %s/run/stored.sock 0", ctl, ctl);
    CHECK(count_in("fusiond.log", want) == 1, "fusiond's arguments: <file> <socket> 0");

    CHECK(wait_for("dskyd.log", "INFO hb name=cloudd state=RUNNING", 1, 3000), "a heartbeat per child");
    CHECK(wait_for("dskyd.log", "INFO hb name=dskyd uptime_s=", 2, 4000), "heartbeats keep coming (every 2 s here)");

    int rc = stop_dskyd(d, 15000);
    CHECK(rc == 0, "orderly stop exits 0: %d", rc);
    for (int i = 0; i < 5; i++) {
        char file[64];
        snprintf(file, sizeof file, "%s.log", NAMES[i]);
        CHECK(count_in(file, "term") == 1, "%s got SIGTERM", NAMES[i]);
    }
    char *order = slurp("order");
    size_t len = strlen(order);
    CHECK(len > 12 && strcmp(order + len - 12, "term stored\n") == 0, "stored stops last:\n%s", order);
    free(order);
    CHECK(count_in("dskyd.log", "INFO stop uptime_s=") == 1, "the log ends with stop");
}

/* The soak's injected fault and staff's favorite: kill -9 a sensor program. */
static void test_kill_9_restarts(void)
{
    fresh();
    pid_t d = start_dskyd();
    CHECK(wait_for("cloudd.log", "start pid=", 1, 3000), "cloudd up");
    pid_t victim = last_pid("cloudd");
    CHECK(victim > 0 && kill(victim, SIGKILL) == 0, "kill -9 cloudd (%ld)", (long)victim);
    CHECK(wait_for("cloudd.log", "start pid=", 2, 4000), "restarted within the 1 s backoff");
    char want[1024];   /* two folder names of up to 255 bytes, plus the rest */
    snprintf(want, sizeof want, "args=%s/run/stored.sock 1", ctl);
    CHECK(count_in("cloudd.log", want) == 1, "the restart is run 1");
    CHECK(count_in("dskyd.log", "WARN died name=cloudd") == 1 && count_in("dskyd.log", "sig=9") == 1,
          "the log line proving dskyd noticed");
    CHECK(starts("skyd") == 1 && starts("stored") == 1, "nothing else restarted");
    stop_dskyd(d, 15000);
}

static void test_absent_sensor(void)
{
    fresh();
    set_mode("skyd", "absent");
    pid_t d = start_dskyd();
    CHECK(wait_for("dskyd.log", "ERROR absent name=skyd", 1, 3000), "absent logged");
    sleep_ms(2500);
    CHECK(starts("skyd") == 1, "not restarted fast: %d starts", starts("skyd"));
    CHECK(count_in("dskyd.log", "storm") == 0, "an absent sensor is not a storm");
    CHECK(count_in("dskyd.log", "INFO hb name=skyd state=DEAD") >= 1, "its heartbeat says DEAD");
    stop_dskyd(d, 15000);
}

static void test_crash_backoff(void)
{
    fresh();
    set_mode("cloudd", "crash");
    pid_t d = start_dskyd();
    CHECK(wait_for("cloudd.log", "start pid=", 3, 6000), "crash, 1 s, crash, 2 s, crash: %d starts", starts("cloudd"));
    CHECK(count_in("dskyd.log", "restart_in_s=1") >= 1 && count_in("dskyd.log", "restart_in_s=2") >= 1,
          "the backoff doubles in the log");
    stop_dskyd(d, 15000);
}

/* Linux only: kill -9 dskyd itself, and every child must go too
 * (PR_SET_PDEATHSIG), so a restarted dskyd starts a clean tree. */
static void test_dskyd_dies(void)
{
#ifdef __linux__
    fresh();
    pid_t d = start_dskyd();
    CHECK(wait_for("fusiond.log", "start pid=", 1, 3000), "everything up");
    kill(d, SIGKILL);
    waitpid(d, NULL, 0);
    bool all = true;
    for (int i = 0; i < 5; i++) {
        char file[64];
        snprintf(file, sizeof file, "%s.log", NAMES[i]);
        all = wait_for(file, "term", 1, 3000) && all;
    }
    CHECK(all, "every child got SIGTERM when dskyd died");
#else
    printf("supertest: skipping the kill -9 dskyd check (PR_SET_PDEATHSIG is Linux only)\n");
#endif
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: supertest <dskyd> <fake-bin-dir>\n");
        return 1;
    }
    dskyd_path = argv[1];
    fake_dir = argv[2];
    const char *tmp = getenv("TMPDIR");
    snprintf(ctl, sizeof ctl, "%s/dsm-super-%ld", tmp != NULL && *tmp ? tmp : "/tmp", (long)getpid());

    test_normal_run();
    test_kill_9_restarts();
    test_absent_sensor();
    test_crash_backoff();
    test_dskyd_dies();
    kill_leftovers();

    char cmd[300];
    snprintf(cmd, sizeof cmd, "rm -rf '%s'", ctl);
    if (system(cmd) != 0)
        fprintf(stderr, "supertest: could not remove %s\n", ctl);
    printf("supertest: %d checks, %d failed\n", check_count, check_failures);
    return check_failures == 0 ? 0 : 1;
}
