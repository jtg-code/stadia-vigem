/*
 * test_engine.c -- Macro engine with a fake clock: jitter rule, deadlines, triggers, ownership,
 * suppression, once/repeat, key events, config switch, pause.
 */

#include <string.h>

#include "macro_engine.h"
#include "tinytest.h"

/* ---- Jitter rule (me_jitter_delay) ------------------------------------------------------- */

/* Spec: j = min(J, 10, d / 4). Written out from the plan, not from the implementation. */
static DWORD spec_j(DWORD d, DWORD jitter)
{
    DWORD j = jitter;
    if (j > 10)
    {
        j = 10;
    }
    if (j > d / 4)
    {
        j = d / 4;
    }
    return j;
}

static void test_jitter_matrix(void)
{
    static const DWORD delays[] = {0, 1, 3, 4, 25, 92, 490, 60000};
    int out_of_range = 0;
    int edge_missing = 0;
    int rng_moved_at_zero = 0;
    int not_identical_at_zero = 0;

    for (int di = 0; di < (int)(sizeof(delays) / sizeof(delays[0])); di++)
    {
        for (DWORD jit = 0; jit <= 12; jit++)
        {
            DWORD d = delays[di];
            DWORD j = spec_j(d, jit);
            UINT32 rng = 0x12345678u + (UINT32)(di * 13 + jit);
            BOOL low = FALSE;
            BOOL high = FALSE;

            for (int k = 0; k < 10000; k++)
            {
                UINT32 before = rng;
                DWORD r = me_jitter_delay(&rng, d, (BYTE)jit);

                if (r < d - j || r > d + j)
                {
                    out_of_range++;
                }
                if (j == 0)
                {
                    if (r != d)
                    {
                        not_identical_at_zero++;
                    }
                    if (rng != before)
                    {
                        rng_moved_at_zero++;
                    }
                }
                low = low || r == d - j;
                high = high || r == d + j;
            }
            if (!low || !high)
            {
                edge_missing++;
                printf("edge missing: d=%lu J=%lu j=%lu low=%d high=%d\n", d, jit, j, low, high);
            }
        }
    }
    CHECK_EQ(out_of_range, 0);
    CHECK_EQ(edge_missing, 0);
    CHECK_EQ(rng_moved_at_zero, 0);
    CHECK_EQ(not_identical_at_zero, 0);
}

static void test_jitter_examples(void)
{
    /* Worked examples (independent of the formula above). */
    UINT32 rng = 1;
    DWORD minv = 0xFFFFFFFFu;
    DWORD maxv = 0;

    /* d = 25, J = 12 -> capped by d/4 = 6: [19, 31]. */
    for (int k = 0; k < 5000; k++)
    {
        DWORD r = me_jitter_delay(&rng, 25, 12);
        minv = r < minv ? r : minv;
        maxv = r > maxv ? r : maxv;
    }
    CHECK_EQ(minv, 19);
    CHECK_EQ(maxv, 31);

    /* d = 490, J = 12 -> hard maximum 10: [480, 500]. */
    minv = 0xFFFFFFFFu;
    maxv = 0;
    for (int k = 0; k < 5000; k++)
    {
        DWORD r = me_jitter_delay(&rng, 490, 12);
        minv = r < minv ? r : minv;
        maxv = r > maxv ? r : maxv;
    }
    CHECK_EQ(minv, 480);
    CHECK_EQ(maxv, 500);

    /* d = 0 stays 0, d = 3 stays 3 (3/4 = 0), and the generator does not move. */
    rng = 77;
    CHECK_EQ(me_jitter_delay(&rng, 0, 10), 0);
    CHECK_EQ(me_jitter_delay(&rng, 3, 10), 3);
    CHECK_EQ(me_jitter_delay(&rng, 92, 0), 92);
    CHECK_EQ(rng, 77);

    /* NULL generator: no variation. */
    CHECK_EQ(me_jitter_delay(NULL, 92, 10), 92);
}

static void test_jitter_seed(void)
{
    UINT32 a = 4242;
    UINT32 b = 4242;
    UINT32 c = 4243;
    int same = 1;
    int differs = 0;

    for (int k = 0; k < 1000; k++)
    {
        DWORD ra = me_jitter_delay(&a, 92, 10);
        DWORD rb = me_jitter_delay(&b, 92, 10);
        DWORD rc = me_jitter_delay(&c, 92, 10);
        same = same && ra == rb;
        differs = differs || ra != rc;
    }
    CHECK(same);
    CHECK(differs);

    /* Seed 0 must not lock the generator at a constant. */
    {
        UINT32 z = 0;
        DWORD first = me_jitter_delay(&z, 92, 10);
        int varies = 0;
        for (int k = 0; k < 100; k++)
        {
            varies = varies || me_jitter_delay(&z, 92, 10) != first;
        }
        CHECK(varies);
    }
}

/* ---- Builders (macros are built in code, no parser) ------------------------------------- */

#define T0 1000000LL /* fake clock start in microseconds */
#define MS(x) ((INT64)(x) * 1000)

static struct stadia_state user_state(DWORD buttons)
{
    struct stadia_state s;

    memset(&s, 0, sizeof(s));
    s.buttons = buttons;
    s.left_stick_x = s.left_stick_y = s.right_stick_x = s.right_stick_y = 128;
    return s;
}

static struct macro_step step_buttons(DWORD delay_ms, DWORD channels, WORD pressed_xusb)
{
    struct macro_step s;

    memset(&s, 0, sizeof(s));
    s.delay_ms = delay_ms;
    s.set_mask = channels;
    s.v.buttons = pressed_xusb;
    return s;
}

static struct macro_step step_lx(DWORD delay_ms, SHORT lx)
{
    struct macro_step s;

    memset(&s, 0, sizeof(s));
    s.delay_ms = delay_ms;
    s.set_mask = CH_LX;
    s.v.lx = lx;
    return s;
}

static struct macro_step step_end(DWORD delay_ms)
{
    struct macro_step s;

    memset(&s, 0, sizeof(s));
    s.delay_ms = delay_ms;
    s.end = TRUE;
    return s;
}

static struct macro make_macro(DWORD trigger, enum macro_mode mode, BYTE jitter, struct macro_step *steps, int n)
{
    struct macro m;

    memset(&m, 0, sizeof(m));
    m.type = MACRO_CONTROLLER;
    m.enabled = TRUE;
    m.trigger = trigger;
    m.mode = mode;
    m.jitter_ms = jitter;
    m.steps = steps;
    m.step_count = n;
    return m;
}

static struct macro make_keys_macro(DWORD trigger, BYTE mods, BYTE vk)
{
    struct macro m;

    memset(&m, 0, sizeof(m));
    m.type = MACRO_KEYS;
    m.enabled = TRUE;
    m.trigger = trigger;
    m.keys.mods = mods;
    m.keys.vk = vk;
    return m;
}

static struct app_config make_config(struct macro *macros, int n)
{
    struct app_config c;

    memset(&c, 0, sizeof(c));
    c.version = 1;
    c.macro_count = n;
    c.macros = macros;
    return c;
}

static struct pad_state compose(const struct macro_engine *e, DWORD buttons)
{
    struct stadia_state u = user_state(buttons);
    struct pad_state p;

    me_compose(e, &u, &p);
    return p;
}

static INT64 press(struct macro_engine *e, DWORD buttons, INT64 now)
{
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;

    return me_on_input(e, buttons, now, ev, ME_MAX_KEY_EVENTS, &n);
}

/* ---- Timeline with a fake clock ---------------------------------------------------------- */

/* A=1 at 0, A=0 at +100 ms, LX=20000 at +150 ms, END at +350 ms. */
static struct macro_step timeline_steps[4];

static struct macro_engine *timeline_engine(enum macro_mode mode, BYTE jitter, UINT32 seed)
{
    static struct macro m[1];
    struct app_config c;

    timeline_steps[0] = step_buttons(0, CH_A, XUSB_GAMEPAD_A);
    timeline_steps[1] = step_buttons(100, CH_A, 0);
    timeline_steps[2] = step_lx(50, 20000);
    timeline_steps[3] = step_end(200);
    m[0] = make_macro(STADIA_BUTTON_LEFT, mode, jitter, timeline_steps, 4);
    c = make_config(m, 1);
    return me_create(&c, seed);
}

static void test_timeline_exact(void)
{
    struct macro_engine *e = timeline_engine(MACRO_ONCE, 0, 1);
    BOOL changed = TRUE;
    INT64 next;

    CHECK(e != NULL);
    if (e == NULL)
    {
        return;
    }

    /* Idle: nothing scheduled. */
    CHECK_EQ(me_tick(e, T0, &changed), ME_NO_DEADLINE);
    CHECK(!changed);

    /* Trigger: step 0 (delay 0) applies immediately. */
    next = press(e, STADIA_BUTTON_LEFT, T0);
    CHECK_EQ(next, T0 + MS(100));
    CHECK_EQ(compose(e, 0).buttons, XUSB_GAMEPAD_A);

    /* 1 us before the deadline nothing happens. */
    CHECK_EQ(me_tick(e, T0 + MS(100) - 1, &changed), T0 + MS(100));
    CHECK(!changed);
    CHECK_EQ(compose(e, 0).buttons, XUSB_GAMEPAD_A);

    /* Exactly at the deadline. */
    CHECK_EQ(me_tick(e, T0 + MS(100), &changed), T0 + MS(150));
    CHECK(changed);
    CHECK_EQ(compose(e, 0).buttons, 0);
    CHECK_EQ(compose(e, 0).lx, 0);

    CHECK_EQ(me_tick(e, T0 + MS(150), &changed), T0 + MS(350));
    CHECK(changed);
    CHECK_EQ(compose(e, 0).lx, 20000);

    /* END returns all channels to the player. */
    CHECK_EQ(me_tick(e, T0 + MS(350), &changed), ME_NO_DEADLINE);
    CHECK(changed);
    {
        struct stadia_state u = user_state(STADIA_BUTTON_A);
        struct pad_state p;
        u.left_stick_x = 0;
        me_compose(e, &u, &p);
        CHECK_EQ(p.buttons, XUSB_GAMEPAD_A);
        CHECK_EQ(p.lx, -32767);
    }
    me_destroy(e);
}

static void test_timeline_late_ticks(void)
{
    struct macro_engine *e = timeline_engine(MACRO_ONCE, 0, 1);
    BOOL changed = FALSE;

    CHECK(e != NULL);
    if (e == NULL)
    {
        return;
    }
    CHECK_EQ(press(e, STADIA_BUTTON_LEFT, T0), T0 + MS(100));

    /* Every tick 3 ms late: the following deadlines stay on the nominal grid. */
    CHECK_EQ(me_tick(e, T0 + MS(103), &changed), T0 + MS(150));
    CHECK(changed);
    CHECK_EQ(me_tick(e, T0 + MS(153), &changed), T0 + MS(350));
    CHECK_EQ(compose(e, 0).lx, 20000);
    CHECK_EQ(me_tick(e, T0 + MS(353), &changed), ME_NO_DEADLINE);
    me_destroy(e);

    /* One very late tick catches up every overdue step in list order and ends the macro. */
    e = timeline_engine(MACRO_ONCE, 0, 1);
    press(e, STADIA_BUTTON_LEFT, T0);
    CHECK_EQ(me_tick(e, T0 + MS(160), &changed), T0 + MS(350));
    CHECK(changed);
    CHECK_EQ(compose(e, 0).buttons, 0);  /* A=1 then A=0, in that order */
    CHECK_EQ(compose(e, 0).lx, 20000);
    CHECK_EQ(me_tick(e, T0 + MS(5000), &changed), ME_NO_DEADLINE);
    me_destroy(e);
}

static void test_ownership(void)
{
    struct macro_engine *e = timeline_engine(MACRO_ONCE, 0, 1);
    struct stadia_state u = user_state(STADIA_BUTTON_LEFT | STADIA_BUTTON_A | STADIA_BUTTON_B);
    struct pad_state p;
    BOOL changed;

    CHECK(e != NULL);
    if (e == NULL)
    {
        return;
    }
    u.left_stick_x = 0;    /* player: full left */
    u.right_stick_y = 0;   /* player: right stick full up */
    u.right_trigger = 200; /* player: RT */

    me_on_input(e, u.buttons, T0, NULL, 0, NULL);
    me_compose(e, &u, &p);
    /* Owned: A (macro pressed), LX (start value 0). Passed through: B, RY, RT. Trigger suppressed. */
    CHECK_EQ(p.buttons, XUSB_GAMEPAD_A | XUSB_GAMEPAD_B);
    CHECK_EQ(p.lx, 0);
    CHECK_EQ(p.ry, 32767);
    CHECK_EQ(p.rt, 200);

    /* Macro releases A while the player still holds it: the macro wins. */
    me_tick(e, T0 + MS(100), &changed);
    me_compose(e, &u, &p);
    CHECK_EQ(p.buttons, XUSB_GAMEPAD_B);
    CHECK_EQ(p.lx, 0);

    me_tick(e, T0 + MS(150), &changed);
    me_compose(e, &u, &p);
    CHECK_EQ(p.lx, 20000);
    CHECK_EQ(p.rt, 200);

    /* After END everything belongs to the player again (trigger stays suppressed). */
    me_tick(e, T0 + MS(350), &changed);
    me_compose(e, &u, &p);
    CHECK_EQ(p.buttons, XUSB_GAMEPAD_A | XUSB_GAMEPAD_B);
    CHECK_EQ(p.lx, -32767);
    me_destroy(e);
}

static void test_suppression(void)
{
    struct macro_step s[2];
    struct macro m[2];
    struct app_config c;
    struct macro_engine *e;

    s[0] = step_buttons(0, CH_X, XUSB_GAMEPAD_X);
    s[1] = step_end(50);
    m[0] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 0, s, 2);
    m[1] = make_macro(STADIA_BUTTON_RIGHT, MACRO_ONCE, 0, s, 2);
    m[1].enabled = FALSE; /* disabled macro: its trigger passes through */
    c = make_config(m, 2);
    e = me_create(&c, 1);
    CHECK(e != NULL);
    if (e == NULL)
    {
        return;
    }

    /* Idle: enabled trigger is suppressed, disabled one passes, other buttons pass. */
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT | STADIA_BUTTON_RIGHT | STADIA_BUTTON_Y).buttons,
             XUSB_GAMEPAD_DPAD_RIGHT | XUSB_GAMEPAD_Y);

    /* Running and after END: still suppressed. */
    press(e, STADIA_BUTTON_LEFT, T0);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, XUSB_GAMEPAD_X);
    me_tick(e, T0 + MS(50), NULL);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, 0);

    /* The disabled macro never runs. */
    press(e, STADIA_BUTTON_RIGHT, T0 + MS(60));
    CHECK_EQ(compose(e, 0).buttons, 0);
    me_destroy(e);

    /* Without any enabled macro nothing is suppressed; NULL engine is a pure pass-through. */
    m[0].enabled = FALSE;
    e = me_create(&c, 1);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, XUSB_GAMEPAD_DPAD_LEFT);
    me_destroy(e);
    CHECK_EQ(compose(NULL, STADIA_BUTTON_LEFT).buttons, XUSB_GAMEPAD_DPAD_LEFT);
}

/* ---- Modes and triggers ------------------------------------------------------------------ */

static void test_once_release_does_not_abort(void)
{
    struct macro_engine *e = timeline_engine(MACRO_ONCE, 0, 1);
    BOOL changed;

    CHECK_EQ(press(e, STADIA_BUTTON_LEFT, T0), T0 + MS(100));
    CHECK_EQ(press(e, 0, T0 + MS(10)), T0 + MS(100)); /* released early */
    CHECK_EQ(me_tick(e, T0 + MS(100), &changed), T0 + MS(150));
    CHECK_EQ(me_tick(e, T0 + MS(150), &changed), T0 + MS(350));
    CHECK_EQ(compose(e, 0).lx, 20000);
    CHECK_EQ(me_tick(e, T0 + MS(350), &changed), ME_NO_DEADLINE);
    me_destroy(e);

    /* once: still held at END -> no restart. */
    e = timeline_engine(MACRO_ONCE, 0, 1);
    press(e, STADIA_BUTTON_LEFT, T0);
    CHECK_EQ(me_tick(e, T0 + MS(350), &changed), ME_NO_DEADLINE);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, 0);
    me_destroy(e);
}

static void test_repeat_while_held(void)
{
    struct macro_engine *e = timeline_engine(MACRO_REPEAT, 0, 1);
    BOOL changed;

    press(e, STADIA_BUTTON_LEFT, T0);
    me_tick(e, T0 + MS(100), &changed);
    me_tick(e, T0 + MS(150), &changed);
    /* END at +350 while held: restart on the same grid, step 0 applies at once. */
    CHECK_EQ(me_tick(e, T0 + MS(350), &changed), T0 + MS(450));
    CHECK(changed);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, XUSB_GAMEPAD_A);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).lx, 0);

    /* Released during the second run: the run finishes, then no restart. */
    CHECK_EQ(press(e, 0, T0 + MS(400)), T0 + MS(450));
    CHECK_EQ(me_tick(e, T0 + MS(450), &changed), T0 + MS(500));
    CHECK_EQ(me_tick(e, T0 + MS(500), &changed), T0 + MS(700));
    CHECK_EQ(me_tick(e, T0 + MS(700), &changed), ME_NO_DEADLINE);
    CHECK_EQ(compose(e, 0).buttons, 0);
    me_destroy(e);
}

static void test_repeat_resync(void)
{
    struct macro_engine *e = timeline_engine(MACRO_REPEAT, 0, 1);
    INT64 late = T0 + MS(350) + MS(10000);

    press(e, STADIA_BUTTON_LEFT, T0);
    /* Normal lateness (+3 ms at END) keeps the grid. */
    CHECK_EQ(me_tick(e, T0 + MS(353), NULL), T0 + MS(450));
    /* Standby: END missed by more than a whole run -> next run starts now, no replay of runs. */
    CHECK_EQ(me_tick(e, late, NULL), late + MS(100));
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, XUSB_GAMEPAD_A);
    me_destroy(e);
}

static void test_repeat_zero_duration(void)
{
    struct macro_step s[2];
    struct macro m[1];
    struct app_config c;
    struct macro_engine *e;

    /* All delays 0: repeating would never advance the clock, so it runs once. */
    s[0] = step_buttons(0, CH_A, XUSB_GAMEPAD_A);
    s[1] = step_end(0);
    m[0] = make_macro(STADIA_BUTTON_LEFT, MACRO_REPEAT, 5, s, 2);
    c = make_config(m, 1);
    e = me_create(&c, 1);
    CHECK_EQ(press(e, STADIA_BUTTON_LEFT, T0), ME_NO_DEADLINE);
    CHECK_EQ(me_tick(e, T0 + MS(1), NULL), ME_NO_DEADLINE);
    me_destroy(e);
}

static void test_second_trigger_ignored(void)
{
    struct macro_step other[2];
    struct macro m[2];
    struct app_config c;
    struct macro_engine *e;
    BOOL changed;

    me_destroy(timeline_engine(MACRO_ONCE, 0, 1)); /* fills timeline_steps */
    other[0] = step_buttons(0, CH_X, XUSB_GAMEPAD_X);
    other[1] = step_end(1000);
    m[0] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 0, timeline_steps, 4);
    m[1] = make_macro(STADIA_BUTTON_RIGHT, MACRO_ONCE, 0, other, 2);
    c = make_config(m, 2);
    e = me_create(&c, 1);

    CHECK_EQ(press(e, STADIA_BUTTON_LEFT, T0), T0 + MS(100));
    CHECK_EQ(press(e, 0, T0 + MS(10)), T0 + MS(100));
    /* Same trigger again: ignored, no restart of the grid. */
    CHECK_EQ(press(e, STADIA_BUTTON_LEFT, T0 + MS(20)), T0 + MS(100));
    /* Another macro's trigger: ignored as well (one macro per controller). */
    CHECK_EQ(press(e, STADIA_BUTTON_LEFT | STADIA_BUTTON_RIGHT, T0 + MS(30)), T0 + MS(100));
    CHECK_EQ(compose(e, 0).buttons, XUSB_GAMEPAD_A);
    CHECK_EQ(me_tick(e, T0 + MS(100), &changed), T0 + MS(150));
    CHECK_EQ(me_tick(e, T0 + MS(150), &changed), T0 + MS(350));
    CHECK_EQ(me_tick(e, T0 + MS(350), &changed), ME_NO_DEADLINE);
    CHECK_EQ(compose(e, 0).buttons, 0);

    /* After END a new edge starts the other macro normally. */
    press(e, 0, T0 + MS(400));
    CHECK_EQ(press(e, STADIA_BUTTON_RIGHT, T0 + MS(410)), T0 + MS(1410));
    CHECK_EQ(compose(e, 0).buttons, XUSB_GAMEPAD_X);
    me_destroy(e);
}

/* ---- Key events -------------------------------------------------------------------------- */

#define VK_F13_ 0x7C
#define VK_SNAPSHOT_ 0x2C
#define VK_K_ 0x4B

static int ev_is(const struct me_key_event *ev, BYTE mods, BYTE vk, BOOL down)
{
    return ev->combo.mods == mods && ev->combo.vk == vk && (ev->down != FALSE) == (down != FALSE);
}

static struct app_config keys_config(struct macro *m, int count)
{
    struct app_config c = make_config(m, count);

    c.assist.enabled = TRUE;
    c.assist.combo.mods = KC_CTRL | KC_SHIFT;
    c.assist.combo.vk = VK_F13_;
    c.capture.enabled = TRUE;
    c.capture.combo.mods = KC_WIN | KC_ALT;
    c.capture.combo.vk = VK_SNAPSHOT_;
    return c;
}

static void test_key_bindings(void)
{
    struct app_config c = keys_config(NULL, 0);
    struct macro_engine *e = me_create(&c, 1);
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;

    me_on_input(e, STADIA_BUTTON_ASSIST, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, TRUE));

    /* Held, no edge: no event (no auto repeat). */
    me_on_input(e, STADIA_BUTTON_ASSIST, T0 + 1, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 0);

    me_on_input(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_CAPTURE, T0 + 2, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_WIN | KC_ALT, VK_SNAPSHOT_, TRUE));

    me_on_input(e, 0, T0 + 3, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 2);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, FALSE));
    CHECK(ev_is(&ev[1], KC_WIN | KC_ALT, VK_SNAPSHOT_, FALSE));

    /* Assist/Capture never reach the pad. */
    CHECK_EQ(compose(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_CAPTURE).buttons, 0);
    me_destroy(e);

    /* Disabled binding or binding without key: no events. */
    c.assist.enabled = FALSE;
    c.capture.combo.vk = 0;
    e = me_create(&c, 1);
    me_on_input(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_CAPTURE, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 0);
    me_on_input(e, 0, T0 + 1, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 0);
    me_destroy(e);
}

static void test_keys_macro(void)
{
    struct macro m[2];
    struct app_config c;
    struct macro_engine *e;
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;

    me_destroy(timeline_engine(MACRO_ONCE, 0, 1));
    m[0] = make_keys_macro(STADIA_BUTTON_Y, KC_CTRL, VK_K_);
    m[1] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 0, timeline_steps, 4);
    c = make_config(m, 2);
    e = me_create(&c, 1);

    me_on_input(e, STADIA_BUTTON_Y, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL, VK_K_, TRUE));
    CHECK_EQ(compose(e, STADIA_BUTTON_Y).buttons, 0); /* trigger suppressed */

    /* A key macro does not block the controller macro. */
    CHECK_EQ(me_on_input(e, STADIA_BUTTON_Y | STADIA_BUTTON_LEFT, T0 + MS(1), ev, ME_MAX_KEY_EVENTS, &n), T0 + MS(101));
    CHECK_EQ(n, 0);

    me_on_input(e, STADIA_BUTTON_LEFT, T0 + MS(2), ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL, VK_K_, FALSE));
    me_destroy(e);
}

static void test_set_config_releases(void)
{
    struct macro m[2];
    struct app_config c;
    struct macro_engine *e;
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;
    BOOL changed;

    me_destroy(timeline_engine(MACRO_ONCE, 0, 1));
    m[0] = make_keys_macro(STADIA_BUTTON_Y, KC_CTRL, VK_K_);
    m[1] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 0, timeline_steps, 4);
    c = keys_config(m, 2);
    e = me_create(&c, 1);

    me_on_input(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_Y | STADIA_BUTTON_LEFT, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 2);
    CHECK_EQ(compose(e, 0).buttons, XUSB_GAMEPAD_A);

    /* Config switch: key ups for every held combo, running macro stopped. */
    me_set_config(e, &c, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 2);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, FALSE));
    CHECK(ev_is(&ev[1], KC_CTRL, VK_K_, FALSE));
    CHECK_EQ(me_tick(e, T0 + MS(100), &changed), ME_NO_DEADLINE);
    CHECK(!changed);
    CHECK_EQ(compose(e, 0).buttons, 0);

    /* Buttons still held across the switch: no new edge, nothing starts, no second key up. */
    CHECK_EQ(me_on_input(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_Y | STADIA_BUTTON_LEFT, T0 + MS(110), ev, ME_MAX_KEY_EVENTS, &n), ME_NO_DEADLINE);
    CHECK_EQ(n, 0);
    me_on_input(e, 0, T0 + MS(120), ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 0);

    /* New config without the bindings and macros: nothing is triggered or suppressed. */
    {
        struct app_config empty = make_config(NULL, 0);
        me_set_config(e, &empty, ev, ME_MAX_KEY_EVENTS, &n);
        CHECK_EQ(n, 0);
        CHECK_EQ(me_on_input(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_LEFT, T0 + MS(200), ev, ME_MAX_KEY_EVENTS, &n), ME_NO_DEADLINE);
        CHECK_EQ(n, 0);
        CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, XUSB_GAMEPAD_DPAD_LEFT);
    }
    me_destroy(e);
}

static void test_release_all(void)
{
    struct macro m[1];
    struct app_config c;
    struct macro_engine *e;
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;

    me_destroy(timeline_engine(MACRO_ONCE, 0, 1));
    m[0] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 0, timeline_steps, 4);
    c = keys_config(m, 1);
    e = me_create(&c, 1);
    me_on_input(e, STADIA_BUTTON_CAPTURE | STADIA_BUTTON_LEFT, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);

    me_release_all(e, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_WIN | KC_ALT, VK_SNAPSHOT_, FALSE));
    CHECK_EQ(me_tick(e, T0 + MS(1000), NULL), ME_NO_DEADLINE);

    me_release_all(e, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 0);
    me_destroy(e);
}

static void test_event_buffer_limits(void)
{
    struct app_config c = keys_config(NULL, 0);
    struct macro_engine *e = me_create(&c, 1);
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;

    /* Room for one event: the second key down is dropped and must not produce a key up later. */
    me_on_input(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_CAPTURE, T0, ev, 1, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, TRUE));
    me_on_input(e, 0, T0 + 1, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, FALSE));

    /* No room for a key up: the combo stays held and release_all delivers the key up. */
    me_on_input(e, STADIA_BUTTON_ASSIST, T0 + 2, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    me_on_input(e, 0, T0 + 3, NULL, 0, &n);
    CHECK_EQ(n, 0);
    me_release_all(e, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, FALSE));
    me_destroy(e);
}

/* A key up that did not fit into the buffer is repeated on every later call until it is delivered. */
static void test_key_up_retry(void)
{
    struct app_config c = keys_config(NULL, 0);
    struct macro_engine *e = me_create(&c, 1);
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;

    me_on_input(e, STADIA_BUTTON_ASSIST | STADIA_BUTTON_CAPTURE, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 2);

    /* Both released, room for one: assist goes up, capture must follow on the next call without a new edge. */
    me_on_input(e, 0, T0 + 1, ev, 1, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, FALSE));
    me_on_input(e, 0, T0 + 2, ev, 0, &n);
    CHECK_EQ(n, 0);
    me_on_input(e, 0, T0 + 3, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_WIN | KC_ALT, VK_SNAPSHOT_, FALSE));
    me_on_input(e, 0, T0 + 4, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 0); /* delivered once, not again */

    /* Binding still held across me_set_config without room: the key up comes with the next call. */
    me_on_input(e, STADIA_BUTTON_ASSIST, T0 + 5, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    me_set_config(e, &c, ev, 0, &n);
    CHECK_EQ(n, 0);
    me_on_input(e, 0, T0 + 6, ev, 0, &n);
    CHECK_EQ(n, 0);
    me_on_input(e, 0, T0 + 7, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, FALSE));
    me_destroy(e);
}

static void test_paused(void)
{
    struct macro m[2];
    struct app_config c;
    struct macro_engine *e;
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    int n = -1;

    me_destroy(timeline_engine(MACRO_ONCE, 0, 1));
    m[0] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 0, timeline_steps, 4);
    m[1] = make_keys_macro(STADIA_BUTTON_Y, KC_CTRL, VK_K_);
    c = keys_config(m, 2);
    e = me_create(&c, 1);

    me_on_input(e, STADIA_BUTTON_LEFT | STADIA_BUTTON_Y, T0, ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    me_set_paused(e, TRUE);
    /* Pure pass-through: macro stopped, trigger not suppressed. */
    CHECK_EQ(me_tick(e, T0 + MS(100), NULL), ME_NO_DEADLINE);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, XUSB_GAMEPAD_DPAD_LEFT);

    /* Held key combo still gets its key up; new triggers do nothing; bindings keep working. */
    me_on_input(e, STADIA_BUTTON_LEFT, T0 + MS(110), ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL, VK_K_, FALSE));
    CHECK_EQ(me_on_input(e, STADIA_BUTTON_Y, T0 + MS(120), ev, ME_MAX_KEY_EVENTS, &n), ME_NO_DEADLINE);
    CHECK_EQ(n, 0);
    me_on_input(e, 0, T0 + MS(125), ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(me_on_input(e, STADIA_BUTTON_LEFT, T0 + MS(130), ev, ME_MAX_KEY_EVENTS, &n), ME_NO_DEADLINE);
    me_on_input(e, STADIA_BUTTON_ASSIST, T0 + MS(140), ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(n, 1);
    CHECK(ev_is(&ev[0], KC_CTRL | KC_SHIFT, VK_F13_, TRUE));

    /* Resume: suppression is back and a new edge starts the macro. */
    me_set_paused(e, FALSE);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT).buttons, 0);
    me_on_input(e, 0, T0 + MS(150), ev, ME_MAX_KEY_EVENTS, &n);
    CHECK_EQ(me_on_input(e, STADIA_BUTTON_LEFT, T0 + MS(160), ev, ME_MAX_KEY_EVENTS, &n), T0 + MS(260));
    me_destroy(e);
}

/* ---- Jitter inside the engine ------------------------------------------------------------ */

/*
 * Steps (delay ms -> LX): 0 -> 1000, 100 -> 2000, 25 -> 3000, 3 -> 4000, 0 -> 5000, END after 100.
 * With jitter 10 the gaps must lie in [90,110], [19,31], exactly 3, exactly 0, [90,110].
 */
#define JIT_RUN_TICKS 8

struct jit_run
{
    int ticks;
    INT64 deadline[JIT_RUN_TICKS];
    SHORT lx[JIT_RUN_TICKS];
};

static struct jit_run run_jitter_macro(UINT32 seed)
{
    struct macro_step s[6];
    struct macro m[1];
    struct app_config c;
    struct macro_engine *e;
    struct jit_run r;
    INT64 next;

    memset(&r, 0, sizeof(r));
    s[0] = step_lx(0, 1000);
    s[1] = step_lx(100, 2000);
    s[2] = step_lx(25, 3000);
    s[3] = step_lx(3, 4000);
    s[4] = step_lx(0, 5000);
    s[5] = step_end(100);
    m[0] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 10, s, 6);
    c = make_config(m, 1);
    e = me_create(&c, seed);

    next = press(e, STADIA_BUTTON_LEFT, T0);
    r.deadline[0] = T0;
    r.lx[0] = compose(e, 0).lx;
    r.ticks = 1;
    while (next != ME_NO_DEADLINE && r.ticks < JIT_RUN_TICKS)
    {
        INT64 at = next;
        next = me_tick(e, at, NULL);
        r.deadline[r.ticks] = at;
        r.lx[r.ticks] = compose(e, 0).lx;
        r.ticks++;
    }
    me_destroy(e);
    return r;
}

static void test_engine_jitter(void)
{
    int bad_ticks = 0;
    int bad_gap = 0;
    int bad_order = 0;
    BOOL low = FALSE;
    BOOL high = FALSE;
    BOOL low_end = FALSE;
    BOOL high_end = FALSE;

    for (UINT32 seed = 1; seed <= 2000; seed++)
    {
        struct jit_run r = run_jitter_macro(seed);
        INT64 g1;
        INT64 g2;
        INT64 g3;
        INT64 g4;

        /* Ticks: trigger, step 1, step 2, steps 3+4 together, END. */
        if (r.ticks != 5)
        {
            bad_ticks++;
            continue;
        }
        g1 = r.deadline[1] - r.deadline[0];
        g2 = r.deadline[2] - r.deadline[1];
        g3 = r.deadline[3] - r.deadline[2];
        g4 = r.deadline[4] - r.deadline[3];
        if (g1 < MS(90) || g1 > MS(110) || g2 < MS(19) || g2 > MS(31) || g3 != MS(3) || g4 < MS(90) || g4 > MS(110))
        {
            bad_gap++;
        }
        low = low || g1 == MS(90);
        high = high || g1 == MS(110);
        low_end = low_end || g4 == MS(90);
        high_end = high_end || g4 == MS(110);
        /* Values appear in list order; the simultaneous steps 3 and 4 end with step 4. */
        if (r.lx[0] != 1000 || r.lx[1] != 2000 || r.lx[2] != 3000 || r.lx[3] != 5000 || r.lx[4] != 0)
        {
            bad_order++;
        }
    }
    CHECK_EQ(bad_ticks, 0);
    CHECK_EQ(bad_gap, 0);
    CHECK_EQ(bad_order, 0);
    CHECK(low && high && low_end && high_end);

    /* Same seed -> same schedule; another seed -> another schedule. */
    {
        struct jit_run a = run_jitter_macro(99);
        struct jit_run b = run_jitter_macro(99);
        struct jit_run c = run_jitter_macro(100);
        CHECK_EQ(a.ticks, b.ticks);
        CHECK(memcmp(a.deadline, b.deadline, sizeof(a.deadline)) == 0);
        CHECK(memcmp(a.lx, b.lx, sizeof(a.lx)) == 0);
        CHECK(memcmp(a.deadline, c.deadline, sizeof(a.deadline)) != 0);
    }
}

static void test_channel_buttons(void)
{
    CHECK_EQ(me_channel_buttons(CH_A), XUSB_GAMEPAD_A);
    CHECK_EQ(me_channel_buttons(CH_B), XUSB_GAMEPAD_B);
    CHECK_EQ(me_channel_buttons(CH_X), XUSB_GAMEPAD_X);
    CHECK_EQ(me_channel_buttons(CH_Y), XUSB_GAMEPAD_Y);
    CHECK_EQ(me_channel_buttons(CH_LB), XUSB_GAMEPAD_LEFT_SHOULDER);
    CHECK_EQ(me_channel_buttons(CH_RB), XUSB_GAMEPAD_RIGHT_SHOULDER);
    CHECK_EQ(me_channel_buttons(CH_LS), XUSB_GAMEPAD_LEFT_THUMB);
    CHECK_EQ(me_channel_buttons(CH_RS), XUSB_GAMEPAD_RIGHT_THUMB);
    CHECK_EQ(me_channel_buttons(CH_START), XUSB_GAMEPAD_START);
    CHECK_EQ(me_channel_buttons(CH_BACK), XUSB_GAMEPAD_BACK);
    CHECK_EQ(me_channel_buttons(CH_GUIDE), XUSB_GAMEPAD_GUIDE);
    CHECK_EQ(me_channel_buttons(CH_UP), XUSB_GAMEPAD_DPAD_UP);
    CHECK_EQ(me_channel_buttons(CH_DOWN), XUSB_GAMEPAD_DPAD_DOWN);
    CHECK_EQ(me_channel_buttons(CH_LEFT), XUSB_GAMEPAD_DPAD_LEFT);
    CHECK_EQ(me_channel_buttons(CH_RIGHT), XUSB_GAMEPAD_DPAD_RIGHT);
    CHECK_EQ(me_channel_buttons(CH_LT | CH_RT | CH_LX | CH_LY | CH_RX | CH_RY), 0);
}

static void test_robustness(void)
{
    struct macro_step s[2];
    struct macro m[3];
    struct app_config c;
    struct macro_engine *e;

    /* NULL config and NULL engine are safe. */
    e = me_create(NULL, 0);
    CHECK(e != NULL);
    CHECK_EQ(press(e, STADIA_BUTTON_LEFT, T0), ME_NO_DEADLINE);
    me_destroy(e);
    me_destroy(NULL);
    CHECK_EQ(press(NULL, STADIA_BUTTON_LEFT, T0), ME_NO_DEADLINE);
    CHECK_EQ(me_tick(NULL, T0, NULL), ME_NO_DEADLINE);
    me_set_paused(NULL, TRUE);
    me_release_all(NULL, NULL, 0, NULL);

    /* Unusable macros are ignored and do not suppress: two trigger bits, no steps. */
    s[0] = step_buttons(0, CH_X, XUSB_GAMEPAD_X);
    s[1] = step_end(10);
    m[0] = make_macro(STADIA_BUTTON_LEFT | STADIA_BUTTON_RIGHT, MACRO_ONCE, 0, s, 2);
    m[1] = make_macro(STADIA_BUTTON_UP, MACRO_ONCE, 0, NULL, 0);
    m[2] = make_macro(0, MACRO_ONCE, 0, s, 2);
    c = make_config(m, 3);
    e = me_create(&c, 1);
    CHECK_EQ(press(e, STADIA_BUTTON_LEFT | STADIA_BUTTON_UP, T0), ME_NO_DEADLINE);
    CHECK_EQ(compose(e, STADIA_BUTTON_LEFT | STADIA_BUTTON_UP).buttons, XUSB_GAMEPAD_DPAD_LEFT | XUSB_GAMEPAD_DPAD_UP);
    me_destroy(e);

    /* The engine copies the config: changing the caller's steps afterwards has no effect. */
    m[0] = make_macro(STADIA_BUTTON_LEFT, MACRO_ONCE, 0, s, 2);
    c = make_config(m, 1);
    e = me_create(&c, 1);
    s[0].v.buttons = XUSB_GAMEPAD_Y;
    s[0].set_mask = CH_Y;
    press(e, STADIA_BUTTON_LEFT, T0);
    CHECK_EQ(compose(e, 0).buttons, XUSB_GAMEPAD_X);
    me_destroy(e);
}

int main(void)
{
    test_jitter_matrix();
    test_jitter_examples();
    test_jitter_seed();
    test_timeline_exact();
    test_timeline_late_ticks();
    test_ownership();
    test_suppression();
    test_once_release_does_not_abort();
    test_repeat_while_held();
    test_repeat_resync();
    test_repeat_zero_duration();
    test_second_trigger_ignored();
    test_key_bindings();
    test_keys_macro();
    test_set_config_releases();
    test_release_all();
    test_event_buffer_limits();
    test_key_up_retry();
    test_paused();
    test_engine_jitter();
    test_channel_buttons();
    test_robustness();
    return tt_finish("test_engine");
}
