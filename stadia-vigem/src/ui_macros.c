/*
 * ui_macros.c -- "Makros" tab: list of macros with on/off checkboxes, new / edit / duplicate / delete,
 * adding the Rocket League templates and recording a new macro. The editor is in ui_macro_edit.c.
 *
 * Every action reads the configuration fresh through app_api, changes it and applies it at once,
 * so the tab never holds a second copy that could go stale against the "Tasten" tab.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tchar.h>
#include <windows.h>
#include <commctrl.h>

#include "app_api.h"
#include "macro_templates.h"
#include "ui_pages.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "comctl32.lib")

#define MACROS_PAGE_CLASS TEXT("StadiaViGEmMacrosPage")

#define PAGE_MARGIN 12 /* 96-dpi pixels around the controls */

#define ID_LIST 200
#define ID_NEW 201
#define ID_RECORD 202
#define ID_EDIT 203
#define ID_DUPLICATE 204
#define ID_DELETE 205
#define ID_TEMPLATES 206
#define ID_STATUS 207

#define ID_TEMPLATE_BASE 5000 /* popup menu: ID_TEMPLATE_BASE + i, ID_TEMPLATE_BASE + count = all */

enum column
{
    COL_NAME,
    COL_TRIGGER,
    COL_TYPE,
    COL_MODE,
    COL_JITTER,
    COL_COUNT
};

struct macros_page
{
    const struct app_api *api;
    HWND list, status;
    HWND btn_new, btn_record, btn_edit, btn_duplicate, btn_delete, btn_templates;
    BOOL populating; /* list is being rebuilt: ignore check state notifications */
    BOOL loaded;
};

static void set_status(struct macros_page *p, const TCHAR *text)
{
    SetWindowText(p->status, text);
}

static BOOL load_config(struct macros_page *p, struct app_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    if (p->api == NULL || p->api->get_config(cfg) != 0)
    {
        set_status(p, TEXT("Die Einstellungen konnten nicht gelesen werden."));
        return FALSE;
    }
    return TRUE;
}

/* Applies cfg. On failure the message is shown and FALSE is returned. */
static BOOL apply_config(struct macros_page *p, const struct app_config *cfg)
{
    WCHAR err[200] = L"";

    if (p->api->apply_config(cfg, err, _countof(err)) != 0)
    {
        TCHAR text[260];
        _stprintf_s(text, _countof(text), TEXT("Nicht \u00fcbernommen: %ls"),
                    err[0] != L'\0' ? err : L"Die Einstellungen sind ung\u00fcltig.");
        set_status(p, text);
        return FALSE;
    }
    return TRUE;
}

/* Macro index of the selected row, -1 if none. */
static int selected_index(const struct macros_page *p)
{
    int row = ListView_GetNextItem(p->list, -1, LVNI_SELECTED);
    LVITEM item;

    if (row < 0)
    {
        return -1;
    }
    memset(&item, 0, sizeof(item));
    item.mask = LVIF_PARAM;
    item.iItem = row;
    if (!ListView_GetItem(p->list, &item))
    {
        return -1;
    }
    return (int)item.lParam;
}

static void update_buttons(const struct macros_page *p)
{
    BOOL has = selected_index(p) >= 0;

    EnableWindow(p->btn_edit, has);
    EnableWindow(p->btn_duplicate, has);
    EnableWindow(p->btn_delete, has);
}

static void set_cell(HWND list, int row, int col, const WCHAR *text)
{
    ListView_SetItemText(list, row, col, (LPWSTR)text);
}

static void fill_row(HWND list, int row, const struct macro *m)
{
    WCHAR text[160];

    set_cell(list, row, COL_TRIGGER, ui_trigger_name(m->trigger));
    if (m->type == MACRO_KEYS)
    {
        WCHAR keys[96];
        ui_hotkey_format(&m->keys, keys, _countof(keys));
        set_cell(list, row, COL_TYPE, L"Tastenkombination");
        set_cell(list, row, COL_MODE, keys); /* what the trigger sends, in place of once/repeat */
        set_cell(list, row, COL_JITTER, L"\u2013");
        return;
    }
    set_cell(list, row, COL_TYPE, L"Controller-Makro");
    set_cell(list, row, COL_MODE, m->mode == MACRO_REPEAT ? L"Wiederholen" : L"Einmal");
    if (m->jitter_ms == 0)
    {
        set_cell(list, row, COL_JITTER, L"aus");
    }
    else
    {
        swprintf_s(text, _countof(text), L"\u00b1 %d ms", (int)m->jitter_ms);
        set_cell(list, row, COL_JITTER, text);
    }
}

/* Rebuilds the list from the stored configuration; select = macro index to select, -1 keeps nothing selected. */
static void refresh_list(struct macros_page *p, int select)
{
    struct app_config cfg;

    if (!load_config(p, &cfg))
    {
        return;
    }
    p->populating = TRUE;
    ListView_DeleteAllItems(p->list);
    for (int i = 0; i < cfg.macro_count; i++)
    {
        LVITEM item;

        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = i;
        item.pszText = cfg.macros[i].name;
        item.lParam = i;
        if (ListView_InsertItem(p->list, &item) < 0)
        {
            continue;
        }
        fill_row(p->list, i, &cfg.macros[i]);
        ListView_SetCheckState(p->list, i, cfg.macros[i].enabled);
    }
    if (select >= 0 && select < cfg.macro_count)
    {
        ListView_SetItemState(p->list, select, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(p->list, select, FALSE);
    }
    p->populating = FALSE;
    update_buttons(p);
    config_free(&cfg);
}

/* ---- actions -------------------------------------------------------------------------------- */

static void edit_macro(struct macros_page *p, int index, BOOL record_now)
{
    struct app_config cfg;

    if (!load_config(p, &cfg))
    {
        return;
    }
    if (index < 0 || index > cfg.macro_count)
    {
        config_free(&cfg);
        return;
    }
    if (index == cfg.macro_count && cfg.macro_count >= MACRO_MAX_MACROS)
    {
        TCHAR text[80];
        _stprintf_s(text, _countof(text), TEXT("H\u00f6chstens %d Makros m\u00f6glich."), MACRO_MAX_MACROS);
        set_status(p, text);
        config_free(&cfg);
        return;
    }
    if (ui_macro_edit(GetAncestor(p->list, GA_ROOT), p->api, &cfg, index, record_now))
    {
        set_status(p, TEXT("\u00dcbernommen und gespeichert."));
        refresh_list(p, index);
    }
    else
    {
        refresh_list(p, index < cfg.macro_count ? index : -1);
    }
    config_free(&cfg);
}

static void duplicate_macro(struct macros_page *p, int index)
{
    struct app_config cfg;
    struct macro copy;

    if (!load_config(p, &cfg))
    {
        return;
    }
    if (index < 0 || index >= cfg.macro_count)
    {
        config_free(&cfg);
        return;
    }
    if (cfg.macro_count >= MACRO_MAX_MACROS)
    {
        TCHAR text[80];
        _stprintf_s(text, _countof(text), TEXT("H\u00f6chstens %d Makros m\u00f6glich."), MACRO_MAX_MACROS);
        set_status(p, text);
        config_free(&cfg);
        return;
    }
    copy = cfg.macros[index];
    /* The copy starts switched off, so it can never collide with the trigger of the original. */
    copy.enabled = FALSE;
    {
        WCHAR name[MACRO_MAX_NAME];
        swprintf_s(name, _countof(name), L"%.*ls (Kopie)", MACRO_MAX_NAME - 1 - 9, copy.name);
        wcscpy_s(copy.name, _countof(copy.name), name);
    }
    if (ui_config_put_macro(&cfg, cfg.macro_count, &copy) && apply_config(p, &cfg))
    {
        set_status(p, TEXT("Makro dupliziert. Die Kopie ist ausgeschaltet."));
        refresh_list(p, cfg.macro_count - 1);
    }
    config_free(&cfg);
}

static void delete_macro(struct macros_page *p, int index)
{
    struct app_config cfg;
    TCHAR text[140];

    if (!load_config(p, &cfg))
    {
        return;
    }
    if (index < 0 || index >= cfg.macro_count)
    {
        config_free(&cfg);
        return;
    }
    _stprintf_s(text, _countof(text), TEXT("Makro \u201e%ls\u201c l\u00f6schen?"), cfg.macros[index].name);
    if (MessageBox(GetAncestor(p->list, GA_ROOT), text, TEXT("Makro l\u00f6schen"), MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES)
    {
        ui_config_remove_macro(&cfg, index);
        if (apply_config(p, &cfg))
        {
            set_status(p, TEXT("Makro gel\u00f6scht."));
            refresh_list(p, cfg.macro_count > 0 ? (index < cfg.macro_count ? index : cfg.macro_count - 1) : -1);
        }
    }
    config_free(&cfg);
}

static BOOL name_taken(const struct app_config *cfg, const WCHAR *name)
{
    for (int j = 0; j < cfg->macro_count; j++)
    {
        if (wcscmp(cfg->macros[j].name, name) == 0)
        {
            return TRUE;
        }
    }
    return FALSE;
}

/* Adds template i (or all templates for i < 0) to the configuration, disabled and without a trigger. */
static void add_templates(struct macros_page *p, int only)
{
    struct app_config cfg;
    int count = macro_templates_count();
    int added = 0;
    int first = only >= 0 ? only : 0;
    int last = only >= 0 ? only + 1 : count;

    if (!load_config(p, &cfg))
    {
        return;
    }
    for (int i = first; i < last; i++)
    {
        struct macro m;
        BOOL ok;

        memset(&m, 0, sizeof(m));
        if (macro_templates_get(i, &m) != 0)
        {
            continue;
        }
        /* Same name already there: number the new one, so the list stays readable. */
        {
            WCHAR base[MACRO_MAX_NAME];

            wcscpy_s(base, _countof(base), m.name);
            base[MACRO_MAX_NAME - 8] = L'\0'; /* room for " (99)" */
            for (int n = 1; n <= 99; n++)
            {
                if (n == 1)
                {
                    wcscpy_s(m.name, _countof(m.name), base);
                }
                else
                {
                    swprintf_s(m.name, _countof(m.name), L"%ls (%d)", base, n);
                }
                if (!name_taken(&cfg, m.name))
                {
                    break;
                }
            }
        }
        m.enabled = FALSE;
        m.trigger = 0;
        ok = cfg.macro_count < MACRO_MAX_MACROS && ui_config_put_macro(&cfg, cfg.macro_count, &m);
        free(m.steps);
        if (!ok)
        {
            set_status(p, TEXT("Nicht alle Vorlagen konnten hinzugef\u00fcgt werden (Makro-Grenze)."));
            break;
        }
        added++;
    }
    if (added > 0 && apply_config(p, &cfg))
    {
        TCHAR text[120];
        _stprintf_s(text, _countof(text), TEXT("%d Vorlage(n) hinzugef\u00fcgt. Sie sind ausgeschaltet und haben keine Ausl\u00f6ser-Taste."),
                    added);
        set_status(p, text);
        refresh_list(p, cfg.macro_count - 1);
    }
    config_free(&cfg);
}

static void show_template_menu(struct macros_page *p)
{
    HMENU menu = CreatePopupMenu();
    RECT rc;
    int count = macro_templates_count();
    UINT cmd;

    if (menu == NULL)
    {
        return;
    }
    if (count <= 0)
    {
        AppendMenu(menu, MF_STRING | MF_GRAYED, 0, TEXT("Keine Vorlagen verf\u00fcgbar"));
    }
    else
    {
        for (int i = 0; i < count; i++)
        {
            struct macro m;
            memset(&m, 0, sizeof(m));
            if (macro_templates_get(i, &m) == 0)
            {
                AppendMenu(menu, MF_STRING, (UINT_PTR)(ID_TEMPLATE_BASE + i), m.name);
                free(m.steps);
            }
        }
        if (count > 1)
        {
            AppendMenu(menu, MF_SEPARATOR, 0, NULL);
            AppendMenu(menu, MF_STRING, (UINT_PTR)(ID_TEMPLATE_BASE + count), TEXT("Alle Vorlagen hinzuf\u00fcgen"));
        }
    }
    GetWindowRect(p->btn_templates, &rc);
    cmd = (UINT)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, rc.left, rc.bottom, 0,
                               GetParent(p->list), NULL);
    DestroyMenu(menu);
    if (cmd >= ID_TEMPLATE_BASE)
    {
        int i = (int)(cmd - ID_TEMPLATE_BASE);
        add_templates(p, i >= count ? -1 : i);
    }
}

/* A checkbox was clicked: store it at once; on a conflict the check mark is taken back. */
static void on_check_changed(struct macros_page *p, int row, BOOL checked)
{
    struct app_config cfg;
    LVITEM item;
    int index;

    memset(&item, 0, sizeof(item));
    item.mask = LVIF_PARAM;
    item.iItem = row;
    if (!ListView_GetItem(p->list, &item) || !load_config(p, &cfg))
    {
        return;
    }
    index = (int)item.lParam;
    if (index >= 0 && index < cfg.macro_count && (BOOL)cfg.macros[index].enabled != checked)
    {
        struct macro *m = &cfg.macros[index];
        BOOL ok = FALSE;

        if (checked && m->trigger == 0)
        {
            set_status(p, TEXT("Erst im Editor eine Ausl\u00f6ser-Taste w\u00e4hlen, dann l\u00e4sst sich das Makro einschalten."));
        }
        else if (checked && m->type == MACRO_KEYS && m->keys.vk == 0)
        {
            set_status(p, TEXT("Erst im Editor eine Tastenkombination w\u00e4hlen, dann l\u00e4sst sich das Makro einschalten."));
        }
        else
        {
            m->enabled = checked;
            ok = apply_config(p, &cfg);
            if (ok)
            {
                TCHAR text[140];
                _stprintf_s(text, _countof(text), TEXT("Makro \u201e%ls\u201c ist jetzt %s."), m->name,
                            checked ? TEXT("an") : TEXT("aus"));
                set_status(p, text);
            }
        }
        if (!ok)
        {
            p->populating = TRUE;
            ListView_SetCheckState(p->list, row, !checked);
            p->populating = FALSE;
        }
    }
    config_free(&cfg);
}

static LRESULT on_notify(struct macros_page *p, NMHDR *header)
{
    if (header->idFrom != ID_LIST || p->populating)
    {
        return 0;
    }
    switch (header->code)
    {
    case LVN_ITEMCHANGED:
    {
        const NMLISTVIEW *nm = (const NMLISTVIEW *)header;

        if (nm->uChanged & LVIF_STATE)
        {
            if ((nm->uNewState ^ nm->uOldState) & LVIS_SELECTED)
            {
                update_buttons(p);
            }
            if (((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK) != 0 && (nm->uOldState & LVIS_STATEIMAGEMASK) != 0 &&
                (nm->uNewState & LVIS_STATEIMAGEMASK) != 0)
            {
                on_check_changed(p, nm->iItem, ((nm->uNewState & LVIS_STATEIMAGEMASK) >> 12) == 2);
            }
        }
        break;
    }
    case LVN_ITEMACTIVATE:
    {
        int index = selected_index(p);
        if (index >= 0)
        {
            edit_macro(p, index, FALSE);
        }
        break;
    }
    case LVN_KEYDOWN:
        if (((const NMLVKEYDOWN *)header)->wVKey == VK_DELETE && selected_index(p) >= 0)
        {
            delete_macro(p, selected_index(p));
        }
        break;
    }
    return 0;
}

static void on_command(struct macros_page *p, int id, int code)
{
    if (code != BN_CLICKED)
    {
        return;
    }
    switch (id)
    {
    case ID_NEW:
    {
        struct app_config cfg;
        int count = 0;

        if (load_config(p, &cfg))
        {
            count = cfg.macro_count;
            config_free(&cfg);
            edit_macro(p, count, FALSE);
        }
        break;
    }
    case ID_RECORD:
    {
        struct app_config cfg;

        if (load_config(p, &cfg))
        {
            int count = cfg.macro_count;
            config_free(&cfg);
            edit_macro(p, count, TRUE);
        }
        break;
    }
    case ID_EDIT:
    case IDOK:
    {
        int index = selected_index(p);
        if (index >= 0 && (id == ID_EDIT || GetFocus() == p->list))
        {
            edit_macro(p, index, FALSE);
        }
        break;
    }
    case ID_DUPLICATE:
        duplicate_macro(p, selected_index(p));
        break;
    case ID_DELETE:
        delete_macro(p, selected_index(p));
        break;
    case ID_TEMPLATES:
        show_template_menu(p);
        break;
    }
}

/* ---- window --------------------------------------------------------------------------------- */

static HWND make_control(HWND parent, const TCHAR *cls, const TCHAR *text, DWORD style, DWORD ex_style, int x, int y,
                         int w, int h, int id)
{
    HWND hwnd = CreateWindowEx(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, ui_scale(x + PAGE_MARGIN),
                               ui_scale(y + PAGE_MARGIN), ui_scale(w), ui_scale(h), parent, (HMENU)(INT_PTR)id,
                               GetModuleHandle(NULL), NULL);
    if (hwnd != NULL)
    {
        SendMessage(hwnd, WM_SETFONT, (WPARAM)ui_font(), TRUE);
    }
    return hwnd;
}

static BOOL create_controls(struct macros_page *p, HWND hwnd, int width)
{
    static const struct
    {
        const TCHAR *text;
        int width;
    } columns[COL_COUNT] = {{TEXT("Name"), 130}, {TEXT("Ausl\u00f6ser"), 125}, {TEXT("Typ"), 130}, {TEXT("Modus"), 110}, {TEXT("Zufall"), 75}};
    const int list_h = 196;
    int y = list_h + 8;
    int total = 0;

    p->list = make_control(hwnd, WC_LISTVIEW, TEXT("Makros"),
                           LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP | WS_GROUP, WS_EX_CLIENTEDGE, 0, 0,
                           width, list_h, ID_LIST);
    if (p->list == NULL)
    {
        return FALSE;
    }
    ListView_SetExtendedListViewStyle(p->list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    for (int c = 0; c < COL_COUNT; c++)
    {
        total += columns[c].width;
    }
    for (int c = 0; c < COL_COUNT; c++)
    {
        LVCOLUMN col;
        int w = columns[c].width;

        /* The list is about as wide as the columns; scale them to the page width, the checkbox needs ~22 px. */
        w = w * (width - 22 - 20) / total;
        memset(&col, 0, sizeof(col));
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
        col.pszText = (LPTSTR)columns[c].text;
        col.cx = ui_scale(w);
        col.iSubItem = c;
        ListView_InsertColumn(p->list, c, &col);
    }

    p->btn_new = make_control(hwnd, TEXT("BUTTON"), TEXT("Neu"), BS_PUSHBUTTON | WS_TABSTOP, 0, 0, y, 70, 26, ID_NEW);
    p->btn_record = make_control(hwnd, TEXT("BUTTON"), TEXT("Neu aufnehmen"), BS_PUSHBUTTON | WS_TABSTOP, 0, 78, y, 110, 26, ID_RECORD);
    p->btn_edit = make_control(hwnd, TEXT("BUTTON"), TEXT("Bearbeiten"), BS_PUSHBUTTON | WS_TABSTOP, 0, 196, y, 90, 26, ID_EDIT);
    p->btn_duplicate = make_control(hwnd, TEXT("BUTTON"), TEXT("Duplizieren"), BS_PUSHBUTTON | WS_TABSTOP, 0, 294, y, 90, 26, ID_DUPLICATE);
    p->btn_delete = make_control(hwnd, TEXT("BUTTON"), TEXT("L\u00f6schen"), BS_PUSHBUTTON | WS_TABSTOP, 0, 392, y, 80, 26, ID_DELETE);
    y += 34;
    p->btn_templates = make_control(hwnd, TEXT("BUTTON"), TEXT("Vorlagen hinzuf\u00fcgen \u2026"), BS_PUSHBUTTON | WS_TABSTOP, 0, 0, y,
                                    170, 26, ID_TEMPLATES);
    y += 34;
    p->status = make_control(hwnd, TEXT("STATIC"), TEXT(""), SS_LEFT, 0, 0, y, width, 36, ID_STATUS);
    return p->btn_new != NULL && p->btn_record != NULL && p->btn_edit != NULL && p->btn_duplicate != NULL &&
           p->btn_delete != NULL && p->btn_templates != NULL && p->status != NULL;
}

static LRESULT CALLBACK macros_page_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct macros_page *p = (struct macros_page *)GetWindowLongPtr(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_COMMAND:
        if (p != NULL && p->loaded)
        {
            on_command(p, LOWORD(wparam), HIWORD(wparam));
        }
        return 0;
    case WM_NOTIFY:
        if (p != NULL && p->loaded)
        {
            return on_notify(p, (NMHDR *)lparam);
        }
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        SetBkMode((HDC)wparam, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_NCDESTROY:
        free(p);
        SetWindowLongPtr(hwnd, GWLP_USERDATA, 0);
        break;
    }
    return DefWindowProc(hwnd, msg, wparam, lparam);
}

HWND ui_macros_page_create(HWND parent, const RECT *rc, const struct app_api *api)
{
    static BOOL registered = FALSE;
    struct macros_page *p;
    HWND hwnd;

    if (!registered)
    {
        WNDCLASSEX wc;
        INITCOMMONCONTROLSEX icc = {.dwSize = sizeof(icc), .dwICC = ICC_LISTVIEW_CLASSES};

        InitCommonControlsEx(&icc);
        memset(&wc, 0, sizeof(wc));
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = macros_page_proc;
        wc.hInstance = GetModuleHandle(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        wc.lpszClassName = MACROS_PAGE_CLASS;
        if (!RegisterClassEx(&wc))
        {
            return NULL;
        }
        registered = TRUE;
    }

    p = (struct macros_page *)calloc(1, sizeof(*p));
    if (p == NULL)
    {
        return NULL;
    }
    p->api = api;

    hwnd = CreateWindowEx(WS_EX_CONTROLPARENT, MACROS_PAGE_CLASS, TEXT("Makros"),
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
    refresh_list(p, -1);
    return hwnd;
}
