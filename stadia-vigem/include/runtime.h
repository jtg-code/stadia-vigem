/*
 * runtime.h -- Timer thread, per-device slots and publishing. Owner: SV-MAKRO-5.
 * Lock order: active_devices_lock, then the slot lock; never the other way round.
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

int rt_init(rt_publish_fn pub, rt_keys_fn keys);
void rt_shutdown(void);
void rt_device_add(void *ctx);
void rt_device_remove(void *ctx);
void rt_on_input(void *ctx, const struct stadia_state *s);
int rt_apply_config(const struct app_config *c);

#endif /* RUNTIME_H */
