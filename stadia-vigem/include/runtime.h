/*
 * runtime.h -- Timer thread, per-device slots and publishing. Owner: SV-MAKRO-5.
 * Lock order: active_devices_lock, then the slot lock; never the other way round.
 *
 * Inside the runtime the full order is: active_devices_lock (main.c) -> registry lock -> slot
 * lock -> recorder lock. The timer thread takes only the registry lock (shared) and one slot
 * lock at a time, never active_devices_lock.
 *
 * - Callers of rt_on_input must keep ctx alive for the call (main.c holds active_devices_lock
 *   shared). rt_device_remove(ctx) must run before ctx is freed; when it returns, the publish and
 *   keys callbacks are never called for ctx again and the key ups of all held combos were sent.
 * - Publish and keys callbacks run under the registry lock: shared plus the slot lock on the
 *   input and timer threads, exclusive in rt_apply_config / rt_device_remove / rt_shutdown. They
 *   must not call back into the runtime or take active_devices_lock.
 * - Key ups for held combos are sent on device removal, on configuration change and on shutdown.
 * - Time base: 64-bit QueryPerformanceCounter converted to INT64 microseconds (no 49-day wrap).
 */

#ifndef RUNTIME_H
#define RUNTIME_H

#include <windows.h>

#include "macro.h"
#include "macro_engine.h"
#include "pad.h"
#include "stadia.h"

typedef void (*rt_publish_fn)(void *ctx, const struct pad_state *s);
typedef void (*rt_keys_fn)(const struct me_key_event *ev, int n);

/*
 * Sets the callbacks and starts the timer thread (high-resolution waitable timer, fallback to a
 * normal one with a debug log warning). Returns 0, or -1 if the thread could not be started; the
 * callbacks are set in any case, so input is still mapped (steps then only advance on input).
 */
int rt_init(rt_publish_fn pub, rt_keys_fn keys);
/* Stops the timer thread, releases held keys of all remaining devices and frees everything. */
void rt_shutdown(void);
void rt_device_add(void *ctx);
void rt_device_remove(void *ctx);
void rt_on_input(void *ctx, const struct stadia_state *s);
/* Activates a copy of c for all devices (and devices added later). Returns 0, or -1. */
int rt_apply_config(const struct app_config *c);

/* Copy of the active configuration (caller: config_free). Returns 0, or -1 on out of memory. */
int rt_get_config(struct app_config *out);
/* Number of devices known to the runtime. */
int rt_device_count(void);

/*
 * Macro recording (app_api rec_*). rt_rec_start pauses the engines (pure pass-through) and waits
 * for the first controller whose input changes; that controller is recorded, the others resume.
 * Controllers connected while waiting take part. The recorder ends by itself after 30 s or at
 * the step limit (the engine then resumes); the result is kept until rt_rec_stop.
 * rt_rec_status returns -1 when no recording was started, otherwise enum rec_state
 * (REC_WAITING, REC_RECORDING, REC_DONE) and the recorded steps and duration so far.
 * rt_rec_stop ends the recording and resumes all engines; it returns 0 and fills out (disabled
 * MACRO_CONTROLLER "Aufnahme", out->steps for free()), or -1 when nothing was recorded.
 */
int rt_rec_start(void);
int rt_rec_status(int *steps, DWORD *ms);
int rt_rec_stop(struct macro *out);

/* keys_send.c: rt_keys_fn that sends the events with SendInput (logs when fewer were sent). */
void keys_send(const struct me_key_event *ev, int n);

#endif /* RUNTIME_H */
