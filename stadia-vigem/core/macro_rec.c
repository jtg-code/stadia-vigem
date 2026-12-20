/*
 * macro_rec.c -- Macro recorder (stub, real code: SV-MAKRO-3).
 */

#include <string.h>

#include "macro_rec.h"

void rec_start(struct macro_rec *r)
{
    memset(r, 0, sizeof(*r));
}

void rec_feed(struct macro_rec *r, const struct pad_state *s, INT64 now_us)
{
    (void)r;
    (void)s;
    (void)now_us;
}

int rec_finish(struct macro_rec *r, struct macro *out)
{
    (void)r;
    (void)out;
    return -1;
}

int rec_status(const struct macro_rec *r, int *steps, DWORD *ms)
{
    (void)r;
    if (steps != NULL)
    {
        *steps = 0;
    }
    if (ms != NULL)
    {
        *ms = 0;
    }
    return 0;
}
