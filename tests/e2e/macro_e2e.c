// LINK: ViGEmClient/src/*.cpp stadia-vigem/src/macro_runtime.c stadia-vigem/src/config_store.c
/*
 * macro_e2e.c -- End-to-end test without Stadia hardware (SV-MAKRO-8).
 *
 * Path under test: settings.ini (config_store, redirected to a temp dir with
 * STADIA_VIGEM_CONFIG_DIR) -> rt_apply_config -> macro_runtime (real timer thread) -> publish ->
 * virtual X360 pad (ViGEmBus) -> XInputGetState read back in a tight polling thread (QPC time).
 *
 * Build and run: Build.ps1 -E2E (tools\dev.cmd x64 RELEASE e2e). Not part of -RunTests and not of CI.
 * Exit code: 0 = all passed or skipped, otherwise the number of failed checks.
 * Skipped (exit 0, "SKIPPED: <reason>"): ViGEmBus not reachable, a game is running (RocketLeague.exe
 * or a full-screen foreground window; --force ignores only the latter), no XInput slot.
 *
 * Options: --runs=N (default 20, jitter 0), --jitter-runs=N (default 5, jitter 2 ms), --csv=<file>,
 *          --force, --inject=lag|value (counter-probes: the test must turn red).
 *   lag   the publish callback sleeps 0..12 ms at random (simulates a bad timer).
 *   value the expected LX of every step is shifted (simulates a wrong mapping).
 * Only the virtual pad created here and the temp directory of this run are touched; the real
 * %APPDATA%\Stadia-ViGEm and other processes are left alone.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <tlhelp32.h>
#include <xinput.h>

#pragma warning(push)
#pragma warning(disable : 4201) /* nameless struct/union in the ViGEm header */
#include <ViGEm/Client.h>
#pragma warning(pop)

#include "config_store.h"
#include "macro_templates.h"
#include "runtime.h"
#include "tinytest.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "xinput.lib")
#pragma comment(lib, "setupapi.lib")

#define MAX_EVENTS 512
#define MAX_EXPECTED (MACRO_MAX_STEPS + 1)
#define TRIGGER_BUTTON STADIA_BUTTON_X /* no template sets X, so a leak of the trigger is visible */
#define LAG_MAX_MS 12

/* Plan limits at jitter 0: p95 <= 2 ms, max <= 6 ms per step change. */
#define LIMIT_P95_US 2000
#define LIMIT_MAX_US 6000
/* With jitter: every interval within j_eff + 2 ms. */
#define LIMIT_JITTER_EXTRA_US 2000

struct xin_event
{
    INT64 t_us;
    struct pad_state s;
};

struct expected_change
{
    INT64 nominal_us;      /* cumulative nominal time since the trigger */
    INT64 jitter_sum_us;   /* sum of j_eff of the steps since the previous change */
    struct pad_state s;
};

static PVIGEM_CLIENT g_client;
static PVIGEM_TARGET g_target;
static ULONG g_slot;

static volatile LONG g_reader_run;
static volatile LONG g_event_count;
static struct xin_event g_events[MAX_EVENTS];
static HANDLE g_reader_thread;

static const int g_skipped = 0; /* a skip ends the run in skip(), so a completed run has none */
static int g_inject_lag;
static int g_inject_value;
static UINT32 g_lag_rng = 12345u;

static INT64 t_now_us(void)
{
    LARGE_INTEGER f;
    LARGE_INTEGER c;

    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (c.QuadPart / f.QuadPart) * 1000000 + (c.QuadPart % f.QuadPart) * 1000000 / f.QuadPart;
}

static int skip(const char *reason)
{
    printf("SKIPPED: %s\n", reason);
    printf("E2E: 0 passed, 0 failed, 1 skipped (not run: %s)\n", reason);
    return 0;
}

/* ---- publish: runtime -> virtual pad ------------------------------------------------------- */

static void publish(void *ctx, const struct pad_state *s)
{
    XUSB_REPORT r;

    (void)ctx;
    if (g_inject_lag)
    {
        g_lag_rng = g_lag_rng * 1664525u + 1013904223u;
        Sleep((g_lag_rng >> 16) % (LAG_MAX_MS + 1));
    }
    XUSB_REPORT_INIT(&r);
    r.wButtons = s->buttons;
    r.bLeftTrigger = s->lt;
    r.bRightTrigger = s->rt;
    r.sThumbLX = s->lx;
    r.sThumbLY = s->ly;
    r.sThumbRX = s->rx;
    r.sThumbRY = s->ry;
    vigem_target_x360_update(g_client, g_target, r);
}

static void keys_ignore(const struct me_key_event *ev, int n)
{
    (void)ev;
    (void)n;
}

/* ---- XInput reader -------------------------------------------------------------------------- */

static BOOL pad_equal(const struct pad_state *a, const struct pad_state *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

static void from_xinput(const XINPUT_STATE *x, struct pad_state *p)
{
    memset(p, 0, sizeof(*p));
    p->buttons = x->Gamepad.wButtons;
    p->lt = x->Gamepad.bLeftTrigger;
    p->rt = x->Gamepad.bRightTrigger;
    p->lx = x->Gamepad.sThumbLX;
    p->ly = x->Gamepad.sThumbLY;
    p->rx = x->Gamepad.sThumbRX;
    p->ry = x->Gamepad.sThumbRY;
}

static DWORD WINAPI reader_proc(LPVOID arg)
{
    struct pad_state last;
    XINPUT_STATE x;

    (void)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    memset(&last, 0, sizeof(last));
    while (g_reader_run)
    {
        if (XInputGetState(g_slot, &x) == ERROR_SUCCESS)
        {
            struct pad_state cur;

            from_xinput(&x, &cur);
            if (!pad_equal(&cur, &last))
            {
                LONG n = g_event_count;

                if (n < MAX_EVENTS)
                {
                    g_events[n].t_us = t_now_us();
                    g_events[n].s = cur;
                    InterlockedExchange(&g_event_count, n + 1);
                }
                last = cur;
            }
        }
        Sleep(0);
    }
    return 0;
}

static void reader_start(void)
{
    g_reader_run = 1;
    g_reader_thread = CreateThread(NULL, 0, reader_proc, NULL, 0, NULL);
}

static void reader_stop(void)
{
    g_reader_run = 0;
    if (g_reader_thread != NULL)
    {
        WaitForSingleObject(g_reader_thread, 2000);
        CloseHandle(g_reader_thread);
        g_reader_thread = NULL;
    }
}

/* ---- environment checks ----------------------------------------------------------------------- */

static BOOL process_running(const WCHAR *name)
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe;
    BOOL found = FALSE;

    if (snap == INVALID_HANDLE_VALUE)
    {
        return FALSE;
    }
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe))
    {
        do
        {
            if (_wcsicmp(pe.szExeFile, name) == 0)
            {
                found = TRUE;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return found;
}

/* A borderless window that covers its whole monitor in the foreground looks like a running game. */
static BOOL fullscreen_foreground(void)
{
    HWND w = GetForegroundWindow();
    RECT r;
    MONITORINFO mi;
    WCHAR cls[64];

    if (w == NULL || IsIconic(w) || !GetWindowRect(w, &r))
    {
        return FALSE;
    }
    if (GetClassNameW(w, cls, _countof(cls)) > 0 &&
        (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Shell_TrayWnd") == 0))
    {
        return FALSE;
    }
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi))
    {
        return FALSE;
    }
    return (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) != WS_CAPTION && r.left <= mi.rcMonitor.left &&
           r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
}

/* Connects to ViGEmBus, plugs in one X360 pad and waits until XInput reports its slot. */
static int pad_open(const char **reason)
{
    VIGEM_ERROR e;
    ULONG slot = 0;
    INT64 end;
    XINPUT_STATE x;

    g_client = vigem_alloc();
    if (g_client == NULL)
    {
        *reason = "ViGEm-Client nicht erzeugt";
        return -1;
    }
    e = vigem_connect(g_client);
    if (!VIGEM_SUCCESS(e))
    {
        *reason = "ViGEmBus nicht erreichbar (Treiber nicht installiert oder nicht gestartet)";
        return -1;
    }
    g_target = vigem_target_x360_alloc();
    e = g_target == NULL ? VIGEM_ERROR_TARGET_UNINITIALIZED : vigem_target_add(g_client, g_target);
    if (!VIGEM_SUCCESS(e))
    {
        *reason = "virtuelles X360-Pad konnte nicht angelegt werden";
        return -1;
    }
    end = t_now_us() + 5000000;
    while (t_now_us() < end)
    {
        if (VIGEM_SUCCESS(vigem_target_x360_get_user_index(g_client, g_target, &slot)) && slot < XUSER_MAX_COUNT &&
            XInputGetState(slot, &x) == ERROR_SUCCESS)
        {
            g_slot = slot;
            return 0;
        }
        Sleep(20);
    }
    *reason = "XInput meldet das virtuelle Pad nicht (kein Slot)";
    return -1;
}

static void pad_close(void)
{
    if (g_client != NULL && g_target != NULL)
    {
        vigem_target_remove(g_client, g_target);
        vigem_target_free(g_target);
        g_target = NULL;
    }
    if (g_client != NULL)
    {
        vigem_disconnect(g_client);
        vigem_free(g_client);
        g_client = NULL;
    }
}

/* ---- config path: settings.ini in a temp dir -> runtime ------------------------------------- */

static WCHAR g_tmp_dir[MAX_PATH];

static int tmp_dir_create(void)
{
    WCHAR base[MAX_PATH];

    if (GetTempPathW(_countof(base), base) == 0)
    {
        return -1;
    }
    swprintf_s(g_tmp_dir, _countof(g_tmp_dir), L"%sstadia-vigem-e2e-%lu", base, GetCurrentProcessId());
    if (!CreateDirectoryW(g_tmp_dir, NULL) && GetLastError() != ERROR_ALREADY_EXISTS)
    {
        return -1;
    }
    return SetEnvironmentVariableW(CONFIG_STORE_DIR_ENV, g_tmp_dir) ? 0 : -1;
}

static void tmp_dir_remove(void)
{
    WCHAR f[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE h;

    if (g_tmp_dir[0] == 0)
    {
        return;
    }
    swprintf_s(f, _countof(f), L"%s\\*", g_tmp_dir);
    h = FindFirstFileW(f, &fd);
    if (h != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                swprintf_s(f, _countof(f), L"%s\\%s", g_tmp_dir, fd.cFileName);
                DeleteFileW(f);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(g_tmp_dir);
}

/* Saves cfg through config_store, loads it again and activates the loaded copy in the runtime. */
static int apply_via_store(const struct app_config *cfg)
{
    struct app_config loaded;
    WCHAR warn[128];
    int rc;

    if (config_store_save(cfg) != 0)
    {
        return -1;
    }
    memset(&loaded, 0, sizeof(loaded));
    if (config_store_load(&loaded, warn, _countof(warn)) != 0 || warn[0] != 0)
    {
        config_free(&loaded);
        return -1;
    }
    rc = rt_apply_config(&loaded);
    config_free(&loaded);
    return rc;
}

/* ---- run and analysis -------------------------------------------------------------------------- */

static struct stadia_state input_with(DWORD buttons)
{
    struct stadia_state s;

    memset(&s, 0, sizeof(s));
    s.buttons = buttons;
    s.left_stick_x = s.left_stick_y = s.right_stick_x = s.right_stick_y = 128;
    return s;
}

static void apply_step(struct pad_state *s, const struct macro_step *st)
{
    WORD bmask;

    if (st->end)
    {
        memset(s, 0, sizeof(*s));
        return;
    }
    bmask = me_channel_buttons(st->set_mask);
    s->buttons = (WORD)((s->buttons & ~bmask) | (st->v.buttons & bmask));
    if (st->set_mask & CH_LT) s->lt = st->v.lt;
    if (st->set_mask & CH_RT) s->rt = st->v.rt;
    if (st->set_mask & CH_LX) s->lx = st->v.lx;
    if (st->set_mask & CH_LY) s->ly = st->v.ly;
    if (st->set_mask & CH_RX) s->rx = st->v.rx;
    if (st->set_mask & CH_RY) s->ry = st->v.ry;
}

/* Builds the list of observable state changes of a macro (steps that change nothing are merged). */
static int build_expected(const struct macro *m, struct expected_change *out)
{
    struct pad_state cur;
    INT64 cum = 0;
    INT64 jsum = 0;
    int n = 0;

    memset(&cur, 0, sizeof(cur));
    for (int i = 0; i < m->step_count && n < MAX_EXPECTED; i++)
    {
        struct pad_state next = cur;
        DWORD d = m->steps[i].delay_ms;
        DWORD j = m->jitter_ms;

        if (j > ME_JITTER_MAX_MS) j = ME_JITTER_MAX_MS;
        if (j > d / 4) j = d / 4;
        cum += (INT64)d * 1000;
        jsum += (INT64)j * 1000;
        apply_step(&next, &m->steps[i]);
        if (!pad_equal(&next, &cur))
        {
            out[n].nominal_us = cum;
            out[n].jitter_sum_us = jsum;
            out[n].s = next;
            if (g_inject_value)
            {
                out[n].s.lx = (SHORT)(out[n].s.lx + 5000);
            }
            n++;
            jsum = 0;
            cur = next;
        }
    }
    return n;
}

static BOOL state_matches(const struct pad_state *got, const struct pad_state *want)
{
    return got->buttons == want->buttons && got->lt == want->lt && got->rt == want->rt &&
           abs(got->lx - want->lx) <= 1 && abs(got->ly - want->ly) <= 1 && abs(got->rx - want->rx) <= 1 &&
           abs(got->ry - want->ry) <= 1;
}

static int cmp_i64(const void *a, const void *b)
{
    INT64 x = *(const INT64 *)a;
    INT64 y = *(const INT64 *)b;

    return x < y ? -1 : (x > y);
}

struct tpl_stats
{
    INT64 *abs_err; /* jitter 0: |observed - nominal| of every step change of every run */
    int n_err;
    int cap;
    int value_bad;
    int count_bad;
    int leak_bad;     /* X (trigger) visible during the macro */
    int final_bad;    /* pad not neutral afterwards */
    int jitter_bad;   /* interval outside j_eff + 2 ms */
    int jitter_varied;/* intervals that differ from nominal by >= 1 ms */
    INT64 worst_us;
};

static void run_once(const struct expected_change *exp, int n_exp, INT64 total_us,
                     BOOL jitter_mode, struct tpl_stats *st, FILE *csv, int run_no)
{
    void *ctx = &g_slot;
    struct stadia_state press = input_with(TRIGGER_BUTTON);
    struct stadia_state idle = input_with(0);
    INT64 t0;
    LONG n;
    INT64 prev_obs;
    INT64 prev_nom = 0;

    InterlockedExchange(&g_event_count, 0);
    t0 = t_now_us();
    rt_on_input(ctx, &press);
    rt_on_input(ctx, &idle); /* releasing does not abort a once macro */
    Sleep((DWORD)(total_us / 1000) + 600);
    n = g_event_count;

    if (n != n_exp)
    {
        st->count_bad++;
    }
    prev_obs = t0;
    for (LONG i = 0; i < n; i++)
    {
        const struct xin_event *e = &g_events[i];

        if (e->s.buttons & XUSB_GAMEPAD_X)
        {
            st->leak_bad++;
        }
        if (csv != NULL)
        {
            fprintf(csv, "%d,%ld,%s,%lld,%u,%u,%u,%d,%d\n", run_no, i, jitter_mode ? "jitter" : "exact",
                    e->t_us - t0, e->s.buttons, e->s.lt, e->s.rt, e->s.lx, e->s.ly);
        }
        if (i < n_exp)
        {
            INT64 obs = e->t_us - t0;

            if (!state_matches(&e->s, &exp[i].s))
            {
                st->value_bad++;
            }
            if (!jitter_mode)
            {
                INT64 err = obs - exp[i].nominal_us;

                if (err < 0) err = -err;
                if (st->n_err < st->cap)
                {
                    st->abs_err[st->n_err++] = err;
                }
                if (err > st->worst_us) st->worst_us = err;
            }
            else
            {
                INT64 d = (e->t_us - prev_obs) - (exp[i].nominal_us - prev_nom);

                if (d < 0) d = -d;
                if (d > exp[i].jitter_sum_us + LIMIT_JITTER_EXTRA_US)
                {
                    st->jitter_bad++;
                }
                if (d >= 1000)
                {
                    st->jitter_varied++;
                }
            }
            prev_obs = e->t_us;
            prev_nom = exp[i].nominal_us;
        }
    }
    if (n > 0 && !(g_events[n - 1].s.buttons == 0 && g_events[n - 1].s.lt == 0 && g_events[n - 1].s.rt == 0 &&
                   g_events[n - 1].s.lx == 0 && g_events[n - 1].s.ly == 0))
    {
        st->final_bad++;
    }
    Sleep(150); /* re-arm: the idle input above was already fed, the next press is a new edge */
}

static void test_template(int index, int runs, int jitter_runs, FILE *csv)
{
    struct macro tpl;
    struct macro m;
    struct app_config cfg;
    struct expected_change exp[MAX_EXPECTED];
    struct tpl_stats st;
    INT64 total_us;
    int n_exp;
    INT64 p95 = 0;
    INT64 mx = 0;
    char name[96];

    if (macro_templates_get(index, &tpl) != 0)
    {
        CHECK(!"macro_templates_get");
        return;
    }
    WideCharToMultiByte(CP_ACP, 0, tpl.template_id, -1, name, sizeof(name), NULL, NULL);
    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    cfg.macro_count = 1;
    cfg.macros = &m;

    /* --- jitter 0 ------------------------------------------------------------------------- */
    m = tpl;
    m.enabled = TRUE;
    m.trigger = TRIGGER_BUTTON;
    m.jitter_ms = 0;
    CHECK_EQ(apply_via_store(&cfg), 0);
    n_exp = build_expected(&m, exp);
    total_us = exp[n_exp - 1].nominal_us;
    memset(&st, 0, sizeof(st));
    st.cap = runs * n_exp;
    st.abs_err = (INT64 *)calloc((size_t)st.cap, sizeof(INT64));
    CHECK(st.abs_err != NULL);
    if (st.abs_err == NULL)
    {
        free(tpl.steps);
        return;
    }
    for (int r = 0; r < runs; r++)
    {
        run_once(exp, n_exp, total_us, FALSE, &st, csv, r);
    }
    qsort(st.abs_err, (size_t)st.n_err, sizeof(INT64), cmp_i64);
    if (st.n_err > 0)
    {
        p95 = st.abs_err[(st.n_err * 95 + 99) / 100 - 1];
        mx = st.abs_err[st.n_err - 1];
    }
    printf("%-20s jitter 0: %d runs, %d changes, p95 %.2f ms, max %.2f ms (limit %d / %d ms); total %lld ms\n", name,
           runs, st.n_err, p95 / 1000.0, mx / 1000.0, LIMIT_P95_US / 1000, LIMIT_MAX_US / 1000, total_us / 1000);
    CHECK_EQ(st.count_bad, 0);
    CHECK_EQ(st.value_bad, 0);
    CHECK_EQ(st.leak_bad, 0);
    CHECK_EQ(st.final_bad, 0);
    CHECK(p95 <= LIMIT_P95_US);
    CHECK(mx <= LIMIT_MAX_US);
    free(st.abs_err);

    /* --- jitter 2 ms (template default) ----------------------------------------------------- */
    m = tpl;
    m.enabled = TRUE;
    m.trigger = TRIGGER_BUTTON;
    m.jitter_ms = 2;
    CHECK_EQ(apply_via_store(&cfg), 0);
    n_exp = build_expected(&m, exp);
    memset(&st, 0, sizeof(st));
    for (int r = 0; r < jitter_runs; r++)
    {
        run_once(exp, n_exp, total_us + 20000, TRUE, &st, csv, 1000 + r);
    }
    printf("%-20s jitter 2: %d runs, intervals outside j_eff+2 ms: %d, intervals varied >= 1 ms: %d\n", name,
           jitter_runs, st.jitter_bad, st.jitter_varied);
    CHECK_EQ(st.count_bad, 0);
    CHECK_EQ(st.value_bad, 0);
    CHECK_EQ(st.leak_bad, 0);
    CHECK_EQ(st.final_bad, 0);
    CHECK_EQ(st.jitter_bad, 0);
    CHECK(jitter_runs == 0 || st.jitter_varied > 0); /* the randomizer is really active */

    free(tpl.steps);
}

/* Without a macro the trigger passes through to XInput: proves the read-back path itself works. */
static void test_passthrough_control(void)
{
    struct app_config cfg;
    struct stadia_state press = input_with(TRIGGER_BUTTON);
    struct stadia_state idle = input_with(0);
    BOOL seen = FALSE;
    INT64 end;

    memset(&cfg, 0, sizeof(cfg));
    cfg.version = 1;
    CHECK_EQ(apply_via_store(&cfg), 0);
    InterlockedExchange(&g_event_count, 0);
    rt_on_input(&g_slot, &press);
    end = t_now_us() + 500000;
    while (t_now_us() < end && !seen)
    {
        for (LONG i = 0; i < g_event_count; i++)
        {
            if (g_events[i].s.buttons & XUSB_GAMEPAD_X)
            {
                seen = TRUE;
            }
        }
        Sleep(1);
    }
    CHECK(seen);
    rt_on_input(&g_slot, &idle);
    Sleep(150);
}

/* ---- main ------------------------------------------------------------------------------------- */

int main(int argc, char **argv)
{
    int runs = 20;
    int jitter_runs = 5;
    BOOL force = FALSE;
    FILE *csv = NULL;
    const char *reason = "";
    int rc;

    for (int i = 1; i < argc; i++)
    {
        if (strncmp(argv[i], "--runs=", 7) == 0) runs = atoi(argv[i] + 7);
        else if (strncmp(argv[i], "--jitter-runs=", 14) == 0) jitter_runs = atoi(argv[i] + 14);
        else if (strncmp(argv[i], "--csv=", 6) == 0) fopen_s(&csv, argv[i] + 6, "w");
        else if (strcmp(argv[i], "--force") == 0) force = TRUE;
        else if (strcmp(argv[i], "--inject=lag") == 0) g_inject_lag = 1;
        else if (strcmp(argv[i], "--inject=value") == 0) g_inject_value = 1;
        else
        {
            printf("macro_e2e: unbekanntes Argument %s\n", argv[i]);
            return 2;
        }
    }
    if (runs < 1) runs = 1;
    if (jitter_runs < 0) jitter_runs = 0;

    if (process_running(L"RocketLeague.exe"))
    {
        return skip("RocketLeague.exe laeuft (der Test wuerde das Spiel stoeren)");
    }
    if (!force && fullscreen_foreground())
    {
        return skip("Vollbildfenster im Vordergrund (vermutlich ein Spiel); mit --force trotzdem laufen lassen");
    }
    if (tmp_dir_create() != 0)
    {
        return skip("temporaeres Konfigurationsverzeichnis nicht anlegbar");
    }
    if (pad_open(&reason) != 0)
    {
        pad_close();
        tmp_dir_remove();
        return skip(reason);
    }

    printf("macro_e2e: virtuelles X360-Pad auf XInput-Slot %lu%s%s\n", g_slot, g_inject_lag ? ", inject=lag" : "",
           g_inject_value ? ", inject=value" : "");
    if (csv != NULL)
    {
        fprintf(csv, "run,event,mode,t_us,buttons,lt,rt,lx,ly\n");
    }

    rc = rt_init(publish, keys_ignore);
    CHECK_EQ(rc, 0);
    rt_device_add(&g_slot);
    reader_start();
    Sleep(100);

    test_passthrough_control();
    for (int i = 0; i < macro_templates_count(); i++)
    {
        test_template(i, runs, jitter_runs, csv);
    }

    reader_stop();
    rt_device_remove(&g_slot);
    rt_shutdown();
    pad_close();
    tmp_dir_remove();
    if (csv != NULL)
    {
        fclose(csv);
    }

    printf("E2E: %d passed, %d failed, %d skipped\n", tt_checks - tt_failures, tt_failures, g_skipped);
    return tt_finish("macro_e2e");
}
