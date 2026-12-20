/*
 * ui_pages.h -- Pages (tabs) of the settings window and helpers shared by the pages.
 * ui_keys_page_create, ui_hotkey_*, ui_scale, ui_font: SV-MAKRO-4.
 * ui_macros_page_create: SV-MAKRO-6 (stub in SV-MAKRO-1).
 * Changes are additive only.
 */

#ifndef UI_PAGES_H
#define UI_PAGES_H

#include <windows.h>

#include "app_api.h"

/* The page is created hidden as a child of parent; the caller shows and positions it. */
HWND ui_keys_page_create(HWND parent, const RECT *rc, const struct app_api *api);
HWND ui_macros_page_create(HWND parent, const RECT *rc, const struct app_api *api);

/* Helpers of the settings window (ui_settings.c). */
int ui_scale(int px);  /* 96-dpi pixels to device pixels */
HFONT ui_font(void);   /* dialog font of the settings window (not owned by the caller) */

/*
 * Hotkey recorder (ui_hotkey.c). While recording, a low-level keyboard hook on the calling
 * (UI) thread swallows all keys. The first non-modifier key finishes the recording, Esc
 * cancels it, and after UI_HOTKEY_TIMEOUT_MS without a key it ends as well. The result is
 * posted to the notify window as UI_WM_HOTKEY_DONE (wParam: UI_HOTKEY_*; for
 * UI_HOTKEY_ACCEPTED lParam = MAKELPARAM(mods, vk)). The hook is gone in every path.
 */
#define UI_WM_HOTKEY_DONE (WM_APP + 41)
#define UI_HOTKEY_ACCEPTED 0
#define UI_HOTKEY_CANCELLED 1
#define UI_HOTKEY_TIMEOUT 2
#define UI_HOTKEY_TIMEOUT_MS 10000

BOOL ui_hotkey_start(HWND notify);
void ui_hotkey_stop(void); /* cancels silently, no message */
BOOL ui_hotkey_active(void);
/* Display text such as "Strg+Umschalt+F13", "(keine)" for an empty combination. */
void ui_hotkey_format(const struct key_combo *k, WCHAR *buf, size_t n);
void ui_hotkey_key_name(BYTE vk, WCHAR *buf, size_t n); /* name of a single key, e.g. "F13" */

#endif /* UI_PAGES_H */
