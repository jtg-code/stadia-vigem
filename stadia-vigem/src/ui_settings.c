/*
 * ui_settings.c -- Settings window (stub, real code: SV-MAKRO-4).
 */

#include <tchar.h>
#include <windows.h>

#include "ui.h"

#pragma comment(lib, "user32.lib")

BOOL ui_settings_show(void)
{
    MessageBox(NULL, TEXT("Die Einstellungen sind noch nicht implementiert."), TEXT("Stadia-ViGEm"),
               MB_OK | MB_ICONINFORMATION);
    return TRUE;
}

HWND ui_settings_hwnd(void)
{
    return NULL;
}
