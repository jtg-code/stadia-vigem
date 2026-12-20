/*
 * test_rec.c -- Macro recorder: timing, noise filter, limits (512 steps, 30 s), END tail,
 * start values, and playback of a recording through the engine.
 */

#include <stdlib.h>
#include <string.h>

#include "macro_engine.h"
#include "macro_rec.h"
#include "tinytest.h"

#define T0 5000000LL /* fake clock start in microseconds */
#define MS(x) ((INT64)(x) * 1000)
#define PCT(p) ((SHORT)(32767 * (p) / 100))

static struct macro_rec rec; /* large (step buffer), keep it off the stack */

static struct pad_state pad(WORD buttons, BYTE lt, BYTE rt, SHORT lx, SHORT ly)
{
    struct pad_state p;

    memset(&p, 0, sizeof(p));
    p.buttons = buttons;
    p.lt = lt;
    p.rt = rt;
    p.lx = lx;
    p.ly = ly;
    return p;
}

static void feed(WORD buttons, BYTE lt, BYTE rt, SHORT lx, SHORT ly, INT64 t)
{
    struct pad_state p = pad(buttons, lt, rt, lx, ly);
    rec_feed(&rec, &p, t);
}

static int within(long long actual, long long expected, long long tol)
{
    return actual >= expected - tol && actual <= expected + tol;
}

static void test_basic_timeline(void)
{
    struct macro m;
    int steps = -1;
    DWORD ms = 1;

    rec_start(&rec);
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_WAITING);
    CHECK_EQ(steps, 0);
    CHECK_EQ(ms, 0);

    /* Baseline and unchanged samples do not start the recording. */
    feed(0, 0, 0, 0, 0, T0);
    feed(0, 0, 0, 0, 0, T0 + MS(50));
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_WAITING);

    feed(XUSB_GAMEPAD_A, 0, 0, 0, 0, T0 + MS(100));
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_RECORDING);
    CHECK_EQ(steps, 1);
    feed(0, 0, 0, 32767, 0, T0 + MS(250));
    feed(0, 255, 0, 32767, 0, T0 + MS(400));
    feed(0, 255, 0, 32767, 0, T0 + MS(420)); /* no change */
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_RECORDING);
    CHECK_EQ(steps, 3);
    CHECK_EQ(ms, 320);

    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_DONE);
    CHECK_EQ(m.step_count, 4);
    CHECK(m.steps != NULL);
    if (m.steps == NULL || m.step_count != 4)
    {
        return;
    }
    CHECK_EQ(m.steps[0].delay_ms, 0);
    CHECK_EQ(m.steps[0].set_mask, CH_A);
    CHECK_EQ(m.steps[0].v.buttons, XUSB_GAMEPAD_A);
    CHECK(!m.steps[0].end);
    CHECK_EQ(m.steps[1].delay_ms, 150);
    CHECK_EQ(m.steps[1].set_mask, CH_A | CH_LX);
    CHECK_EQ(m.steps[1].v.buttons, 0);
    CHECK_EQ(m.steps[1].v.lx, 32767);
    CHECK_EQ(m.steps[2].delay_ms, 150);
    CHECK_EQ(m.steps[2].set_mask, CH_LT);
    CHECK_EQ(m.steps[2].v.lt, 255);
    /* END = last change + 50 ms. */
    CHECK(m.steps[3].end);
    CHECK_EQ(m.steps[3].delay_ms, 50);
    CHECK_EQ(m.steps[3].set_mask, 0);

    CHECK_EQ(m.type, MACRO_CONTROLLER);
    CHECK(!m.enabled);
    CHECK_EQ(m.trigger, 0);
    CHECK_EQ(m.mode, MACRO_ONCE);
    CHECK_EQ(m.jitter_ms, 0);
    CHECK(wcscmp(m.name, L"Aufnahme") == 0);
    free(m.steps);
}

/* Test-local PRNG for the synthetic noise (independent of the engine). */
static UINT32 noise_state = 12345;

static int noise(int amplitude)
{
    noise_state ^= noise_state << 13;
    noise_state ^= noise_state >> 17;
    noise_state ^= noise_state << 5;
    return (int)(noise_state % (UINT32)(2 * amplitude + 1)) - amplitude;
}

static SHORT noisy_stick(int level)
{
    int v = level + noise(32767 * 2 / 100);
    v = v > 32767 ? 32767 : v;
    v = v < -32767 ? -32767 : v;
    return (SHORT)v;
}

static BYTE noisy_trigger(int level)
{
    int v = level + noise(255 * 2 / 100);
    v = v > 255 ? 255 : v;
    v = v < 0 ? 0 : v;
    return (BYTE)v;
}

static void test_noise_filter(void)
{
    /* Levels change at 500, 1200, 1800 and 2400 ms; everything else is +-2 % noise. */
    static const struct
    {
        int at_ms;
        WORD buttons;
        int rt;
        int lx;
        int ly;
    } seg[] = {
        {0, 0, 0, 0, 0},
        {500, XUSB_GAMEPAD_A, 128, 32767 / 2, 0},
        {1200, XUSB_GAMEPAD_A, 128, -32767 * 3 / 4, 32767},
        {1800, 0, 255, -32767 * 3 / 4, 32767},
        {2400, 0, 0, 0, 0},
    };
    struct macro m;
    int k = 0;
    long long tol_stick = 32767 * 2 / 100;

    rec_start(&rec);
    for (int t = 0; t <= 3000; t += 4)
    {
        while (k + 1 < (int)(sizeof(seg) / sizeof(seg[0])) && t >= seg[k + 1].at_ms)
        {
            k++;
        }
        feed(seg[k].buttons, noisy_trigger(0), noisy_trigger(seg[k].rt), noisy_stick(seg[k].lx), noisy_stick(seg[k].ly), T0 + MS(t));
    }
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    /* Exactly the 4 real changes plus END: no extra steps from the noise. */
    CHECK_EQ(m.step_count, 5);
    if (m.step_count != 5 || m.steps == NULL)
    {
        free(m.steps);
        return;
    }
    CHECK_EQ(m.steps[0].delay_ms, 0);
    CHECK_EQ(m.steps[0].set_mask, CH_A | CH_RT | CH_LX);
    CHECK(within(m.steps[0].v.rt, 128, 5));
    CHECK(within(m.steps[0].v.lx, 32767 / 2, tol_stick));

    CHECK_EQ(m.steps[1].delay_ms, 700);
    CHECK_EQ(m.steps[1].set_mask, CH_LX | CH_LY);
    CHECK(within(m.steps[1].v.lx, -32767 * 3 / 4, tol_stick));
    CHECK_EQ(m.steps[1].v.ly, 32767); /* within 3 % of full: snapped */

    CHECK_EQ(m.steps[2].delay_ms, 600);
    CHECK_EQ(m.steps[2].set_mask, CH_A | CH_RT);
    CHECK_EQ(m.steps[2].v.buttons, 0);
    CHECK_EQ(m.steps[2].v.rt, 255); /* >= 247: snapped */

    CHECK_EQ(m.steps[3].delay_ms, 600);
    CHECK_EQ(m.steps[3].set_mask, CH_RT | CH_LX | CH_LY);
    CHECK_EQ(m.steps[3].v.rt, 0);  /* <= 8: snapped */
    CHECK_EQ(m.steps[3].v.lx, 0);  /* dead zone */
    CHECK_EQ(m.steps[3].v.ly, 0);

    CHECK(m.steps[4].end);
    CHECK_EQ(m.steps[4].delay_ms, 50);
    free(m.steps);
}

static void test_small_moves(void)
{
    struct macro m;

    /* Dead zone: 7 % is 0. Window: 50 % -> 55 % fits into +-3 %, 50 % -> 57 % does not. */
    rec_start(&rec);
    feed(0, 0, 0, 0, 0, T0);
    feed(0, 0, 0, PCT(7), 0, T0 + MS(10));
    feed(0, 0, 0, PCT(50), 0, T0 + MS(20));
    feed(0, 0, 0, PCT(55), 0, T0 + MS(30));
    feed(0, 0, 0, PCT(57), 0, T0 + MS(40));
    /* Triggers: 100 -> 115 fits into +-8, 100 -> 117 does not. */
    feed(0, 100, 0, PCT(57), 0, T0 + MS(50));
    feed(0, 115, 0, PCT(57), 0, T0 + MS(60));
    feed(0, 117, 0, PCT(57), 0, T0 + MS(70));
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    CHECK_EQ(m.step_count, 5);
    if (m.step_count == 5 && m.steps != NULL)
    {
        CHECK_EQ(m.steps[0].set_mask, CH_LX);
        CHECK_EQ(m.steps[0].v.lx, PCT(50));
        CHECK_EQ(m.steps[1].delay_ms, 20);
        CHECK_EQ(m.steps[1].v.lx, PCT(57));
        CHECK_EQ(m.steps[2].set_mask, CH_LT);
        CHECK_EQ(m.steps[2].v.lt, 100);
        CHECK_EQ(m.steps[3].delay_ms, 20);
        CHECK_EQ(m.steps[3].v.lt, 117);
    }
    free(m.steps);
}

static void test_extremes(void)
{
    struct macro m;

    /* A ramp to full and back to released ends exactly at 255 / 0, not inside the window. */
    rec_start(&rec);
    feed(0, 0, 0, 0, 0, T0);
    feed(0, 0, 60, 0, 0, T0 + MS(10));
    feed(0, 0, 130, 0, 0, T0 + MS(20));
    feed(0, 0, 200, 0, 0, T0 + MS(30));
    feed(0, 0, 240, 0, 0, T0 + MS(40));
    feed(0, 0, 255, 0, 0, T0 + MS(50)); /* 240 -> 255 fits into +-8, but 255 is full */
    feed(0, 0, 15, 0, 0, T0 + MS(60));
    feed(0, 0, 9, 0, 0, T0 + MS(70));
    feed(0, 0, 0, 0, 0, T0 + MS(80)); /* 15 -> 0 fits into +-8, but 0 is released */
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    CHECK_EQ(m.step_count, 8);
    if (m.steps != NULL && m.step_count == 8)
    {
        CHECK_EQ(m.steps[3].v.rt, 240);
        CHECK_EQ(m.steps[4].v.rt, 255);
        CHECK_EQ(m.steps[5].v.rt, 15);
        CHECK_EQ(m.steps[6].v.rt, 0);
        CHECK_EQ(m.steps[6].delay_ms, 20);
    }
    free(m.steps);
}

static void test_step_limit(void)
{
    struct macro m;
    int steps = 0;
    DWORD ms = 0;

    rec_start(&rec);
    feed(0, 0, 0, 0, 0, T0);
    for (int i = 1; i <= 2000; i++)
    {
        feed((i & 1) != 0 ? XUSB_GAMEPAD_A : 0, 0, 0, 0, 0, T0 + MS(10 * i));
    }
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_DONE);
    CHECK_EQ(steps, MACRO_MAX_STEPS - 1);
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    CHECK_EQ(m.step_count, MACRO_MAX_STEPS);
    if (m.steps != NULL && m.step_count == MACRO_MAX_STEPS)
    {
        CHECK(m.steps[MACRO_MAX_STEPS - 1].end);
        CHECK(!m.steps[MACRO_MAX_STEPS - 2].end);
    }
    free(m.steps);
}

static void test_time_limit(void)
{
    struct macro m;
    int steps = 0;
    DWORD ms = 0;

    rec_start(&rec);
    feed(0, 0, 0, 0, 0, T0);
    feed(XUSB_GAMEPAD_B, 0, 0, 0, 0, T0 + MS(1000));
    feed(0, 0, 0, 0, 0, T0 + MS(1000) + REC_MAX_US - MS(1)); /* last accepted change */
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_RECORDING);
    feed(XUSB_GAMEPAD_B, 0, 0, 0, 0, T0 + MS(1000) + REC_MAX_US); /* 30 s after the first change */
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_DONE);
    CHECK_EQ(steps, 2);
    feed(0, 0, 0, 0, 0, T0 + MS(1000) + REC_MAX_US + MS(5)); /* ignored after the end */
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    CHECK_EQ(m.step_count, 3);
    if (m.steps != NULL && m.step_count == 3)
    {
        CHECK_EQ(m.steps[1].delay_ms, 29999);
        CHECK_EQ(m.steps[1].v.buttons, 0);
        CHECK_EQ(m.steps[2].delay_ms, 50);
    }
    free(m.steps);
}

static void test_rounding_and_clock(void)
{
    struct macro m;

    /* Sub-millisecond timestamps: rounded on the absolute time line, no accumulated drift. */
    rec_start(&rec);
    feed(0, 0, 0, 0, 0, T0);
    feed(XUSB_GAMEPAD_A, 0, 0, 0, 0, T0 + 400);
    feed(0, 0, 0, 0, 0, T0 + 400 + 1499600);
    feed(XUSB_GAMEPAD_A, 0, 0, 0, 0, T0 + 400 + 2000400);
    /* Clock going backwards: treated as "now", the delay never wraps around. */
    feed(0, 0, 0, 0, 0, T0 + 400 + 1000000);
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    CHECK_EQ(m.step_count, 5);
    if (m.steps != NULL && m.step_count == 5)
    {
        CHECK_EQ(m.steps[1].delay_ms, 1500);
        CHECK_EQ(m.steps[2].delay_ms, 500);
        CHECK_EQ(m.steps[3].delay_ms, 0);
    }
    free(m.steps);
}

static void test_start_values(void)
{
    struct macro m;

    /* RT is held before the first change and released later; LB is held all the time. */
    rec_start(&rec);
    feed(XUSB_GAMEPAD_LEFT_SHOULDER, 0, 255, 0, 0, T0);
    feed(XUSB_GAMEPAD_LEFT_SHOULDER | XUSB_GAMEPAD_A, 0, 255, 0, 0, T0 + MS(10));
    feed(XUSB_GAMEPAD_LEFT_SHOULDER | XUSB_GAMEPAD_A, 0, 0, 0, 0, T0 + MS(310));
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    CHECK_EQ(m.step_count, 3);
    if (m.steps != NULL && m.step_count == 3)
    {
        CHECK_EQ(m.steps[0].set_mask, CH_A | CH_RT);
        CHECK_EQ(m.steps[0].v.buttons, XUSB_GAMEPAD_A);
        CHECK_EQ(m.steps[0].v.rt, 255);
        CHECK_EQ(m.steps[1].set_mask, CH_RT);
        CHECK_EQ(m.steps[1].v.rt, 0);
        CHECK_EQ((m.steps[0].set_mask | m.steps[1].set_mask) & CH_LB, 0);
    }
    free(m.steps);
}

static void test_nothing_recorded(void)
{
    struct macro m;
    int steps = 0;
    DWORD ms = 0;

    rec_start(&rec);
    feed(0, 0, 0, 0, 0, T0);
    feed(0, 0, 0, 100, 0, T0 + MS(10)); /* inside the dead zone */
    memset(&m, 0, sizeof(m));
    m.step_count = 77;
    CHECK_EQ(rec_finish(&rec, &m), -1);
    CHECK_EQ(m.step_count, 77); /* untouched */
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_DONE);
    CHECK_EQ(rec_status(NULL, &steps, &ms), -1);
    CHECK_EQ(rec_finish(NULL, &m), -1);
    rec_feed(NULL, NULL, 0);

    /* rec_start resets a finished recorder. */
    rec_start(&rec);
    CHECK_EQ(rec_status(&rec, &steps, &ms), REC_WAITING);
    CHECK_EQ(steps, 0);
}

/* A recording played back through the engine reproduces the recorded values on time. */
static void test_playback(void)
{
    struct macro m;
    struct app_config c;
    struct macro_engine *e;
    struct stadia_state user;
    struct pad_state p;
    INT64 start = T0 + MS(10000);

    rec_start(&rec);
    feed(0, 0, 0, 0, 0, T0);
    feed(XUSB_GAMEPAD_A, 0, 255, 0, 0, T0 + MS(100));
    feed(0, 0, 255, -32767, 0, T0 + MS(200));
    feed(0, 0, 0, 0, 0, T0 + MS(500));
    memset(&m, 0, sizeof(m));
    CHECK_EQ(rec_finish(&rec, &m), 0);
    m.enabled = TRUE;
    m.trigger = STADIA_BUTTON_LEFT;
    memset(&c, 0, sizeof(c));
    c.macro_count = 1;
    c.macros = &m;
    e = me_create(&c, 1);
    CHECK(e != NULL);
    if (e == NULL)
    {
        free(m.steps);
        return;
    }
    memset(&user, 0, sizeof(user));
    user.left_stick_x = user.left_stick_y = user.right_stick_x = user.right_stick_y = 128;

    CHECK_EQ(me_on_input(e, STADIA_BUTTON_LEFT, start, NULL, 0, NULL), start + MS(100));
    me_compose(e, &user, &p);
    CHECK_EQ(p.buttons, XUSB_GAMEPAD_A);
    CHECK_EQ(p.rt, 255);
    CHECK_EQ(me_tick(e, start + MS(100), NULL), start + MS(400));
    me_compose(e, &user, &p);
    CHECK_EQ(p.buttons, 0);
    CHECK_EQ(p.lx, -32767);
    CHECK_EQ(me_tick(e, start + MS(400), NULL), start + MS(450));
    me_compose(e, &user, &p);
    CHECK_EQ(p.rt, 0);
    CHECK_EQ(p.lx, 0);
    CHECK_EQ(me_tick(e, start + MS(450), NULL), ME_NO_DEADLINE);
    me_destroy(e);
    free(m.steps);
}

int main(void)
{
    test_basic_timeline();
    test_noise_filter();
    test_small_moves();
    test_extremes();
    test_step_limit();
    test_time_limit();
    test_rounding_and_clock();
    test_start_values();
    test_nothing_recorded();
    test_playback();
    return tt_finish("test_rec");
}
