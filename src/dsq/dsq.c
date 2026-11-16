/* dsq: look at what the Dark Sky Monitor has stored. Portable.
 *
 *   dsq dump <file> [-n N]        every record as text; -n: only the last N
 *   dsq analyze <file> [-m MIN]   features, sun and moon every MIN minutes
 *
 * dump is Liam's (storage side); analyze and the later query commands are
 * Nick's (src/dsq/analyze.c). dsq only reads: it never changes a store file,
 * even one with a torn tail. */
#include "dsq/analyze.h"
#include "dsq/dump.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int usage(void)
{
    fprintf(stderr, "usage: dsq dump <file> [-n N]\n"
                    "       dsq analyze <file> [-m MINUTES]\n");
    return 1;
}

/* dsq analyze <file> [-m MINUTES] */
static int analyze_main(int argc, char **argv)
{
    const char *file = NULL;
    unsigned long every = ANALYZE_DEFAULT_MIN;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            char *end;
            errno = 0;
            every = strtoul(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0' || end == argv[i] || argv[i][0] == '-'
                || every < 1 || every > ANALYZE_MAX_MIN)
                return usage();
        } else if (file == NULL && argv[i][0] != '-') {
            file = argv[i];
        } else {
            return usage();
        }
    }
    if (file == NULL)
        return usage();
    tzset();
    return analyze_file(file, (unsigned)every, stdout, stderr);
}

int main(int argc, char **argv)
{
    const char *file = NULL;
    unsigned long long last_n = 0;

    if (argc >= 3 && strcmp(argv[1], "analyze") == 0)
        return analyze_main(argc, argv);
    if (argc < 3 || strcmp(argv[1], "dump") != 0)
        return usage();
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            char *end;
            errno = 0;
            last_n = strtoull(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0' || end == argv[i] || last_n == 0
                || argv[i][0] == '-')
                return usage();
        } else if (file == NULL && argv[i][0] != '-') {
            file = argv[i];
        } else {
            return usage();
        }
    }
    if (file == NULL)
        return usage();

    tzset();                   /* record times are shown in local time */
    return dump_file(file, last_n, stdout, stderr);
}
