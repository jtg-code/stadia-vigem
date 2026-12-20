/*
 * pad_map.c -- Maps a Stadia controller state to a neutral X360 pad state.
 */

#include "pad.h"

static SHORT map_byte_to_short(BYTE value, BOOL inverted)
{
    CHAR centered = (CHAR)(value - 128);
    if (centered < -127)
    {
        centered = -127;
    }
    if (inverted)
    {
        centered = -centered;
    }
    return (SHORT)(32767 * centered / 127);
}

void pad_from_stadia(const struct stadia_state *in, DWORD suppress_stadia_mask, struct pad_state *out)
{
    DWORD b = in->buttons & ~suppress_stadia_mask;
    WORD w = 0;

    w |= (b & STADIA_BUTTON_UP) != 0 ? XUSB_GAMEPAD_DPAD_UP : 0;
    w |= (b & STADIA_BUTTON_DOWN) != 0 ? XUSB_GAMEPAD_DPAD_DOWN : 0;
    w |= (b & STADIA_BUTTON_LEFT) != 0 ? XUSB_GAMEPAD_DPAD_LEFT : 0;
    w |= (b & STADIA_BUTTON_RIGHT) != 0 ? XUSB_GAMEPAD_DPAD_RIGHT : 0;
    w |= (b & STADIA_BUTTON_MENU) != 0 ? XUSB_GAMEPAD_START : 0;
    w |= (b & STADIA_BUTTON_OPTIONS) != 0 ? XUSB_GAMEPAD_BACK : 0;
    w |= (b & STADIA_BUTTON_LS) != 0 ? XUSB_GAMEPAD_LEFT_THUMB : 0;
    w |= (b & STADIA_BUTTON_RS) != 0 ? XUSB_GAMEPAD_RIGHT_THUMB : 0;
    w |= (b & STADIA_BUTTON_LB) != 0 ? XUSB_GAMEPAD_LEFT_SHOULDER : 0;
    w |= (b & STADIA_BUTTON_RB) != 0 ? XUSB_GAMEPAD_RIGHT_SHOULDER : 0;
    w |= (b & STADIA_BUTTON_A) != 0 ? XUSB_GAMEPAD_A : 0;
    w |= (b & STADIA_BUTTON_B) != 0 ? XUSB_GAMEPAD_B : 0;
    w |= (b & STADIA_BUTTON_X) != 0 ? XUSB_GAMEPAD_X : 0;
    w |= (b & STADIA_BUTTON_Y) != 0 ? XUSB_GAMEPAD_Y : 0;
    w |= (b & STADIA_BUTTON_STADIA_BTN) != 0 ? XUSB_GAMEPAD_GUIDE : 0;

    out->buttons = w;
    out->lt = in->left_trigger;
    out->rt = in->right_trigger;
    out->lx = map_byte_to_short(in->left_stick_x, FALSE);
    out->ly = map_byte_to_short(in->left_stick_y, TRUE);
    out->rx = map_byte_to_short(in->right_stick_x, FALSE);
    out->ry = map_byte_to_short(in->right_stick_y, TRUE);
}
