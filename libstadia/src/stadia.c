/*
 * stadia.c -- Routines for interacting with a Stadia controller.
 */

#include "stadia.h"

#include "hid.h"

#include <stdio.h>
#include <synchapi.h>
#include <tchar.h>
#include <windows.h>

#pragma comment(lib, "kernel32.lib")

#define STADIA_READ_TIMEOUT 10

/*
 * Stadia controller vibration output report identifier.
 */
#define STADIA_VIBRATION_IDENTIFIER 0x05

static const BYTE init_vibration[5] = {STADIA_VIBRATION_IDENTIFIER, 0x00, 0x00, 0x00, 0x00};

static const DWORD dpad_map[8] =
    {
        STADIA_BUTTON_UP,
        STADIA_BUTTON_UP | STADIA_BUTTON_RIGHT,
        STADIA_BUTTON_RIGHT,
        STADIA_BUTTON_RIGHT | STADIA_BUTTON_DOWN,
        STADIA_BUTTON_DOWN,
        STADIA_BUTTON_DOWN | STADIA_BUTTON_LEFT,
        STADIA_BUTTON_LEFT,
        STADIA_BUTTON_LEFT | STADIA_BUTTON_UP};

static int last_error = 0;

void (*stadia_raw_report_callback)(struct stadia_controller *, const BYTE *report, size_t length) = NULL;

BOOL stadia_parse_report(const BYTE *report, size_t length, struct stadia_state *out)
{
    if (report == NULL || out == NULL || length < STADIA_REPORT_MIN_LENGTH || report[0] != STADIA_REPORT_IDENTIFIER)
    {
        return FALSE;
    }

    DWORD buttons = STADIA_BUTTON_NONE;

    buttons |= report[1] < 8 ? dpad_map[report[1]] : 0;

    buttons |= (report[2] & (1 << 7)) != 0 ? STADIA_BUTTON_RS : 0;
    buttons |= (report[2] & (1 << 6)) != 0 ? STADIA_BUTTON_OPTIONS : 0;
    buttons |= (report[2] & (1 << 5)) != 0 ? STADIA_BUTTON_MENU : 0;
    buttons |= (report[2] & (1 << 4)) != 0 ? STADIA_BUTTON_STADIA_BTN : 0;
    buttons |= (report[2] & (1 << 1)) != 0 ? STADIA_BUTTON_ASSIST : 0;
    buttons |= (report[2] & (1 << 0)) != 0 ? STADIA_BUTTON_CAPTURE : 0;

    buttons |= (report[3] & (1 << 6)) != 0 ? STADIA_BUTTON_A : 0;
    buttons |= (report[3] & (1 << 5)) != 0 ? STADIA_BUTTON_B : 0;
    buttons |= (report[3] & (1 << 4)) != 0 ? STADIA_BUTTON_X : 0;
    buttons |= (report[3] & (1 << 3)) != 0 ? STADIA_BUTTON_Y : 0;
    buttons |= (report[3] & (1 << 2)) != 0 ? STADIA_BUTTON_LB : 0;
    buttons |= (report[3] & (1 << 1)) != 0 ? STADIA_BUTTON_RB : 0;
    buttons |= (report[3] & (1 << 0)) != 0 ? STADIA_BUTTON_LS : 0;

    out->buttons = buttons;

    out->left_stick_x = report[4];
    out->left_stick_y = report[5];

    out->right_stick_x = report[6];
    out->right_stick_y = report[7];

    out->left_trigger = report[8];
    out->right_trigger = report[9];

    return TRUE;
}

/*
 * Cancels a read or write of the device that is still in flight and waits until it has completed,
 * so the owner may close and free the device (its OVERLAPPED structures and buffers) right after.
 * Only called when no other thread uses the device any more.
 */
static void _stadia_cancel_pending_io(struct hid_device *device)
{
    DWORD transferred = 0;

    if (device->read_pending)
    {
        CancelIoEx(device->handle, &device->input_ol);
        GetOverlappedResult(device->handle, &device->input_ol, &transferred, TRUE);
        device->read_pending = FALSE;
    }

    if (device->write_pending)
    {
        CancelIoEx(device->handle, &device->output_ol);
        GetOverlappedResult(device->handle, &device->output_ol, &transferred, TRUE);
        device->write_pending = FALSE;
    }
}

/*
 * Ends a started controller. Runs on its input thread after the read loop, so there is exactly one
 * teardown per controller: stop and join the output thread, finish the device I/O, hand the device
 * back via stadia_destroy_callback, then close the handles and free the controller.
 */
static void _stadia_controller_teardown(struct stadia_controller *controller)
{
    controller->active = FALSE;
    SetEvent(controller->stopping_event);

    DWORD joined = WaitForSingleObject(controller->output_thread, INFINITE);

    if (joined == WAIT_OBJECT_0)
    {
        _stadia_cancel_pending_io(controller->device);
    }
    else
    {
        last_error = STADIA_ERROR_THREAD_JOIN_FAILURE;
    }

    // stadia_controller_destroy may be called until this callback has returned, so the events
    // stay open until then.
    if (stadia_destroy_callback != NULL)
    {
        stadia_destroy_callback(controller);
    }

    if (joined != WAIT_OBJECT_0)
    {
        // The output thread may still run: keep the controller instead of freeing memory in use.
        return;
    }

    CloseHandle(controller->output_thread);
    CloseHandle(controller->input_thread);
    CloseHandle(controller->output_event);
    CloseHandle(controller->stopping_event);

    free(controller);
}

static DWORD WINAPI _stadia_input_thread(LPVOID lparam)
{
    struct stadia_controller *controller = (struct stadia_controller *)lparam;
    INT bytes_read = 0;

    while (controller->active)
    {
        // A stop request cancels a pending read. If it came between two reads, the next read is
        // still in flight here; checking active ends the loop anyway (the teardown cancels it).
        while ((bytes_read = hid_get_input_report(controller->device, STADIA_READ_TIMEOUT)) == 0 &&
               controller->active)
            ;

        if (bytes_read <= 0)
        {
            break;
        }

        if (stadia_raw_report_callback != NULL)
        {
            stadia_raw_report_callback(controller, controller->device->input_buffer, (size_t)bytes_read);
        }

        // check packet header and length
        struct stadia_state parsed;
        if (!stadia_parse_report(controller->device->input_buffer, (size_t)bytes_read, &parsed))
        {
            continue;
        }

        AcquireSRWLockExclusive(&controller->state_lock);
        controller->state = parsed;
        ReleaseSRWLockExclusive(&controller->state_lock);

        stadia_update_callback(controller, &controller->state);
    }

    // Not started: stadia_controller_create failed and cleans up itself.
    if (controller->started)
    {
        _stadia_controller_teardown(controller);
    }

    return 0;
}

static DWORD WINAPI _stadia_output_thread(LPVOID lparam)
{
    struct stadia_controller *controller = (struct stadia_controller *)lparam;

    BYTE vibration[5] = {STADIA_VIBRATION_IDENTIFIER, 0x0, 0x0, 0x0, 0x0};

    HANDLE wait_events[2] = {controller->output_event, controller->stopping_event};

    while (controller->active)
    {
        DWORD wait_result = WaitForMultipleObjects(2, wait_events, FALSE, INFINITE);

        AcquireSRWLockShared(&controller->vibration_lock);

        vibration[2] = controller->big_motor;
        vibration[4] = controller->small_motor;

        ReleaseSRWLockShared(&controller->vibration_lock);

        hid_send_output_report(controller->device, vibration, sizeof(vibration), STADIA_READ_TIMEOUT);

        ResetEvent(controller->output_event);
    }

    hid_send_output_report(controller->device, init_vibration, sizeof(init_vibration), STADIA_READ_TIMEOUT);

    return 0;
}

/*
 * Undoes a stadia_controller_create that failed half way. The suspended threads run to their end
 * without reading (active and started are FALSE, so the input thread does no teardown); then all
 * handles and the controller are released. The device stays with the caller.
 */
static void _stadia_controller_abort(struct stadia_controller *controller)
{
    HANDLE threads[2];
    DWORD thread_count = 0;

    controller->active = FALSE;
    if (controller->stopping_event != NULL)
    {
        SetEvent(controller->stopping_event);
    }

    if (controller->input_thread != NULL)
    {
        threads[thread_count++] = controller->input_thread;
    }
    if (controller->output_thread != NULL)
    {
        threads[thread_count++] = controller->output_thread;
    }

    for (DWORD i = 0; i < thread_count; i++)
    {
        ResumeThread(threads[i]);
    }

    if (thread_count > 0 && WaitForMultipleObjects(thread_count, threads, TRUE, INFINITE) >= WAIT_OBJECT_0 + thread_count)
    {
        // A thread may still run: keep the controller instead of freeing memory in use.
        last_error = STADIA_ERROR_THREAD_JOIN_FAILURE;
        return;
    }

    // The initial vibration report may still be in flight; the caller closes the device next.
    _stadia_cancel_pending_io(controller->device);

    for (DWORD i = 0; i < thread_count; i++)
    {
        CloseHandle(threads[i]);
    }
    if (controller->output_event != NULL)
    {
        CloseHandle(controller->output_event);
    }
    if (controller->stopping_event != NULL)
    {
        CloseHandle(controller->stopping_event);
    }

    free(controller);
}

struct stadia_controller *stadia_controller_create(struct hid_device *device)
{
    if (!hid_send_output_report(device, init_vibration, sizeof(init_vibration), STADIA_READ_TIMEOUT) <= 0)
    {
        last_error = STADIA_ERROR_VIBRATION_INIT_FAILURE;
        // Don't error out for now.
        // TODO: Fix vibration for bluetooth controllers.
        //return NULL;
    }

    SECURITY_ATTRIBUTES security = {.nLength = sizeof(SECURITY_ATTRIBUTES),
                                    .lpSecurityDescriptor = NULL,
                                    .bInheritHandle = TRUE};

    // calloc: handles start as NULL, started as FALSE
    struct stadia_controller *controller = (struct stadia_controller *)calloc(1, sizeof(struct stadia_controller));
    if (controller == NULL)
    {
        last_error = STADIA_ERROR_RESOURCE_FAILURE;
        return NULL;
    }
    controller->device = device;
    controller->active = TRUE;

    // Create locks.
    InitializeSRWLock(&controller->state_lock);
    InitializeSRWLock(&controller->vibration_lock);

    // Create events.
    controller->stopping_event = CreateEvent(&security, TRUE, FALSE, NULL);
    controller->output_event = CreateEvent(&security, TRUE, FALSE, NULL);

    if (controller->stopping_event == NULL || controller->output_event == NULL)
    {
        _stadia_controller_abort(controller);

        last_error = STADIA_ERROR_RESOURCE_FAILURE;
        return NULL;
    }

    // Create threads (suspended, so nothing runs before both exist).
    controller->input_thread = CreateThread(&security, 0, _stadia_input_thread, controller, CREATE_SUSPENDED, NULL);
    controller->output_thread = CreateThread(&security, 0, _stadia_output_thread, controller, CREATE_SUSPENDED, NULL);

    if (controller->input_thread == NULL || controller->output_thread == NULL)
    {
        _stadia_controller_abort(controller);

        last_error = STADIA_ERROR_THREAD_CREATE_FAILURE;
        return NULL;
    }

    // From here on the input thread owns the teardown.
    controller->started = TRUE;

    ResumeThread(controller->input_thread);
    ResumeThread(controller->output_thread);

    return controller;
}

void stadia_controller_set_vibration(struct stadia_controller *controller, BYTE small_motor, BYTE big_motor)
{
    AcquireSRWLockExclusive(&controller->vibration_lock);

    controller->small_motor = small_motor;
    controller->big_motor = big_motor;

    ReleaseSRWLockExclusive(&controller->vibration_lock);

    SetEvent(controller->output_event);
}

void stadia_controller_destroy(struct stadia_controller *controller)
{
    // Only a request (see stadia.h): the input thread ends its read loop and tears down.
    controller->active = FALSE;
    SetEvent(controller->stopping_event);
    CancelIoEx(controller->device->handle, &controller->device->input_ol);
}