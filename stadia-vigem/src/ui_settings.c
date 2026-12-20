/*
 * ui_settings.c -- Settings window: tabs "Tasten" and "Makros" plus the fixed Easy Anti-Cheat notice.
 * The window lives on the tray thread; tray_loop hands its messages to IsDialogMessage.
 */

#include <tchar.h>
#include <windows.h>
#include <commctrl.h>

#include "app_api.h"
#include "tray.h"
#include "ui.h"
#include "ui_pages.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")

#define SETTINGS_CLASS TEXT("StadiaViGEmSettings")
#define SETTINGS_TITLE TEXT("Stadia-ViGEm \u2013 Einstellungen")
#define EAC_NOTICE                                                                                                    \
    TEXT("Hinweis: Rocket League nutzt Easy Anti-Cheat. Makros und automatisierte Eingaben k\u00f6nnen je nach "      \
         "Spielmodus gegen die Nutzungsbedingungen von Psyonix/Epic versto\u00dfen. Nutzung auf eigene "              \
         "Verantwortung.")

#define PAGE_KEYS 0
#define PAGE_MACROS 1
#define PAGE_COUNT 2

#define ID_TAB 10
#define ID_NOTICE 11

#define CLIENT_W 580 /* 96-dpi pixels */
#define CLIENT_H 470
#define NOTICE_H 56
#define MARGIN 10

static HWND settings_hwnd = NULL;
static HWND tab_hwnd = NULL;
static HWND notice_hwnd = NULL;
static HWND pages[PAGE_COUNT];
static HFONT dialog_font = NULL;
static int dpi = 0;

int ui_scale(int px)
{
    if (dpi == 0)
    {
        HDC screen = GetDC(NULL);
        dpi = screen != NULL ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
        if (screen != NULL)
        {
            ReleaseDC(NULL, screen);
        }
        if (dpi <= 0)
        {
            dpi = 96;
        }
    }
    return MulDiv(px, dpi, 96);
}

HFONT ui_font(void)
{
    return dialog_font;
}

static void create_font(void)
{
    NONCLIENTMETRICS metrics;

    if (dialog_font != NULL)
    {
        return;
    }
    memset(&metrics, 0, sizeof(metrics));
    metrics.cbSize = sizeof(metrics);
    if (SystemParametersInfo(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0))
    {
        dialog_font = CreateFontIndirect(&metrics.lfMessageFont);
    }
    if (dialog_font == NULL)
    {
        dialog_font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    }
}

static void show_page(int index)
{
    for (int i = 0; i < PAGE_COUNT; i++)
    {
        if (pages[i] != NULL)
        {
            ShowWindow(pages[i], i == index ? SW_SHOW : SW_HIDE);
        }
    }
}

static HWND create_placeholder_page(HWND parent, const RECT *rc)
{
    HWND hwnd = CreateWindowEx(WS_EX_CONTROLPARENT, TEXT("STATIC"),
                               TEXT("Der Makro-Bereich ist in diesem Stand noch nicht verf\u00fcgbar."),
                               WS_CHILD | SS_LEFT, rc->left + ui_scale(12), rc->top + ui_scale(12),
                               rc->right - rc->left - ui_scale(24), ui_scale(24), parent, NULL, GetModuleHandle(NULL),
                               NULL);
    if (hwnd != NULL)
    {
        SendMessage(hwnd, WM_SETFONT, (WPARAM)dialog_font, TRUE);
    }
    return hwnd;
}

static BOOL create_children(HWND hwnd)
{
    RECT client, tab_rc, page_rc;
    TCITEM item;
    const struct app_api *api = app_api_get();
    static const TCHAR *const tab_names[PAGE_COUNT] = {TEXT("Tasten"), TEXT("Makros")};

    GetClientRect(hwnd, &client);
    InflateRect(&client, -ui_scale(MARGIN), -ui_scale(MARGIN));

    tab_rc = client;
    tab_rc.bottom -= ui_scale(NOTICE_H + MARGIN);
    tab_hwnd = CreateWindowEx(0, WC_TABCONTROL, TEXT(""), WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS,
                              tab_rc.left, tab_rc.top, tab_rc.right - tab_rc.left, tab_rc.bottom - tab_rc.top, hwnd,
                              (HMENU)(INT_PTR)ID_TAB, GetModuleHandle(NULL), NULL);
    if (tab_hwnd == NULL)
    {
        return FALSE;
    }
    SendMessage(tab_hwnd, WM_SETFONT, (WPARAM)dialog_font, TRUE);
    for (int i = 0; i < PAGE_COUNT; i++)
    {
        memset(&item, 0, sizeof(item));
        item.mask = TCIF_TEXT;
        item.pszText = (LPTSTR)tab_names[i];
        TabCtrl_InsertItem(tab_hwnd, i, &item);
    }

    /* The display area of the tab control, in the coordinates of the main window. */
    page_rc = tab_rc;
    TabCtrl_AdjustRect(tab_hwnd, FALSE, &page_rc);

    /*
     * Later siblings lie below earlier ones, so the pages could not be drawn over a full-size tab
     * control. The tab control therefore keeps only its header row and each page gets a thin border.
     */
    SetWindowPos(tab_hwnd, NULL, 0, 0, tab_rc.right - tab_rc.left, page_rc.top - tab_rc.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    pages[PAGE_KEYS] = ui_keys_page_create(hwnd, &page_rc, api);
    pages[PAGE_MACROS] = ui_macros_page_create(hwnd, &page_rc, api);
    if (pages[PAGE_MACROS] == NULL)
    {
        pages[PAGE_MACROS] = create_placeholder_page(hwnd, &page_rc);
    }
    if (pages[PAGE_KEYS] == NULL)
    {
        return FALSE;
    }
    for (int i = 0; i < PAGE_COUNT; i++)
    {
        if (pages[i] != NULL)
        {
            SetWindowLongPtr(pages[i], GWL_STYLE, GetWindowLongPtr(pages[i], GWL_STYLE) | WS_BORDER);
            SetWindowPos(pages[i], NULL, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }

    notice_hwnd = CreateWindowEx(WS_EX_CLIENTEDGE, TEXT("STATIC"), EAC_NOTICE, WS_CHILD | WS_VISIBLE | SS_LEFT,
                                 client.left, client.bottom - ui_scale(NOTICE_H), client.right - client.left,
                                 ui_scale(NOTICE_H), hwnd, (HMENU)(INT_PTR)ID_NOTICE, GetModuleHandle(NULL), NULL);
    if (notice_hwnd == NULL)
    {
        return FALSE;
    }
    SendMessage(notice_hwnd, WM_SETFONT, (WPARAM)dialog_font, TRUE);

    show_page(PAGE_KEYS);
    return TRUE;
}

static LRESULT CALLBACK settings_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg)
    {
    case WM_CREATE:
        if (!create_children(hwnd))
        {
            return -1;
        }
        return 0;
    case WM_GETFONT:
        return (LRESULT)dialog_font;
    case WM_SETFOCUS:
        if (tab_hwnd != NULL)
        {
            SetFocus(tab_hwnd);
        }
        return 0;
    case WM_NOTIFY:
    {
        const NMHDR *header = (const NMHDR *)lparam;
        if (header->idFrom == ID_TAB && header->code == TCN_SELCHANGE)
        {
            show_page(TabCtrl_GetCurSel(tab_hwnd));
        }
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wparam) == IDOK)
        {
            int index = TabCtrl_GetCurSel(tab_hwnd);
            if (index >= 0 && index < PAGE_COUNT && pages[index] != NULL)
            {
                SendMessage(pages[index], WM_COMMAND, IDOK, 0);
            }
            return 0;
        }
        if (LOWORD(wparam) == IDCANCEL)
        {
            PostMessage(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        ui_hotkey_stop();
        {
            /* A recording of the macro editor must not outlive the window: it pauses the engines. */
            const struct app_api *api = app_api_get();
            if (api != NULL && api->rec_status(NULL, NULL) >= 0)
            {
                api->rec_stop(NULL);
            }
        }
        tray_set_dialog(NULL);
        settings_hwnd = NULL;
        tab_hwnd = NULL;
        notice_hwnd = NULL;
        memset(pages, 0, sizeof(pages));
        return 0;
    }
    return DefWindowProc(hwnd, msg, wparam, lparam);
}

BOOL ui_settings_show(void)
{
    static BOOL registered = FALSE;
    RECT frame;
    int width, height;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    const DWORD ex_style = WS_EX_CONTROLPARENT;

    if (settings_hwnd != NULL)
    {
        if (IsIconic(settings_hwnd))
        {
            ShowWindow(settings_hwnd, SW_RESTORE);
        }
        SetForegroundWindow(settings_hwnd);
        return TRUE;
    }

    if (!registered)
    {
        INITCOMMONCONTROLSEX icc = {.dwSize = sizeof(icc), .dwICC = ICC_TAB_CLASSES};
        WNDCLASSEX wc;

        InitCommonControlsEx(&icc);
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = settings_proc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hIcon = LoadIcon(wc.hInstance, TEXT("APP_ICON"));
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.lpszClassName = SETTINGS_CLASS;
        if (!RegisterClassEx(&wc))
        {
            return FALSE;
        }
        registered = TRUE;
    }

    create_font();

    frame.left = 0;
    frame.top = 0;
    frame.right = ui_scale(CLIENT_W);
    frame.bottom = ui_scale(CLIENT_H);
    AdjustWindowRectEx(&frame, style, FALSE, ex_style);
    width = frame.right - frame.left;
    height = frame.bottom - frame.top;

    {
        RECT work;
        int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
        if (SystemParametersInfo(SPI_GETWORKAREA, 0, &work, 0))
        {
            x = work.left + ((work.right - work.left) - width) / 2;
            y = work.top + ((work.bottom - work.top) - height) / 2;
        }
        settings_hwnd = CreateWindowEx(ex_style, SETTINGS_CLASS, SETTINGS_TITLE, style, x, y, width, height, NULL, NULL,
                                       GetModuleHandle(NULL), NULL);
    }
    if (settings_hwnd == NULL)
    {
        return FALSE;
    }

    tray_set_dialog(settings_hwnd);
    ShowWindow(settings_hwnd, SW_SHOW);
    UpdateWindow(settings_hwnd);
    SetForegroundWindow(settings_hwnd);
    return TRUE;
}

HWND ui_settings_hwnd(void)
{
    return settings_hwnd;
}
