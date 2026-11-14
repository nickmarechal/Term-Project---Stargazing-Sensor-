#ifndef DSM_TESTS_SCENES_H
#define DSM_TESTS_SCENES_H

#include "common/record.h"

/* Made-up nights, for running the analysis with no hardware. Every record is
 * marked SYNTHETIC. The numbers are invented to look like the situation each
 * scene names; they exercise code paths and are NEVER evaluation evidence.
 *
 * Each scene is 2 hours on a real date at Fort Collins, chosen so the sun and
 * moon really are where the scene says (tests/test_scenes.c checks this with
 * the ephemeris). Building a scene twice gives the same bytes on any machine. */

#define SCENE_SECONDS 7200

typedef void (*scene_emit_fn)(const struct dsm_record *r, void *ctx);

int scene_count(void);
const char *scene_name(int i);         /* NULL if i is out of range */
const char *scene_about(int i);        /* one line: what it is meant to show */

/* Calls emit with each sealed record, in time order. Returns how many, or -1
 * if there is no scene with that name. */
long scene_build(const char *name, scene_emit_fn emit, void *ctx);

/* Writes the scene to a new store file. Refuses a path that already exists,
 * so it can never mix with real data. Returns records written, or -1 with
 * errno set (EEXIST, ENOENT for an unknown scene, or the store's error). */
long scene_write(const char *name, const char *path);

#endif
