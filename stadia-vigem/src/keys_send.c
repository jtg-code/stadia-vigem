/*
 * keys_send.c -- Sends the key events of the macro engine with SendInput (rt_keys_fn).
 */

#include <stdio.h>
#include <windows.h>

#include "keys.h"
#include "runtime.h"

#define KEYS_PER_COMBO 5 /* Ctrl, Shift, Alt, Win and the key (keys_build_inputs) */
#define KEYS_BATCH (ME_MAX_KEY_EVENTS * KEYS_PER_COMBO)

static void flush(INPUT *in, UINT count)
{
    UINT sent;
    WCHAR buf[160];

    if (count == 0)
    {
        return;
    }
    sent = SendInput(count, in, sizeof(INPUT));
    if (sent < count)
    {
        /* UIPI (window with higher integrity) or a protected combo such as Ctrl+Alt+Del */
        swprintf_s(buf, _countof(buf), L"[stadia-vigem] keys_send: SendInput hat %u von %u Ereignissen gesendet (Fehler %lu)\n",
                   sent, count, GetLastError());
        OutputDebugStringW(buf);
    }
}

void keys_send(const struct me_key_event *ev, int n)
{
    INPUT in[KEYS_BATCH];
    UINT count = 0;

    if (ev == NULL)
    {
        return;
    }
    for (int i = 0; i < n; i++)
    {
        int k;

        if (count + KEYS_PER_COMBO > KEYS_BATCH)
        {
            flush(in, count);
            count = 0;
        }
        k = keys_build_inputs(&ev[i].combo, ev[i].down, &in[count], KEYS_BATCH - (int)count);
        if (k < 0)
        {
            OutputDebugStringW(L"[stadia-vigem] keys_send: Tastenkombination ohne Taste uebersprungen\n");
            continue;
        }
        count += (UINT)k;
    }
    flush(in, count); /* one SendInput per call: a combo is not interleaved with other input */
}
