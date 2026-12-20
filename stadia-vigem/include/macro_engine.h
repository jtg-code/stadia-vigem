/*
 * macro_engine.h -- Pure macro state machine (no threads, no I/O; clock and seed are injected).
 * Owner: SV-MAKRO-3 (additive changes only).
 *
 * Behaviour (plan PAKET-MAKRO-1, approach 1):
 * - Trigger: rising edge of the macro's trigger button. MACRO_ONCE runs to END, releasing the
 *   trigger does not abort. MACRO_REPEAT restarts at END while the trigger is still held.
 *   At most one controller macro runs per engine; a trigger while one runs is ignored.
 * - Channel ownership: every channel set by any step of the running macro belongs to the macro
 *   (start value 0 / released); all other channels pass through from the player. END returns
 *   every channel to the player. A repeat macro restarts on the time grid of its END; if END was
 *   missed by more than a whole run (standby), the next run starts at the late tick instead.
 *   A repeat macro whose delays are all 0 runs once.
 * - Trigger suppression (E1): the trigger button of every enabled macro is removed from the
 *   player's report, also while the macro is idle.
 * - Deadlines are absolute microseconds: deadline_k = deadline_{k-1} + jitter(delay_k) * 1000,
 *   so late ticks never shift later steps; overdue steps are applied in list order.
 * - MACRO_KEYS and the Assist/Capture bindings mirror the button: press -> key down event,
 *   release -> key up event (no auto repeat).
 * - Paused (recording): pure pass-through, no macro starts, no suppression. Key combos that are
 *   already held still get their key up when the button is released.
 * - Jitter is a plain timing variation of the waits between steps. It never changes button,
 *   stick or trigger values and never changes the order of the steps.
 * Not thread-safe: the caller serialises all calls per engine (slot lock in the runtime).
 */

#ifndef MACRO_ENGINE_H
#define MACRO_ENGINE_H

#include <stdint.h>
#include <windows.h>

#include "macro.h"
#include "pad.h"
#include "stadia.h"

#define ME_NO_DEADLINE INT64_MAX
#define ME_JITTER_MAX_MS MACRO_JITTER_MAX_MS /* single source: macro.h */

/*
 * Upper bound of key events one call can produce (Assist, Capture, one per MACRO_KEYS macro).
 * Pass ev buffers of at least this size: a key down that does not fit is dropped (no key up
 * follows); a key up that does not fit stays pending until the next release or me_release_all.
 */
#define ME_MAX_KEY_EVENTS (2 + MACRO_MAX_MACROS)

struct macro_engine;

struct me_key_event
{
    struct key_combo combo;
    BOOL down;
};

/*
 * Copies cfg (NULL = empty). Only enabled macros with exactly one trigger bit are used, at most
 * MACRO_MAX_MACROS. seed 0 is replaced by a fixed non-zero seed. Returns NULL on out of memory.
 */
struct macro_engine *me_create(const struct app_config *cfg, UINT32 seed);
void me_destroy(struct macro_engine *e);
/* Stops the running macro, emits key ups for all held combos, then copies the new cfg. */
void me_set_config(struct macro_engine *e, const struct app_config *cfg, struct me_key_event *ev, int max, int *n);
/*
 * Feeds the current Stadia buttons. Emits key events into ev (at most max, *n = count), starts
 * macros on rising edges and applies all steps due at now_us.
 * Returns the next deadline in microseconds or ME_NO_DEADLINE.
 */
INT64 me_on_input(struct macro_engine *e, DWORD stadia_buttons, INT64 now_us, struct me_key_event *ev, int max, int *n);
/* Applies all steps due at now_us in list order; *changed = TRUE if the overlay changed. */
INT64 me_tick(struct macro_engine *e, INT64 now_us, BOOL *changed);
/* Player state with suppressed triggers, overlaid by the channels owned by the running macro. */
void me_compose(const struct macro_engine *e, const struct stadia_state *user, struct pad_state *out);
/* TRUE stops the running macro; see "Paused" above. */
void me_set_paused(struct macro_engine *e, BOOL paused);
/* Emits key ups for all held combos and stops the running macro (device removal, shutdown). */
void me_release_all(struct macro_engine *e, struct me_key_event *ev, int max, int *n);
/* Pure: delay in [d-j, d+j] with j = min(jitter_ms, 10, delay_ms / 4); j == 0 returns delay_ms and leaves *rng unchanged. */
DWORD me_jitter_delay(UINT32 *rng, DWORD delay_ms, BYTE jitter_ms);
/* Maps the button channels (CH_A .. CH_RIGHT) in set_mask to XUSB_GAMEPAD_* bits. */
WORD me_channel_buttons(DWORD set_mask);

#endif /* MACRO_ENGINE_H */
