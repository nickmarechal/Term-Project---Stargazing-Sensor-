#include "check.h"
#include "suites.h"
#include "fusiond/tail.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char dir[256], path[300];

static void count(const struct dsm_record *r, void *ctx)
{
    uint32_t *last_seq = ctx;
    *last_seq = r->seq;
}

/* Appends records first..last-1 the way stored does: open (recovery runs),
 * append, close. */
static void add(uint32_t first, uint32_t last)
{
    struct dsm_store *s;
    if (store_open(path, &s) != STORE_OK) {
        CHECK(0, "store_open");
        return;
    }
    for (uint32_t i = first; i < last; i++) {
        struct dsm_record r;
        record_init(&r, DSM_KIND_SAMPLE, DSM_SRC_CLOUDD);
        r.seq = i;
        record_seal(&r);
        store_append(s, &r);
    }
    store_close(s);
}

static void test_follows_the_file(void)
{
    struct tail t;
    uint64_t n = 99;
    uint32_t last = 0;
    unlink(path);

    CHECK(tail_init(&t, path) == 0 && t.next == 0, "init");
    errno = 0;
    CHECK(tail_read(&t, count, &last, &n) == TAIL_ERROR && errno == ENOENT && t.next == 0,
          "no file yet (stored not started): errno %d", errno);

    add(0, 5);
    CHECK(tail_read(&t, count, &last, &n) == TAIL_OK && n == 5 && last == 4 && t.next == 5,
          "first read: n %llu last %u next %llu", (unsigned long long)n, last, (unsigned long long)t.next);
    CHECK(tail_read(&t, count, &last, &n) == TAIL_OK && n == 0 && t.next == 5, "nothing new: n %llu",
          (unsigned long long)n);
    add(5, 8);
    CHECK(tail_read(&t, count, &last, &n) == TAIL_OK && n == 3 && last == 7 && t.next == 8,
          "only the new ones: n %llu last %u", (unsigned long long)n, last);
    CHECK(tail_read(&t, NULL, NULL, NULL) == TAIL_OK, "fn and visited may be NULL");

    /* The file disappears for a moment: an error, and the place is kept. */
    unlink(path);
    errno = 0;
    CHECK(tail_read(&t, count, &last, &n) == TAIL_ERROR && t.next == 8 && n == 0,
          "error must keep next at 8: %llu", (unsigned long long)t.next);
}

static void test_shorter_file_restarts(void)
{
    struct tail t;
    uint64_t n = 99;
    uint32_t last = 0;
    unlink(path);
    add(0, 8);
    tail_init(&t, path);
    tail_read(&t, count, &last, &n);

    /* The file is replaced by a shorter one (a new store file in its place). */
    unlink(path);
    add(0, 3);
    last = 1234;
    CHECK(tail_read(&t, count, &last, &n) == TAIL_RESTARTED && n == 0 && last == 1234 && t.next == 0,
          "shorter: must hand over nothing and start over: n %llu next %llu", (unsigned long long)n,
          (unsigned long long)t.next);
    CHECK(tail_read(&t, count, &last, &n) == TAIL_OK && n == 3 && last == 2 && t.next == 3,
          "then from the start: n %llu", (unsigned long long)n);
}

static void test_refusals(void)
{
    struct tail t;
    char long_path[TAIL_PATH_MAX + 10];
    memset(long_path, 'a', sizeof long_path - 1);
    long_path[sizeof long_path - 1] = '\0';
    CHECK(tail_init(&t, long_path) == -1, "a path that doesn't fit must be refused");

    unlink(path);
    FILE *f = fopen(path, "wb");
    if (f != NULL) {
        fputs("not a store file, just text, long enough to have a header\n", f);
        fclose(f);
    }
    tail_init(&t, path);
    CHECK(tail_read(&t, NULL, NULL, NULL) == TAIL_ERROR && t.next == 0, "foreign file");
    unlink(path);
}

void test_tail(void)
{
    const char *tmp = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/dsm-tail-%ld", tmp != NULL && *tmp ? tmp : "/tmp", (long)getpid());
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) {
        CHECK(0, "mkdir(%s) failed", dir);
        return;
    }
    snprintf(path, sizeof path, "%s/tail.dsm", dir);
    test_follows_the_file();
    test_shorter_file_restarts();
    test_refusals();
    unlink(path);
    rmdir(dir);
}
