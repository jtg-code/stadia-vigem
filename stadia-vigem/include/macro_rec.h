/*
 * macro_rec.h -- Macro recorder: turns a stream of pad states into macro steps.
 * Owner: SV-MAKRO-3 (additive changes only; the placeholder fields may be replaced).
 */

#ifndef MACRO_REC_H
#define MACRO_REC_H

#include <stdint.h>
#include <windows.h>

#include "macro.h"
#include "pad.h"

struct macro_rec
{
    int state; /* placeholder, replaced by SV-MAKRO-3 */
    INT64 start_us;
    int steps;
    DWORD ms;
};

void rec_start(struct macro_rec *r);
void rec_feed(struct macro_rec *r, const struct pad_state *s, INT64 now_us);
int rec_finish(struct macro_rec *r, struct macro *out);
int rec_status(const struct macro_rec *r, int *steps, DWORD *ms);

#endif /* MACRO_REC_H */
