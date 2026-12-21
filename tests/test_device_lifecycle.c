/*
 * test_device_lifecycle.c -- Controller lifecycle in main.c and libstadia without hardware (SV-MAKRO-9).
 *
 * main.c is compiled in unchanged (its main renamed) together with the real libstadia. Only the
 * boundaries are fakes: the HID layer uses overlapped named-pipe I/O with the read/write logic of
 * libstadia/src/hid.c (closing the device end of the pipe = pulling the cable); ViGEm, tray, UI,
 * settings and the macro runtime are counters.
 *
 * Covered:
 * - F1: refresh_devices removes a controller that left the enumeration (self-deadlock before).
 * - F2: when the destroy callback hands the device back, both I/O threads are finished and no
 *   read or write is still in flight; the device is never used after it was closed.
 * - Unplug racing refresh_devices: exactly one teardown per controller.
 * - A stop request that arrives between two reads still ends the input thread.
 * A watchdog ends the process when a step hangs, so a deadlock shows up as a failure.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "tinytest.h"

/* The code under test. Its own warnings are already reported by the stadia-vigem build. */
#define main stadia_vigem_main
#pragma warning(push)
#pragma warning(disable : 4100 4101 4201 4996)
#include "../stadia-vigem/src/main.c"
#pragma warning(pop)
#undef main
/* main.c asks for the GUI subsystem; the later directive wins, so the test stays a console program. */
#pragma comment(linker, "/SUBSYSTEM:CONSOLE")

#define PORTS 2
#define STEP_MS 5000
#define WATCHDOG_MS 90000
#define STRESS_CYCLES 25
#define LIVE_MAX 16

/* ---- Fake HID devices ------------------------------------------------------------------- */

struct fake_dev
{
    struct hid_device hid; /* first member: main.c and libstadia only see this part */
    SRWLOCK server_lock;
    HANDLE server; /* device end of the pipe, NULL once the cable is pulled */
    volatile LONG closed;
    BYTE in[64];
    BYTE out[64];
    BYTE feature[8];
};

struct port
{
    WCHAR path[96];
    volatile LONG present;        /* listed by hid_enumerate */
    struct fake_dev *volatile dev; /* device opened last on this port; never freed (late use is detected) */
};

static struct port g_ports[PORTS];
static volatile LONG g_pipe_serial = 0;

static volatile LONG g_opened, g_closed, g_freed;
static volatile LONG g_use_after_close; /* read or write on a device that was closed */
static volatile LONG g_close_with_io;   /* device closed while a read or write was still in flight */
static volatile LONG g_rt_added, g_rt_removed, g_rt_inputs;
static volatile LONG g_targets_alloc, g_targets_removed, g_targets_freed;
static volatile LONG g_callbacks, g_callbacks_done;
static volatile LONG g_threads_alive_at_callback; /* an I/O thread still ran when the device was handed back */
static volatile LONG g_unknown_destroy;           /* destroy callback for a controller that is not live */

/* Holds the input thread before it starts a new read (scenario "stop between two reads"). */
static volatile LONG g_gate_armed = 0;
static HANDLE g_gate_reached;
static HANDLE g_gate_open;

static const char *volatile g_phase = "setup";

static void close_server(struct fake_dev *d)
{
    AcquireSRWLockExclusive(&d->server_lock);
    if (d->server != NULL)
    {
        CloseHandle(d->server);
        d->server = NULL;
    }
    ReleaseSRWLockExclusive(&d->server_lock);
}

GUID hid_get_class()
{
    GUID g;
    memset(&g, 0, sizeof(g));
    return g;
}

struct hid_device_info *hid_enumerate(const LPTSTR *path_filters)
{
    struct hid_device_info *head = NULL;

    (void)path_filters;
    for (int i = PORTS - 1; i >= 0; i--)
    {
        if (g_ports[i].present)
        {
            struct hid_device_info *info = (struct hid_device_info *)calloc(1, sizeof(*info));
            info->path = _wcsdup(g_ports[i].path);
            info->next = head;
            head = info;
        }
    }
    return head;
}

void hid_free_device_info(struct hid_device_info *device_info)
{
    free(device_info->description);
    free(device_info->path);
    free(device_info);
}

BOOL hid_reenable_device(LPTSTR path)
{
    (void)path;
    return FALSE;
}

/* The fake controller takes no output reports: fill the pipe towards it, so every later write
   stays in flight until it is cancelled. */
static void fill_towards_device(HANDLE client)
{
    static const BYTE chunk[512] = {0};
    OVERLAPPED ol;
    DWORD n;

    memset(&ol, 0, sizeof(ol));
    ol.hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
    for (int i = 0; i < 4096; i++)
    {
        ResetEvent(ol.hEvent);
        if (!WriteFile(client, chunk, sizeof(chunk), &n, &ol) && GetLastError() != ERROR_IO_PENDING)
        {
            break;
        }
        if (WaitForSingleObject(ol.hEvent, 0) != WAIT_OBJECT_0)
        {
            CancelIoEx(client, &ol); /* the pipe is full */
            GetOverlappedResult(client, &ol, &n, TRUE);
            break;
        }
        GetOverlappedResult(client, &ol, &n, TRUE);
    }
    CloseHandle(ol.hEvent);
}

struct hid_device *hid_open_device(LPTSTR path, BOOL access_rw, BOOL shared)
{
    WCHAR name[96];
    struct fake_dev *d;
    int port = -1;

    (void)access_rw;
    (void)shared;
    for (int i = 0; i < PORTS; i++)
    {
        if (wcscmp(path, g_ports[i].path) == 0)
        {
            port = i;
        }
    }
    if (port < 0)
    {
        return NULL;
    }

    swprintf_s(name, _countof(name), L"\\\\.\\pipe\\stadia-vigem-test-%lu-%ld", GetCurrentProcessId(),
               InterlockedIncrement(&g_pipe_serial));
    d = (struct fake_dev *)calloc(1, sizeof(*d));
    InitializeSRWLock(&d->server_lock);
    d->server = CreateNamedPipeW(name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                 PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 0, 0, 0, NULL);
    d->hid.handle = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (d->server == INVALID_HANDLE_VALUE || d->hid.handle == INVALID_HANDLE_VALUE)
    {
        printf("FAIL %s: fake device pipe could not be created (error %lu)\n", g_phase, GetLastError());
        fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 102);
    }

    d->hid.path = _wcsdup(path);
    d->hid.input_report_size = STADIA_REPORT_MIN_LENGTH;
    d->hid.output_report_size = 5;
    d->hid.feature_report_size = sizeof(d->feature);
    d->hid.input_buffer = d->in;
    d->hid.output_buffer = d->out;
    d->hid.feature_buffer = d->feature;
    d->hid.input_ol.hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
    d->hid.output_ol.hEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
    fill_towards_device(d->hid.handle);

    g_ports[port].dev = d;
    InterlockedIncrement(&g_opened);
    return &d->hid;
}

/* Same logic as hid.c: one overlapped read at a time; on timeout the read stays in flight. */
INT hid_get_input_report(struct hid_device *device, DWORD timeout)
{
    struct fake_dev *d = (struct fake_dev *)device;
    DWORD bytes_read = 0;
    HANDLE ev = device->input_ol.hEvent;

    if (d->closed)
    {
        InterlockedIncrement(&g_use_after_close);
        return -1;
    }

    if (!device->read_pending && InterlockedCompareExchange(&g_gate_armed, 0, 1) == 1)
    {
        SetEvent(g_gate_reached);
        WaitForSingleObject(g_gate_open, INFINITE);
    }

    if (!device->read_pending)
    {
        device->read_pending = TRUE;
        memset(device->input_buffer, 0, device->input_report_size);
        ResetEvent(ev);
        if (!ReadFile(device->handle, device->input_buffer, device->input_report_size, &bytes_read,
                      &device->input_ol))
        {
            if (GetLastError() != ERROR_IO_PENDING)
            {
                CancelIo(device->handle);
                device->read_pending = FALSE;
                return -1;
            }
        }
    }

    if (WaitForSingleObject(ev, timeout) != WAIT_OBJECT_0)
    {
        return 0;
    }

    device->read_pending = FALSE;
    if (GetOverlappedResult(device->handle, &device->input_ol, &bytes_read, TRUE))
    {
        return (INT)bytes_read;
    }
    return -1;
}

/* Same logic as hid.c: one overlapped write at a time; on timeout the write stays in flight. */
INT hid_send_output_report(struct hid_device *device, const void *data, size_t length, DWORD timeout)
{
    struct fake_dev *d = (struct fake_dev *)device;
    DWORD written = 0;
    HANDLE ev = device->output_ol.hEvent;

    if (d->closed)
    {
        InterlockedIncrement(&g_use_after_close);
        return -1;
    }

    if (!device->write_pending)
    {
        device->write_pending = TRUE;
        memset(device->output_buffer, 0, device->output_report_size);
        memmove(device->output_buffer, data, length > device->output_report_size ? device->output_report_size : length);
        ResetEvent(ev);
        if (!WriteFile(device->handle, device->output_buffer, device->output_report_size, &written,
                       &device->output_ol))
        {
            if (GetLastError() != ERROR_IO_PENDING)
            {
                CancelIo(device->handle);
                device->write_pending = FALSE;
                return -1;
            }
        }
    }

    if (WaitForSingleObject(ev, timeout) != WAIT_OBJECT_0)
    {
        return 0;
    }

    device->write_pending = FALSE;
    if (GetOverlappedResult(device->handle, &device->output_ol, &written, TRUE))
    {
        return (INT)written;
    }
    return -1;
}

void hid_close_device(struct hid_device *device)
{
    struct fake_dev *d = (struct fake_dev *)device;

    /* A read or write that was issued, not collected and not completed: the kernel would still
       write into the OVERLAPPED (and buffer) of the freed device. Internal alone is not enough,
       a ReadFile or WriteFile that fails at once leaves it at STATUS_PENDING. */
    if ((device->read_pending && !HasOverlappedIoCompleted(&device->input_ol)) ||
        (device->write_pending && !HasOverlappedIoCompleted(&device->output_ol)))
    {
        InterlockedIncrement(&g_close_with_io);
    }
    InterlockedExchange(&d->closed, 1);
    InterlockedIncrement(&g_closed);

    CancelIoEx(device->handle, NULL);
    CloseHandle(device->input_ol.hEvent);
    CloseHandle(device->output_ol.hEvent);
    CloseHandle(device->handle);
    close_server(d);
}

void hid_free_device(struct hid_device *device)
{
    /* The memory is kept, so a late access is counted instead of crashing the test. */
    InterlockedIncrement(&g_freed);
    free(device->path);
    device->path = NULL;
}

/* ---- Fake ViGEm, tray, UI, settings and runtime ------------------------------------------ */

struct fake_target
{
    volatile LONG removed;
    volatile LONG freed;
};

static struct fake_target g_fake_client;

PVIGEM_CLIENT vigem_alloc(void)
{
    return (PVIGEM_CLIENT)&g_fake_client;
}

void vigem_free(PVIGEM_CLIENT vigem)
{
    (void)vigem;
}

VIGEM_ERROR vigem_connect(PVIGEM_CLIENT vigem)
{
    (void)vigem;
    return VIGEM_ERROR_NONE;
}

void vigem_disconnect(PVIGEM_CLIENT vigem)
{
    (void)vigem;
}

PVIGEM_TARGET vigem_target_x360_alloc(void)
{
    InterlockedIncrement(&g_targets_alloc);
    return (PVIGEM_TARGET)calloc(1, sizeof(struct fake_target));
}

void vigem_target_free(PVIGEM_TARGET target)
{
    InterlockedIncrement(&g_targets_freed);
    InterlockedExchange(&((struct fake_target *)target)->freed, 1);
}

VIGEM_ERROR vigem_target_add(PVIGEM_CLIENT vigem, PVIGEM_TARGET target)
{
    (void)vigem;
    (void)target;
    return VIGEM_ERROR_NONE;
}

VIGEM_ERROR vigem_target_remove(PVIGEM_CLIENT vigem, PVIGEM_TARGET target)
{
    (void)vigem;
    InterlockedIncrement(&g_targets_removed);
    InterlockedExchange(&((struct fake_target *)target)->removed, 1);
    return VIGEM_ERROR_NONE;
}

VIGEM_ERROR vigem_target_x360_register_notification(PVIGEM_CLIENT vigem, PVIGEM_TARGET target,
                                                    PFN_VIGEM_X360_NOTIFICATION notification, LPVOID userData)
{
    (void)vigem;
    (void)target;
    (void)notification;
    (void)userData;
    return VIGEM_ERROR_NONE;
}

void vigem_target_x360_unregister_notification(PVIGEM_TARGET target)
{
    (void)target;
}

VIGEM_ERROR vigem_target_x360_update(PVIGEM_CLIENT vigem, PVIGEM_TARGET target, XUSB_REPORT report)
{
    (void)vigem;
    (void)target;
    (void)report;
    return VIGEM_ERROR_NONE;
}

int tray_init(struct tray *t)
{
    (void)t;
    return 0;
}

int tray_loop(BOOLEAN blocking)
{
    (void)blocking;
    return -1;
}

void tray_update(struct tray *t)
{
    (void)t;
}

void tray_exit()
{
}

void tray_register_device_notification(GUID filter, void (*cb)(UINT, LPTSTR))
{
    (void)filter;
    (void)cb;
}

void tray_show_notification(UINT type, LPTSTR title, LPTSTR text)
{
    (void)type;
    (void)title;
    (void)text;
}

BOOL ui_settings_show(void)
{
    return TRUE;
}

int config_store_load(struct app_config *out, WCHAR *warn, size_t n)
{
    (void)warn;
    (void)n;
    memset(out, 0, sizeof(*out));
    return 0;
}

/* Controllers handed to the runtime and not yet reported by the destroy callback. */
static CRITICAL_SECTION g_live_cs;
static struct stadia_controller *g_live[LIVE_MAX];

int rt_init(rt_publish_fn pub, rt_keys_fn keys)
{
    (void)pub;
    (void)keys;
    return 0;
}

void rt_shutdown(void)
{
}

void rt_device_add(void *ctx)
{
    struct stadia_controller *controller = ((struct active_device *)ctx)->controller;

    InterlockedIncrement(&g_rt_added);
    EnterCriticalSection(&g_live_cs);
    for (int i = 0; i < LIVE_MAX; i++)
    {
        if (g_live[i] == NULL)
        {
            g_live[i] = controller;
            break;
        }
    }
    LeaveCriticalSection(&g_live_cs);
}

void rt_device_remove(void *ctx)
{
    (void)ctx;
    InterlockedIncrement(&g_rt_removed);
}

void rt_on_input(void *ctx, const struct stadia_state *s)
{
    (void)ctx;
    (void)s;
    InterlockedIncrement(&g_rt_inputs);
}

int rt_apply_config(const struct app_config *c)
{
    (void)c;
    return 0;
}

void keys_send(const struct me_key_event *ev, int n)
{
    (void)ev;
    (void)n;
}

static BOOL live_remove(struct stadia_controller *controller)
{
    BOOL found = FALSE;

    EnterCriticalSection(&g_live_cs);
    for (int i = 0; i < LIVE_MAX; i++)
    {
        if (g_live[i] == controller)
        {
            g_live[i] = NULL;
            found = TRUE;
            break;
        }
    }
    LeaveCriticalSection(&g_live_cs);
    return found;
}

/* Destroy callback: checks the hand-over, then runs main.c's own callback. */
static void test_destroy_cb(struct stadia_controller *controller)
{
    InterlockedIncrement(&g_callbacks);
    if (!live_remove(controller))
    {
        InterlockedIncrement(&g_unknown_destroy);
    }
    /* The output thread has ended; the input thread is the caller or has ended. */
    if (WaitForSingleObject(controller->output_thread, 0) != WAIT_OBJECT_0)
    {
        InterlockedIncrement(&g_threads_alive_at_callback);
    }
    if (GetThreadId(controller->input_thread) != GetCurrentThreadId() &&
        WaitForSingleObject(controller->input_thread, 0) != WAIT_OBJECT_0)
    {
        InterlockedIncrement(&g_threads_alive_at_callback);
    }
    stadia_controller_stop_cb(controller);
    InterlockedIncrement(&g_callbacks_done);
}

/* ---- Test helpers ------------------------------------------------------------------------ */

static void die(const char *what)
{
    printf("FAIL %s: %s\n", g_phase, what);
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 100); /* threads may hold locks: no clean-up */
}

static DWORD WINAPI watchdog_main(LPVOID unused)
{
    (void)unused;
    Sleep(WATCHDOG_MS);
    die("watchdog: the test did not end in time");
    return 0;
}

/* Stands in for the tray thread: a long-lived thread runs refresh_devices, so the I/O it starts
   (the first vibration report of a new controller) is not cancelled by a thread exit. */
static HANDLE g_tray_request;
static HANDLE g_tray_done;

static DWORD WINAPI tray_main(LPVOID unused)
{
    (void)unused;
    for (;;)
    {
        WaitForSingleObject(g_tray_request, INFINITE);
        refresh_devices();
        SetEvent(g_tray_done);
    }
}

/* Runs refresh_devices on the tray thread, but fails instead of hanging. */
static void refresh(void)
{
    SetEvent(g_tray_request);
    if (WaitForSingleObject(g_tray_done, STEP_MS) != WAIT_OBJECT_0)
    {
        die("refresh_devices does not return (self-deadlock on active_devices_lock, F1)");
    }
}

static int device_count(void)
{
    int n;

    AcquireSRWLockShared(&active_devices_lock);
    n = active_device_count;
    ReleaseSRWLockShared(&active_devices_lock);
    return n;
}

/* Waits until count devices are listed and the destroy callback has returned callbacks times. */
static BOOL wait_devices(int count, LONG callbacks)
{
    for (DWORD waited = 0; waited < STEP_MS; waited++)
    {
        if (device_count() == count && g_callbacks_done == callbacks)
        {
            return TRUE;
        }
        Sleep(1);
    }
    printf("  %s: %d device(s) listed, %ld destroy callback(s) (expected %d, %ld)\n", g_phase, device_count(),
           g_callbacks_done, count, callbacks);
    return FALSE;
}

static BOOL wait_inputs(LONG inputs)
{
    for (DWORD waited = 0; waited < STEP_MS; waited++)
    {
        if (g_rt_inputs >= inputs)
        {
            return TRUE;
        }
        Sleep(1);
    }
    return FALSE;
}

static void plug(int port)
{
    InterlockedExchange(&g_ports[port].present, 1);
}

/* Leaves the enumeration but stays connected (and quiet), e.g. hidden by HidHide. */
static void hide(int port)
{
    InterlockedExchange(&g_ports[port].present, 0);
}

/* Pulls the cable: reads and writes on the device fail from now on. */
static void unplug(int port)
{
    InterlockedExchange(&g_ports[port].present, 0);
    close_server(g_ports[port].dev);
}

/* Sends n neutral input reports from the device side. */
static void feed(int port, int n)
{
    static const BYTE report[STADIA_REPORT_MIN_LENGTH] = {0x03, 0x08, 0x00, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00};
    struct fake_dev *d = g_ports[port].dev;
    OVERLAPPED ol;
    DWORD n_written;

    memset(&ol, 0, sizeof(ol));
    ol.hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
    AcquireSRWLockShared(&d->server_lock);
    for (int i = 0; i < n && d->server != NULL; i++)
    {
        ResetEvent(ol.hEvent);
        if (!WriteFile(d->server, report, sizeof(report), &n_written, &ol) && GetLastError() != ERROR_IO_PENDING)
        {
            break;
        }
        if (WaitForSingleObject(ol.hEvent, 500) != WAIT_OBJECT_0)
        {
            CancelIoEx(d->server, &ol);
        }
        GetOverlappedResult(d->server, &ol, &n_written, TRUE);
    }
    ReleaseSRWLockShared(&d->server_lock);
    CloseHandle(ol.hEvent);
}

static void reset_counters(const char *phase)
{
    g_phase = phase;
    g_opened = g_closed = g_freed = 0;
    g_use_after_close = g_close_with_io = 0;
    g_rt_added = g_rt_removed = g_rt_inputs = 0;
    g_targets_alloc = g_targets_removed = g_targets_freed = 0;
    g_callbacks = g_callbacks_done = 0;
    g_threads_alive_at_callback = g_unknown_destroy = 0;
}

/* Every controller that was added was torn down exactly once and handed back cleanly. */
static void check_torn_down(LONG controllers)
{
    printf("  %s: %ld controller(s), %ld input report(s)\n", g_phase, controllers, g_rt_inputs);
    CHECK_EQ(device_count(), 0);
    CHECK_EQ(g_opened, controllers);
    CHECK_EQ(g_rt_added, controllers);
    CHECK_EQ(g_rt_removed, controllers); /* the macro slot is gone, held key combos released */
    CHECK_EQ(g_callbacks, controllers);
    CHECK_EQ(g_unknown_destroy, 0);
    CHECK_EQ(g_threads_alive_at_callback, 0);
    CHECK_EQ(g_closed, controllers);
    CHECK_EQ(g_freed, controllers);
    CHECK_EQ(g_close_with_io, 0);
    CHECK_EQ(g_use_after_close, 0);
    CHECK_EQ(g_targets_alloc, controllers);
    CHECK_EQ(g_targets_removed, controllers);
    CHECK_EQ(g_targets_freed, controllers);
}

/* ---- Scenarios --------------------------------------------------------------------------- */

/* F1: refresh_devices finds a listed controller missing from the enumeration. */
static void test_refresh_removes_missing_controller(void)
{
    reset_counters("refresh removes missing controller");
    plug(0);
    refresh();
    CHECK_EQ(device_count(), 1);
    feed(0, 3);
    CHECK(wait_inputs(3));

    hide(0);
    refresh();
    refresh(); /* a second request while the first teardown may still run is harmless */
    CHECK(wait_devices(0, 1));
    check_torn_down(1);
}

/* F2: the input thread notices the pulled cable on its own (no refresh). */
static void test_unplug_seen_by_input_thread(void)
{
    struct active_device *ad = NULL;

    reset_counters("unplug seen by input thread");
    plug(0);
    refresh();
    CHECK_EQ(device_count(), 1);

    AcquireSRWLockShared(&active_devices_lock);
    if (active_device_count == 1)
    {
        ad = active_devices[0];
    }
    ReleaseSRWLockShared(&active_devices_lock);
    if (ad != NULL)
    {
        x360_notification_cb(NULL, NULL, 0x40, 0x80, 0, ad); /* rumble: the output thread writes */
    }
    feed(0, 2);
    CHECK(wait_inputs(2));

    unplug(0);
    CHECK(wait_devices(0, 1));
    check_torn_down(1);
}

/* Unplug and refresh_devices race for the same controllers; a second device stays meanwhile. */
static void test_unplug_races_refresh(void)
{
    BOOL ok = TRUE;

    reset_counters("unplug races refresh");
    for (int cycle = 0; cycle < STRESS_CYCLES && ok; cycle++)
    {
        plug(0);
        plug(1);
        refresh();
        ok = device_count() == 2;
        feed(0, 1);
        feed(1, 1);

        unplug(0);
        refresh();
        ok = ok && wait_devices(1, 2 * cycle + 1);

        unplug(1);
        refresh();
        ok = ok && wait_devices(0, 2 * cycle + 2);
        if (!ok)
        {
            printf("  %s: stopped in cycle %d\n", g_phase, cycle);
        }
    }
    CHECK(ok);
    if (ok)
    {
        check_torn_down(2 * STRESS_CYCLES);
    }
}

/* The stop request arrives while no read is in flight; the next read starts on a quiet device. */
static void test_stop_between_two_reads(void)
{
    reset_counters("stop between two reads");
    plug(0);
    refresh();
    CHECK_EQ(device_count(), 1);

    ResetEvent(g_gate_reached);
    ResetEvent(g_gate_open);
    InterlockedExchange(&g_gate_armed, 1);
    feed(0, 1); /* completes the pending read; the next read waits at the gate */
    if (WaitForSingleObject(g_gate_reached, STEP_MS) != WAIT_OBJECT_0)
    {
        die("the input thread did not reach the gate");
    }

    hide(0);
    refresh(); /* nothing to cancel: no read is in flight right now */
    SetEvent(g_gate_open);
    CHECK(wait_devices(0, 1));
    check_torn_down(1);
}

/* Without arguments all scenarios run; "test_device_lifecycle 24" runs scenarios 2 and 4 only. */
static BOOL selected(int argc, char **argv, char scenario)
{
    return argc < 2 || strchr(argv[1], scenario) != NULL;
}

int main(int argc, char **argv)
{
    HANDLE watchdog;
    HANDLE tray_thread;

    InitializeCriticalSection(&g_live_cs);
    g_gate_reached = CreateEvent(NULL, TRUE, FALSE, NULL);
    g_gate_open = CreateEvent(NULL, TRUE, FALSE, NULL);
    for (int i = 0; i < PORTS; i++)
    {
        swprintf_s(g_ports[i].path, _countof(g_ports[i].path),
                   L"\\\\?\\hid#vid_18d1&pid_9400#test&%d#{4d1e55b2-f16f-11cf-88cb-001111000030}", i);
    }
    g_tray_request = CreateEvent(NULL, FALSE, FALSE, NULL);
    g_tray_done = CreateEvent(NULL, FALSE, FALSE, NULL);
    watchdog = CreateThread(NULL, 0, watchdog_main, NULL, 0, NULL);
    tray_thread = CreateThread(NULL, 0, tray_main, NULL, 0, NULL);
    if (watchdog == NULL || tray_thread == NULL)
    {
        die("CreateThread failed");
    }

    /* The part of main() that wires main.c to libstadia, the runtime and ViGEm. */
    vigem_client = vigem_alloc();
    vigem_connected = TRUE;
    rt_init(publish_cb, keys_send);
    stadia_update_callback = stadia_controller_update_cb;
    stadia_destroy_callback = test_destroy_cb;
    rebuild_tray_menu();

    if (selected(argc, argv, '1'))
    {
        test_refresh_removes_missing_controller();
    }
    if (selected(argc, argv, '2'))
    {
        test_unplug_seen_by_input_thread();
    }
    if (selected(argc, argv, '3'))
    {
        test_unplug_races_refresh();
    }
    if (selected(argc, argv, '4'))
    {
        test_stop_between_two_reads();
    }

    return tt_finish("test_device_lifecycle");
}
