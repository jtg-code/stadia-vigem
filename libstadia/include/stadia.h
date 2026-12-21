/*
 * stadia.h -- Routines for interacting with a Stadia controller.
 */

#ifndef STADIA_H
#define STADIA_H

#include <wtypes.h>

#define STADIA_ERROR_VIBRATION_INIT_FAILURE 0x1
#define STADIA_ERROR_THREAD_CREATE_FAILURE 0x2
#define STADIA_ERROR_RESOURCE_FAILURE 0x3
#define STADIA_ERROR_THREAD_JOIN_FAILURE 0x4

#define STADIA_USB_HW_VENDOR_ID 0x18D1
#define STADIA_USB_HW_PRODUCT_ID 0x9400
#define STADIA_USB_HW_FILTER TEXT("VID_18D1&PID_9400")

#define STADIA_BLT_HW_VENDOR_ID 0x18D1
#define STADIA_BLT_HW_PRODUCT_ID 0x9400
#define STADIA_BLT_HW_FILTER TEXT("vid&0218d1_pid&9400")

#define STADIA_BUTTON_NONE 0x00000000
#define STADIA_BUTTON_A 0x00000001
#define STADIA_BUTTON_B 0x00000002
#define STADIA_BUTTON_X 0x00000004
#define STADIA_BUTTON_Y 0x00000008
#define STADIA_BUTTON_LB 0x00000010
#define STADIA_BUTTON_RB 0x00000020
#define STADIA_BUTTON_LS 0x00000040
#define STADIA_BUTTON_RS 0x00000080
#define STADIA_BUTTON_UP 0x00000100
#define STADIA_BUTTON_DOWN 0x00000200
#define STADIA_BUTTON_LEFT 0x00000400
#define STADIA_BUTTON_RIGHT 0x00000800
#define STADIA_BUTTON_OPTIONS 0x00001000
#define STADIA_BUTTON_MENU 0x00002000
#define STADIA_BUTTON_STADIA_BTN 0x00004000
#define STADIA_BUTTON_ASSIST 0x00008000  /* byte 2 bit 1 (USB layout; Bluetooth layout unverified) */
#define STADIA_BUTTON_CAPTURE 0x00010000 /* byte 2 bit 0 (USB layout; Bluetooth layout unverified) */

/* Input report: identifier byte and minimum length accepted by stadia_parse_report. */
#define STADIA_REPORT_IDENTIFIER 0x03
#define STADIA_REPORT_MIN_LENGTH 10

struct stadia_state
{
    DWORD buttons;

    BYTE left_stick_x;
    BYTE left_stick_y;

    BYTE right_stick_x;
    BYTE right_stick_y;

    BYTE left_trigger;
    BYTE right_trigger;
};

struct stadia_controller
{
    struct hid_device *device;

    SRWLOCK state_lock;
    struct stadia_state state;

    volatile BOOL active; /* FALSE once the controller is asked to stop */
    BOOL started;         /* both threads run; from then on the input thread owns the teardown */
    HANDLE stopping_event;
    HANDLE output_event;

    SRWLOCK vibration_lock;
    BYTE small_motor;
    BYTE big_motor;

    HANDLE input_thread;
    HANDLE output_thread;
};

void (*stadia_update_callback)(struct stadia_controller *, struct stadia_state *);
void (*stadia_destroy_callback)(struct stadia_controller *);

/*
 * Optional hook that sees every raw input report (default NULL), e.g. for --debug-reports.
 * Called on the input thread of each controller.
 */
extern void (*stadia_raw_report_callback)(struct stadia_controller *, const BYTE *report, size_t length);

/*
 * Parses an input report into out. Pure function: returns FALSE (and leaves out untouched)
 * when the report is shorter than STADIA_REPORT_MIN_LENGTH or its identifier is not 0x03.
 */
BOOL stadia_parse_report(const BYTE *report, size_t length, struct stadia_state *out);

/*
 * Lifecycle: stadia_controller_create starts an input and an output thread (NULL on failure; the
 * device then stays with the caller). The controller ends when its input thread stops reading,
 * because the device failed (e.g. unplugged) or stadia_controller_destroy asked it to. The input
 * thread then joins the output thread, finishes the device I/O, calls stadia_destroy_callback
 * (libstadia never touches the device after that, so the callback may close it) and frees the
 * controller. This is the only teardown; it runs once per controller.
 *
 * stadia_controller_destroy only requests that end: it neither blocks nor calls back, so it may be
 * called while holding the lock that the destroy callback takes, and repeated calls are harmless.
 * The caller must know that the controller is still alive, i.e. its destroy callback has not
 * returned yet (main.c: listed in active_devices while holding active_devices_lock).
 */
struct stadia_controller *stadia_controller_create(struct hid_device *device);
void stadia_controller_set_vibration(struct stadia_controller *controller, BYTE small_motor, BYTE big_motor);
void stadia_controller_destroy(struct stadia_controller *controller);

#endif // STADIA_H