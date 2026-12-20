/*
 * ui_pages.h -- Pages (tabs) of the settings window.
 * ui_keys_page_create: SV-MAKRO-4. ui_macros_page_create: SV-MAKRO-6 (stub in SV-MAKRO-1).
 */

#ifndef UI_PAGES_H
#define UI_PAGES_H

#include <windows.h>

#include "app_api.h"

HWND ui_keys_page_create(HWND parent, const RECT *rc, const struct app_api *api);
HWND ui_macros_page_create(HWND parent, const RECT *rc, const struct app_api *api);

#endif /* UI_PAGES_H */
