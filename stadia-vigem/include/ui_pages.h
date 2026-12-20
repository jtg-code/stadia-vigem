/*
 * ui_pages.h -- Pages (tabs) of the settings window and helpers shared by the pages.
 * ui_keys_page_create, ui_hotkey_*, ui_scale, ui_font: SV-MAKRO-4.
 * ui_macros_page_create, ui_macro_edit and the macro helpers: SV-MAKRO-6.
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
/*
 * There is one recording at a time. A start from another notify window ends the running one as
 * UI_HOTKEY_CANCELLED (posted to its window), then takes over. The owner-aware calls leave a
 * recording of another window alone: ui_hotkey_stop_for cancels silently only if notify owns it.
 */
void ui_hotkey_stop_for(HWND notify);
BOOL ui_hotkey_owned_by(HWND notify);
/* Display text such as "Strg+Umschalt+F13", "(keine)" for an empty combination. */
void ui_hotkey_format(const struct key_combo *k, WCHAR *buf, size_t n);
void ui_hotkey_key_name(BYTE vk, WCHAR *buf, size_t n); /* name of a single key, e.g. "F13" */

/*
 * Macro editor and helpers (ui_macro_edit.c; used by the macro tab, ui_macros.c).
 * ui_macro_edit is modal for owner (own message loop with IsDialogMessage; WM_QUIT is passed on).
 * index == cfg->macro_count edits a new macro. OK validates the candidate configuration and applies it
 * with api->apply_config; the editor stays open and shows the message if that fails. record_now starts a
 * recording right away. Returns TRUE if the configuration was changed.
 */
BOOL ui_macro_edit(HWND owner, const struct app_api *api, const struct app_config *cfg, int index, BOOL record_now);
/* Trigger buttons offered in the UI: entry 0 is "(keine)" (value 0); NULL/0 past the end. */
int ui_trigger_count(void);
DWORD ui_trigger_value(int i);
const WCHAR *ui_trigger_name(DWORD stadia_button); /* "(keine)" for 0 */
/* Replaces macro index of cfg by a deep copy of m (index == macro_count appends). FALSE if memory ran out. */
BOOL ui_config_put_macro(struct app_config *cfg, int index, const struct macro *m);
void ui_config_remove_macro(struct app_config *cfg, int index);

#endif /* UI_PAGES_H */
