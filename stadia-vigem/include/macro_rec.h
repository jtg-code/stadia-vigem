/*
 * macro_rec.h -- Macro recorder: turns a stream of pad states into macro steps.
 * Owner: SV-MAKRO-3 (additive changes only; the placeholder fields may be replaced).
 *
 * Pure (no threads, no I/O); timestamps are injected in microseconds (QPC of the report).
 * - The first sample after rec_start is the baseline. Recording starts with the first change
 *   (step 0, delay 0) and ends with rec_finish ("Stopp") or REC_MAX_US after the first change.
 * - Noise filter: sticks with a dead zone of +-8 % (-> 0), values within 3 % of full deflection
 *   snap to full; triggers <= 8 -> 0, >= 247 -> 255. An analog channel counts as changed when its
 *   samples since its last change no longer fit into a window of +-3 % (sticks) or +-8 (triggers),
 *   or when it reaches released/full and the recorded value differs. Buttons count exactly.
 * - Every sample with at least one changed channel becomes one step (delay rounded to ms on the
 *   absolute time line, so rounding never accumulates). At most MACRO_MAX_STEPS - 1 steps plus END;
 *   reaching the limit ends the recording.
 * - rec_finish appends END = last change + REC_END_TAIL_MS. Channels that change later but were
 *   already non-neutral at the first change get their start value in step 0, so playback (owned
 *   channels start at 0) reproduces the recording. Channels that never change are not recorded.
 */

#ifndef MACRO_REC_H
#define MACRO_REC_H

#include <stdint.h>
#include <windows.h>

#include "macro.h"
#include "pad.h"

#define REC_MAX_US (30LL * 1000 * 1000) /* recording ends 30 s after the first change */
#define REC_END_TAIL_MS 50              /* END = last change + 50 ms */
#define REC_STICK_DEADZONE 2621         /* 8 % of 32767: |x| <= dead zone -> 0 */
#define REC_STICK_HYST 983              /* 3 % of 32767: window +-3 % */
#define REC_TRIGGER_HYST 8              /* window +-8 */

/* Return value of rec_status. */
enum rec_state
{
    REC_WAITING = 0,   /* started, waiting for the first change */
    REC_RECORDING = 1, /* recording */
    REC_DONE = 2       /* finished (rec_finish, 30 s or step limit) */
};

/* About 12 KB (fixed step buffer, no allocation while recording): keep it static or on the heap. */
struct macro_rec
{
    int state;              /* enum rec_state */
    BOOL have_base;         /* baseline sample seen */
    INT64 start_us;         /* time of the first change */
    INT64 last_us;          /* time of the last sample (never decreases) */
    DWORD last_abs_ms;      /* time of the last step relative to start_us */
    int steps;              /* recorded steps without END */
    DWORD ms;               /* recorded duration so far */
    struct pad_state ref;   /* last recorded value of every channel */
    struct pad_state first; /* ref right after the first change */
    int lo[6], hi[6];       /* analog windows (LT, RT, LX, LY, RX, RY) since their last change */
    struct macro_step buf[MACRO_MAX_STEPS];
};

void rec_start(struct macro_rec *r);
void rec_feed(struct macro_rec *r, const struct pad_state *s, INT64 now_us);
/*
 * Builds a disabled MACRO_CONTROLLER macro "Aufnahme" (no trigger, once, jitter 0) from the
 * recording and ends it. out->steps is allocated with malloc (caller frees with free()).
 * Returns 0, or -1 if nothing was recorded or memory ran out (out untouched).
 */
int rec_finish(struct macro_rec *r, struct macro *out);
/* Returns enum rec_state (-1 for NULL); *steps = steps without END, *ms = duration so far. */
int rec_status(const struct macro_rec *r, int *steps, DWORD *ms);

#endif /* MACRO_REC_H */
