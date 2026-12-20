/*
 * ui_hotkey.c -- Hotkey recorder: low-level keyboard hook, only while recording.
 */

#include <stdio.h>
#include <tchar.h>
#include <windows.h>

#include "keys.h"
#include "ui_pages.h"

#pragma comment(lib, "user32.lib")

/* After a finished recording the hook stays at most this long to swallow the key-ups of the keys it swallowed. */
#define DRAIN_MS 3000

static HHOOK hook = NULL;
static HWND notify_window = NULL;
static UINT_PTR timer_id = 0;
static BOOL recording = FALSE;
static BYTE held[256];      /* keys currently down (as seen by the hook) */
static BYTE swallowed[256]; /* keys whose key-down was swallowed, their key-up is swallowed too */

static BOOL is_modifier(DWORD vk)
{
    switch (vk)
    {
    case VK_SHIFT:
    case VK_LSHIFT:
    case VK_RSHIFT:
    case VK_CONTROL:
    case VK_LCONTROL:
    case VK_RCONTROL:
    case VK_MENU:
    case VK_LMENU:
    case VK_RMENU:
    case VK_LWIN:
    case VK_RWIN:
        return TRUE;
    }
    return FALSE;
}

static BYTE current_mods(void)
{
    BYTE mods = 0;
    if (held[VK_SHIFT] || held[VK_LSHIFT] || held[VK_RSHIFT])
    {
        mods |= KC_SHIFT;
    }
    if (held[VK_CONTROL] || held[VK_LCONTROL] || held[VK_RCONTROL])
    {
        mods |= KC_CTRL;
    }
    if (held[VK_MENU] || held[VK_LMENU] || held[VK_RMENU])
    {
        mods |= KC_ALT;
    }
    if (held[VK_LWIN] || held[VK_RWIN])
    {
        mods |= KC_WIN;
    }
    return mods;
}

static BOOL any_swallowed(void)
{
    for (int i = 0; i < 256; i++)
    {
        if (swallowed[i])
        {
            return TRUE;
        }
    }
    return FALSE;
}

static void release_hook(void)
{
    if (timer_id != 0)
    {
        KillTimer(NULL, timer_id);
        timer_id = 0;
    }
    if (hook != NULL)
    {
        UnhookWindowsHookEx(hook);
        hook = NULL;
    }
    recording = FALSE;
    notify_window = NULL;
    memset(held, 0, sizeof(held));
    memset(swallowed, 0, sizeof(swallowed));
}

static void CALLBACK timer_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD time);

/* Ends the recording; the hook stays only while keys it swallowed are still held. */
static void finish(int status, BYTE mods, BYTE vk)
{
    HWND target = notify_window;

    recording = FALSE;
    if (timer_id != 0)
    {
        KillTimer(NULL, timer_id);
        timer_id = 0;
    }
    if (any_swallowed() && hook != NULL)
    {
        timer_id = SetTimer(NULL, 0, DRAIN_MS, timer_proc);
        if (timer_id == 0)
        {
            release_hook();
        }
    }
    else
    {
        release_hook();
    }
    if (target != NULL)
    {
        PostMessage(target, UI_WM_HOTKEY_DONE, (WPARAM)status, MAKELPARAM(mods, vk));
    }
}

static void CALLBACK timer_proc(HWND hwnd, UINT msg, UINT_PTR id, DWORD time)
{
    (void)hwnd;
    (void)msg;
    (void)id;
    (void)time;
    if (recording)
    {
        finish(UI_HOTKEY_TIMEOUT, 0, 0);
    }
    else
    {
        release_hook(); /* drain period over */
    }
}

static LRESULT CALLBACK hook_proc(int code, WPARAM wparam, LPARAM lparam)
{
    if (code != HC_ACTION || hook == NULL)
    {
        return CallNextHookEx(NULL, code, wparam, lparam);
    }

    const KBDLLHOOKSTRUCT *key = (const KBDLLHOOKSTRUCT *)lparam;
    DWORD vk = key->vkCode;
    BOOL down = (wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN);

    if (vk == VK_PACKET || vk >= 256)
    {
        return CallNextHookEx(NULL, code, wparam, lparam);
    }

    if (!down)
    {
        held[vk] = 0;
        if (swallowed[vk])
        {
            swallowed[vk] = 0;
            if (!recording && !any_swallowed())
            {
                release_hook();
            }
            return 1;
        }
        return CallNextHookEx(NULL, code, wparam, lparam);
    }

    if (!recording)
    {
        /* Draining: new key presses of the user pass through. */
        return CallNextHookEx(NULL, code, wparam, lparam);
    }

    held[vk] = 1;
    swallowed[vk] = 1;

    if (is_modifier(vk))
    {
        return 1;
    }

    BYTE mods = current_mods();
    if (vk == VK_ESCAPE && mods == 0)
    {
        finish(UI_HOTKEY_CANCELLED, 0, 0);
    }
    else
    {
        finish(UI_HOTKEY_ACCEPTED, mods, (BYTE)vk);
    }
    return 1;
}

BOOL ui_hotkey_start(HWND notify)
{
    if (recording)
    {
        if (notify_window == notify)
        {
            return FALSE;
        }
        /* Another window starts: the earlier recording ends as cancelled, so its owner resets its UI. */
        finish(UI_HOTKEY_CANCELLED, 0, 0);
    }
    release_hook(); /* ends a drain period of an earlier recording */

    hook = SetWindowsHookEx(WH_KEYBOARD_LL, hook_proc, GetModuleHandle(NULL), 0);
    if (hook == NULL)
    {
        return FALSE;
    }
    timer_id = SetTimer(NULL, 0, UI_HOTKEY_TIMEOUT_MS, timer_proc);
    if (timer_id == 0)
    {
        UnhookWindowsHookEx(hook);
        hook = NULL;
        return FALSE;
    }
    notify_window = notify;
    recording = TRUE;
    return TRUE;
}

void ui_hotkey_stop(void)
{
    release_hook();
}

void ui_hotkey_stop_for(HWND notify)
{
    if (notify_window == notify)
    {
        release_hook();
    }
}

BOOL ui_hotkey_active(void)
{
    return recording;
}

BOOL ui_hotkey_owned_by(HWND notify)
{
    return recording && notify_window == notify;
}

static void append_text(WCHAR *buf, size_t n, const WCHAR *text)
{
    if (buf[0] != L'\0')
    {
        wcscat_s(buf, n, L"+");
    }
    wcscat_s(buf, n, text);
}

static const struct
{
    BYTE vk;
    const WCHAR *name;
} key_names[] = {
    {VK_ESCAPE, L"Esc"},     {VK_TAB, L"Tab"},         {VK_SPACE, L"Leertaste"},  {VK_RETURN, L"Enter"},
    {VK_SNAPSHOT, L"Druck"}, {VK_INSERT, L"Einfg"},    {VK_DELETE, L"Entf"},      {VK_HOME, L"Pos1"},
    {VK_END, L"Ende"},       {VK_PRIOR, L"Bild auf"},  {VK_NEXT, L"Bild ab"},     {VK_LEFT, L"Pfeil links"},
    {VK_UP, L"Pfeil hoch"},  {VK_RIGHT, L"Pfeil rechts"}, {VK_DOWN, L"Pfeil runter"},
};

/* Name of a key: own table for the common keys, then the keyboard layout's name, then the hex code. */
void ui_hotkey_key_name(BYTE vk, WCHAR *buf, size_t n)
{
    for (size_t i = 0; i < sizeof(key_names) / sizeof(key_names[0]); i++)
    {
        if (key_names[i].vk == vk)
        {
            wcscpy_s(buf, n, key_names[i].name);
            return;
        }
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
    {
        swprintf_s(buf, n, L"%c", (WCHAR)vk);
        return;
    }
    if (vk >= VK_F1 && vk <= VK_F24)
    {
        swprintf_s(buf, n, L"F%d", vk - VK_F1 + 1);
        return;
    }

    UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    LONG lparam = (LONG)((scan & 0xFF) << 16);
    if ((scan & 0xFF00) != 0)
    {
        lparam |= 1L << 24; /* extended key */
    }
    if (scan == 0 || GetKeyNameTextW(lparam, buf, (int)n) == 0)
    {
        swprintf_s(buf, n, L"0x%02X", vk);
    }
}

void ui_hotkey_format(const struct key_combo *k, WCHAR *buf, size_t n)
{
    if (buf == NULL || n == 0)
    {
        return;
    }
    buf[0] = L'\0';

    if (k->vk == 0 && k->mods == 0)
    {
        wcscpy_s(buf, n, L"(keine)");
        return;
    }
    if (key_combo_format(k, buf, n, TRUE) == 0 && buf[0] != L'\0')
    {
        return;
    }

    buf[0] = L'\0';
    if (k->mods & KC_CTRL)
    {
        append_text(buf, n, L"Strg");
    }
    if (k->mods & KC_SHIFT)
    {
        append_text(buf, n, L"Umschalt");
    }
    if (k->mods & KC_ALT)
    {
        append_text(buf, n, L"Alt");
    }
    if (k->mods & KC_WIN)
    {
        append_text(buf, n, L"Win");
    }
    if (k->vk != 0)
    {
        WCHAR name[64];
        ui_hotkey_key_name(k->vk, name, sizeof(name) / sizeof(name[0]));
        append_text(buf, n, name);
    }
}
