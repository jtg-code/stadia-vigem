/*
 * macro_engine.c -- Pure macro state machine: edges, channel ownership, overlay, trigger
 * suppression, once/repeat, key events and jitter. No threads, no I/O; clock and seed are
 * injected by the caller. Behaviour is documented in macro_engine.h.
 *
 * Jitter is a plain timing variation of the waits between steps; it never changes values or
 * the order of the steps.
 */

#include <stdlib.h>
#include <string.h>

#include "macro_engine.h"

#define ME_SEED_FALLBACK 0x9E3779B9u

/* Button channels and their XUSB bits. */
static const struct
{
    DWORD channel;
    WORD xusb;
} me_button_channels[] = {
    {CH_A, XUSB_GAMEPAD_A},
    {CH_B, XUSB_GAMEPAD_B},
    {CH_X, XUSB_GAMEPAD_X},
    {CH_Y, XUSB_GAMEPAD_Y},
    {CH_LB, XUSB_GAMEPAD_LEFT_SHOULDER},
    {CH_RB, XUSB_GAMEPAD_RIGHT_SHOULDER},
    {CH_LS, XUSB_GAMEPAD_LEFT_THUMB},
    {CH_RS, XUSB_GAMEPAD_RIGHT_THUMB},
    {CH_START, XUSB_GAMEPAD_START},
    {CH_BACK, XUSB_GAMEPAD_BACK},
    {CH_GUIDE, XUSB_GAMEPAD_GUIDE},
    {CH_UP, XUSB_GAMEPAD_DPAD_UP},
    {CH_DOWN, XUSB_GAMEPAD_DPAD_DOWN},
    {CH_LEFT, XUSB_GAMEPAD_DPAD_LEFT},
    {CH_RIGHT, XUSB_GAMEPAD_DPAD_RIGHT},
};

/* Engine-private copy of one usable macro. */
struct me_macro
{
    enum macro_type type;
    enum macro_mode mode;
    DWORD trigger;   /* exactly one STADIA_BUTTON_* bit */
    BYTE jitter_ms;
    struct key_combo keys;
    DWORD own_mask;  /* union of the set_mask of all steps */
    INT64 total_ms;  /* nominal duration up to END; repeat needs > 0 */
    BOOL keys_held;  /* MACRO_KEYS: combo is down */
    int step_count;
    struct macro_step *steps;
};

struct macro_engine
{
    UINT32 rng;
    BOOL paused;
    struct key_binding assist, capture;
    BOOL assist_held, capture_held;
    int macro_count;
    struct me_macro *macros;
    DWORD suppress_mask;      /* triggers of all usable macros */
    DWORD buttons;            /* last Stadia buttons (edges, repeat) */
    int running;              /* index into macros, -1 = idle */
    int next_step;            /* next step of the running macro */
    INT64 deadline_us;        /* absolute deadline of steps[next_step] */
    DWORD owned;              /* channels owned by the running macro */
    struct pad_state overlay; /* values of the owned channels */
};

/* ---- Jitter ------------------------------------------------------------------------------ */

/* xorshift32 (Marsaglia). State 0 would stay 0 forever, so it is replaced by a fixed seed. */
static UINT32 xorshift32(UINT32 *state)
{
    UINT32 x = *state;

    if (x == 0)
    {
        x = ME_SEED_FALLBACK;
    }
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

DWORD me_jitter_delay(UINT32 *rng, DWORD delay_ms, BYTE jitter_ms)
{
    DWORD j = jitter_ms;

    if (j > ME_JITTER_MAX_MS)
    {
        j = ME_JITTER_MAX_MS;
    }
    if (j > delay_ms / 4)
    {
        j = delay_ms / 4;
    }
    if (j == 0 || rng == NULL)
    {
        return delay_ms;
    }
    if (delay_ms > MAXDWORD - j)
    {
        j = MAXDWORD - delay_ms;
    }
    return delay_ms - j + xorshift32(rng) % (2 * j + 1);
}

/* ---- Channels ---------------------------------------------------------------------------- */

WORD me_channel_buttons(DWORD set_mask)
{
    WORD w = 0;

    for (int i = 0; i < (int)(sizeof(me_button_channels) / sizeof(me_button_channels[0])); i++)
    {
        if ((set_mask & me_button_channels[i].channel) != 0)
        {
            w |= me_button_channels[i].xusb;
        }
    }
    return w;
}

/* Copies the channels in mask from src into dst. */
static void copy_channels(struct pad_state *dst, const struct pad_state *src, DWORD mask)
{
    WORD b = me_channel_buttons(mask);

    dst->buttons = (WORD)((dst->buttons & ~b) | (src->buttons & b));
    if ((mask & CH_LT) != 0)
    {
        dst->lt = src->lt;
    }
    if ((mask & CH_RT) != 0)
    {
        dst->rt = src->rt;
    }
    if ((mask & CH_LX) != 0)
    {
        dst->lx = src->lx;
    }
    if ((mask & CH_LY) != 0)
    {
        dst->ly = src->ly;
    }
    if ((mask & CH_RX) != 0)
    {
        dst->rx = src->rx;
    }
    if ((mask & CH_RY) != 0)
    {
        dst->ry = src->ry;
    }
}

/* ---- Configuration copy ------------------------------------------------------------------ */

static BOOL single_bit(DWORD v)
{
    return v != 0 && (v & (v - 1)) == 0;
}

static BOOL macro_usable(const struct macro *m)
{
    if (!m->enabled || !single_bit(m->trigger))
    {
        return FALSE;
    }
    if (m->type == MACRO_KEYS)
    {
        return TRUE;
    }
    return m->type == MACRO_CONTROLLER && m->step_count > 0 && m->steps != NULL;
}

static void free_macros(struct macro_engine *e)
{
    for (int i = 0; i < e->macro_count; i++)
    {
        free(e->macros[i].steps);
    }
    free(e->macros);
    e->macros = NULL;
    e->macro_count = 0;
    e->suppress_mask = 0;
}

/* Replaces the engine's configuration by a copy of cfg. On out of memory the engine is empty. */
static BOOL load_config(struct macro_engine *e, const struct app_config *cfg)
{
    int usable = 0;

    free_macros(e);
    memset(&e->assist, 0, sizeof(e->assist));
    memset(&e->capture, 0, sizeof(e->capture));
    if (cfg == NULL)
    {
        return TRUE;
    }
    e->assist = cfg->assist;
    e->capture = cfg->capture;
    if (cfg->macros == NULL || cfg->macro_count <= 0)
    {
        return TRUE;
    }

    for (int i = 0; i < cfg->macro_count && usable < MACRO_MAX_MACROS; i++)
    {
        usable += macro_usable(&cfg->macros[i]) ? 1 : 0;
    }
    if (usable == 0)
    {
        return TRUE;
    }
    e->macros = (struct me_macro *)calloc((size_t)usable, sizeof(struct me_macro));
    if (e->macros == NULL)
    {
        goto out_of_memory;
    }

    for (int i = 0; i < cfg->macro_count && e->macro_count < usable; i++)
    {
        const struct macro *src = &cfg->macros[i];
        struct me_macro *dst = &e->macros[e->macro_count];

        if (!macro_usable(src))
        {
            continue;
        }
        dst->type = src->type;
        dst->mode = src->mode;
        dst->trigger = src->trigger;
        dst->jitter_ms = src->jitter_ms;
        dst->keys = src->keys;
        if (src->type == MACRO_CONTROLLER)
        {
            dst->steps = (struct macro_step *)malloc((size_t)src->step_count * sizeof(struct macro_step));
            if (dst->steps == NULL)
            {
                goto out_of_memory;
            }
            memcpy(dst->steps, src->steps, (size_t)src->step_count * sizeof(struct macro_step));
            dst->step_count = src->step_count;
            for (int k = 0; k < src->step_count; k++)
            {
                dst->own_mask |= src->steps[k].set_mask;
                dst->total_ms += src->steps[k].delay_ms;
                if (src->steps[k].end)
                {
                    break;
                }
            }
        }
        e->suppress_mask |= dst->trigger;
        e->macro_count++;
    }
    return TRUE;

out_of_memory:
    free_macros(e);
    memset(&e->assist, 0, sizeof(e->assist));
    memset(&e->capture, 0, sizeof(e->capture));
    return FALSE;
}

/* ---- Running macro ----------------------------------------------------------------------- */

static void stop_macro(struct macro_engine *e)
{
    e->running = -1;
    e->next_step = 0;
    e->deadline_us = ME_NO_DEADLINE;
    e->owned = 0;
    memset(&e->overlay, 0, sizeof(e->overlay));
}

static void start_macro(struct macro_engine *e, int index, INT64 start_us)
{
    struct me_macro *m = &e->macros[index];

    e->running = index;
    e->next_step = 0;
    e->owned = m->own_mask;
    memset(&e->overlay, 0, sizeof(e->overlay));
    e->deadline_us = start_us + (INT64)me_jitter_delay(&e->rng, m->steps[0].delay_ms, m->jitter_ms) * 1000;
}

/*
 * Ends the running macro at its current deadline. MACRO_REPEAT restarts on the same time grid
 * (start = END deadline) while the trigger is still held. If END was missed by more than a whole
 * run (e.g. standby), the next run starts at now_us instead of replaying every missed run.
 */
static void finish_macro(struct macro_engine *e, INT64 now_us)
{
    int index = e->running;
    INT64 start_us = e->deadline_us;
    const struct me_macro *m = &e->macros[index];
    BOOL restart = m->mode == MACRO_REPEAT && m->total_ms > 0 && (e->buttons & m->trigger) != 0;

    stop_macro(e);
    if (restart)
    {
        if (now_us - start_us > (INT64)m->total_ms * 1000)
        {
            start_us = now_us;
        }
        start_macro(e, index, start_us);
    }
}

/* Applies every step whose deadline is <= now_us, in list order. Returns TRUE on any change. */
static BOOL advance(struct macro_engine *e, INT64 now_us)
{
    BOOL changed = FALSE;

    while (e->running >= 0 && e->deadline_us <= now_us)
    {
        struct me_macro *m = &e->macros[e->running];
        const struct macro_step *s = &m->steps[e->next_step];

        changed = TRUE;
        if (s->end)
        {
            finish_macro(e, now_us);
            continue;
        }
        copy_channels(&e->overlay, &s->v, s->set_mask);
        e->next_step++;
        if (e->next_step >= m->step_count)
        {
            finish_macro(e, now_us); /* missing END (invalid config): end right after the last step */
            continue;
        }
        e->deadline_us += (INT64)me_jitter_delay(&e->rng, m->steps[e->next_step].delay_ms, m->jitter_ms) * 1000;
    }
    return changed;
}

static INT64 next_deadline(const struct macro_engine *e)
{
    return e->running >= 0 ? e->deadline_us : ME_NO_DEADLINE;
}

/* ---- Key events -------------------------------------------------------------------------- */

struct ev_out
{
    struct me_key_event *ev;
    int max;
    int count;
};

/* Appends one event. FALSE when the buffer is full: the caller then keeps its held state. */
static BOOL emit(struct ev_out *o, const struct key_combo *combo, BOOL down)
{
    if (o->ev == NULL || o->count >= o->max)
    {
        return FALSE;
    }
    o->ev[o->count].combo = *combo;
    o->ev[o->count].down = down;
    o->count++;
    return TRUE;
}

/* Mirrors one button onto a key combo: rising edge -> down; up is repeated every call while the
 * button is not down, until it fits into the event buffer. */
static void mirror(struct ev_out *o, const struct key_combo *combo, BOOL active, BOOL *held, DWORD bit, DWORD buttons, DWORD pressed)
{
    if (*held && (buttons & bit) == 0)
    {
        *held = !emit(o, combo, FALSE);
    }
    else if (!*held && active && combo->vk != 0 && (pressed & bit) != 0)
    {
        *held = emit(o, combo, TRUE);
    }
}

/* Emits key ups for every held combo. */
static void release_keys(struct macro_engine *e, struct ev_out *o)
{
    if (e->assist_held)
    {
        e->assist_held = !emit(o, &e->assist.combo, FALSE);
    }
    if (e->capture_held)
    {
        e->capture_held = !emit(o, &e->capture.combo, FALSE);
    }
    for (int i = 0; i < e->macro_count; i++)
    {
        struct me_macro *m = &e->macros[i];
        if (m->keys_held)
        {
            m->keys_held = !emit(o, &m->keys, FALSE);
        }
    }
}

/* ---- Public interface -------------------------------------------------------------------- */

struct macro_engine *me_create(const struct app_config *cfg, UINT32 seed)
{
    struct macro_engine *e = (struct macro_engine *)calloc(1, sizeof(struct macro_engine));

    if (e == NULL)
    {
        return NULL;
    }
    e->rng = seed != 0 ? seed : ME_SEED_FALLBACK;
    stop_macro(e);
    if (!load_config(e, cfg))
    {
        free(e);
        return NULL;
    }
    return e;
}

void me_destroy(struct macro_engine *e)
{
    if (e == NULL)
    {
        return;
    }
    free_macros(e);
    free(e);
}

void me_set_config(struct macro_engine *e, const struct app_config *cfg, struct me_key_event *ev, int max, int *n)
{
    me_release_all(e, ev, max, n);
    if (e != NULL)
    {
        load_config(e, cfg);
    }
}

INT64 me_on_input(struct macro_engine *e, DWORD stadia_buttons, INT64 now_us, struct me_key_event *ev, int max, int *n)
{
    struct ev_out o = {ev, max, 0};
    DWORD pressed;
    DWORD handled = 0;

    if (e == NULL)
    {
        if (n != NULL)
        {
            *n = 0;
        }
        return ME_NO_DEADLINE;
    }
    pressed = stadia_buttons & ~e->buttons;
    e->buttons = stadia_buttons;

    /* Bindings work while paused; they are button mappings, not macros. */
    mirror(&o, &e->assist.combo, e->assist.enabled, &e->assist_held, STADIA_BUTTON_ASSIST, e->buttons, pressed);
    mirror(&o, &e->capture.combo, e->capture.enabled, &e->capture_held, STADIA_BUTTON_CAPTURE, e->buttons, pressed);

    for (int i = 0; i < e->macro_count; i++)
    {
        struct me_macro *m = &e->macros[i];
        BOOL edge = (pressed & m->trigger & ~handled) != 0;

        if (m->type == MACRO_KEYS)
        {
            /* Held combos are always released; new ones only start when not paused. */
            mirror(&o, &m->keys, edge && !e->paused, &m->keys_held, m->trigger, e->buttons, pressed);
        }
        else if (edge && !e->paused && e->running < 0)
        {
            start_macro(e, i, now_us);
        }
        if (edge)
        {
            handled |= m->trigger; /* first macro in list order wins a trigger */
        }
    }
    if (!e->paused)
    {
        advance(e, now_us);
    }
    if (n != NULL)
    {
        *n = o.count;
    }
    return next_deadline(e);
}

INT64 me_tick(struct macro_engine *e, INT64 now_us, BOOL *changed)
{
    BOOL c = FALSE;

    if (e != NULL && !e->paused)
    {
        c = advance(e, now_us);
    }
    if (changed != NULL)
    {
        *changed = c;
    }
    return e != NULL ? next_deadline(e) : ME_NO_DEADLINE;
}

void me_compose(const struct macro_engine *e, const struct stadia_state *user, struct pad_state *out)
{
    struct stadia_state neutral;
    DWORD suppress = 0;

    if (user == NULL)
    {
        memset(&neutral, 0, sizeof(neutral));
        neutral.left_stick_x = neutral.left_stick_y = 128;
        neutral.right_stick_x = neutral.right_stick_y = 128;
        user = &neutral;
    }
    if (e != NULL && !e->paused)
    {
        suppress = e->suppress_mask;
    }
    pad_from_stadia(user, suppress, out);
    if (e != NULL && e->running >= 0)
    {
        copy_channels(out, &e->overlay, e->owned);
    }
}

void me_set_paused(struct macro_engine *e, BOOL paused)
{
    if (e == NULL)
    {
        return;
    }
    e->paused = paused;
    if (paused)
    {
        stop_macro(e);
    }
}

void me_release_all(struct macro_engine *e, struct me_key_event *ev, int max, int *n)
{
    struct ev_out o = {ev, max, 0};

    if (e != NULL)
    {
        release_keys(e, &o);
        stop_macro(e);
    }
    if (n != NULL)
    {
        *n = o.count;
    }
}
