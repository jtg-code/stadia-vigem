/*
 * keys_build.c -- Key combination parsing/formatting and SendInput sequences (pure, no side effects).
 */

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "keys.h"

struct key_name
{
    const WCHAR *name;      /* canonical (file) name */
    const WCHAR *localized; /* display name, NULL = same as name */
    BYTE vk;
};

/* Named keys besides A-Z, 0-9 and F1-F24 (handled by rule). */
static const struct key_name key_names[] = {
    {L"SNAPSHOT", L"Druck", VK_SNAPSHOT}, {L"ESC", L"Esc", VK_ESCAPE},      {L"TAB", NULL, VK_TAB},
    {L"SPACE", L"Leertaste", VK_SPACE},   {L"ENTER", L"Eingabe", VK_RETURN}, {L"LEFT", L"Links", VK_LEFT},
    {L"UP", L"Hoch", VK_UP},              {L"RIGHT", L"Rechts", VK_RIGHT},  {L"DOWN", L"Runter", VK_DOWN},
    {L"INSERT", L"Einfg", VK_INSERT},     {L"DELETE", L"Entf", VK_DELETE},  {L"HOME", L"Pos1", VK_HOME},
    {L"END", L"Ende", VK_END},            {L"PRIOR", L"Bild auf", VK_PRIOR}, {L"NEXT", L"Bild ab", VK_NEXT},
};

static WCHAR up(WCHAR c)
{
    return (c >= L'a' && c <= L'z') ? (WCHAR)(c - L'a' + L'A') : c;
}

static BOOL name_eq(const WCHAR *s, size_t n, const WCHAR *name)
{
    size_t i;

    if (wcslen(name) != n)
    {
        return FALSE;
    }
    for (i = 0; i < n; i++)
    {
        if (up(s[i]) != up(name[i]))
        {
            return FALSE;
        }
    }
    return TRUE;
}

/* Parses one key token (no modifier) into a vk. Returns 0 on success. */
static int parse_key_token(const WCHAR *s, size_t n, BYTE *vk)
{
    size_t i;

    if (n == 0)
    {
        return -1;
    }
    if (n == 1 && up(s[0]) >= L'A' && up(s[0]) <= L'Z')
    {
        *vk = (BYTE)up(s[0]);
        return 0;
    }
    if (n == 1 && s[0] >= L'0' && s[0] <= L'9')
    {
        *vk = (BYTE)s[0];
        return 0;
    }
    if ((s[0] == L'F' || s[0] == L'f') && n >= 2 && n <= 3)
    {
        int v = 0;
        BOOL digits = TRUE;

        for (i = 1; i < n; i++)
        {
            if (s[i] < L'0' || s[i] > L'9')
            {
                digits = FALSE;
                break;
            }
            v = v * 10 + (s[i] - L'0');
        }
        if (digits && v >= 1 && v <= 24 && s[1] != L'0')
        {
            *vk = (BYTE)(VK_F1 + v - 1);
            return 0;
        }
        if (digits)
        {
            return -1;
        }
    }
    if (n >= 3 && s[0] == L'0' && (s[1] == L'x' || s[1] == L'X') && n <= 4)
    {
        int v = 0;

        for (i = 2; i < n; i++)
        {
            WCHAR c = up(s[i]);
            int d;

            if (c >= L'0' && c <= L'9')
            {
                d = c - L'0';
            }
            else if (c >= L'A' && c <= L'F')
            {
                d = c - L'A' + 10;
            }
            else
            {
                return -1;
            }
            v = v * 16 + d;
        }
        if (v == 0)
        {
            return -1;
        }
        *vk = (BYTE)v;
        return 0;
    }
    for (i = 0; i < _countof(key_names); i++)
    {
        if (name_eq(s, n, key_names[i].name))
        {
            *vk = key_names[i].vk;
            return 0;
        }
    }
    return -1;
}

/* Returns the modifier bit for a token, 0 if it is not a modifier. Accepts German display names too. */
static BYTE parse_mod_token(const WCHAR *s, size_t n)
{
    if (name_eq(s, n, L"CTRL") || name_eq(s, n, L"STRG"))
    {
        return KC_CTRL;
    }
    if (name_eq(s, n, L"SHIFT") || name_eq(s, n, L"UMSCHALT"))
    {
        return KC_SHIFT;
    }
    if (name_eq(s, n, L"ALT"))
    {
        return KC_ALT;
    }
    if (name_eq(s, n, L"WIN"))
    {
        return KC_WIN;
    }
    return 0;
}

int key_combo_parse(const WCHAR *s, struct key_combo *out)
{
    struct key_combo k;
    BOOL have_key = FALSE;

    if (s == NULL || out == NULL)
    {
        return -1;
    }
    k.mods = 0;
    k.vk = 0;
    for (;;)
    {
        const WCHAR *a;
        const WCHAR *b;
        const WCHAR *plus;
        BYTE mod;

        while (*s == L' ' || *s == L'\t')
        {
            s++;
        }
        plus = wcschr(s, L'+');
        b = plus != NULL ? plus : s + wcslen(s);
        a = s;
        while (b > a && (b[-1] == L' ' || b[-1] == L'\t'))
        {
            b--;
        }
        mod = parse_mod_token(a, (size_t)(b - a));
        if (mod != 0)
        {
            k.mods |= mod;
        }
        else
        {
            if (have_key || parse_key_token(a, (size_t)(b - a), &k.vk) != 0)
            {
                return -1;
            }
            have_key = TRUE;
        }
        if (plus == NULL)
        {
            break;
        }
        s = plus + 1;
    }
    if (!have_key)
    {
        return -1;
    }
    *out = k;
    return 0;
}

static int append(WCHAR *buf, size_t n, size_t *pos, const WCHAR *text)
{
    size_t l = wcslen(text);

    if (*pos + l + 1 > n)
    {
        return -1;
    }
    memcpy(buf + *pos, text, (l + 1) * sizeof(WCHAR));
    *pos += l;
    return 0;
}

int key_combo_format(const struct key_combo *k, WCHAR *buf, size_t n, BOOL localized)
{
    static const struct
    {
        BYTE bit;
        const WCHAR *name;
        const WCHAR *loc;
    } mods[] = {{KC_CTRL, L"CTRL", L"Strg"}, {KC_SHIFT, L"SHIFT", L"Umschalt"}, {KC_ALT, L"ALT", L"Alt"}, {KC_WIN, L"WIN", L"Win"}};
    size_t pos = 0;
    size_t i;
    WCHAR tmp[16];
    const WCHAR *keytxt = NULL;

    if (k == NULL || buf == NULL || n == 0)
    {
        return -1;
    }
    buf[0] = 0;
    for (i = 0; i < _countof(mods); i++)
    {
        if ((k->mods & mods[i].bit) != 0)
        {
            if (append(buf, n, &pos, localized ? mods[i].loc : mods[i].name) != 0 || append(buf, n, &pos, L"+") != 0)
            {
                buf[0] = 0;
                return -1;
            }
        }
    }
    if (k->vk == 0)
    {
        /* modifiers only: drop the trailing '+' */
        if (pos > 0)
        {
            buf[pos - 1] = 0;
        }
        return 0;
    }
    if ((k->vk >= 'A' && k->vk <= 'Z') || (k->vk >= '0' && k->vk <= '9'))
    {
        tmp[0] = (WCHAR)k->vk;
        tmp[1] = 0;
        keytxt = tmp;
    }
    else if (k->vk >= VK_F1 && k->vk <= VK_F24)
    {
        swprintf_s(tmp, _countof(tmp), L"F%d", k->vk - VK_F1 + 1);
        keytxt = tmp;
    }
    else
    {
        for (i = 0; i < _countof(key_names); i++)
        {
            if (key_names[i].vk == k->vk)
            {
                keytxt = (localized && key_names[i].localized != NULL) ? key_names[i].localized : key_names[i].name;
                break;
            }
        }
        if (keytxt == NULL)
        {
            swprintf_s(tmp, _countof(tmp), L"0x%02X", k->vk);
            keytxt = tmp;
        }
    }
    if (append(buf, n, &pos, keytxt) != 0)
    {
        buf[0] = 0;
        return -1;
    }
    return 0;
}

static BOOL is_extended(BYTE vk)
{
    switch (vk)
    {
    case VK_PRIOR:
    case VK_NEXT:
    case VK_END:
    case VK_HOME:
    case VK_LEFT:
    case VK_UP:
    case VK_RIGHT:
    case VK_DOWN:
    case VK_SNAPSHOT:
    case VK_INSERT:
    case VK_DELETE:
    case VK_LWIN:
    case VK_RWIN:
    case VK_APPS:
    case VK_DIVIDE:
    case VK_NUMLOCK:
    case VK_RCONTROL:
    case VK_RMENU:
        return TRUE;
    default:
        return FALSE;
    }
}

static void fill(INPUT *in, BYTE vk, BOOL down)
{
    memset(in, 0, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    in->ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (is_extended(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
}

int keys_build_inputs(const struct key_combo *k, BOOL down, INPUT *out, int max)
{
    BYTE seq[5];
    int n = 0;
    int i;

    if (k == NULL || out == NULL || k->vk == 0)
    {
        return -1;
    }
    /* press order: Ctrl, Shift, Alt, Win, key; release order is the exact reverse */
    if ((k->mods & KC_CTRL) != 0)
    {
        seq[n++] = VK_LCONTROL;
    }
    if ((k->mods & KC_SHIFT) != 0)
    {
        seq[n++] = VK_LSHIFT;
    }
    if ((k->mods & KC_ALT) != 0)
    {
        seq[n++] = VK_LMENU;
    }
    if ((k->mods & KC_WIN) != 0)
    {
        seq[n++] = VK_LWIN;
    }
    seq[n++] = k->vk;
    if (n > max)
    {
        return -1;
    }
    for (i = 0; i < n; i++)
    {
        if (down)
        {
            fill(&out[i], seq[i], TRUE);
        }
        else
        {
            fill(&out[i], seq[n - 1 - i], FALSE);
        }
    }
    return n;
}
