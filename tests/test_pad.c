/*
 * test_pad.c -- pad_from_stadia: every Stadia bit maps to the expected XUSB bit, stick scaling, suppression.
 */

#include <string.h>

#include "pad.h"
#include "tinytest.h"

static struct pad_state map(DWORD buttons, DWORD suppress)
{
    struct stadia_state in;
    struct pad_state out;

    memset(&in, 0, sizeof(in));
    in.buttons = buttons;
    in.left_stick_x = in.left_stick_y = in.right_stick_x = in.right_stick_y = 128;
    pad_from_stadia(&in, suppress, &out);
    return out;
}

static struct pad_state map_sticks(BYTE lx, BYTE ly, BYTE rx, BYTE ry)
{
    struct stadia_state in;
    struct pad_state out;

    memset(&in, 0, sizeof(in));
    in.left_stick_x = lx;
    in.left_stick_y = ly;
    in.right_stick_x = rx;
    in.right_stick_y = ry;
    pad_from_stadia(&in, 0, &out);
    return out;
}

int main(void)
{
    static const struct
    {
        DWORD stadia;
        WORD xusb;
    } table[] = {
        {STADIA_BUTTON_UP, XUSB_GAMEPAD_DPAD_UP},
        {STADIA_BUTTON_DOWN, XUSB_GAMEPAD_DPAD_DOWN},
        {STADIA_BUTTON_LEFT, XUSB_GAMEPAD_DPAD_LEFT},
        {STADIA_BUTTON_RIGHT, XUSB_GAMEPAD_DPAD_RIGHT},
        {STADIA_BUTTON_MENU, XUSB_GAMEPAD_START},
        {STADIA_BUTTON_OPTIONS, XUSB_GAMEPAD_BACK},
        {STADIA_BUTTON_LS, XUSB_GAMEPAD_LEFT_THUMB},
        {STADIA_BUTTON_RS, XUSB_GAMEPAD_RIGHT_THUMB},
        {STADIA_BUTTON_LB, XUSB_GAMEPAD_LEFT_SHOULDER},
        {STADIA_BUTTON_RB, XUSB_GAMEPAD_RIGHT_SHOULDER},
        {STADIA_BUTTON_A, XUSB_GAMEPAD_A},
        {STADIA_BUTTON_B, XUSB_GAMEPAD_B},
        {STADIA_BUTTON_X, XUSB_GAMEPAD_X},
        {STADIA_BUTTON_Y, XUSB_GAMEPAD_Y},
        {STADIA_BUTTON_STADIA_BTN, XUSB_GAMEPAD_GUIDE},
    };
    struct pad_state p;
    WORD all = 0;

    for (int i = 0; i < (int)(sizeof(table) / sizeof(table[0])); i++)
    {
        p = map(table[i].stadia, 0);
        CHECK_EQ(p.buttons, table[i].xusb);
        all |= table[i].xusb;
    }

    /* All bits together, no stray bits. */
    DWORD every = 0;
    for (int i = 0; i < (int)(sizeof(table) / sizeof(table[0])); i++)
    {
        every |= table[i].stadia;
    }
    p = map(every, 0);
    CHECK_EQ(p.buttons, all);

    /* Assist and Capture have no X360 counterpart. */
    p = map(STADIA_BUTTON_ASSIST | STADIA_BUTTON_CAPTURE, 0);
    CHECK_EQ(p.buttons, 0);

    /* No buttons. */
    p = map(0, 0);
    CHECK_EQ(p.buttons, 0);

    /* Suppression clears the masked buttons only. */
    p = map(STADIA_BUTTON_A | STADIA_BUTTON_B, STADIA_BUTTON_A);
    CHECK_EQ(p.buttons, XUSB_GAMEPAD_B);
    p = map(STADIA_BUTTON_A, STADIA_BUTTON_A | STADIA_BUTTON_B);
    CHECK_EQ(p.buttons, 0);

    /* Sticks: 0 -> -32767, 128 -> 0, 255 -> 32767; Y is inverted. */
    p = map_sticks(0, 0, 0, 0);
    CHECK_EQ(p.lx, -32767);
    CHECK_EQ(p.ly, 32767);
    CHECK_EQ(p.rx, -32767);
    CHECK_EQ(p.ry, 32767);
    p = map_sticks(128, 128, 128, 128);
    CHECK_EQ(p.lx, 0);
    CHECK_EQ(p.ly, 0);
    CHECK_EQ(p.rx, 0);
    CHECK_EQ(p.ry, 0);
    p = map_sticks(255, 255, 255, 255);
    CHECK_EQ(p.lx, 32767);
    CHECK_EQ(p.ly, -32767);
    CHECK_EQ(p.rx, 32767);
    CHECK_EQ(p.ry, -32767);

    /* Triggers pass through unchanged. */
    {
        struct stadia_state in;
        memset(&in, 0, sizeof(in));
        in.left_trigger = 17;
        in.right_trigger = 255;
        pad_from_stadia(&in, 0, &p);
        CHECK_EQ(p.lt, 17);
        CHECK_EQ(p.rt, 255);
    }

    return tt_finish("test_pad");
}
