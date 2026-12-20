/*
 * ui.h -- Settings window entry points. Owner: SV-MAKRO-4.
 */

#ifndef UI_H
#define UI_H

#include <windows.h>

/* Opens the settings window or brings the open one to the front. */
BOOL ui_settings_show(void);
HWND ui_settings_hwnd(void);

#endif /* UI_H */
