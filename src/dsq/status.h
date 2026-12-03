#ifndef DSM_DSQ_STATUS_H
#define DSM_DSQ_STATUS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* dsq status: what the device says right now, read from the store file, so it
 * works even when fusiond is down. Read-only, portable. Owner: Nick.
 *
 * Exit codes: 0 the hub is reporting; 2 the hub is not (no fusiond record for
 * STATUS_HUB_SILENT_S), so the state shown is UNKNOWN; 1 the file can't be read. */

#define STATUS_HUB_SILENT_S 300   /* fusiond writes FEATUREs every 150 s: two missed */

/* The rule bits in words, "; " between them, or "none". Like snprintf. */
int status_rules_text(char *buf, size_t cap, uint32_t rules);

/* now_mono_ns: CLOCK_MONOTONIC now. replay true: judge the file as of its own
 * last record instead (a file from another boot or another day). */
int status_file(const char *path, bool replay, uint64_t now_mono_ns, FILE *out, FILE *err);

#endif
