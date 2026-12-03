#ifndef DSM_FUSIOND_HUB_H
#define DSM_FUSIOND_HUB_H

#include "analysis/statemachine.h"

#include <stdbool.h>
#include <stdint.h>

/* fusiond's brain, with no I/O of its own: records go in, and every tick it
 * runs features + ephemeris + classify() + the state machine and hands back
 * the records to store. fusiond.c adds the timer, signals and socket.
 * Portable, so it's tested on a Mac. Owner: Nick (docs/d3-plan.md). */

#define HUB_TICK_S     30     /* fusiond calls hub_tick this often */
#define HUB_FEATURE_S  150    /* all features, every 150 s: 4 records/min (record-and-ipc.md) */
#define HUB_STATE_S    600    /* a STATE record at least this often, even without a change */

/* Same shape as classify() in verdict.h, so the real one plugs straight in and
 * tests can pass a stand-in. */
typedef void (*hub_classify_fn)(const struct feat_snapshot *f, const struct ephem_pos *sky,
                                const struct site_baseline *base, bool clock_synced, struct verdict *out);

/* Receives each sealed record fusiond should store, in order. */
typedef void (*hub_emit_fn)(const struct dsm_record *r, void *ctx);

struct hub;

/* NULL if out of memory. */
struct hub *hub_new(hub_classify_fn classify, hub_emit_fn emit, void *ctx);
void hub_free(struct hub *h);

/* The START record for this run (seq 0, v[0] = run). Call once, first. */
void hub_start(struct hub *h, uint32_t run, uint64_t now_mono_ns, uint64_t now_real_ns);

/* One record read from the store file. fusiond's own records come back this
 * way too; the features ignore them. */
void hub_push(struct hub *h, const struct dsm_record *r);

/* The file we were following was replaced: forget every window and start
 * the state machine over. */
void hub_reset(struct hub *h);

/* Decide now. Emits FEATURE records every HUB_FEATURE_S, and STATE on a change
 * or every HUB_STATE_S. clock_synced false: no ephemeris answer is trusted
 * (CLOCK_UNSYNC on every record, and classify() is told). */
void hub_tick(struct hub *h, uint64_t now_mono_ns, uint64_t now_real_ns, bool clock_synced);

/* The state as of the last tick (for logs and tests). */
const struct sm *hub_state(const struct hub *h);

#endif
