/*
 * macro_rec.c -- Macro recorder: filters a stream of pad states and turns the changes into
 * macro steps. Pure (no threads, no I/O); timestamps are injected. See macro_rec.h.
 */

#include <stdlib.h>
#include <string.h>

#include "macro_engine.h"
#include "macro_rec.h"

#define REC_ANALOG_COUNT 6
#define REC_STICK_FULL (32767 - REC_STICK_HYST) /* within 3 % of full deflection */
#define REC_TRIGGER_LOW 8
#define REC_TRIGGER_HIGH 247

static const DWORD rec_analog_channels[REC_ANALOG_COUNT] = {CH_LT, CH_RT, CH_LX, CH_LY, CH_RX, CH_RY};

/* ---- Channel access ---------------------------------------------------------------------- */

static int analog_get(const struct pad_state *p, int i)
{
    switch (i)
    {
    case 0:
        return p->lt;
    case 1:
        return p->rt;
    case 2:
        return p->lx;
    case 3:
        return p->ly;
    case 4:
        return p->rx;
    default:
        return p->ry;
    }
}

static void analog_set(struct pad_state *p, int i, int v)
{
    switch (i)
    {
    case 0:
        p->lt = (BYTE)v;
        break;
    case 1:
        p->rt = (BYTE)v;
        break;
    case 2:
        p->lx = (SHORT)v;
        break;
    case 3:
        p->ly = (SHORT)v;
        break;
    case 4:
        p->rx = (SHORT)v;
        break;
    default:
        p->ry = (SHORT)v;
        break;
    }
}

static int analog_hyst(int i)
{
    return i < 2 ? REC_TRIGGER_HYST : REC_STICK_HYST;
}

/* Released / full values of a filtered analog channel. */
static BOOL analog_extreme(int i, int v)
{
    if (i < 2)
    {
        return v == 0 || v == 255;
    }
    return v == 0 || v == 32767 || v == -32767;
}

/* Copies the channels in mask from src into dst. */
static void copy_channels(struct pad_state *dst, const struct pad_state *src, DWORD mask)
{
    WORD b = me_channel_buttons(mask);

    dst->buttons = (WORD)((dst->buttons & ~b) | (src->buttons & b));
    for (int i = 0; i < REC_ANALOG_COUNT; i++)
    {
        if ((mask & rec_analog_channels[i]) != 0)
        {
            analog_set(dst, i, analog_get(src, i));
        }
    }
}

/* Channels whose value differs from neutral (released / 0). */
static DWORD non_neutral(const struct pad_state *p)
{
    DWORD mask = 0;

    for (DWORD c = CH_A; c <= CH_RIGHT; c <<= 1)
    {
        if ((p->buttons & me_channel_buttons(c)) != 0)
        {
            mask |= c;
        }
    }
    for (int i = 0; i < REC_ANALOG_COUNT; i++)
    {
        if (analog_get(p, i) != 0)
        {
            mask |= rec_analog_channels[i];
        }
    }
    return mask;
}

/* ---- Noise filter ------------------------------------------------------------------------ */

static int filter_stick(int v)
{
    if (v < -32767)
    {
        v = -32767;
    }
    if (v >= -REC_STICK_DEADZONE && v <= REC_STICK_DEADZONE)
    {
        return 0;
    }
    if (v >= REC_STICK_FULL)
    {
        return 32767;
    }
    if (v <= -REC_STICK_FULL)
    {
        return -32767;
    }
    return v;
}

static int filter_trigger(int v)
{
    if (v <= REC_TRIGGER_LOW)
    {
        return 0;
    }
    if (v >= REC_TRIGGER_HIGH)
    {
        return 255;
    }
    return v;
}

static void filter(const struct pad_state *in, struct pad_state *out)
{
    out->buttons = in->buttons;
    out->lt = (BYTE)filter_trigger(in->lt);
    out->rt = (BYTE)filter_trigger(in->rt);
    out->lx = (SHORT)filter_stick(in->lx);
    out->ly = (SHORT)filter_stick(in->ly);
    out->rx = (SHORT)filter_stick(in->rx);
    out->ry = (SHORT)filter_stick(in->ry);
}

/*
 * Compares a filtered sample with the recorded state. Buttons count exactly; an analog channel
 * changes when its samples since its last change no longer fit into the +-hysteresis window, or
 * when it reaches released/full and the recorded value differs (a ramp ends exactly there).
 * Updates the windows and the recorded values of the changed channels; returns their mask.
 */
static DWORD detect_changes(struct macro_rec *r, const struct pad_state *f)
{
    DWORD mask = 0;
    WORD diff = (WORD)(f->buttons ^ r->ref.buttons);

    for (DWORD c = CH_A; c <= CH_RIGHT; c <<= 1)
    {
        if ((diff & me_channel_buttons(c)) != 0)
        {
            mask |= c;
        }
    }
    for (int i = 0; i < REC_ANALOG_COUNT; i++)
    {
        int v = analog_get(f, i);
        int lo = v < r->lo[i] ? v : r->lo[i];
        int hi = v > r->hi[i] ? v : r->hi[i];

        if (hi - lo > 2 * analog_hyst(i) || (analog_extreme(i, v) && v != analog_get(&r->ref, i)))
        {
            mask |= rec_analog_channels[i];
            r->lo[i] = r->hi[i] = v;
        }
        else
        {
            r->lo[i] = lo;
            r->hi[i] = hi;
        }
    }
    copy_channels(&r->ref, f, mask);
    return mask;
}

/* ---- Public interface -------------------------------------------------------------------- */

void rec_start(struct macro_rec *r)
{
    if (r != NULL)
    {
        memset(r, 0, sizeof(*r));
        r->state = REC_WAITING;
    }
}

void rec_feed(struct macro_rec *r, const struct pad_state *s, INT64 now_us)
{
    struct pad_state f;
    struct macro_step *step;
    DWORD mask;
    DWORD abs_ms;

    if (r == NULL || s == NULL || r->state == REC_DONE)
    {
        return;
    }
    if (r->have_base && now_us < r->last_us)
    {
        now_us = r->last_us; /* the clock never runs backwards for the recording */
    }
    r->last_us = now_us;
    filter(s, &f);

    if (!r->have_base)
    {
        r->have_base = TRUE;
        r->ref = f;
        for (int i = 0; i < REC_ANALOG_COUNT; i++)
        {
            r->lo[i] = r->hi[i] = analog_get(&f, i);
        }
        return;
    }
    if (r->state == REC_RECORDING)
    {
        if (now_us - r->start_us >= REC_MAX_US)
        {
            r->state = REC_DONE;
            return;
        }
        r->ms = (DWORD)((now_us - r->start_us) / 1000);
    }

    mask = detect_changes(r, &f);
    if (mask == 0)
    {
        return;
    }
    if (r->steps >= MACRO_MAX_STEPS - 1)
    {
        r->state = REC_DONE; /* no room left besides END */
        return;
    }
    if (r->state == REC_WAITING)
    {
        r->state = REC_RECORDING;
        r->start_us = now_us;
        r->first = r->ref;
        r->ms = 0;
    }

    abs_ms = (DWORD)((now_us - r->start_us + 500) / 1000);
    step = &r->buf[r->steps++];
    memset(step, 0, sizeof(*step));
    step->delay_ms = abs_ms - r->last_abs_ms;
    step->set_mask = mask;
    copy_channels(&step->v, &f, mask);
    r->last_abs_ms = abs_ms;
}

int rec_finish(struct macro_rec *r, struct macro *out)
{
    struct macro_step *steps;
    DWORD owned = 0;
    DWORD extra;
    int count;

    if (r == NULL || out == NULL)
    {
        return -1;
    }
    r->state = REC_DONE;
    if (r->steps == 0)
    {
        return -1;
    }
    count = r->steps + 1;
    steps = (struct macro_step *)malloc((size_t)count * sizeof(struct macro_step));
    if (steps == NULL)
    {
        return -1;
    }
    memcpy(steps, r->buf, (size_t)r->steps * sizeof(struct macro_step));

    /* Owned channels start at 0 on playback: give step 0 their recorded start values. */
    for (int i = 0; i < r->steps; i++)
    {
        owned |= steps[i].set_mask;
    }
    extra = owned & ~steps[0].set_mask & non_neutral(&r->first);
    steps[0].set_mask |= extra;
    copy_channels(&steps[0].v, &r->first, extra);

    memset(&steps[r->steps], 0, sizeof(struct macro_step));
    steps[r->steps].delay_ms = REC_END_TAIL_MS;
    steps[r->steps].end = TRUE;

    memset(out, 0, sizeof(*out));
    wcscpy_s(out->name, MACRO_MAX_NAME, L"Aufnahme");
    out->type = MACRO_CONTROLLER;
    out->enabled = FALSE;
    out->trigger = 0;
    out->mode = MACRO_ONCE;
    out->jitter_ms = 0;
    out->step_count = count;
    out->steps = steps;
    return 0;
}

int rec_status(const struct macro_rec *r, int *steps, DWORD *ms)
{
    if (steps != NULL)
    {
        *steps = r != NULL ? r->steps : 0;
    }
    if (ms != NULL)
    {
        *ms = r != NULL ? r->ms : 0;
    }
    return r != NULL ? r->state : -1;
}
