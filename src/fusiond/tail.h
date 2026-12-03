#ifndef DSM_FUSIOND_TAIL_H
#define DSM_FUSIOND_TAIL_H

#include "store/store.h"

#include <stdint.h>

/* Follows a store file that stored keeps appending to: each tail_read() hands
 * over only the records added since the last one. Read-only, so it's safe
 * while stored writes. Portable. Owner: Nick (fusiond, docs/d3-plan.md). */

#define TAIL_PATH_MAX 256

struct tail {
    char path[TAIL_PATH_MAX];
    uint64_t next;        /* records already handed over */
};

enum tail_result {
    TAIL_OK,              /* new records (maybe none) were handed over */
    TAIL_RESTARTED,       /* the file got shorter than what we had read; nothing
                             was handed over. Throw away what was built from it,
                             then call again to read from the start. */
    TAIL_ERROR,           /* missing, unreadable, or not a store file; errno
                             says why, next is unchanged. Try again later. */
};

/* 0, or -1 if path doesn't fit. */
int tail_init(struct tail *t, const char *path);

/* Calls fn on each new record in order. *visited (may be NULL) = how many. */
enum tail_result tail_read(struct tail *t, store_visit_fn fn, void *ctx, uint64_t *visited);

#endif
