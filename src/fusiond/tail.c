#include "fusiond/tail.h"

#include <errno.h>
#include <string.h>

int tail_init(struct tail *t, const char *path)
{
    size_t len = strlen(path);
    if (len >= sizeof t->path)
        return -1;
    memcpy(t->path, path, len + 1);
    t->next = 0;
    return 0;
}

enum tail_result tail_read(struct tail *t, store_visit_fn fn, void *ctx, uint64_t *visited)
{
    struct store_recovery got;
    if (visited != NULL)
        *visited = 0;

    if (store_scan_from(t->path, t->next, fn, ctx, &got) != STORE_OK)
        return TAIL_ERROR;

    /* Fewer records than we already read: this isn't the file we were
     * following any more. store_scan_from() handed over nothing, so the
     * caller can throw away what it built before reading from the start. */
    if (got.kept < t->next) {
        t->next = 0;
        return TAIL_RESTARTED;
    }
    if (visited != NULL)
        *visited = got.kept - t->next;
    t->next = got.kept;
    return TAIL_OK;
}
