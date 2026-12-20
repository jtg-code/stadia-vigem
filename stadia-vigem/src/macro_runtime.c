/*
 * macro_runtime.c -- Runtime around the pure macro engine: one slot (engine + lock) per device,
 * one timer thread with a high-resolution waitable timer and absolute deadlines, publishing,
 * key events and the macro recorder. Contract and lock order: runtime.h.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "macro_rec.h"
#include "runtime.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

#define RT_MAX_SLOTS 16

enum rec_phase
{
    RP_IDLE,      /* no recording */
    RP_WAITING,   /* started, all engines paused, waiting for the first change */
    RP_RECORDING, /* g_rec_source is recorded, its engine is paused */
    RP_DONE       /* recorder finished by itself (30 s, step limit) or its device was removed */
};

/*
 * Every user of a slot holds the registry lock (g_slots_lock) at least shared. Under the shared
 * registry lock the slot lock serialises the input thread and the timer thread on one slot.
 * Holding the registry lock exclusively (add, remove, apply_config, shutdown) therefore excludes
 * every other user of every slot; no slot lock is needed there.
 */
struct rt_slot
{
    void *ctx;
    SRWLOCK lock;                /* serialises engine, user, deadline_us, paused */
    struct macro_engine *engine; /* NULL after out of memory: plain pass-through */
    struct stadia_state user;    /* last player input */
    INT64 deadline_us;           /* next engine deadline */
    BOOL paused;
    UINT rec_gen;          /* recording generation of rec; rec_gen and rec need g_rec_lock */
    struct macro_rec rec;  /* about 12 KB */
};

/* Registry lock: slot list, active configuration, callbacks and the wake event. */
static SRWLOCK g_slots_lock = SRWLOCK_INIT;
static struct rt_slot *g_slots[RT_MAX_SLOTS];
static int g_slot_count;
static struct app_config g_config;
static rt_publish_fn g_publish;
static rt_keys_fn g_keys;
static HANDLE g_wake;
static UINT32 g_device_serial;

/* Timer thread; rt_init and rt_shutdown run on one thread. */
static HANDLE g_thread;
static HANDLE g_stop;
static HANDLE g_timer;

/* Recorder state, leaf lock (taken after any slot lock). */
static SRWLOCK g_rec_lock = SRWLOCK_INIT;
static enum rec_phase g_rec_phase = RP_IDLE;
static UINT g_rec_gen;
static struct rt_slot *g_rec_source;
static int g_rec_steps;
static DWORD g_rec_ms;
static BOOL g_rec_have_result;
static struct macro g_rec_result;

static void dbg(const WCHAR *fmt, ...)
{
    WCHAR buf[256];
    va_list ap;
    int len;

    len = swprintf_s(buf, _countof(buf), L"[stadia-vigem] runtime: ");
    va_start(ap, fmt);
    _vsnwprintf_s(buf + len, _countof(buf) - (size_t)len, _TRUNCATE, fmt, ap);
    va_end(ap);
    OutputDebugStringW(buf);
    OutputDebugStringW(L"\n");
}

/* 64-bit QPC in microseconds, split so the multiplication cannot overflow. */
static INT64 now_us(void)
{
    LARGE_INTEGER f;
    LARGE_INTEGER c;

    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (c.QuadPart / f.QuadPart) * 1000000 + (c.QuadPart % f.QuadPart) * 1000000 / f.QuadPart;
}

/* ---- slots (registry lock held) ---------------------------------------------------------- */

static int find_index(const void *ctx)
{
    for (int i = 0; i < g_slot_count; i++)
    {
        if (g_slots[i]->ctx == ctx)
        {
            return i;
        }
    }
    return -1;
}

static void publish_slot(struct rt_slot *s)
{
    struct pad_state pad;

    if (g_publish != NULL)
    {
        me_compose(s->engine, &s->user, &pad);
        g_publish(s->ctx, &pad);
    }
}

static void send_keys(const struct me_key_event *ev, int n)
{
    if (n > 0 && g_keys != NULL)
    {
        g_keys(ev, n);
    }
}

static void wake_timer(void)
{
    if (g_wake != NULL)
    {
        SetEvent(g_wake);
    }
}

/* ---- recorder (slot lock held) ----------------------------------------------------------- */

/* Pauses the engine while the recording waits for a controller or records this one. TRUE on change. */
static BOOL sync_pause(struct rt_slot *s)
{
    BOOL want;

    AcquireSRWLockShared(&g_rec_lock);
    want = g_rec_phase == RP_WAITING || (g_rec_phase == RP_RECORDING && g_rec_source == s);
    ReleaseSRWLockShared(&g_rec_lock);
    if (want == s->paused)
    {
        return FALSE;
    }
    s->paused = want;
    me_set_paused(s->engine, want);
    return TRUE;
}

static void rec_input(struct rt_slot *s, const struct pad_state *pad, INT64 t)
{
    AcquireSRWLockExclusive(&g_rec_lock);
    if (g_rec_phase == RP_WAITING || (g_rec_phase == RP_RECORDING && g_rec_source == s))
    {
        int steps = 0;
        DWORD ms = 0;
        int state;

        if (s->rec_gen != g_rec_gen)
        {
            rec_start(&s->rec);
            s->rec_gen = g_rec_gen;
        }
        rec_feed(&s->rec, pad, t);
        state = rec_status(&s->rec, &steps, &ms);
        if (g_rec_phase == RP_WAITING && state != REC_WAITING)
        {
            g_rec_phase = RP_RECORDING; /* first controller with a change wins */
            g_rec_source = s;
        }
        if (g_rec_source == s)
        {
            g_rec_steps = steps;
            g_rec_ms = ms;
            if (state == REC_DONE)
            {
                g_rec_phase = RP_DONE;
            }
        }
    }
    ReleaseSRWLockExclusive(&g_rec_lock);
}

/* The slot goes away: keep what it recorded, so rt_rec_stop can still return it. */
static void rec_detach(struct rt_slot *s)
{
    AcquireSRWLockExclusive(&g_rec_lock);
    if (g_rec_source == s)
    {
        if (!g_rec_have_result && rec_finish(&s->rec, &g_rec_result) == 0)
        {
            g_rec_have_result = TRUE;
        }
        g_rec_source = NULL;
        g_rec_phase = RP_DONE;
    }
    ReleaseSRWLockExclusive(&g_rec_lock);
}

static void rec_discard_result(void)
{
    if (g_rec_have_result)
    {
        free(g_rec_result.steps);
        memset(&g_rec_result, 0, sizeof(g_rec_result));
        g_rec_have_result = FALSE;
    }
}

/* ---- timer thread ------------------------------------------------------------------------ */

/* Applies due steps of all devices, publishes changes. Returns the earliest deadline. */
static INT64 tick_all(void)
{
    INT64 next = ME_NO_DEADLINE;
    INT64 t = now_us();

    AcquireSRWLockShared(&g_slots_lock);
    for (int i = 0; i < g_slot_count; i++)
    {
        struct rt_slot *s = g_slots[i];
        BOOL changed = FALSE;
        BOOL dirty;

        AcquireSRWLockExclusive(&s->lock);
        dirty = sync_pause(s);
        s->deadline_us = me_tick(s->engine, t, &changed);
        if (changed || dirty)
        {
            publish_slot(s);
        }
        if (s->deadline_us < next)
        {
            next = s->deadline_us;
        }
        ReleaseSRWLockExclusive(&s->lock);
    }
    ReleaseSRWLockShared(&g_slots_lock);
    return next;
}

static DWORD WINAPI timer_main(LPVOID param)
{
    HANDLE h[3];

    (void)param;
    h[0] = g_stop;
    h[1] = g_wake;
    h[2] = g_timer;
    if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST))
    {
        dbg(L"Thread-Prioritaet HIGHEST nicht gesetzt (Fehler %lu)", GetLastError());
    }
    for (;;)
    {
        INT64 next = tick_all();
        DWORD count = 2;
        DWORD timeout = INFINITE;
        DWORD r;

        if (next != ME_NO_DEADLINE)
        {
            INT64 delta = next - now_us();
            LARGE_INTEGER due;

            if (delta <= 0)
            {
                if (WaitForSingleObject(h[0], 0) == WAIT_OBJECT_0)
                {
                    break;
                }
                continue; /* already due: apply it right away */
            }
            due.QuadPart = -delta * 10; /* relative, in 100 ns */
            if (SetWaitableTimer(h[2], &due, 0, NULL, NULL, FALSE))
            {
                count = 3;
            }
            else
            {
                dbg(L"SetWaitableTimer fehlgeschlagen (Fehler %lu)", GetLastError());
                timeout = (DWORD)((delta + 999) / 1000);
            }
        }
        r = WaitForMultipleObjects(count, h, FALSE, timeout);
        if (r == WAIT_OBJECT_0)
        {
            break;
        }
        if (r == WAIT_FAILED)
        {
            dbg(L"WaitForMultipleObjects fehlgeschlagen (Fehler %lu)", GetLastError());
            Sleep(1);
        }
    }
    return 0;
}

/* ---- public interface -------------------------------------------------------------------- */

int rt_init(rt_publish_fn pub, rt_keys_fn keys)
{
    HANDLE stop;
    HANDLE wake;
    HANDLE timer;

    AcquireSRWLockExclusive(&g_slots_lock);
    g_publish = pub;
    g_keys = keys;
    ReleaseSRWLockExclusive(&g_slots_lock);
    if (g_thread != NULL)
    {
        return 0;
    }

    stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (timer == NULL)
    {
        dbg(L"Hochaufloesender Zeitgeber nicht verfuegbar (Fehler %lu), normaler Zeitgeber wird genutzt",
            GetLastError());
        timer = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
    }
    if (stop == NULL || wake == NULL || timer == NULL)
    {
        dbg(L"Zeitgeber-Objekte nicht angelegt (Fehler %lu)", GetLastError());
        goto fail;
    }
    g_stop = stop;
    g_timer = timer;
    AcquireSRWLockExclusive(&g_slots_lock);
    g_wake = wake;
    ReleaseSRWLockExclusive(&g_slots_lock);
    g_thread = CreateThread(NULL, 0, timer_main, NULL, 0, NULL);
    if (g_thread != NULL)
    {
        return 0;
    }
    dbg(L"Zeitgeber-Thread nicht gestartet (Fehler %lu)", GetLastError());
    AcquireSRWLockExclusive(&g_slots_lock);
    g_wake = NULL;
    ReleaseSRWLockExclusive(&g_slots_lock);
    g_stop = NULL;
    g_timer = NULL;
fail:
    if (stop != NULL)
    {
        CloseHandle(stop);
    }
    if (wake != NULL)
    {
        CloseHandle(wake);
    }
    if (timer != NULL)
    {
        CloseHandle(timer);
    }
    return -1;
}

void rt_shutdown(void)
{
    struct me_key_event ev[ME_MAX_KEY_EVENTS];

    if (g_thread != NULL)
    {
        SetEvent(g_stop);
        WaitForSingleObject(g_thread, INFINITE);
        CloseHandle(g_thread);
        g_thread = NULL;
    }

    AcquireSRWLockExclusive(&g_slots_lock);
    for (int i = 0; i < g_slot_count; i++)
    {
        struct rt_slot *s = g_slots[i];
        int n = 0;

        me_release_all(s->engine, ev, ME_MAX_KEY_EVENTS, &n);
        send_keys(ev, n);
        rec_detach(s);
        me_destroy(s->engine);
        free(s);
        g_slots[i] = NULL;
    }
    g_slot_count = 0;
    config_free(&g_config);
    g_publish = NULL;
    g_keys = NULL;
    if (g_wake != NULL)
    {
        CloseHandle(g_wake);
        g_wake = NULL;
    }
    ReleaseSRWLockExclusive(&g_slots_lock);

    if (g_stop != NULL)
    {
        CloseHandle(g_stop);
        g_stop = NULL;
    }
    if (g_timer != NULL)
    {
        CloseHandle(g_timer);
        g_timer = NULL;
    }

    AcquireSRWLockExclusive(&g_rec_lock);
    rec_discard_result();
    g_rec_phase = RP_IDLE;
    g_rec_source = NULL;
    g_rec_steps = 0;
    g_rec_ms = 0;
    ReleaseSRWLockExclusive(&g_rec_lock);
}

void rt_device_add(void *ctx)
{
    struct rt_slot *s;
    LARGE_INTEGER qpc;

    if (ctx == NULL)
    {
        return;
    }
    s = (struct rt_slot *)calloc(1, sizeof(*s));
    if (s == NULL)
    {
        dbg(L"Geraet nicht angelegt: kein Speicher");
        return;
    }
    InitializeSRWLock(&s->lock);
    s->ctx = ctx;
    s->user.left_stick_x = s->user.left_stick_y = 128;
    s->user.right_stick_x = s->user.right_stick_y = 128;
    s->deadline_us = ME_NO_DEADLINE;
    QueryPerformanceCounter(&qpc);

    AcquireSRWLockExclusive(&g_slots_lock);
    if (find_index(ctx) >= 0 || g_slot_count >= RT_MAX_SLOTS)
    {
        ReleaseSRWLockExclusive(&g_slots_lock);
        dbg(L"Geraet nicht angelegt: doppelt oder mehr als %d Geraete", RT_MAX_SLOTS);
        free(s);
        return;
    }
    /* seed: QPC ^ device number, so two devices added in the same tick differ */
    s->engine = me_create(&g_config, (UINT32)qpc.QuadPart ^ (++g_device_serial * 0x9E3779B9u));
    if (s->engine == NULL)
    {
        dbg(L"Makro-Engine nicht angelegt (kein Speicher): nur Durchleitung");
    }
    g_slots[g_slot_count++] = s;
    ReleaseSRWLockExclusive(&g_slots_lock);
}

void rt_device_remove(void *ctx)
{
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    struct rt_slot *s;
    int index;
    int n = 0;

    /* Exclusive: waits for every input or timer publish in flight, then nobody finds the slot. */
    AcquireSRWLockExclusive(&g_slots_lock);
    index = find_index(ctx);
    if (index < 0)
    {
        ReleaseSRWLockExclusive(&g_slots_lock);
        return;
    }
    s = g_slots[index];
    memmove(&g_slots[index], &g_slots[index + 1], (size_t)(g_slot_count - index - 1) * sizeof(g_slots[0]));
    g_slots[--g_slot_count] = NULL;
    me_release_all(s->engine, ev, ME_MAX_KEY_EVENTS, &n);
    send_keys(ev, n);
    rec_detach(s);
    ReleaseSRWLockExclusive(&g_slots_lock);

    me_destroy(s->engine);
    free(s);
}

void rt_on_input(void *ctx, const struct stadia_state *st)
{
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    struct pad_state pad;
    struct rt_slot *s;
    INT64 t;
    int index;

    if (st == NULL)
    {
        return;
    }
    t = now_us();
    AcquireSRWLockShared(&g_slots_lock);
    index = find_index(ctx);
    if (index >= 0)
    {
        INT64 before;
        INT64 after;
        int n = 0;

        s = g_slots[index];
        AcquireSRWLockExclusive(&s->lock);
        before = s->deadline_us;
        s->user = *st;
        sync_pause(s);
        after = me_on_input(s->engine, st->buttons, t, ev, ME_MAX_KEY_EVENTS, &n);
        s->deadline_us = after;
        send_keys(ev, n);
        me_compose(s->engine, &s->user, &pad);
        if (g_publish != NULL)
        {
            g_publish(s->ctx, &pad);
        }
        rec_input(s, &pad, t);
        ReleaseSRWLockExclusive(&s->lock);
        if (after < before)
        {
            wake_timer(); /* a new, earlier deadline (macro started) */
        }
    }
    ReleaseSRWLockShared(&g_slots_lock);
}

int rt_apply_config(const struct app_config *c)
{
    struct me_key_event ev[ME_MAX_KEY_EVENTS];
    struct app_config copy;
    struct app_config old;

    if (c == NULL || config_clone(c, &copy) != 0)
    {
        return -1;
    }
    AcquireSRWLockExclusive(&g_slots_lock);
    old = g_config;
    g_config = copy;
    for (int i = 0; i < g_slot_count; i++)
    {
        struct rt_slot *s = g_slots[i];
        int n = 0;

        if (s->engine != NULL)
        {
            me_set_config(s->engine, &g_config, ev, ME_MAX_KEY_EVENTS, &n); /* stops the macro, key ups */
            send_keys(ev, n);
        }
        else
        {
            s->engine = me_create(&g_config, (UINT32)now_us() ^ (++g_device_serial * 0x9E3779B9u));
        }
        if (s->engine != NULL && s->paused)
        {
            me_set_paused(s->engine, TRUE);
        }
        s->deadline_us = ME_NO_DEADLINE;
        publish_slot(s); /* channels owned by a stopped macro go back to the player */
    }
    ReleaseSRWLockExclusive(&g_slots_lock);
    config_free(&old);
    return 0;
}

int rt_get_config(struct app_config *out)
{
    int rc;

    if (out == NULL)
    {
        return -1;
    }
    AcquireSRWLockShared(&g_slots_lock);
    rc = config_clone(&g_config, out);
    ReleaseSRWLockShared(&g_slots_lock);
    if (rc == 0 && out->version <= 0)
    {
        out->version = 1;
    }
    return rc;
}

int rt_device_count(void)
{
    int n;

    AcquireSRWLockShared(&g_slots_lock);
    n = g_slot_count;
    ReleaseSRWLockShared(&g_slots_lock);
    return n;
}

int rt_rec_start(void)
{
    AcquireSRWLockShared(&g_slots_lock);
    AcquireSRWLockExclusive(&g_rec_lock);
    rec_discard_result();
    if (++g_rec_gen == 0)
    {
        g_rec_gen = 1; /* 0 marks slots that never recorded */
    }
    g_rec_phase = RP_WAITING;
    g_rec_source = NULL;
    g_rec_steps = 0;
    g_rec_ms = 0;
    ReleaseSRWLockExclusive(&g_rec_lock);
    wake_timer(); /* pause idle devices now, not only at their next input */
    ReleaseSRWLockShared(&g_slots_lock);
    return 0;
}

int rt_rec_status(int *steps, DWORD *ms)
{
    int state;

    AcquireSRWLockShared(&g_rec_lock);
    switch (g_rec_phase)
    {
    case RP_WAITING:
        state = REC_WAITING;
        break;
    case RP_RECORDING:
        state = REC_RECORDING;
        break;
    case RP_DONE:
        state = REC_DONE;
        break;
    default:
        state = -1;
        break;
    }
    if (steps != NULL)
    {
        *steps = state < 0 ? 0 : g_rec_steps;
    }
    if (ms != NULL)
    {
        *ms = state < 0 ? 0 : g_rec_ms;
    }
    ReleaseSRWLockShared(&g_rec_lock);
    return state;
}

int rt_rec_stop(struct macro *out)
{
    int rc = -1;

    /* The registry lock keeps the source slot alive; its recorder is guarded by g_rec_lock. */
    AcquireSRWLockShared(&g_slots_lock);
    AcquireSRWLockExclusive(&g_rec_lock);
    if (g_rec_have_result)
    {
        if (out != NULL)
        {
            *out = g_rec_result;
            memset(&g_rec_result, 0, sizeof(g_rec_result));
            g_rec_have_result = FALSE;
            rc = 0;
        }
        rec_discard_result();
    }
    else if (g_rec_source != NULL && out != NULL)
    {
        rc = rec_finish(&g_rec_source->rec, out);
    }
    g_rec_phase = RP_IDLE;
    g_rec_source = NULL;
    g_rec_steps = 0;
    g_rec_ms = 0;
    ReleaseSRWLockExclusive(&g_rec_lock);
    wake_timer(); /* resume the paused engines right away */
    ReleaseSRWLockShared(&g_slots_lock);
    return rc;
}
