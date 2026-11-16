#ifndef DSM_DSQ_ANALYZE_H
#define DSM_DSQ_ANALYZE_H

#include "analysis/ephemeris.h"
#include "analysis/features.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* dsq analyze: runs a store file through the features and the ephemeris and
 * prints one line every few minutes of wall-clock time. Read-only, portable.
 * No verdict yet: the classifier isn't written (docs/m4-plan.md, L3).
 * Owner: Nick. */

#define ANALYZE_DEFAULT_MIN 10
#define ANALYZE_MAX_MIN     1440

/* One line, without a newline, like snprintf. clock_ok false means a record in
 * this interval had CLOCK_UNSYNC, so the sun and moon print as "?". */
int analyze_format_line(char *buf, size_t cap, uint64_t t_real_ns, bool clock_ok,
                        const struct ephem_pos *sky, const struct feat_snapshot *f);

/* The whole analysis of path to out. every_min is 1 to ANALYZE_MAX_MIN.
 * Returns 0, or 1 after printing the reason to err. */
int analyze_file(const char *path, unsigned every_min, FILE *out, FILE *err);

#endif
