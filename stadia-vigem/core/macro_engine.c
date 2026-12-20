/*
 * macro_engine.c -- Pure macro state machine (stub, real code: SV-MAKRO-3).
 */

#include "macro_engine.h"

struct macro_engine
{
    int unused;
};

struct macro_engine *me_create(const struct app_config *cfg, UINT32 seed)
{
    (void)cfg;
    (void)seed;
    return NULL;
}

void me_destroy(struct macro_engine *e)
{
    (void)e;
}

void me_set_config(struct macro_engine *e, const struct app_config *cfg, struct me_key_event *ev, int max, int *n)
{
    (void)e;
    (void)cfg;
    (void)ev;
    (void)max;
    if (n != NULL)
    {
        *n = 0;
    }
}

INT64 me_on_input(struct macro_engine *e, DWORD stadia_buttons, INT64 now_us, struct me_key_event *ev, int max, int *n)
{
    (void)e;
    (void)stadia_buttons;
    (void)now_us;
    (void)ev;
    (void)max;
    if (n != NULL)
    {
        *n = 0;
    }
    return ME_NO_DEADLINE;
}

INT64 me_tick(struct macro_engine *e, INT64 now_us, BOOL *changed)
{
    (void)e;
    (void)now_us;
    if (changed != NULL)
    {
        *changed = FALSE;
    }
    return ME_NO_DEADLINE;
}

void me_compose(const struct macro_engine *e, const struct stadia_state *user, struct pad_state *out)
{
    (void)e;
    pad_from_stadia(user, 0, out);
}

void me_set_paused(struct macro_engine *e, BOOL paused)
{
    (void)e;
    (void)paused;
}

void me_release_all(struct macro_engine *e, struct me_key_event *ev, int max, int *n)
{
    (void)e;
    (void)ev;
    (void)max;
    if (n != NULL)
    {
        *n = 0;
    }
}

DWORD me_jitter_delay(UINT32 *rng, DWORD delay_ms, BYTE jitter_ms)
{
    (void)rng;
    (void)jitter_ms;
    return delay_ms;
}
