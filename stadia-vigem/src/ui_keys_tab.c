/*
 * ui_keys_tab.c -- "Tasten" tab: key combinations for the Assist and Capture buttons.
 */

#include <stdio.h>
#include <stdlib.h>
#include <tchar.h>
#include <windows.h>
#include <commctrl.h>

#include "app_api.h"
#include "ui_pages.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "comctl32.lib")

#define KEYS_PAGE_CLASS TEXT("StadiaViGEmKeysPage")

#define GROUP_COUNT 2
#define ID_GROUP_BASE 100 /* group g uses ID_GROUP_BASE + 100 * g + ID_G_* */
#define ID_G_ENABLED 0
#define ID_G_DISPLAY 1
#define ID_G_RECORD 2
#define ID_G_CLEAR 3
#define ID_G_CTRL 4
#define ID_G_SHIFT 5
#define ID_G_ALT 6
#define ID_G_WIN 7
#define ID_G_KEY 8
#define ID_G_NOTE 9

#define PAGE_MARGIN 12 /* 96-dpi pixels around the controls */

#define ID_APPLY 900
#define ID_RESET 901
#define ID_STATUS 902

struct keys_page
{
    const struct app_api *api;
    struct key_binding binding[GROUP_COUNT];
    int recording; /* -1 = none, otherwise the group being recorded */
    BOOL dirty;
    BOOL loaded;
    HWND status;
    HWND apply;
    HWND reset;
    HWND group_ctl[GROUP_COUNT][ID_G_NOTE + 1];
};

static const TCHAR *const group_names[GROUP_COUNT] = {TEXT("Assist"), TEXT("Capture")};

static int group_id(int g, int what)
{
    return ID_GROUP_BASE + 100 * g + what;
}

/* Keys besides letters, digits and F1-F24 offered in the manual drop-down. */
static const BYTE key_list[] = {VK_ESCAPE, VK_TAB,   VK_SPACE, VK_RETURN, VK_SNAPSHOT, VK_INSERT, VK_DELETE, VK_HOME,
                                VK_END,    VK_PRIOR, VK_NEXT,  VK_LEFT,   VK_UP,       VK_RIGHT,  VK_DOWN};

static void add_key_item(HWND combo, BYTE vk, const WCHAR *text)
{
    LRESULT index = SendMessage(combo, CB_ADDSTRING, 0, (LPARAM)text);
    if (index >= 0)
    {
        SendMessage(combo, CB_SETITEMDATA, (WPARAM)index, (LPARAM)vk);
    }
}

static void fill_key_combo(HWND combo)
{
    TCHAR text[16];

    add_key_item(combo, 0, TEXT("(keine)"));
    for (int c = 'A'; c <= 'Z'; c++)
    {
        _stprintf_s(text, _countof(text), TEXT("%c"), (TCHAR)c);
        add_key_item(combo, (BYTE)c, text);
    }
    for (int c = '0'; c <= '9'; c++)
    {
        _stprintf_s(text, _countof(text), TEXT("%c"), (TCHAR)c);
        add_key_item(combo, (BYTE)c, text);
    }
    for (int f = 1; f <= 24; f++)
    {
        _stprintf_s(text, _countof(text), TEXT("F%d"), f);
        add_key_item(combo, (BYTE)(VK_F1 + f - 1), text);
    }
    for (size_t i = 0; i < _countof(key_list); i++)
    {
        WCHAR name[32];
        ui_hotkey_key_name(key_list[i], name, _countof(name));
        add_key_item(combo, key_list[i], name);
    }
}

/* Selects the entry for vk; keys not in the list (e.g. a recorded numpad key) are appended once. */
static void select_key(HWND combo, BYTE vk)
{
    int count = (int)SendMessage(combo, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < count; i++)
    {
        if ((BYTE)SendMessage(combo, CB_GETITEMDATA, (WPARAM)i, 0) == vk)
        {
            SendMessage(combo, CB_SETCURSEL, (WPARAM)i, 0);
            return;
        }
    }

    WCHAR name[64];
    ui_hotkey_key_name(vk, name, _countof(name));
    add_key_item(combo, vk, name);
    SendMessage(combo, CB_SETCURSEL, (WPARAM)count, 0);
}

static void set_status(struct keys_page *p, const TCHAR *text)
{
    SetWindowText(p->status, text);
}

static void set_note(struct keys_page *p, int g, const TCHAR *text)
{
    SetWindowText(p->group_ctl[g][ID_G_NOTE], text);
}

static const TCHAR *combo_warning(const struct key_combo *k)
{
    if (k->mods == KC_WIN && k->vk == 'L')
    {
        return TEXT("Win+L sperrt den Rechner und kann nicht gesendet werden.");
    }
    if (k->mods == (KC_CTRL | KC_ALT) && k->vk == VK_DELETE)
    {
        return TEXT("Strg+Alt+Entf kann nicht gesendet werden.");
    }
    return TEXT("");
}

static void update_dirty(struct keys_page *p, BOOL dirty)
{
    p->dirty = dirty;
    if (dirty)
    {
        set_status(p, TEXT("\u00c4nderungen noch nicht \u00fcbernommen."));
    }
    EnableWindow(p->apply, dirty);
    EnableWindow(p->reset, dirty);
}

/* Writes the binding of group g into its controls. */
static void show_binding(struct keys_page *p, int g)
{
    const struct key_binding *b = &p->binding[g];
    WCHAR text[96];

    SendMessage(p->group_ctl[g][ID_G_ENABLED], BM_SETCHECK, b->enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    ui_hotkey_format(&b->combo, text, _countof(text));
    SetWindowText(p->group_ctl[g][ID_G_DISPLAY], text);
    SendMessage(p->group_ctl[g][ID_G_CTRL], BM_SETCHECK, (b->combo.mods & KC_CTRL) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(p->group_ctl[g][ID_G_SHIFT], BM_SETCHECK, (b->combo.mods & KC_SHIFT) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(p->group_ctl[g][ID_G_ALT], BM_SETCHECK, (b->combo.mods & KC_ALT) ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(p->group_ctl[g][ID_G_WIN], BM_SETCHECK, (b->combo.mods & KC_WIN) ? BST_CHECKED : BST_UNCHECKED, 0);
    select_key(p->group_ctl[g][ID_G_KEY], b->combo.vk);
    set_note(p, g, combo_warning(&b->combo));
}

static BOOL load_bindings(struct keys_page *p)
{
    struct app_config cfg;

    memset(&cfg, 0, sizeof(cfg));
    if (p->api == NULL || p->api->get_config(&cfg) != 0)
    {
        set_status(p, TEXT("Die Einstellungen konnten nicht gelesen werden."));
        return FALSE;
    }
    p->binding[0] = cfg.assist;
    p->binding[1] = cfg.capture;
    config_free(&cfg);
    for (int g = 0; g < GROUP_COUNT; g++)
    {
        show_binding(p, g);
    }
    return TRUE;
}

static const TCHAR *record_label(int g, BOOL recording)
{
    static TCHAR labels[GROUP_COUNT][2][32];
    static BOOL init = FALSE;

    if (!init)
    {
        for (int i = 0; i < GROUP_COUNT; i++)
        {
            _stprintf_s(labels[i][0], 32, TEXT("%s aufnehmen"), group_names[i]);
            _stprintf_s(labels[i][1], 32, TEXT("%s: Abbrechen"), group_names[i]);
        }
        init = TRUE;
    }
    return labels[g][recording ? 1 : 0];
}

static void stop_recording(struct keys_page *p)
{
    if (p->recording >= 0)
    {
        int g = p->recording;
        p->recording = -1;
        ui_hotkey_stop_for(GetParent(p->group_ctl[g][ID_G_RECORD]));
        SetWindowText(p->group_ctl[g][ID_G_RECORD], record_label(g, FALSE));
        show_binding(p, g);
    }
}

static void start_recording(struct keys_page *p, int g)
{
    stop_recording(p);
    if (!ui_hotkey_start(GetParent(p->group_ctl[g][ID_G_RECORD])))
    {
        set_status(p, TEXT("Aufnahme nicht m\u00f6glich. Bitte die manuelle Auswahl nutzen."));
        return;
    }
    p->recording = g;
    SetWindowText(p->group_ctl[g][ID_G_RECORD], record_label(g, TRUE));
    SetWindowText(p->group_ctl[g][ID_G_DISPLAY], TEXT("Kombination dr\u00fccken \u2026 (Esc = Abbrechen)"));
    set_status(p, TEXT("Aufnahme l\u00e4uft: Taste mit Modifier dr\u00fccken. Nach 10 Sekunden ohne Taste endet sie."));
}

/* Reads the manual controls of group g into the binding. */
static void read_manual(struct keys_page *p, int g)
{
    struct key_binding *b = &p->binding[g];
    BYTE mods = 0;
    LRESULT sel;

    if (SendMessage(p->group_ctl[g][ID_G_CTRL], BM_GETCHECK, 0, 0) == BST_CHECKED)
    {
        mods |= KC_CTRL;
    }
    if (SendMessage(p->group_ctl[g][ID_G_SHIFT], BM_GETCHECK, 0, 0) == BST_CHECKED)
    {
        mods |= KC_SHIFT;
    }
    if (SendMessage(p->group_ctl[g][ID_G_ALT], BM_GETCHECK, 0, 0) == BST_CHECKED)
    {
        mods |= KC_ALT;
    }
    if (SendMessage(p->group_ctl[g][ID_G_WIN], BM_GETCHECK, 0, 0) == BST_CHECKED)
    {
        mods |= KC_WIN;
    }
    sel = SendMessage(p->group_ctl[g][ID_G_KEY], CB_GETCURSEL, 0, 0);
    b->combo.mods = mods;
    b->combo.vk = sel >= 0 ? (BYTE)SendMessage(p->group_ctl[g][ID_G_KEY], CB_GETITEMDATA, (WPARAM)sel, 0) : 0;
}

static void apply_bindings(struct keys_page *p)
{
    struct app_config cfg;
    WCHAR err[160] = L"";

    for (int g = 0; g < GROUP_COUNT; g++)
    {
        if (p->binding[g].enabled && p->binding[g].combo.vk == 0)
        {
            TCHAR text[128];
            _stprintf_s(text, _countof(text), TEXT("%s ist aktiv, aber ohne Taste. Bitte eine Kombination w\u00e4hlen."),
                        group_names[g]);
            set_status(p, text);
            return;
        }
    }

    memset(&cfg, 0, sizeof(cfg));
    /* Fresh copy, so macros changed on the other tab are kept. */
    if (p->api == NULL || p->api->get_config(&cfg) != 0)
    {
        set_status(p, TEXT("Die Einstellungen konnten nicht gelesen werden."));
        return;
    }
    cfg.assist = p->binding[0];
    cfg.capture = p->binding[1];
    if (p->api->apply_config(&cfg, err, _countof(err)) != 0)
    {
        TCHAR text[200];
        _stprintf_s(text, _countof(text), TEXT("Nicht \u00fcbernommen: %s"),
                    err[0] != L'\0' ? err : L"Die Einstellungen sind ung\u00fcltig.");
        set_status(p, text);
    }
    else
    {
        update_dirty(p, FALSE);
        set_status(p, TEXT("\u00dcbernommen und gespeichert."));
    }
    config_free(&cfg);
}

static void on_hotkey_done(struct keys_page *p, WPARAM status, LPARAM lparam)
{
    int g = p->recording;

    if (g < 0)
    {
        return;
    }
    p->recording = -1;
    SetWindowText(p->group_ctl[g][ID_G_RECORD], record_label(g, FALSE));

    if (status == UI_HOTKEY_ACCEPTED)
    {
        p->binding[g].combo.mods = (BYTE)LOWORD(lparam);
        p->binding[g].combo.vk = (BYTE)HIWORD(lparam);
        p->binding[g].enabled = TRUE;
        show_binding(p, g);
        update_dirty(p, TRUE);
    }
    else
    {
        show_binding(p, g);
        set_status(p, status == UI_HOTKEY_TIMEOUT
                          ? TEXT("Keine Taste innerhalb von 10 Sekunden. Die Kombination ist unver\u00e4ndert.")
                          : TEXT("Aufnahme abgebrochen. Die Kombination ist unver\u00e4ndert."));
    }
}

static void on_command(struct keys_page *p, HWND hwnd, int id, int code)
{
    (void)hwnd;

    if (id == ID_APPLY || id == IDOK)
    {
        if (p->dirty && code == BN_CLICKED)
        {
            stop_recording(p);
            apply_bindings(p);
        }
        return;
    }
    if (id == ID_RESET && code == BN_CLICKED)
    {
        stop_recording(p);
        if (load_bindings(p))
        {
            update_dirty(p, FALSE);
            set_status(p, TEXT("Gespeicherte Einstellungen wiederhergestellt."));
        }
        return;
    }

    for (int g = 0; g < GROUP_COUNT; g++)
    {
        int what = id - group_id(g, 0);
        if (what < 0 || what > ID_G_KEY)
        {
            continue;
        }
        switch (what)
        {
        case ID_G_ENABLED:
            if (code == BN_CLICKED)
            {
                p->binding[g].enabled = SendMessage(p->group_ctl[g][ID_G_ENABLED], BM_GETCHECK, 0, 0) == BST_CHECKED;
                update_dirty(p, TRUE);
            }
            break;
        case ID_G_RECORD:
            if (code == BN_CLICKED)
            {
                if (p->recording == g)
                {
                    stop_recording(p);
                    set_status(p, TEXT("Aufnahme abgebrochen. Die Kombination ist unver\u00e4ndert."));
                }
                else
                {
                    start_recording(p, g);
                }
            }
            break;
        case ID_G_CLEAR:
            if (code == BN_CLICKED)
            {
                stop_recording(p);
                memset(&p->binding[g].combo, 0, sizeof(p->binding[g].combo));
                p->binding[g].enabled = FALSE;
                show_binding(p, g);
                update_dirty(p, TRUE);
            }
            break;
        case ID_G_CTRL:
        case ID_G_SHIFT:
        case ID_G_ALT:
        case ID_G_WIN:
            if (code == BN_CLICKED)
            {
                stop_recording(p);
                read_manual(p, g);
                show_binding(p, g);
                update_dirty(p, TRUE);
            }
            break;
        case ID_G_KEY:
            if (code == CBN_SELCHANGE)
            {
                stop_recording(p);
                read_manual(p, g);
                show_binding(p, g);
                update_dirty(p, TRUE);
            }
            break;
        }
        return;
    }
}

static HWND make_control(HWND parent, const TCHAR *cls, const TCHAR *text, DWORD style, DWORD ex_style, int x, int y,
                         int w, int h, int id)
{
    HWND hwnd = CreateWindowEx(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, ui_scale(x + PAGE_MARGIN), ui_scale(y + PAGE_MARGIN),
                               ui_scale(w), ui_scale(h), parent, (HMENU)(INT_PTR)id, GetModuleHandle(NULL), NULL);
    if (hwnd != NULL)
    {
        SendMessage(hwnd, WM_SETFONT, (WPARAM)ui_font(), TRUE);
    }
    return hwnd;
}

static BOOL create_controls(struct keys_page *p, HWND hwnd, int width)
{
    static const struct
    {
        const TCHAR *text;
        int id;
        int x;
        int w;
    } mod_checks[] = {{TEXT("Strg"), ID_G_CTRL, 80, 50},
                      {TEXT("Umschalt"), ID_G_SHIFT, 134, 80},
                      {TEXT("Alt"), ID_G_ALT, 218, 46},
                      {TEXT("Win"), ID_G_WIN, 268, 50}};
    const int group_h = 142;
    const int inner_right = width - 12;

    for (int g = 0; g < GROUP_COUNT; g++)
    {
        int top = g * (group_h + 8);
        TCHAR text[64];
        HWND *c = p->group_ctl[g];

        make_control(hwnd, TEXT("BUTTON"), group_names[g], BS_GROUPBOX, 0, 0, top, width, group_h, 0);

        _stprintf_s(text, _countof(text), TEXT("%s aktiv"), group_names[g]);
        c[ID_G_ENABLED] = make_control(hwnd, TEXT("BUTTON"), text, BS_AUTOCHECKBOX | WS_TABSTOP | WS_GROUP, 0, 12,
                                       top + 20, 200, 20, group_id(g, ID_G_ENABLED));

        make_control(hwnd, TEXT("STATIC"), TEXT("Kombination:"), SS_LEFT, 0, 12, top + 52, 80, 18, 0);
        c[ID_G_DISPLAY] = make_control(hwnd, TEXT("STATIC"), TEXT(""), SS_LEFT | SS_CENTERIMAGE | SS_SUNKEN, 0, 96,
                                       top + 48, inner_right - 230 - 8 - 96, 24, group_id(g, ID_G_DISPLAY));
        c[ID_G_RECORD] = make_control(hwnd, TEXT("BUTTON"), record_label(g, FALSE), BS_PUSHBUTTON | WS_TABSTOP, 0,
                                      inner_right - 230, top + 47, 130, 26, group_id(g, ID_G_RECORD));
        _stprintf_s(text, _countof(text), TEXT("%s leeren"), group_names[g]);
        c[ID_G_CLEAR] = make_control(hwnd, TEXT("BUTTON"), text, BS_PUSHBUTTON | WS_TABSTOP, 0, inner_right - 96,
                                     top + 47, 96, 26, group_id(g, ID_G_CLEAR));

        make_control(hwnd, TEXT("STATIC"), TEXT("Manuell:"), SS_LEFT, 0, 12, top + 86, 64, 18, 0);
        for (size_t i = 0; i < _countof(mod_checks); i++)
        {
            c[mod_checks[i].id] = make_control(hwnd, TEXT("BUTTON"), mod_checks[i].text,
                                               BS_AUTOCHECKBOX | WS_TABSTOP, 0, mod_checks[i].x, top + 84,
                                               mod_checks[i].w, 20, group_id(g, mod_checks[i].id));
        }
        make_control(hwnd, TEXT("STATIC"), TEXT("Taste:"), SS_LEFT, 0, 332, top + 86, 40, 18, 0);
        c[ID_G_KEY] = make_control(hwnd, TEXT("COMBOBOX"), TEXT(""),
                                   CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_VSCROLL | WS_TABSTOP, 0, 376, top + 82,
                                   inner_right - 376, 300, group_id(g, ID_G_KEY));
        c[ID_G_NOTE] = make_control(hwnd, TEXT("STATIC"), TEXT(""), SS_LEFT, 0, 12, top + 114, width - 24, 18,
                                    group_id(g, ID_G_NOTE));
        for (int i = 0; i <= ID_G_NOTE; i++)
        {
            if (c[i] == NULL)
            {
                return FALSE;
            }
        }
        fill_key_combo(c[ID_G_KEY]);
    }

    {
        int y = GROUP_COUNT * (group_h + 8) + 4;
        p->apply = make_control(hwnd, TEXT("BUTTON"), TEXT("\u00dcbernehmen"), BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 0, y,
                                110, 28, ID_APPLY);
        p->reset = make_control(hwnd, TEXT("BUTTON"), TEXT("Zur\u00fccksetzen"), BS_PUSHBUTTON | WS_TABSTOP, 0, 118,
                                y, 110, 28, ID_RESET);
        p->status = make_control(hwnd, TEXT("STATIC"), TEXT(""), SS_LEFT | SS_CENTERIMAGE, 0, 240, y, width - 240, 28,
                                 ID_STATUS);
        if (p->apply == NULL || p->reset == NULL || p->status == NULL)
        {
            return FALSE;
        }
    }
    return TRUE;
}

static LRESULT CALLBACK keys_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct keys_page *p = (struct keys_page *)GetWindowLongPtr(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_COMMAND:
        if (p != NULL && p->loaded)
        {
            on_command(p, hwnd, LOWORD(wparam), HIWORD(wparam));
        }
        return 0;
    case UI_WM_HOTKEY_DONE:
        if (p != NULL)
        {
            on_hotkey_done(p, wparam, lparam);
        }
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wparam, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_DESTROY:
        if (p != NULL && p->recording >= 0)
        {
            ui_hotkey_stop_for(hwnd);
        }
        return 0;
    case WM_NCDESTROY:
        free(p);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProc(hwnd, msg, wparam, lparam);
}

HWND ui_keys_page_create(HWND parent, const RECT *rc, const struct app_api *api)
{
    static BOOL registered = FALSE;
    struct keys_page *p;
    HWND hwnd;

    if (!registered)
    {
        WNDCLASSEX wc;
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = keys_page_proc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        wc.lpszClassName = KEYS_PAGE_CLASS;
        if (!RegisterClassEx(&wc))
        {
            return NULL;
        }
        registered = TRUE;
    }

    p = (struct keys_page *)calloc(1, sizeof(*p));
    if (p == NULL)
    {
        return NULL;
    }
    p->api = api;
    p->recording = -1;

    hwnd = CreateWindowEx(WS_EX_CONTROLPARENT, KEYS_PAGE_CLASS, TEXT("Tasten"),
                          WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, rc->left, rc->top, rc->right - rc->left,
                          rc->bottom - rc->top, parent, NULL, GetModuleHandle(NULL), NULL);
    if (hwnd == NULL)
    {
        free(p);
        return NULL;
    }
    SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)p);

    if (!create_controls(p, hwnd, (rc->right - rc->left) * 96 / ui_scale(96) - 2 * PAGE_MARGIN))
    {
        DestroyWindow(hwnd);
        return NULL;
    }
    p->loaded = TRUE;
    if (load_bindings(p))
    {
        update_dirty(p, FALSE);
    }
    else
    {
        EnableWindow(p->apply, FALSE);
        EnableWindow(p->reset, FALSE);
    }
    return hwnd;
}
