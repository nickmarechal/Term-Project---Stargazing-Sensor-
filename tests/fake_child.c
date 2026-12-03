/* A stand-in for stored, skyd, cloudd, envd and fusiond, so dskyd can be tested
 * with real processes and no hardware. Test tool only: never run by the device.
 *
 * Its name (argv[0]'s last part) says which program it plays. FAKE_CTL names a
 * folder; on every start it appends "start pid=N args=..." to <ctl>/<name>.log,
 * reads <ctl>/<name>.mode, and behaves:
 *   run (default)  wait for SIGTERM, then log "term" (and to <ctl>/order) and exit 0
 *   absent         exit 3 at once, like a sensor program with its chip unplugged
 *   crash          exit 1 after 0.2 s
 * The "stored" one also makes a real socket file at argv[2], like stored. */
#define _DEFAULT_SOURCE

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t term;

static void on_term(int sig)
{
    (void)sig;
    term = 1;
}

static void append(const char *ctl, const char *file, const char *text)
{
    char path[600];
    snprintf(path, sizeof path, "%s/%s", ctl, file);
    FILE *f = fopen(path, "a");
    if (f != NULL) {
        fputs(text, f);
        fclose(f);
    }
}

int main(int argc, char **argv)
{
    const char *ctl = getenv("FAKE_CTL");
    const char *name = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
    if (ctl == NULL)
        return 1;

    char line[1024], file[128];
    int n = snprintf(line, sizeof line, "start pid=%ld args=", (long)getpid());
    for (int i = 1; i < argc && n > 0 && (size_t)n < sizeof line; i++)
        n += snprintf(line + n, sizeof line - (size_t)n, "%s%s", i > 1 ? " " : "", argv[i]);
    if (n > 0 && (size_t)n < sizeof line - 1)
        strcat(line, "\n");
    snprintf(file, sizeof file, "%s.log", name);
    append(ctl, file, line);

    char mode[32] = "run", path[600];
    snprintf(path, sizeof path, "%s/%s.mode", ctl, name);
    FILE *m = fopen(path, "r");
    if (m != NULL) {
        if (fscanf(m, "%31s", mode) != 1)
            strcpy(mode, "run");
        fclose(m);
    }
    if (strcmp(mode, "absent") == 0)
        return 3;
    if (strcmp(mode, "crash") == 0) {
        struct timespec t = { 0, 200000000 };
        nanosleep(&t, NULL);
        return 1;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);

    int sock = -1;
    if (strcmp(name, "stored") == 0 && argc >= 3) {
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        snprintf(addr.sun_path, sizeof addr.sun_path, "%s", argv[2]);
        unlink(argv[2]);
        sock = socket(AF_UNIX, SOCK_STREAM, 0);
        if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof addr) != 0)
            return 1;
    }

    while (!term) {             /* short sleeps, not pause(): no lost-signal race */
        struct timespec t = { 0, 20000000 };
        nanosleep(&t, NULL);
    }
    if (sock >= 0) {
        close(sock);
        unlink(argv[2]);
    }
    append(ctl, file, "term\n");
    snprintf(line, sizeof line, "term %s\n", name);
    append(ctl, "order", line);
    return 0;
}
