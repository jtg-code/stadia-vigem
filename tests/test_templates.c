/*
 * test_templates.c -- Rocket League templates: parse, invariants (mirror, channels, timing),
 * round trips, and one fake-clock engine run per template.
 */

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "macro_engine.h"
#include "macro_templates.h"
#include "tinytest.h"

#define TPL_N 4
#define TPL_ALLOWED_CH (CH_A | CH_B | CH_RB | CH_RT | CH_LT | CH_LX | CH_LY)
#define MS(x) ((INT64)(x) * 1000)
#define T0 ((INT64)1000000000)

static const WCHAR *tpl_ids[TPL_N] = {L"rl_speedflip_left", L"rl_speedflip_right", L"rl_fast_aerial", L"rl_half_flip"};
static const DWORD tpl_total_ms[TPL_N] = {1607, 1607, 525, 950};
enum
{
    IDX_LEFT = 0,
    IDX_RIGHT = 1
};

static void free_all(struct macro *t)
{
    int i;

    for (i = 0; i < TPL_N; i++)
    {
        free(t[i].steps);
        t[i].steps = NULL;
    }
}

static BOOL same_steps(const struct macro *a, const struct macro *b)
{
    int k;

    if (a->step_count != b->step_count)
    {
        return FALSE;
    }
    for (k = 0; k < a->step_count; k++)
    {
        const struct macro_step *x = &a->steps[k];
        const struct macro_step *y = &b->steps[k];

        if (x->delay_ms != y->delay_ms || x->set_mask != y->set_mask || x->end != y->end || x->v.buttons != y->v.buttons ||
            x->v.lt != y->v.lt || x->v.rt != y->v.rt || x->v.lx != y->v.lx || x->v.ly != y->v.ly || x->v.rx != y->v.rx ||
            x->v.ry != y->v.ry)
        {
            return FALSE;
        }
    }
    return TRUE;
}

/* Loads all templates; the caller frees them with free_all. Returns the number loaded. */
static int load_all(struct macro *t)
{
    int i;
    int loaded = 0;

    for (i = 0; i < TPL_N; i++)
    {
        memset(&t[i], 0, sizeof(t[i]));
        if (macro_templates_get(i, &t[i]) == 0)
        {
            loaded++;
        }
    }
    return loaded;
}

/* The test_* functions below take templates loaded by the caller and do not free them. */
static void test_properties(struct macro *t)
{
    struct macro tmp;
    int i;

    CHECK_EQ(macro_templates_count(), TPL_N);
    memset(&tmp, 0, sizeof(tmp));
    CHECK_EQ(macro_templates_get(TPL_N, &tmp), -1);
    CHECK_EQ(macro_templates_get(-1, &tmp), -1);
    for (i = 0; i < TPL_N; i++)
    {
        if (t[i].steps == NULL)
        {
            continue;
        }
        CHECK(wcscmp(t[i].template_id, tpl_ids[i]) == 0);
        CHECK(t[i].name[0] != 0);
        CHECK_EQ(t[i].type, MACRO_CONTROLLER);
        CHECK_EQ(t[i].mode, MACRO_ONCE);
        CHECK_EQ(t[i].enabled, 0);   /* disabled by default (E2) */
        CHECK_EQ(t[i].trigger, 0);   /* no preset trigger (E2) */
        CHECK_EQ(t[i].jitter_ms, 2); /* plan default */
        CHECK(t[i].jitter_ms <= MACRO_JITTER_MAX_MS);
        CHECK(t[i].step_count > 0);
        CHECK(t[i].step_count <= MACRO_MAX_STEPS);
        CHECK(t[i].steps[t[i].step_count - 1].end);
    }
}

static void test_steps(struct macro *t)
{
    int i;
    int k;

    for (i = 0; i < TPL_N; i++)
    {
        DWORD total = 0;
        int ends = 0;

        if (t[i].steps == NULL)
        {
            continue;
        }
        for (k = 0; k < t[i].step_count; k++)
        {
            const struct macro_step *s = &t[i].steps[k];

            CHECK(s->delay_ms == 0 || s->delay_ms >= 25);
            CHECK((s->set_mask & ~TPL_ALLOWED_CH) == 0);
            if (s->end)
            {
                ends++;
            }
            total += s->delay_ms;
        }
        CHECK_EQ(ends, 1);
        CHECK_EQ(total, tpl_total_ms[i]);
    }
}

/* Right template is the left one mirrored: LX sign flipped, LT=255 replaced by RB=1, all else equal. */
static void test_mirror(struct macro *t)
{
    const struct macro *l = &t[IDX_LEFT];
    const struct macro *r = &t[IDX_RIGHT];
    int k;

    CHECK(l->steps != NULL && r->steps != NULL);
    if (l->steps == NULL || r->steps == NULL)
    {
        return;
    }
    CHECK_EQ(l->step_count, r->step_count);
    if (l->step_count != r->step_count)
    {
        return;
    }
    for (k = 0; k < l->step_count; k++)
    {
        const struct macro_step *a = &l->steps[k];
        const struct macro_step *b = &r->steps[k];
        DWORD want_mask = (a->set_mask & ~CH_LT) | ((a->set_mask & CH_LT) ? CH_RB : 0);
        WORD want_buttons = (WORD)(a->v.buttons | ((a->set_mask & CH_LT) ? XUSB_GAMEPAD_RIGHT_SHOULDER : 0));

        CHECK_EQ(b->delay_ms, a->delay_ms);
        CHECK_EQ(b->end, a->end);
        CHECK_EQ(b->set_mask, want_mask);
        CHECK_EQ(b->v.buttons, want_buttons);
        CHECK_EQ(b->v.lx, -a->v.lx);
        CHECK_EQ(b->v.ly, a->v.ly);
        CHECK_EQ(b->v.rt, a->v.rt);
        CHECK_EQ(b->v.lt, 0);
        CHECK_EQ(b->v.rx, a->v.rx);
        CHECK_EQ(b->v.ry, a->v.ry);
    }
}

/* Left rolls with LT only, right rolls with RB only. */
static void test_roll_channels(struct macro *t)
{
    int k;
    int left_lt = 0;
    int left_rb = 0;
    int right_lt = 0;
    int right_rb = 0;

    for (k = 0; k < t[IDX_LEFT].step_count; k++)
    {
        const struct macro_step *s = &t[IDX_LEFT].steps[k];

        if (s->set_mask & CH_LT)
        {
            left_lt++;
            CHECK_EQ(s->v.lt, 255);
        }
        if (s->set_mask & CH_RB)
        {
            left_rb++;
        }
    }
    for (k = 0; k < t[IDX_RIGHT].step_count; k++)
    {
        const struct macro_step *s = &t[IDX_RIGHT].steps[k];

        if (s->set_mask & CH_LT)
        {
            right_lt++;
        }
        if (s->set_mask & CH_RB)
        {
            right_rb++;
            CHECK(s->v.buttons & XUSB_GAMEPAD_RIGHT_SHOULDER);
        }
    }
    CHECK_EQ(left_lt, 1);
    CHECK_EQ(left_rb, 0);
    CHECK_EQ(right_lt, 0);
    CHECK_EQ(right_rb, 1);
}

static void test_roundtrip_steps(struct macro *t)
{
    int i;

    for (i = 0; i < TPL_N; i++)
    {
        struct macro m2;
        struct parse_diag d;
        WCHAR *txt = NULL;

        if (t[i].steps == NULL)
        {
            continue;
        }
        memset(&m2, 0, sizeof(m2));
        CHECK_EQ(steps_format(&t[i], &txt), 0);
        CHECK(txt != NULL);
        if (txt == NULL)
        {
            continue;
        }
        CHECK_EQ(steps_parse(txt, &m2, &d), 0);
        CHECK(same_steps(&t[i], &m2));
        free(txt);
        free(m2.steps);
    }
}

static void test_roundtrip_config(struct macro *t)
{
    struct app_config c;
    struct app_config c2;
    struct parse_diag d;
    WCHAR *text = NULL;
    int i;

    memset(&c, 0, sizeof(c));
    memset(&c2, 0, sizeof(c2));
    c.version = 1;
    c.macro_count = TPL_N;
    c.macros = (struct macro *)calloc(TPL_N, sizeof(struct macro));
    CHECK(c.macros != NULL);
    if (c.macros == NULL)
    {
        free_all(t);
        return;
    }
    for (i = 0; i < TPL_N; i++)
    {
        c.macros[i] = t[i]; /* ownership moves to c */
        t[i].steps = NULL;
    }
    CHECK_EQ(config_validate(&c, &d), 0);
    CHECK_EQ(config_serialize(&c, &text), 0);
    CHECK(text != NULL);
    if (text != NULL)
    {
        CHECK_EQ(config_parse(text, wcslen(text), &c2, &d), 0);
        CHECK_EQ(c2.macro_count, TPL_N);
        for (i = 0; i < TPL_N && i < c2.macro_count; i++)
        {
            CHECK(wcscmp(c2.macros[i].template_id, tpl_ids[i]) == 0);
            CHECK_EQ(c2.macros[i].enabled, 0);
            CHECK_EQ(c2.macros[i].trigger, 0);
            CHECK_EQ(c2.macros[i].jitter_ms, 2);
            CHECK(same_steps(&c.macros[i], &c2.macros[i]));
        }
        CHECK_EQ(config_validate(&c2, &d), 0);
    }
    config_free(&c2);
    config_free(&c);
    free(text);
}

/* One fake-clock run of a template with the trigger pressed and held, then released. */
static void run_template(const struct macro *tpl, BYTE jitter, int *ended, INT64 *elapsed_us, int *saw_lt, int *saw_rb)
{
    struct macro m = *tpl;
    struct app_config c;
    struct macro_engine *e;
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    struct stadia_state u;
    struct pad_state out;
    INT64 next;
    INT64 now = T0;
    int n = 0;
    int guard = 0;
    BOOL changed = FALSE;

    *ended = 0;
    *elapsed_us = -1;
    *saw_lt = 0;
    *saw_rb = 0;
    m.enabled = TRUE;
    m.trigger = STADIA_BUTTON_LEFT;
    m.jitter_ms = jitter;
    memset(&c, 0, sizeof(c));
    c.version = 1;
    c.macro_count = 1;
    c.macros = &m;
    memset(&u, 0, sizeof(u));
    u.left_stick_x = u.left_stick_y = u.right_stick_x = u.right_stick_y = 128; /* centred sticks */

    e = me_create(&c, 1);
    CHECK(e != NULL);
    if (e == NULL)
    {
        return;
    }
    next = me_on_input(e, STADIA_BUTTON_LEFT, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 0);
    while (next != ME_NO_DEADLINE && guard < 1000)
    {
        guard++;
        now = next;
        next = me_tick(e, now, &changed);
        me_compose(e, &u, &out);
        if (out.lt == 255)
        {
            (*saw_lt)++;
        }
        if (out.buttons & XUSB_GAMEPAD_RIGHT_SHOULDER)
        {
            (*saw_rb)++;
        }
    }
    *ended = (next == ME_NO_DEADLINE);
    *elapsed_us = now - T0;
    /* END returns every owned channel to the player: nothing is held any more. */
    me_compose(e, &u, &out);
    CHECK_EQ(out.buttons, 0);
    CHECK_EQ(out.lt, 0);
    CHECK_EQ(out.rt, 0);
    CHECK_EQ(out.lx, 0);
    CHECK_EQ(out.ly, 0);
    /* Trigger suppression while held, then release. */
    me_on_input(e, 0, now, ev, ME_MAX_KEY_EVENTS, &n);
    me_destroy(e);
}

static void test_engine(struct macro *t)
{
    int i;

    for (i = 0; i < TPL_N; i++)
    {
        int ended = 0;
        int lt = 0;
        int rb = 0;
        INT64 elapsed = -1;
        INT64 bound;

        if (t[i].steps == NULL)
        {
            continue;
        }
        /* Jitter 0: exact timing, END at the sum of all delays. */
        run_template(&t[i], 0, &ended, &elapsed, &lt, &rb);
        CHECK(ended);
        CHECK_EQ(elapsed, MS(tpl_total_ms[i]));

        /* Jitter 2: END still reached, deviation bounded by 2 ms per step. */
        run_template(&t[i], 2, &ended, &elapsed, &lt, &rb);
        CHECK(ended);
        bound = MS(2 * t[i].step_count);
        CHECK(elapsed - MS(tpl_total_ms[i]) <= bound);
        CHECK(MS(tpl_total_ms[i]) - elapsed <= bound);

        if (i == IDX_LEFT)
        {
            CHECK(lt > 0 && rb == 0);
        }
        else if (i == IDX_RIGHT)
        {
            CHECK(rb > 0 && lt == 0);
        }
    }
}

int main(void)
{
    struct macro t[TPL_N];

    CHECK_EQ(load_all(t), TPL_N);
    test_properties(t);
    test_steps(t);
    test_mirror(t);
    test_roll_channels(t);
    test_roundtrip_steps(t);
    free_all(t);

    CHECK_EQ(load_all(t), TPL_N);
    test_roundtrip_config(t); /* takes ownership of the steps */

    CHECK_EQ(load_all(t), TPL_N);
    test_engine(t);
    free_all(t);

    return tt_finish("test_templates");
}
