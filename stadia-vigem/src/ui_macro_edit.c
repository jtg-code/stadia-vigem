/*
 * ui_macro_edit.c -- Macro editor (modal window) and the macro helpers shared with the macro tab.
 *
 * The editor is a popup window owned by the settings window. It runs its own message loop with
 * IsDialogMessage (Tab, Esc, Enter) and passes WM_QUIT on, so "Quit" in the tray menu still works.
 * Steps are edited as text (steps_parse / steps_format). Every change is checked live: the first
 * error line and the trigger conflicts are shown in the message line and block "Uebernehmen".
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tchar.h>
#include <windows.h>
#include <commctrl.h>

#include "app_api.h"
#include "macro_rec.h"
#include "ui_pages.h"

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "comctl32.lib")

#define EDIT_CLASS TEXT("StadiaViGEmMacroEdit")

/* Control ids. */
#define ID_NAME 101
#define ID_ENABLED 102
#define ID_TYPE 103
#define ID_TRIGGER 104
#define ID_MODE 105
#define ID_JITTER 106
#define ID_JITTER_UD 107
#define ID_STEPS 110
#define ID_CHECK 112
#define ID_REC 113
#define ID_REC_STATUS 114
#define ID_KEYS_DISPLAY 120
#define ID_KEYS_REC 121
#define ID_KEYS_CLEAR 122
#define ID_KEYS_NOTE 123
#define ID_MSG 130

#define TIMER_REC 1
#define WM_EDIT_START_REC (WM_APP + 51)

#define CLIENT_W 520 /* 96-dpi pixels */
#define CLIENT_H 512
#define STEPS_TEXT_LIMIT 200000

static const struct
{
    DWORD button;
    const WCHAR *name;
} trigger_table[] = {{0, L"(keine)"},
                     {STADIA_BUTTON_A, L"A"},
                     {STADIA_BUTTON_B, L"B"},
                     {STADIA_BUTTON_X, L"X"},
                     {STADIA_BUTTON_Y, L"Y"},
                     {STADIA_BUTTON_LB, L"LB"},
                     {STADIA_BUTTON_RB, L"RB"},
                     {STADIA_BUTTON_LS, L"LS"},
                     {STADIA_BUTTON_RS, L"RS"},
                     {STADIA_BUTTON_UP, L"Steuerkreuz oben"},
                     {STADIA_BUTTON_DOWN, L"Steuerkreuz unten"},
                     {STADIA_BUTTON_LEFT, L"Steuerkreuz links"},
                     {STADIA_BUTTON_RIGHT, L"Steuerkreuz rechts"},
                     {STADIA_BUTTON_MENU, L"Men\u00fc"},
                     {STADIA_BUTTON_OPTIONS, L"Optionen"},
                     {STADIA_BUTTON_STADIA_BTN, L"Stadia"},
                     {STADIA_BUTTON_ASSIST, L"Assist"},
                     {STADIA_BUTTON_CAPTURE, L"Capture"}};

int ui_trigger_count(void)
{
    return (int)_countof(trigger_table);
}

DWORD ui_trigger_value(int i)
{
    return (i >= 0 && i < ui_trigger_count()) ? trigger_table[i].button : 0;
}

const WCHAR *ui_trigger_name(DWORD stadia_button)
{
    for (int i = 0; i < ui_trigger_count(); i++)
    {
        if (trigger_table[i].button == stadia_button)
        {
            return trigger_table[i].name;
        }
    }
    return L"?";
}

BOOL ui_config_put_macro(struct app_config *cfg, int index, const struct macro *m)
{
    struct macro copy;

    if (cfg == NULL || m == NULL || index < 0 || index > cfg->macro_count)
    {
        return FALSE;
    }
    copy = *m;
    copy.steps = NULL;
    if (m->step_count > 0)
    {
        size_t bytes = (size_t)m->step_count * sizeof(struct macro_step);
        copy.steps = (struct macro_step *)malloc(bytes);
        if (copy.steps == NULL)
        {
            return FALSE;
        }
        memcpy(copy.steps, m->steps, bytes);
    }

    if (index == cfg->macro_count)
    {
        struct macro *grown = (struct macro *)realloc(cfg->macros, ((size_t)cfg->macro_count + 1) * sizeof(struct macro));
        if (grown == NULL)
        {
            free(copy.steps);
            return FALSE;
        }
        cfg->macros = grown;
        cfg->macros[index] = copy;
        cfg->macro_count++;
    }
    else
    {
        free(cfg->macros[index].steps);
        cfg->macros[index] = copy;
    }
    return TRUE;
}

void ui_config_remove_macro(struct app_config *cfg, int index)
{
    if (cfg == NULL || index < 0 || index >= cfg->macro_count)
    {
        return;
    }
    free(cfg->macros[index].steps);
    memmove(&cfg->macros[index], &cfg->macros[index + 1], (size_t)(cfg->macro_count - index - 1) * sizeof(struct macro));
    cfg->macro_count--;
    memset(&cfg->macros[cfg->macro_count], 0, sizeof(struct macro));
}

struct editor
{
    HWND hwnd;
    HWND owner;
    const struct app_api *api;
    const struct app_config *cfg; /* snapshot taken by the caller, not owned */
    int index;
    struct macro base;  /* the macro at open time (template id, steps for the first text) */
    struct key_combo keys;
    BOOL ready;     /* controls exist and are filled: change notifications count */
    BOOL done;
    BOOL accepted;
    BOOL recording;
    BOOL msg_error;
    BOOL record_now;
    HFONT mono;
    HWND name, enabled, type, trigger, mode, jitter, updown, steps, check, rec, rec_status;
    HWND keys_label, keys_display, keys_rec, keys_clear, keys_note;
    HWND steps_label, steps_help, msg, ok, cancel;
};

static HWND make(struct editor *ed, const TCHAR *cls, const TCHAR *text, DWORD style, DWORD ex_style, int x, int y, int w,
                 int h, int id)
{
    HWND hwnd = CreateWindowEx(ex_style, cls, text, WS_CHILD | WS_VISIBLE | style, ui_scale(x), ui_scale(y), ui_scale(w),
                               ui_scale(h), ed->hwnd, (HMENU)(INT_PTR)id, GetModuleHandle(NULL), NULL);
    if (hwnd != NULL)
    {
        SendMessage(hwnd, WM_SETFONT, (WPARAM)ui_font(), TRUE);
    }
    return hwnd;
}

static void add_item(HWND combo, const TCHAR *text)
{
    SendMessage(combo, CB_ADDSTRING, 0, (LPARAM)text);
}

static int read_jitter(const struct editor *ed)
{
    TCHAR text[16];
    int v;

    GetWindowText(ed->jitter, text, _countof(text));
    v = _ttoi(text);
    if (v < 0)
    {
        v = 0;
    }
    if (v > MACRO_JITTER_MAX_MS)
    {
        v = MACRO_JITTER_MAX_MS;
    }
    return v;
}

static void set_jitter(struct editor *ed, int v)
{
    TCHAR text[16];

    _stprintf_s(text, _countof(text), TEXT("%d"), v);
    SetWindowText(ed->jitter, text);
}

/* Steps text with CR LF as the edit control needs it. */
static void set_steps_text(struct editor *ed, const struct macro *m)
{
    WCHAR *plain = NULL;
    WCHAR *out;
    size_t n = 0;

    if (steps_format(m, &plain) != 0 || plain == NULL)
    {
        SetWindowText(ed->steps, TEXT(""));
        return;
    }
    for (const WCHAR *s = plain; *s != L'\0'; s++)
    {
        n += (*s == L'\n') ? 2 : 1;
    }
    out = (WCHAR *)malloc((n + 1) * sizeof(WCHAR));
    if (out != NULL)
    {
        WCHAR *d = out;
        for (const WCHAR *s = plain; *s != L'\0'; s++)
        {
            if (*s == L'\n')
            {
                *d++ = L'\r';
            }
            *d++ = *s;
        }
        *d = L'\0';
        SetWindowText(ed->steps, out);
        free(out);
    }
    free(plain);
}

/* Steps text without CR; the caller frees it. */
static WCHAR *get_steps_text(const struct editor *ed)
{
    int len = GetWindowTextLength(ed->steps);
    WCHAR *text = (WCHAR *)calloc((size_t)len + 2, sizeof(WCHAR));
    WCHAR *d;

    if (text == NULL)
    {
        return NULL;
    }
    GetWindowText(ed->steps, text, len + 1);
    d = text;
    for (const WCHAR *s = text; *s != L'\0'; s++)
    {
        if (*s != L'\r')
        {
            *d++ = *s;
        }
    }
    *d = L'\0';
    return text;
}

static void show_keys(struct editor *ed)
{
    WCHAR text[96];
    const TCHAR *note = TEXT("");

    ui_hotkey_format(&ed->keys, text, _countof(text));
    SetWindowText(ed->keys_display, text);
    if (ed->keys.mods == KC_WIN && ed->keys.vk == 'L')
    {
        note = TEXT("Win+L sperrt den Rechner und kann nicht gesendet werden.");
    }
    else if (ed->keys.mods == (KC_CTRL | KC_ALT) && ed->keys.vk == VK_DELETE)
    {
        note = TEXT("Strg+Alt+Entf kann nicht gesendet werden.");
    }
    SetWindowText(ed->keys_note, note);
}

static BOOL is_keys_type(const struct editor *ed)
{
    return SendMessage(ed->type, CB_GETCURSEL, 0, 0) == 1;
}

/* Shows the controls of the chosen type; controller-only fields are disabled for key combinations. */
static void apply_type_layout(struct editor *ed)
{
    BOOL keys = is_keys_type(ed);
    int sw_controller = keys ? SW_HIDE : SW_SHOW;
    int sw_keys = keys ? SW_SHOW : SW_HIDE;

    ShowWindow(ed->steps_label, sw_controller);
    ShowWindow(ed->steps_help, sw_controller);
    ShowWindow(ed->steps, sw_controller);
    ShowWindow(ed->check, sw_controller);
    ShowWindow(ed->rec, sw_controller);
    ShowWindow(ed->rec_status, sw_controller);
    ShowWindow(ed->keys_label, sw_keys);
    ShowWindow(ed->keys_display, sw_keys);
    ShowWindow(ed->keys_rec, sw_keys);
    ShowWindow(ed->keys_clear, sw_keys);
    ShowWindow(ed->keys_note, sw_keys);
    EnableWindow(ed->mode, !keys);
    EnableWindow(ed->jitter, !keys);
    EnableWindow(ed->updown, !keys);
}

static void set_message(struct editor *ed, const TCHAR *text, BOOL error)
{
    ed->msg_error = error;
    SetWindowText(ed->msg, text);
    InvalidateRect(ed->msg, NULL, TRUE);
}

/*
 * Reads the controls into out (out->steps is allocated for controller macros, the caller frees it).
 * Returns 0, or -1 if the steps text is invalid (d tells the line).
 */
static int read_macro(const struct editor *ed, struct macro *out, struct parse_diag *d)
{
    memset(out, 0, sizeof(*out));
    memset(d, 0, sizeof(*d));
    GetWindowText(ed->name, out->name, MACRO_MAX_NAME);
    out->type = is_keys_type(ed) ? MACRO_KEYS : MACRO_CONTROLLER;
    out->enabled = SendMessage(ed->enabled, BM_GETCHECK, 0, 0) == BST_CHECKED;
    out->trigger = ui_trigger_value((int)SendMessage(ed->trigger, CB_GETCURSEL, 0, 0));
    out->mode = SendMessage(ed->mode, CB_GETCURSEL, 0, 0) == 1 ? MACRO_REPEAT : MACRO_ONCE;
    out->jitter_ms = (BYTE)read_jitter(ed);
    out->keys = ed->keys;
    wcscpy_s(out->template_id, _countof(out->template_id), ed->base.template_id);
    if (out->type == MACRO_CONTROLLER)
    {
        WCHAR *text = get_steps_text(ed);
        int rc;

        if (text == NULL)
        {
            swprintf_s(d->msg, _countof(d->msg), L"Zu wenig Speicher.");
            return -1;
        }
        rc = steps_parse(text, out, d);
        free(text);
        if (rc != 0 && d->msg[0] == L'\0')
        {
            swprintf_s(d->msg, _countof(d->msg), L"Zu wenig Speicher.");
        }
        return rc;
    }
    return 0;
}

static BOOL name_blank(const WCHAR *name)
{
    for (; *name != L'\0'; name++)
    {
        if (*name != L' ' && *name != L'\t')
        {
            return FALSE;
        }
    }
    return TRUE;
}

/* Candidate configuration: the snapshot with this macro replaced (or appended). */
static BOOL build_candidate(const struct editor *ed, const struct macro *m, struct app_config *cand)
{
    memset(cand, 0, sizeof(*cand));
    if (config_clone(ed->cfg, cand) != 0)
    {
        config_free(cand);
        return FALSE;
    }
    if (!ui_config_put_macro(cand, ed->index, m))
    {
        config_free(cand);
        return FALSE;
    }
    return TRUE;
}

static void select_line(struct editor *ed, int line)
{
    LRESULT start = SendMessage(ed->steps, EM_LINEINDEX, (WPARAM)(line - 1), 0);

    if (start >= 0)
    {
        LRESULT len = SendMessage(ed->steps, EM_LINELENGTH, (WPARAM)start, 0);
        SendMessage(ed->steps, EM_SETSEL, (WPARAM)start, (LPARAM)(start + len));
        SendMessage(ed->steps, EM_SCROLLCARET, 0, 0);
    }
}

/* Checks the steps text and the candidate configuration, shows the result and (un)locks "Uebernehmen". */
static void refresh_state(struct editor *ed, BOOL mark_error_line)
{
    struct macro m;
    struct parse_diag d;
    TCHAR text[300];
    BOOL ok = FALSE;
    int rc;

    if (!ed->ready)
    {
        return;
    }
    rc = read_macro(ed, &m, &d);
    if (ed->recording)
    {
        free(m.steps);
        EnableWindow(ed->ok, FALSE);
        return;
    }
    if (rc != 0)
    {
        if (d.line > 0)
        {
            _stprintf_s(text, _countof(text), TEXT("Schritte ung\u00fcltig \u2013 Zeile %d: %ls"), d.line, d.msg);
        }
        else
        {
            _stprintf_s(text, _countof(text), TEXT("Schritte ung\u00fcltig: %ls"), d.msg);
        }
        set_message(ed, text, TRUE);
        if (mark_error_line && d.line > 0)
        {
            select_line(ed, d.line);
        }
    }
    else if (name_blank(m.name))
    {
        set_message(ed, TEXT("Bitte einen Namen eingeben."), TRUE);
    }
    else if (m.enabled && m.trigger == 0)
    {
        set_message(ed, TEXT("Ein aktives Makro braucht eine Ausl\u00f6ser-Taste."), TRUE);
    }
    else if (m.enabled && m.type == MACRO_KEYS && m.keys.vk == 0)
    {
        set_message(ed, TEXT("Ein aktives Makro braucht eine Tastenkombination."), TRUE);
    }
    else
    {
        struct app_config cand;
        struct parse_diag v;

        if (!build_candidate(ed, &m, &cand))
        {
            set_message(ed, TEXT("Zu wenig Speicher."), TRUE);
        }
        else
        {
            if (config_validate(&cand, &v) == 0)
            {
                ok = TRUE;
                if (m.type == MACRO_KEYS)
                {
                    set_message(ed, TEXT("Gepr\u00fcft: Tastenkombination in Ordnung."), FALSE);
                }
                else
                {
                    DWORD total = 0;
                    for (int i = 0; i < m.step_count; i++)
                    {
                        total += m.steps[i].delay_ms;
                    }
                    _stprintf_s(text, _countof(text), TEXT("Gepr\u00fcft: %d Schritte, Gesamtdauer %lu ms."), m.step_count,
                                (unsigned long)total);
                    set_message(ed, text, FALSE);
                }
            }
            else
            {
                _stprintf_s(text, _countof(text), TEXT("Nicht m\u00f6glich: %ls"), v.msg);
                set_message(ed, text, TRUE);
            }
            config_free(&cand);
        }
    }
    free(m.steps);
    EnableWindow(ed->ok, ok);
}

/* ---- recording of steps (app_api) ----------------------------------------------------------- */

static void rec_show_status(struct editor *ed, const TCHAR *text)
{
    SetWindowText(ed->rec_status, text);
}

static void rec_ui(struct editor *ed, BOOL on)
{
    SetWindowText(ed->rec, on ? TEXT("Stopp") : TEXT("Aufnehmen"));
    SendMessage(ed->steps, EM_SETREADONLY, on, 0);
    EnableWindow(ed->check, !on);
    EnableWindow(ed->type, !on);
}

/* Ends a running recording; keep = take the steps over into the text. */
static void rec_end(struct editor *ed, BOOL keep)
{
    struct macro rec;
    int rc;

    if (!ed->recording)
    {
        return;
    }
    KillTimer(ed->hwnd, TIMER_REC);
    ed->recording = FALSE;
    rec_ui(ed, FALSE);

    memset(&rec, 0, sizeof(rec));
    rc = ed->api != NULL ? ed->api->rec_stop(&rec) : -1;
    if (rc == 0 && keep && rec.step_count > 0)
    {
        TCHAR text[80];

        set_steps_text(ed, &rec);
        _stprintf_s(text, _countof(text), TEXT("Aufnahme \u00fcbernommen: %d Schritte."), rec.step_count);
        rec_show_status(ed, text);
    }
    else if (keep)
    {
        rec_show_status(ed, TEXT("Nichts aufgenommen. Der Schritt-Text ist unver\u00e4ndert."));
    }
    else
    {
        rec_show_status(ed, TEXT(""));
    }
    free(rec.steps);
    refresh_state(ed, FALSE);
}

static void rec_begin(struct editor *ed)
{
    if (ed->api == NULL || ed->api->controller_count() <= 0)
    {
        rec_show_status(ed, TEXT("Kein Controller verbunden. Aufnahme nicht m\u00f6glich."));
        return;
    }
    if (ed->api->rec_start() != 0)
    {
        rec_show_status(ed, TEXT("Die Aufnahme konnte nicht gestartet werden."));
        return;
    }
    ed->recording = TRUE;
    rec_ui(ed, TRUE);
    EnableWindow(ed->ok, FALSE);
    SetTimer(ed->hwnd, TIMER_REC, 100, NULL);
    rec_show_status(ed, TEXT("Aufnahme: warte auf die erste Bewegung am Controller \u2026"));
    set_message(ed, TEXT("Aufnahme l\u00e4uft. \u201eStopp\u201c beendet sie (nach 30 Sekunden endet sie von selbst)."), FALSE);
}

static void rec_poll(struct editor *ed)
{
    int steps = 0;
    DWORD ms = 0;
    int st;
    TCHAR text[96];

    st = ed->api->rec_status(&steps, &ms);
    if (st < 0 || st == REC_DONE)
    {
        rec_end(ed, TRUE);
        return;
    }
    if (st == REC_WAITING)
    {
        rec_show_status(ed, TEXT("Aufnahme: warte auf die erste Bewegung am Controller \u2026"));
        return;
    }
    _stprintf_s(text, _countof(text), TEXT("Aufnahme l\u00e4uft: %d Schritte, %lu.%lu s"), steps, (unsigned long)(ms / 1000),
                (unsigned long)((ms % 1000) / 100));
    rec_show_status(ed, text);
}

/* ---- apply ---------------------------------------------------------------------------------- */

static void on_ok(struct editor *ed)
{
    struct macro m;
    struct parse_diag d;
    struct app_config cand;
    WCHAR err[200] = L"";
    TCHAR text[300];

    if (ed->recording || !IsWindowEnabled(ed->ok))
    {
        return;
    }
    if (read_macro(ed, &m, &d) != 0)
    {
        free(m.steps);
        refresh_state(ed, TRUE);
        return;
    }
    if (!build_candidate(ed, &m, &cand))
    {
        free(m.steps);
        set_message(ed, TEXT("Zu wenig Speicher."), TRUE);
        return;
    }
    if (ed->api == NULL || ed->api->apply_config(&cand, err, _countof(err)) != 0)
    {
        _stprintf_s(text, _countof(text), TEXT("Nicht \u00fcbernommen: %ls"),
                    err[0] != L'\0' ? err : L"Die Einstellungen sind ung\u00fcltig.");
        set_message(ed, text, TRUE);
    }
    else
    {
        ed->accepted = TRUE;
        ed->done = TRUE;
    }
    config_free(&cand);
    free(m.steps);
}

static void on_cancel(struct editor *ed)
{
    if (ed->recording)
    {
        rec_end(ed, FALSE);
    }
    ed->done = TRUE;
}

static void on_command(struct editor *ed, int id, int code)
{
    switch (id)
    {
    case IDOK:
        on_ok(ed);
        break;
    case IDCANCEL:
        on_cancel(ed);
        break;
    case ID_NAME:
        if (code == EN_CHANGE)
        {
            refresh_state(ed, FALSE);
        }
        break;
    case ID_ENABLED:
        if (code == BN_CLICKED)
        {
            refresh_state(ed, FALSE);
        }
        break;
    case ID_TYPE:
        if (code == CBN_SELCHANGE)
        {
            ui_hotkey_stop_for(ed->hwnd);
            apply_type_layout(ed);
            refresh_state(ed, FALSE);
        }
        break;
    case ID_TRIGGER:
    case ID_MODE:
        if (code == CBN_SELCHANGE)
        {
            refresh_state(ed, FALSE);
        }
        break;
    case ID_JITTER:
        if (code == EN_CHANGE && ed->ready)
        {
            /* Typed values are held to the allowed range at once (the arrows already stop there). */
            TCHAR text[16];
            GetWindowText(ed->jitter, text, _countof(text));
            if (_ttoi(text) > MACRO_JITTER_MAX_MS)
            {
                ed->ready = FALSE;
                set_jitter(ed, MACRO_JITTER_MAX_MS);
                ed->ready = TRUE;
            }
            refresh_state(ed, FALSE);
        }
        break;
    case ID_STEPS:
        if (code == EN_CHANGE)
        {
            refresh_state(ed, FALSE);
        }
        break;
    case ID_CHECK:
        if (code == BN_CLICKED)
        {
            refresh_state(ed, TRUE);
            if (!ed->msg_error)
            {
                SetFocus(ed->steps);
            }
        }
        break;
    case ID_REC:
        if (code == BN_CLICKED)
        {
            if (ed->recording)
            {
                rec_end(ed, TRUE);
            }
            else
            {
                rec_begin(ed);
            }
        }
        break;
    case ID_KEYS_REC:
        if (code == BN_CLICKED)
        {
            if (ui_hotkey_owned_by(ed->hwnd))
            {
                ui_hotkey_stop_for(ed->hwnd);
                SetWindowText(ed->keys_rec, TEXT("Aufnehmen"));
                show_keys(ed);
            }
            else if (ui_hotkey_start(ed->hwnd))
            {
                SetWindowText(ed->keys_rec, TEXT("Abbrechen"));
                SetWindowText(ed->keys_display, TEXT("Kombination dr\u00fccken \u2026 (Esc = Abbrechen)"));
            }
            else
            {
                set_message(ed, TEXT("Aufnahme nicht m\u00f6glich."), TRUE);
            }
        }
        break;
    case ID_KEYS_CLEAR:
        if (code == BN_CLICKED)
        {
            ui_hotkey_stop_for(ed->hwnd);
            SetWindowText(ed->keys_rec, TEXT("Aufnehmen"));
            memset(&ed->keys, 0, sizeof(ed->keys));
            show_keys(ed);
            refresh_state(ed, FALSE);
        }
        break;
    }
}

static void on_hotkey_done(struct editor *ed, WPARAM status, LPARAM lparam)
{
    SetWindowText(ed->keys_rec, TEXT("Aufnehmen"));
    if (status == UI_HOTKEY_ACCEPTED)
    {
        ed->keys.mods = (BYTE)LOWORD(lparam);
        ed->keys.vk = (BYTE)HIWORD(lparam);
    }
    show_keys(ed);
    refresh_state(ed, FALSE);
    if (status == UI_HOTKEY_TIMEOUT)
    {
        set_message(ed, TEXT("Keine Taste innerhalb von 10 Sekunden. Die Kombination ist unver\u00e4ndert."), FALSE);
    }
    else if (status == UI_HOTKEY_CANCELLED)
    {
        set_message(ed, TEXT("Aufnahme abgebrochen. Die Kombination ist unver\u00e4ndert."), FALSE);
    }
}

/* ---- window --------------------------------------------------------------------------------- */

static BOOL create_controls(struct editor *ed)
{
    make(ed, TEXT("STATIC"), TEXT("Name:"), SS_LEFT, 0, 12, 16, 90, 18, 0);
    ed->name = make(ed, TEXT("EDIT"), TEXT(""), ES_AUTOHSCROLL | WS_TABSTOP | WS_GROUP, WS_EX_CLIENTEDGE, 110, 12, 290, 24, ID_NAME);
    ed->enabled = make(ed, TEXT("BUTTON"), TEXT("Aktiv"), BS_AUTOCHECKBOX | WS_TABSTOP, 0, 420, 14, 90, 20, ID_ENABLED);

    make(ed, TEXT("STATIC"), TEXT("Typ:"), SS_LEFT, 0, 12, 52, 90, 18, 0);
    ed->type = make(ed, TEXT("COMBOBOX"), TEXT(""), CBS_DROPDOWNLIST | WS_TABSTOP, 0, 110, 48, 220, 120, ID_TYPE);

    make(ed, TEXT("STATIC"), TEXT("Ausl\u00f6ser-Taste:"), SS_LEFT, 0, 12, 88, 96, 18, 0);
    ed->trigger = make(ed, TEXT("COMBOBOX"), TEXT(""), CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 0, 110, 84, 220, 300, ID_TRIGGER);

    make(ed, TEXT("STATIC"), TEXT("Modus:"), SS_LEFT, 0, 12, 124, 90, 18, 0);
    ed->mode = make(ed, TEXT("COMBOBOX"), TEXT(""), CBS_DROPDOWNLIST | WS_TABSTOP, 0, 110, 120, 260, 120, ID_MODE);

    make(ed, TEXT("STATIC"), TEXT("Zufallsabweichung (\u00b1 ms):"), SS_LEFT, 0, 12, 160, 158, 18, 0);
    ed->jitter = make(ed, TEXT("EDIT"), TEXT(""), ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 176, 156, 50, 24, ID_JITTER);
    ed->updown = CreateWindowEx(0, UPDOWN_CLASS, NULL, WS_CHILD | WS_VISIBLE | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
                                0, 0, 0, 0, ed->hwnd, (HMENU)(INT_PTR)ID_JITTER_UD, GetModuleHandle(NULL), NULL);
    make(ed, TEXT("STATIC"),
         TEXT("Variiert die Wartezeiten zwischen den Schritten um bis zu \u00b1 N ms; Werte, Tasten und Reihenfolge "
              "bleiben gleich. 0 = aus, h\u00f6chstens 10."),
         SS_LEFT, 0, 12, 184, 496, 32, 0);

    /* Controller macro: step text. */
    ed->steps_label = make(ed, TEXT("STATIC"), TEXT("Schritte (eine Zeile je Schritt):"), SS_LEFT, 0, 12, 222, 300, 18, 0);
    ed->steps_help = make(ed, TEXT("STATIC"),
                          TEXT("Zeile: <Wartezeit ms> <KANAL=Wert \u2026> oder <Wartezeit ms> END. Kan\u00e4le: A B X Y LB RB LS RS START "
                               "BACK GUIDE UP DOWN LEFT RIGHT (0/1), LT RT (0-255), LX LY RX RY (-100 bis 100). # beginnt einen "
                               "Kommentar."),
                          SS_LEFT, 0, 12, 240, 496, 46, 0);
    ed->steps = make(ed, TEXT("EDIT"), TEXT(""),
                     ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_WANTRETURN | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP,
                     WS_EX_CLIENTEDGE, 12, 290, 496, 112, ID_STEPS);
    ed->check = make(ed, TEXT("BUTTON"), TEXT("Pr\u00fcfen"), BS_PUSHBUTTON | WS_TABSTOP, 0, 12, 408, 90, 26, ID_CHECK);
    ed->rec = make(ed, TEXT("BUTTON"), TEXT("Aufnehmen"), BS_PUSHBUTTON | WS_TABSTOP, 0, 110, 408, 110, 26, ID_REC);
    ed->rec_status = make(ed, TEXT("STATIC"), TEXT(""), SS_LEFT | SS_CENTERIMAGE, 0, 228, 408, 280, 26, ID_REC_STATUS);

    /* Key combination macro. */
    ed->keys_label = make(ed, TEXT("STATIC"), TEXT("Tastenkombination:"), SS_LEFT, 0, 12, 226, 120, 18, 0);
    ed->keys_display = make(ed, TEXT("STATIC"), TEXT(""), SS_LEFT | SS_CENTERIMAGE | SS_SUNKEN, 0, 140, 222, 220, 26, ID_KEYS_DISPLAY);
    ed->keys_rec = make(ed, TEXT("BUTTON"), TEXT("Aufnehmen"), BS_PUSHBUTTON | WS_TABSTOP, 0, 368, 222, 90, 26, ID_KEYS_REC);
    ed->keys_clear = make(ed, TEXT("BUTTON"), TEXT("Leeren"), BS_PUSHBUTTON | WS_TABSTOP, 0, 464, 222, 44, 26, ID_KEYS_CLEAR);
    ed->keys_note = make(ed, TEXT("STATIC"), TEXT(""), SS_LEFT, 0, 12, 254, 496, 18, ID_KEYS_NOTE);

    ed->msg = make(ed, TEXT("STATIC"), TEXT(""), SS_LEFT, 0, 12, 440, 496, 32, ID_MSG);
    ed->ok = make(ed, TEXT("BUTTON"), TEXT("\u00dcbernehmen"), BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 298, 476, 110, 28, IDOK);
    ed->cancel = make(ed, TEXT("BUTTON"), TEXT("Abbrechen"), BS_PUSHBUTTON | WS_TABSTOP, 0, 416, 476, 92, 28, IDCANCEL);

    if (ed->name == NULL || ed->enabled == NULL || ed->type == NULL || ed->trigger == NULL || ed->mode == NULL ||
        ed->jitter == NULL || ed->updown == NULL || ed->steps == NULL || ed->check == NULL || ed->rec == NULL ||
        ed->msg == NULL || ed->ok == NULL || ed->cancel == NULL || ed->keys_display == NULL || ed->keys_rec == NULL ||
        ed->keys_clear == NULL)
    {
        return FALSE;
    }

    ed->mono = CreateFont(-ui_scale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, TEXT("Consolas"));
    if (ed->mono != NULL)
    {
        SendMessage(ed->steps, WM_SETFONT, (WPARAM)ed->mono, TRUE);
    }
    SendMessage(ed->name, EM_LIMITTEXT, MACRO_MAX_NAME - 1, 0);
    SendMessage(ed->jitter, EM_LIMITTEXT, 3, 0);
    SendMessage(ed->steps, EM_LIMITTEXT, STEPS_TEXT_LIMIT, 0);

    add_item(ed->type, TEXT("Controller-Makro"));
    add_item(ed->type, TEXT("Tastenkombination"));
    for (int i = 0; i < ui_trigger_count(); i++)
    {
        add_item(ed->trigger, ui_trigger_name(ui_trigger_value(i)));
    }
    add_item(ed->mode, TEXT("Einmal (l\u00e4uft bis zum Ende)"));
    add_item(ed->mode, TEXT("Wiederholen, solange die Taste gehalten wird"));

    SendMessage(ed->updown, UDM_SETBUDDY, (WPARAM)ed->jitter, 0);
    SendMessage(ed->updown, UDM_SETRANGE32, 0, MACRO_JITTER_MAX_MS);
    return TRUE;
}

static void fill_controls(struct editor *ed)
{
    int sel = 0;

    SetWindowText(ed->name, ed->base.name);
    SendMessage(ed->enabled, BM_SETCHECK, ed->base.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessage(ed->type, CB_SETCURSEL, ed->base.type == MACRO_KEYS ? 1 : 0, 0);
    for (int i = 0; i < ui_trigger_count(); i++)
    {
        if (ui_trigger_value(i) == ed->base.trigger)
        {
            sel = i;
        }
    }
    SendMessage(ed->trigger, CB_SETCURSEL, (WPARAM)sel, 0);
    SendMessage(ed->mode, CB_SETCURSEL, ed->base.mode == MACRO_REPEAT ? 1 : 0, 0);
    SendMessage(ed->updown, UDM_SETPOS32, 0, ed->base.jitter_ms > MACRO_JITTER_MAX_MS ? MACRO_JITTER_MAX_MS : ed->base.jitter_ms);
    ed->keys = ed->base.keys;
    set_steps_text(ed, &ed->base);
    show_keys(ed);
    apply_type_layout(ed);
}

static LRESULT CALLBACK edit_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    struct editor *ed = (struct editor *)GetWindowLongPtr(hwnd, GWLP_USERDATA);

    switch (msg)
    {
    case WM_NCCREATE:
        ed = (struct editor *)((const CREATESTRUCT *)lparam)->lpCreateParams;
        SetWindowLongPtr(hwnd, GWLP_USERDATA, (LONG_PTR)ed);
        ed->hwnd = hwnd;
        break;
    case WM_CREATE:
        if (!create_controls(ed))
        {
            return -1;
        }
        return 0;
    case WM_COMMAND:
        if (ed != NULL && ed->ready)
        {
            on_command(ed, LOWORD(wparam), HIWORD(wparam));
        }
        return 0;
    case WM_TIMER:
        if (ed != NULL && wparam == TIMER_REC && ed->recording)
        {
            rec_poll(ed);
        }
        return 0;
    case UI_WM_HOTKEY_DONE:
        if (ed != NULL)
        {
            on_hotkey_done(ed, wparam, lparam);
        }
        return 0;
    case WM_EDIT_START_REC:
        if (ed != NULL && !is_keys_type(ed))
        {
            rec_begin(ed);
        }
        return 0;
    case WM_CTLCOLORSTATIC:
        if (ed != NULL && (HWND)lparam == ed->msg && ed->msg_error)
        {
            SetTextColor((HDC)wparam, RGB(176, 0, 0));
            SetBkMode((HDC)wparam, TRANSPARENT);
            return (LRESULT)GetSysColorBrush(COLOR_BTNFACE);
        }
        break;
    case WM_CLOSE:
        if (ed != NULL)
        {
            on_cancel(ed);
        }
        return 0;
    case WM_DESTROY:
        ui_hotkey_stop_for(hwnd);
        if (ed != NULL)
        {
            /* Destroyed from outside (the owner closes) while recording: end the recording, so the
               paused engines run again, and release the modal loop. */
            rec_end(ed, FALSE);
            ed->done = TRUE;
        }
        KillTimer(hwnd, TIMER_REC);
        return 0;
    case WM_NCDESTROY:
        if (ed != NULL && ed->mono != NULL)
        {
            DeleteObject(ed->mono);
            ed->mono = NULL;
        }
        break;
    }
    return DefWindowProc(hwnd, msg, wparam, lparam);
}

static BOOL register_class(void)
{
    static BOOL registered = FALSE;
    WNDCLASSEX wc;
    INITCOMMONCONTROLSEX icc = {.dwSize = sizeof(icc), .dwICC = ICC_UPDOWN_CLASS};

    if (registered)
    {
        return TRUE;
    }
    InitCommonControlsEx(&icc);
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = edit_proc;
    wc.hInstance = GetModuleHandle(NULL);
    wc.hIcon = LoadIcon(wc.hInstance, TEXT("APP_ICON"));
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
    wc.lpszClassName = EDIT_CLASS;
    if (!RegisterClassEx(&wc))
    {
        return FALSE;
    }
    registered = TRUE;
    return TRUE;
}

static void run_modal(struct editor *ed)
{
    MSG msg;

    while (!ed->done)
    {
        BOOL r = GetMessage(&msg, NULL, 0, 0);
        if (r == 0)
        {
            PostQuitMessage((int)msg.wParam); /* the tray loop must see the quit as well */
            break;
        }
        if (r < 0)
        {
            break;
        }
        if (!IsDialogMessage(ed->hwnd, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessage(&msg);
        }
    }
}

BOOL ui_macro_edit(HWND owner, const struct app_api *api, const struct app_config *cfg, int index, BOOL record_now)
{
    struct editor *ed;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN;
    const DWORD ex_style = WS_EX_CONTROLPARENT | WS_EX_DLGMODALFRAME;
    RECT frame, owner_rc;
    int width, height, x, y;
    BOOL accepted;

    if (api == NULL || cfg == NULL || index < 0 || index > cfg->macro_count || !register_class())
    {
        return FALSE;
    }
    ed = (struct editor *)calloc(1, sizeof(*ed));
    if (ed == NULL)
    {
        return FALSE;
    }
    ed->owner = owner;
    ed->api = api;
    ed->cfg = cfg;
    ed->index = index;
    if (index < cfg->macro_count)
    {
        ed->base = cfg->macros[index]; /* steps stay owned by cfg and are only read */
    }
    else
    {
        wcscpy_s(ed->base.name, _countof(ed->base.name), L"Neues Makro");
        ed->base.type = MACRO_CONTROLLER;
        ed->base.mode = MACRO_ONCE;
    }
    ed->record_now = record_now;

    frame.left = 0;
    frame.top = 0;
    frame.right = ui_scale(CLIENT_W);
    frame.bottom = ui_scale(CLIENT_H);
    AdjustWindowRectEx(&frame, style, FALSE, ex_style);
    width = frame.right - frame.left;
    height = frame.bottom - frame.top;
    x = CW_USEDEFAULT;
    y = CW_USEDEFAULT;
    if (owner != NULL && GetWindowRect(owner, &owner_rc))
    {
        x = owner_rc.left + ((owner_rc.right - owner_rc.left) - width) / 2;
        y = owner_rc.top + ((owner_rc.bottom - owner_rc.top) - height) / 2;
        if (y < 0)
        {
            y = 0;
        }
    }

    ed->hwnd = CreateWindowEx(ex_style, EDIT_CLASS,
                              index < cfg->macro_count ? TEXT("Makro bearbeiten") : TEXT("Neues Makro"), style, x, y, width,
                              height, owner, NULL, GetModuleHandle(NULL), ed);
    if (ed->hwnd == NULL)
    {
        free(ed);
        return FALSE;
    }

    fill_controls(ed);
    ed->ready = TRUE;
    refresh_state(ed, FALSE);

    if (owner != NULL)
    {
        EnableWindow(owner, FALSE);
    }
    ShowWindow(ed->hwnd, SW_SHOW);
    UpdateWindow(ed->hwnd);
    SetForegroundWindow(ed->hwnd);
    SetFocus(ed->name);
    if (record_now)
    {
        PostMessage(ed->hwnd, WM_EDIT_START_REC, 0, 0);
    }

    run_modal(ed);

    if (ed->recording)
    {
        rec_end(ed, FALSE);
    }
    if (owner != NULL)
    {
        EnableWindow(owner, TRUE); /* before the editor goes away, so the owner gets the activation back */
    }
    accepted = ed->accepted;
    if (IsWindow(ed->hwnd))
    {
        DestroyWindow(ed->hwnd);
    }
    free(ed);
    return accepted;
}
