/*
 * pad.h -- Neutral X360 pad state shared by the mapping, macro engine and runtime.
 */

#ifndef PAD_H
#define PAD_H

#include <windows.h>

#pragma warning(push)
#pragma warning(disable : 4201) /* nameless struct/union in the ViGEm header */
#include <ViGEm/Common.h>
#pragma warning(pop)

#include "stadia.h"

/* buttons holds XUSB_GAMEPAD_* bit values; lt/rt are 0..255, sticks are -32767..32767. */
struct pad_state
{
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};

/*
 * Maps a Stadia state to a pad state. Buttons in suppress_stadia_mask (STADIA_BUTTON_*)
 * are cleared before mapping. ASSIST and CAPTURE have no X360 counterpart and are never mapped.
 */
void pad_from_stadia(const struct stadia_state *in, DWORD suppress_stadia_mask, struct pad_state *out);

#endif /* PAD_H */
