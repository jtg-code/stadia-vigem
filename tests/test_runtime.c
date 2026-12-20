// LINK: stadia-vigem/src/macro_runtime.c
/*
 * test_runtime.c -- Runtime adapter with fake publish and keys callbacks (real timer thread).
 * Only coarse time limits (+-50 ms), so the test does not flicker on a loaded machine.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "macro_rec.h"
#include "runtime.h"
#include "tinytest.h"

#define CANARY_MAGIC 0x5AD1A5EDu
#define LOG_MAX 8192
#define STRESS_CYCLES 1000

struct canary
{
    DWORD magic;
    volatile LONG removed; /* set right after rt_device_remove returned */
};

struct pub_entry
{
    const struct canary *ctx;
    INT64 t_us;
    WORD buttons;
};

static CRITICAL_SECTION g_log_cs;
static struct pub_entry g_pubs[LOG_MAX];
static int g_pub_count;
static struct me_key_event g_keys[LOG_MAX];
static int g_key_count;

static volatile LONG g_publish_spin_us;   /* stress: widen the window of an unlocked publish */
static volatile LONG g_after_remove;      /* publishes for a removed context */
static volatile LONG g_bad_magic;
static volatile LONG g_timer_publishes;   /* publishes from neither the input nor the stress thread */
static DWORD g_input_tid;
static DWORD g_stress_tid;

static INT64 t_now_us(void)
{
    LARGE_INTEGER f;
    LARGE_INTEGER c;

    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (c.QuadPart / f.QuadPart) * 1000000 + (c.QuadPart % f.QuadPart) * 1000000 / f.QuadPart;
}

static void spin_us(LONG us)
{
    INT64 end = t_now_us() + us;

    while (t_now_us() < end)
    {
        YieldProcessor();
    }
}

static void fake_publish(void *ctx, const struct pad_state *s)
{
    struct canary *c = (struct canary *)ctx;
    DWORD tid = GetCurrentThreadId();

    if (c->magic != CANARY_MAGIC)
    {
        InterlockedIncrement(&g_bad_magic);
    }
    if (g_publish_spin_us > 0)
    {
        spin_us(g_publish_spin_us);
    }
    if (InterlockedCompareExchange(&c->removed, 0, 0) != 0)
    {
        InterlockedIncrement(&g_after_remove);
    }
    if (g_input_tid != 0 && tid != g_input_tid && tid != g_stress_tid)
    {
        InterlockedIncrement(&g_timer_publishes);
    }
    EnterCriticalSection(&g_log_cs);
    if (g_pub_count < LOG_MAX)
    {
        g_pubs[g_pub_count].ctx = c;
        g_pubs[g_pub_count].t_us = t_now_us();
        g_pubs[g_pub_count].buttons = s->buttons;
        g_pub_count++;
    }
    LeaveCriticalSection(&g_log_cs);
}

static void fake_keys(const struct me_key_event *ev, int n)
{
    EnterCriticalSection(&g_log_cs);
    for (int i = 0; i < n && g_key_count < LOG_MAX; i++)
    {
        g_keys[g_key_count++] = ev[i];
    }
    LeaveCriticalSection(&g_log_cs);
}

static void reset_logs(void)
{
    EnterCriticalSection(&g_log_cs);
    g_pub_count = 0;
    g_key_count = 0;
    LeaveCriticalSection(&g_log_cs);
}

static struct stadia_state pad_input(DWORD buttons)
{
    struct stadia_state s;

    memset(&s, 0, sizeof(s));
    s.buttons = buttons;
    s.left_stick_x = s.left_stick_y = s.right_stick_x = s.right_stick_y = 128;
    return s;
}

/* Last published buttons for ctx, or 0xFFFF if none. */
static WORD last_buttons(const struct canary *ctx)
{
    WORD b = 0xFFFF;

    EnterCriticalSection(&g_log_cs);
    for (int i = g_pub_count - 1; i >= 0; i--)
    {
        if (g_pubs[i].ctx == ctx)
        {
            b = g_pubs[i].buttons;
            break;
        }
    }
    LeaveCriticalSection(&g_log_cs);
    return b;
}

static int pub_count(void)
{
    int n;

    EnterCriticalSection(&g_log_cs);
    n = g_pub_count;
    LeaveCriticalSection(&g_log_cs);
    return n;
}

/* Time of the first publish for ctx from log index start on where (buttons & mask) == value, or -1. */
static INT64 first_time(const struct canary *ctx, int start, WORD mask, WORD value)
{
    INT64 t = -1;

    EnterCriticalSection(&g_log_cs);
    for (int i = start; i < g_pub_count; i++)
    {
        if (g_pubs[i].ctx == ctx && (g_pubs[i].buttons & mask) == value)
        {
            t = g_pubs[i].t_us;
            break;
        }
    }
    LeaveCriticalSection(&g_log_cs);
    return t;
}

static void make_macro(struct macro *m, DWORD trigger, enum macro_mode mode, const struct macro_step *steps, int count)
{
    memset(m, 0, sizeof(*m));
    wcscpy_s(m->name, _countof(m->name), L"Test");
    m->type = MACRO_CONTROLLER;
    m->enabled = TRUE;
    m->trigger = trigger;
    m->mode = mode;
    m->step_count = count;
    m->steps = (struct macro_step *)malloc((size_t)count * sizeof(struct macro_step));
    if (m->steps != NULL)
    {
        memcpy(m->steps, steps, (size_t)count * sizeof(struct macro_step));
    }
}

static struct macro_step step_set(DWORD delay, DWORD mask, WORD buttons)
{
    struct macro_step s;

    memset(&s, 0, sizeof(s));
    s.delay_ms = delay;
    s.set_mask = mask;
    s.v.buttons = buttons;
    return s;
}

static struct macro_step step_end(DWORD delay)
{
    struct macro_step s;

    memset(&s, 0, sizeof(s));
    s.delay_ms = delay;
    s.end = TRUE;
    return s;
}

/* Macro on A: t+0 B down; t+100 B up, X down; t+200 END (X back to the player). */
static void config_timed(struct app_config *c, struct macro *m)
{
    struct macro_step st[3];

    st[0] = step_set(0, CH_B, XUSB_GAMEPAD_B);
    st[1] = step_set(100, CH_B | CH_X, XUSB_GAMEPAD_X);
    st[2] = step_end(100);
    make_macro(m, STADIA_BUTTON_A, MACRO_ONCE, st, 3);
    memset(c, 0, sizeof(*c));
    c->version = 1;
    c->macro_count = 1;
    c->macros = m;
}

static void wait_ms_for(const struct canary *ctx, int start, WORD mask, WORD value, DWORD limit_ms)
{
    INT64 end = t_now_us() + (INT64)limit_ms * 1000;

    while (first_time(ctx, start, mask, value) < 0 && t_now_us() < end)
    {
        Sleep(5);
    }
}

/* ---- cases -------------------------------------------------------------------------------- */

/* The timer thread applies the steps on time without further input; the trigger is suppressed (E1). */
static void test_timer_drives_macro(void)
{
    struct canary ctx = {CANARY_MAGIC, 0};
    struct app_config c;
    struct macro m;
    struct stadia_state in;
    INT64 t0;
    INT64 t_b_up;
    INT64 t_end;
    int start;

    reset_logs();
    CHECK_EQ(rt_init(fake_publish, fake_keys), 0);
    rt_device_add(&ctx);
    config_timed(&c, &m);
    CHECK_EQ(rt_apply_config(&c), 0); /* after add: reconfigures the existing engine */
    free(m.steps);
    CHECK_EQ(rt_device_count(), 1);

    in = pad_input(STADIA_BUTTON_A);
    start = pub_count(); /* later publishes only: rt_apply_config also published */
    t0 = t_now_us();
    rt_on_input(&ctx, &in);
    CHECK_EQ(last_buttons(&ctx), XUSB_GAMEPAD_B); /* step 0 at once, A suppressed */
    in = pad_input(0);
    rt_on_input(&ctx, &in); /* releasing does not abort a once macro */
    CHECK_EQ(last_buttons(&ctx), XUSB_GAMEPAD_B);

    wait_ms_for(&ctx, start, XUSB_GAMEPAD_B | XUSB_GAMEPAD_X, 0, 1000);
    t_b_up = first_time(&ctx, start, XUSB_GAMEPAD_B | XUSB_GAMEPAD_X, XUSB_GAMEPAD_X);
    t_end = first_time(&ctx, start, XUSB_GAMEPAD_B | XUSB_GAMEPAD_X, 0);
    printf("test_runtime: step 1 at %lld us, END at %lld us (nominal 100000 / 200000)\n", t_b_up - t0, t_end - t0);
    CHECK(t_b_up > 0 && t_b_up - t0 >= 100000 - 50000 && t_b_up - t0 <= 100000 + 50000);
    CHECK(t_end > 0 && t_end - t0 >= 200000 - 50000 && t_end - t0 <= 200000 + 50000);

    rt_device_remove(&ctx);
    CHECK_EQ(rt_device_count(), 0);
    rt_shutdown();
}

static int count_keys(BOOL down)
{
    int n = 0;

    EnterCriticalSection(&g_log_cs);
    for (int i = 0; i < g_key_count; i++)
    {
        if (g_keys[i].down == down && g_keys[i].combo.vk == VK_F13 && g_keys[i].combo.mods == (KC_CTRL | KC_SHIFT))
        {
            n++;
        }
    }
    LeaveCriticalSection(&g_log_cs);
    return n;
}

/* Held Assist combo: key up on device removal, configuration change and shutdown. */
static void test_key_ups(void)
{
    struct canary a = {CANARY_MAGIC, 0};
    struct canary b = {CANARY_MAGIC, 0};
    struct canary d = {CANARY_MAGIC, 0};
    struct app_config c;
    struct stadia_state in = pad_input(STADIA_BUTTON_ASSIST);

    memset(&c, 0, sizeof(c));
    c.version = 1;
    c.assist.enabled = TRUE;
    c.assist.combo.mods = KC_CTRL | KC_SHIFT;
    c.assist.combo.vk = VK_F13;

    reset_logs();
    CHECK_EQ(rt_init(fake_publish, fake_keys), 0);
    CHECK_EQ(rt_apply_config(&c), 0); /* before add: new devices get it */

    rt_device_add(&a);
    rt_on_input(&a, &in);
    CHECK_EQ(count_keys(TRUE), 1);
    CHECK_EQ(count_keys(FALSE), 0);
    rt_device_remove(&a);
    CHECK_EQ(count_keys(FALSE), 1);

    rt_device_add(&b);
    rt_on_input(&b, &in);
    CHECK_EQ(count_keys(TRUE), 2);
    CHECK_EQ(rt_apply_config(&c), 0);
    CHECK_EQ(count_keys(FALSE), 2);
    rt_on_input(&b, &in); /* still held: no new key down without a new press */
    CHECK_EQ(count_keys(TRUE), 2);
    rt_device_remove(&b);
    CHECK_EQ(count_keys(FALSE), 2);

    rt_device_add(&d);
    rt_on_input(&d, &in);
    CHECK_EQ(count_keys(TRUE), 3);
    rt_shutdown();
    CHECK_EQ(count_keys(FALSE), 3);
    CHECK_EQ(rt_device_count(), 0);
}

/* rec_*: engines paused while waiting, the first changing controller is recorded, the others resume. */
static void test_recording(void)
{
    struct canary one = {CANARY_MAGIC, 0};
    struct canary two = {CANARY_MAGIC, 0};
    struct app_config c;
    struct macro m;
    struct macro rec;
    struct stadia_state idle = pad_input(0);
    struct stadia_state press = pad_input(STADIA_BUTTON_A);
    int steps = -1;
    DWORD ms = 1;

    reset_logs();
    CHECK_EQ(rt_init(fake_publish, fake_keys), 0);
    config_timed(&c, &m);
    CHECK_EQ(rt_apply_config(&c), 0);
    free(m.steps);
    rt_device_add(&one);

    CHECK_EQ(rt_rec_status(&steps, &ms), -1);
    CHECK_EQ(steps, 0);
    CHECK_EQ(rt_rec_stop(&rec), -1); /* nothing recorded */
    CHECK_EQ(rt_rec_start(), 0);
    CHECK_EQ(rt_rec_status(NULL, NULL), REC_WAITING);

    rt_on_input(&one, &idle); /* baseline */
    rt_on_input(&one, &press);
    CHECK_EQ(last_buttons(&one), XUSB_GAMEPAD_A); /* paused: no macro, no suppression */
    CHECK_EQ(rt_rec_status(&steps, NULL), REC_RECORDING);
    CHECK_EQ(steps, 1);

    rt_device_add(&two); /* not the source: its macros work during the recording */
    rt_on_input(&two, &idle);
    rt_on_input(&two, &press);
    CHECK_EQ(last_buttons(&two), XUSB_GAMEPAD_B);

    Sleep(30);
    rt_on_input(&one, &idle);
    CHECK_EQ(rt_rec_status(&steps, &ms), REC_RECORDING);
    CHECK_EQ(steps, 2);
    CHECK(ms >= 25);
    memset(&rec, 0, sizeof(rec));
    CHECK_EQ(rt_rec_stop(&rec), 0);
    CHECK_EQ(rec.step_count, 3); /* A down, A up, END */
    CHECK(rec.step_count == 3 && rec.steps != NULL && rec.steps[2].end);
    CHECK(!rec.enabled);
    free(rec.steps);
    CHECK_EQ(rt_rec_status(NULL, NULL), -1);

    rt_on_input(&one, &press); /* engine resumed: macro starts again */
    CHECK_EQ(last_buttons(&one), XUSB_GAMEPAD_B);

    /* the source goes away while recording: the result survives for rt_rec_stop */
    rt_on_input(&one, &idle);
    rt_device_remove(&one);
    rt_device_add(&one);
    CHECK_EQ(rt_rec_start(), 0);
    rt_on_input(&one, &idle);
    rt_on_input(&one, &press);
    rt_device_remove(&one);
    CHECK_EQ(rt_rec_status(&steps, NULL), REC_DONE);
    memset(&rec, 0, sizeof(rec));
    CHECK_EQ(rt_rec_stop(&rec), 0);
    CHECK(rec.step_count >= 2);
    free(rec.steps);

    rt_device_remove(&two);
    rt_shutdown();
}

/* ---- stress ------------------------------------------------------------------------------- */

static SRWLOCK g_adl = SRWLOCK_INIT; /* plays main.c's active_devices_lock */
static struct canary *volatile g_current;
static volatile LONG g_stop_input;
static struct canary g_canaries[STRESS_CYCLES];

static DWORD WINAPI input_main(LPVOID p)
{
    struct stadia_state held = pad_input(STADIA_BUTTON_A);

    (void)p;
    while (!g_stop_input)
    {
        AcquireSRWLockShared(&g_adl);
        if (g_current != NULL)
        {
            rt_on_input(g_current, &held);
        }
        ReleaseSRWLockShared(&g_adl);
        spin_us(3000); /* sparse input: the timer thread drives the 1 ms steps in between */
    }
    return 0;
}

static DWORD WINAPI stress_main(LPVOID p)
{
    struct stadia_state held = pad_input(STADIA_BUTTON_A);

    (void)p;
    for (int i = 0; i < STRESS_CYCLES; i++)
    {
        struct canary *c = &g_canaries[i];

        c->magic = CANARY_MAGIC;
        AcquireSRWLockExclusive(&g_adl);
        rt_device_add(c);
        rt_on_input(c, &held); /* starts the repeat macro; the timer thread keeps it running */
        g_current = c;
        ReleaseSRWLockExclusive(&g_adl);

        spin_us(300 + (i % 7) * 250); /* let the running macro publish from the timer thread */

        AcquireSRWLockExclusive(&g_adl);
        rt_device_remove(c);
        InterlockedExchange(&c->removed, 1);
        g_current = NULL;
        ReleaseSRWLockExclusive(&g_adl);
    }
    return 0;
}

/* 1000 add/remove cycles while a 1 ms repeat macro runs: no hang, no publish after removal. */
static void test_stress_add_remove(void)
{
    struct macro_step st[6];
    struct app_config c;
    struct macro m;
    HANDLE input;
    HANDLE stress;
    INT64 t0;
    DWORD w;

    st[0] = step_set(0, CH_B, XUSB_GAMEPAD_B);
    st[1] = step_set(1, CH_B, 0);
    st[2] = step_set(1, CH_B, XUSB_GAMEPAD_B);
    st[3] = step_set(1, CH_B, 0);
    st[4] = step_set(1, CH_B, XUSB_GAMEPAD_B);
    st[5] = step_end(1);
    make_macro(&m, STADIA_BUTTON_A, MACRO_REPEAT, st, 6);
    memset(&c, 0, sizeof(c));
    c.version = 1;
    c.macro_count = 1;
    c.macros = &m;

    reset_logs();
    CHECK_EQ(rt_init(fake_publish, fake_keys), 0);
    CHECK_EQ(rt_apply_config(&c), 0);
    free(m.steps);
    g_publish_spin_us = 50;
    g_after_remove = 0;
    g_bad_magic = 0;
    g_timer_publishes = 0;

    t0 = t_now_us();
    input = CreateThread(NULL, 0, input_main, NULL, CREATE_SUSPENDED, &g_input_tid);
    stress = CreateThread(NULL, 0, stress_main, NULL, CREATE_SUSPENDED, &g_stress_tid);
    CHECK(input != NULL && stress != NULL);
    if (input == NULL || stress == NULL)
    {
        return;
    }
    ResumeThread(input);
    ResumeThread(stress);
    w = WaitForSingleObject(stress, 10000);
    CHECK_EQ(w, WAIT_OBJECT_0);
    if (w != WAIT_OBJECT_0)
    {
        printf("test_runtime: stress test hangs (no end after 10 s)\n");
        fflush(stdout);
        ExitProcess(100); /* threads may hold locks: do not try to clean up */
    }
    g_stop_input = 1;
    WaitForSingleObject(input, INFINITE);
    CloseHandle(input);
    CloseHandle(stress);
    printf("test_runtime: %d cycles in %lld ms, %ld timer publishes, %ld after removal\n", STRESS_CYCLES,
           (t_now_us() - t0) / 1000, g_timer_publishes, g_after_remove);

    CHECK_EQ(g_after_remove, 0);
    CHECK_EQ(g_bad_magic, 0);
    CHECK(g_timer_publishes > 100); /* the timer thread really raced the removals */
    CHECK_EQ(rt_device_count(), 0);
    g_publish_spin_us = 0;
    rt_shutdown();
}

int main(void)
{
    InitializeCriticalSection(&g_log_cs);
    test_timer_drives_macro();
    test_key_ups();
    test_recording();
    test_stress_add_remove();
    DeleteCriticalSection(&g_log_cs);
    return tt_finish("test_runtime");
}
