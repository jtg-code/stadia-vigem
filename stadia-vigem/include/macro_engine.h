/*
 * macro_engine.h -- Pure macro state machine (no threads, no I/O; clock and seed are injected).
 * Owner: SV-MAKRO-3 (additive changes only).
 */

#ifndef MACRO_ENGINE_H
#define MACRO_ENGINE_H

#include <stdint.h>
#include <windows.h>

#include "macro.h"
#include "pad.h"
#include "stadia.h"

#define ME_NO_DEADLINE INT64_MAX
#define ME_JITTER_MAX_MS 10

struct macro_engine;

struct me_key_event
{
    struct key_combo combo;
    BOOL down;
};

struct macro_engine *me_create(const struct app_config *cfg, UINT32 seed); /* copies cfg */
void me_destroy(struct macro_engine *e);
void me_set_config(struct macro_engine *e, const struct app_config *cfg, struct me_key_event *ev, int max, int *n);
/* Returns the next deadline in microseconds or ME_NO_DEADLINE. */
INT64 me_on_input(struct macro_engine *e, DWORD stadia_buttons, INT64 now_us, struct me_key_event *ev, int max, int *n);
INT64 me_tick(struct macro_engine *e, INT64 now_us, BOOL *changed);
void me_compose(const struct macro_engine *e, const struct stadia_state *user, struct pad_state *out);
void me_set_paused(struct macro_engine *e, BOOL paused);
void me_release_all(struct macro_engine *e, struct me_key_event *ev, int max, int *n);
/* Pure: delay in [d-j, d+j] with j = min(jitter_ms, 10, delay_ms / 4); j == 0 returns delay_ms and leaves *rng unchanged. */
DWORD me_jitter_delay(UINT32 *rng, DWORD delay_ms, BYTE jitter_ms);

#endif /* MACRO_ENGINE_H */
