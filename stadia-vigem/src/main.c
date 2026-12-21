/*
 * main.c -- Program entry point and Stadia device mapping.
 */

#include <stdio.h>
#include <string.h>
#include <tchar.h>
#include <windows.h>
#include <synchapi.h>

#include <ViGEm/Client.h>

#include "tray.h"
#include "config_store.h"
#include "hid.h"
#include "pad.h"
#include "runtime.h"
#include "stadia.h"
#include "ui.h"

#ifndef _DEBUG
#pragma comment(linker, "/SUBSYSTEM:windows /ENTRY:mainCRTStartup")
#endif

#define MAX_ACTIVE_DEVICE_COUNT 4
#define DEVICE_COUNT_TEMPLATE TEXT("%d/4 device(s) connected")

struct active_device
{
    struct hid_device *src_device;
    struct stadia_controller *controller;
    PVIGEM_TARGET tgt_device; /* NULL without ViGEmBus */
};

static int active_device_count = 0;
static struct active_device *active_devices[MAX_ACTIVE_DEVICE_COUNT];
static SRWLOCK active_devices_lock = SRWLOCK_INIT;
static PVIGEM_CLIENT vigem_client;
static BOOL vigem_connected = FALSE;
static BOOL option_no_devices = FALSE;
static BOOL option_settings = FALSE;
static BOOL option_debug_reports = FALSE;

static struct tray_menu tray_menu_device_count;

// future declarations
static void stadia_controller_update_cb(struct stadia_controller *controller, struct stadia_state *state);
static void stadia_controller_stop_cb(struct stadia_controller *controller);
static void CALLBACK x360_notification_cb(PVIGEM_CLIENT client, PVIGEM_TARGET target, UCHAR large_motor,
                                          UCHAR small_motor, UCHAR led_number, LPVOID user_data);
static void settings_cb(struct tray_menu *item);
static void refresh_cb(struct tray_menu *item);
static void quit_cb(struct tray_menu *item);

static const struct tray_menu tray_menu_settings = {.text = TEXT("Einstellungen\u2026"), .cb = settings_cb};
static const struct tray_menu tray_menu_refresh = {.text = TEXT("Refresh"), .cb = refresh_cb};
static const struct tray_menu tray_menu_quit = {.text = TEXT("Quit"), .cb = quit_cb};
static const struct tray_menu tray_menu_separator = {.text = TEXT("-")};
static const struct tray_menu tray_menu_terminator = {.text = NULL};
static struct tray tray =
    {
        .icon = TEXT("APP_ICON"),
        .tip = TEXT("Stadia Controller"),
        .menu = NULL};

static void rebuild_tray_menu()
{
    struct tray_menu *prev_menu = tray.menu;
    
    struct tray_menu *new_menu = (struct tray_menu *)malloc(6 * sizeof(struct tray_menu));
    int index = 0;

    AcquireSRWLockShared(&active_devices_lock);

    LPTSTR old_device_count_text = tray_menu_device_count.text;

    INT tray_text_length = _sctprintf(DEVICE_COUNT_TEMPLATE, active_device_count);
    tray_menu_device_count.text = (LPTSTR)malloc((tray_text_length + 1) * sizeof(TCHAR));
    _stprintf(tray_menu_device_count.text, DEVICE_COUNT_TEMPLATE, active_device_count);

    free(old_device_count_text);

    ReleaseSRWLockShared(&active_devices_lock);

    new_menu[index++] = tray_menu_device_count;
    new_menu[index++] = tray_menu_separator;
    new_menu[index++] = tray_menu_settings;
    new_menu[index++] = tray_menu_refresh;
    new_menu[index++] = tray_menu_quit;
    new_menu[index++] = tray_menu_terminator;

    tray.menu = new_menu;
    free(prev_menu);
}

static BOOL add_device(LPTSTR path)
{
    if (active_device_count == MAX_ACTIVE_DEVICE_COUNT)
    {
        tray_show_notification(NT_TRAY_WARNING, TEXT("Stadia Controller error"),
                               TEXT("Device count limit reached"));
        return FALSE;
    }

    struct hid_device *device = hid_open_device(path, TRUE, FALSE);
    if (device == NULL)
    {
        if (hid_reenable_device(path))
        {
            device = hid_open_device(path, TRUE, FALSE);
            if (device == NULL)
            {
                device = hid_open_device(path, TRUE, TRUE);
            }
        }
        else
        {
            device = hid_open_device(path, TRUE, TRUE);
        }
    }

    if (device == NULL)
    {
        tray_show_notification(NT_TRAY_WARNING, TEXT("Stadia Controller error"),
                               TEXT("Error opening new device"));
        return FALSE;
    }

    struct stadia_controller *controller = stadia_controller_create(device);
    if (controller == NULL)
    {
        tray_show_notification(NT_TRAY_WARNING, TEXT("Stadia Controller error"),
                               TEXT("Error initializing new device"));
        hid_close_device(device);
        hid_free_device(device);
        return FALSE;
    }

    // calloc: tgt_device stays NULL without ViGEmBus (publish_cb checks it)
    struct active_device *active_device = (struct active_device *)calloc(1, sizeof(struct active_device));
    active_device->src_device = device;
    active_device->controller = controller;

    if (vigem_connected)
    {
        active_device->tgt_device = vigem_target_x360_alloc();
        vigem_target_add(vigem_client, active_device->tgt_device);
        vigem_target_x360_register_notification(vigem_client, active_device->tgt_device, x360_notification_cb,
                                                (LPVOID)active_device);
    }

    AcquireSRWLockExclusive(&active_devices_lock);
    rt_device_add(active_device); /* macros and key bindings also work without ViGEmBus */
    active_devices[active_device_count++] = active_device;
    ReleaseSRWLockExclusive(&active_devices_lock);

    rebuild_tray_menu();
    tray_update(&tray);

    if (!vigem_connected)
    {
        tray_show_notification(NT_TRAY_WARNING, TEXT("Stadia Controller error"),
                               TEXT("Device added, but emulation doesn't work due to ViGEmBus problem"));
    }

    return TRUE;
}

static BOOL remove_device(struct stadia_controller *controller)
{
    BOOL removed = FALSE;

    AcquireSRWLockExclusive(&active_devices_lock);

    for (int i = 0; i < active_device_count; i++)
    {
        if (active_devices[i]->controller == controller)
        {
            // No publish for this device after this call; held key combos are released.
            rt_device_remove(active_devices[i]);

            hid_close_device(active_devices[i]->src_device);
            hid_free_device(active_devices[i]->src_device);

            if (vigem_connected)
            {
                vigem_target_x360_unregister_notification(active_devices[i]->tgt_device);
                vigem_target_remove(vigem_client, active_devices[i]->tgt_device);
                vigem_target_free(active_devices[i]->tgt_device);
            }

            free(active_devices[i]);

            if (i < active_device_count - 1)
            {
                memmove(&active_devices[i], &active_devices[i + 1],
                        sizeof(struct active_device *) * (active_device_count - i - 1));
            }

            active_device_count--;
            removed = TRUE;

            break;
        }
    }

    ReleaseSRWLockExclusive(&active_devices_lock);

    return removed;
}

static void refresh_devices()
{
    LPTSTR stadia_hw_path_filters[3] = {STADIA_USB_HW_FILTER, STADIA_BLT_HW_FILTER, NULL};
    struct hid_device_info *device_info = hid_enumerate(stadia_hw_path_filters);
    struct hid_device_info *cur;
    BOOL found = FALSE;

    // remove missing devices: only ask their controllers to stop. stadia_controller_destroy neither
    // blocks nor calls back, so holding the lock is fine, and the lock keeps the pointer valid: the
    // input thread frees a controller only after stadia_controller_stop_cb -> remove_device took
    // the lock exclusively. That teardown runs outside this lock and removes the device.
    AcquireSRWLockShared(&active_devices_lock);

    for (int i = 0; i < active_device_count; i++)
    {
        found = FALSE;
        cur = device_info;

        while (cur != NULL)
        {
            if (_tcscmp(active_devices[i]->src_device->path, cur->path) == 0)
            {
                found = TRUE;
                break;
            }

            cur = cur->next;
        }

        if (!found)
        {
            stadia_controller_destroy(active_devices[i]->controller);
        }
    }

    ReleaseSRWLockShared(&active_devices_lock);

    // add new devices
    cur = device_info;
    while (cur != NULL)
    {
        found = FALSE;
        AcquireSRWLockShared(&active_devices_lock);
        for (int i = 0; i < active_device_count; i++)
        {
            if (_tcscmp(cur->path, active_devices[i]->src_device->path) == 0)
            {
                found = TRUE;
                break;
            }
        }
        ReleaseSRWLockShared(&active_devices_lock);
        if (!found)
        {
            add_device(cur->path);
        }
        cur = cur->next;
    }

    // free hid_device_info list
    while (device_info)
    {
        cur = device_info->next;
        hid_free_device_info(device_info);
        device_info = cur;
    }
}

static void device_change_cb(UINT op, LPTSTR path)
{
    refresh_devices();
}

static void pad_to_xusb(const struct pad_state *pad, XUSB_REPORT *report)
{
    report->wButtons = pad->buttons;
    report->bLeftTrigger = pad->lt;
    report->bRightTrigger = pad->rt;
    report->sThumbLX = pad->lx;
    report->sThumbLY = pad->ly;
    report->sThumbRX = pad->rx;
    report->sThumbRY = pad->ry;
}

/*
 * Runtime publish callback (input thread, timer thread or UI thread, slot lock held): sends the
 * composed pad state of one device to its virtual X360 pad. Takes no lock of its own.
 */
static void publish_cb(void *ctx, const struct pad_state *pad)
{
    struct active_device *active_device = (struct active_device *)ctx;
    XUSB_REPORT report;

    if (!vigem_connected || active_device->tgt_device == NULL)
    {
        return;
    }
    XUSB_REPORT_INIT(&report);
    pad_to_xusb(pad, &report);
    vigem_target_x360_update(vigem_client, active_device->tgt_device, report);
}

static void stadia_controller_update_cb(struct stadia_controller *controller, struct stadia_state *state)
{
    // The shared lock is held until the runtime has published, so remove_device cannot free the
    // device in between (lock order: active_devices_lock, then the runtime's locks).
    AcquireSRWLockShared(&active_devices_lock);
    for (int i = 0; i < active_device_count; i++)
    {
        if (active_devices[i]->controller == controller)
        {
            rt_on_input(active_devices[i], state);
            break;
        }
    }
    ReleaseSRWLockShared(&active_devices_lock);
}

static void stadia_controller_stop_cb(struct stadia_controller *controller)
{
    LPTSTR ntf_text;
    if (remove_device(controller))
    {
        rebuild_tray_menu();
        tray_update(&tray);
    }
}

static void CALLBACK x360_notification_cb(PVIGEM_CLIENT client, PVIGEM_TARGET target, UCHAR large_motor,
                                          UCHAR small_motor, UCHAR led_number, LPVOID user_data)
{
    struct active_device *active_device = (struct active_device *)user_data;
    stadia_controller_set_vibration(active_device->controller, small_motor, large_motor);
}

static void settings_cb(struct tray_menu *item)
{
    (void)item;
    ui_settings_show();
}

static void refresh_cb(struct tray_menu *item)
{
    (void)item;
    fflush(stdout);
    refresh_devices();
}

static void quit_cb(struct tray_menu *item)
{
    (void)item;
    fflush(stdout);
    tray_exit();
}

/*
 * --debug-reports: prints bytes 1-3 of an input report in hex whenever they change.
 * Called from the input thread of each controller.
 */
static void debug_report_cb(struct stadia_controller *controller, const BYTE *report, size_t length)
{
    static BYTE previous[3] = {0xFF, 0xFF, 0xFF};

    (void)controller;

    if (length < 4 || memcmp(previous, report + 1, sizeof(previous)) == 0)
    {
        return;
    }

    memcpy(previous, report + 1, sizeof(previous));
    printf("report: %02X %02X %02X (length %u)\n", report[1], report[2], report[3], (unsigned)length);
    fflush(stdout);
}

/* Loads settings.ini (or defaults) and activates it; problems are shown as a tray warning. */
static void load_settings(void)
{
    struct app_config config;
    WCHAR warn[200] = L"";

    if (config_store_load(&config, warn, _countof(warn)) != 0)
    {
        tray_show_notification(NT_TRAY_ERROR, TEXT("Stadia-ViGEm Einstellungen"),
                               TEXT("Die Einstellungen konnten nicht geladen werden (kein Speicher)."));
        return;
    }
    if (rt_apply_config(&config) != 0)
    {
        wcscpy_s(warn, _countof(warn), L"Die Einstellungen konnten nicht aktiviert werden (kein Speicher).");
    }
    config_free(&config);
    if (warn[0] != L'\0')
    {
        tray_show_notification(NT_TRAY_WARNING, TEXT("Stadia-ViGEm Einstellungen"), warn);
    }
}

static void parse_arguments(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--settings") == 0)
        {
            option_settings = TRUE;
        }
        else if (strcmp(argv[i], "--no-devices") == 0)
        {
            option_no_devices = TRUE;
        }
        else if (strcmp(argv[i], "--debug-reports") == 0)
        {
            option_debug_reports = TRUE;
        }
    }
}

INT main(int argc, char **argv)
{
    parse_arguments(argc, argv);

    if (option_debug_reports)
    {
        // The program is a GUI application, so a console has to be created explicitly.
        if (AllocConsole())
        {
            FILE *console;
            freopen_s(&console, "CONOUT$", "w", stdout);
        }
        stadia_raw_report_callback = debug_report_cb;
    }

    rebuild_tray_menu();
    if (tray_init(&tray) < 0)
    {
        printf("Failed to create tray\n");
        return 1;
    }
    vigem_client = vigem_alloc();
    VIGEM_ERROR vigem_res = vigem_connect(vigem_client);
    if (vigem_res == VIGEM_ERROR_BUS_NOT_FOUND)
    {
        tray_show_notification(NT_TRAY_ERROR, TEXT("Stadia Controller error"),
                               TEXT("ViGEmBus not installed"));
    }
    else if (vigem_res == VIGEM_ERROR_BUS_VERSION_MISMATCH)
    {
        tray_show_notification(NT_TRAY_ERROR, TEXT("Stadia Controller error"),
                               TEXT("ViGEmBus incompatible version"));
    }
    else if (vigem_res != VIGEM_ERROR_NONE)
    {
        tray_show_notification(NT_TRAY_ERROR, TEXT("Stadia Controller error"),
                               TEXT("Error connecting to ViGEmBus"));
    }
    else
    {
        vigem_connected = TRUE;
    }

    if (rt_init(publish_cb, keys_send) != 0)
    {
        tray_show_notification(NT_TRAY_ERROR, TEXT("Stadia-ViGEm"),
                               TEXT("Der Makro-Zeitgeber konnte nicht gestartet werden."));
    }
    load_settings();

    stadia_update_callback = stadia_controller_update_cb;
    stadia_destroy_callback = stadia_controller_stop_cb;

    if (!option_no_devices)
    {
        refresh_devices();
        tray_register_device_notification(hid_get_class(), device_change_cb);
    }

    if (option_settings)
    {
        ui_settings_show();
    }

    while (tray_loop(TRUE) == 0)
    {
        ;
    }

    AcquireSRWLockExclusive(&active_devices_lock);
    for (INT i = 0; i < active_device_count; i++)
    {
        rt_device_remove(active_devices[i]); // releases held key combos
        hid_close_device(active_devices[i]->src_device);
        hid_free_device(active_devices[i]->src_device);
        if (vigem_connected)
        {
            vigem_target_x360_unregister_notification(active_devices[i]->tgt_device);
            vigem_target_remove(vigem_client, active_devices[i]->tgt_device);
            vigem_target_free(active_devices[i]->tgt_device);
        }
        free(active_devices[i]);
    }
    active_device_count = 0;
    ReleaseSRWLockExclusive(&active_devices_lock);
    rt_shutdown();
    if (vigem_connected)
    {
        vigem_disconnect(vigem_client);
    }
    vigem_free(vigem_client);
    free(tray.menu);
    return 0;
}
