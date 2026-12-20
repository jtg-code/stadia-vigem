/*
 * macro_format.c -- Parser, serializer and validation of settings.ini and the step DSL (pure, no I/O).
 *
 * Return convention of config_parse: 0 = ok (warnings possible), 1 = loaded with at least one
 * rejected line (diag->line/msg name the first one, everything else is kept), -1 = unusable
 * (bad argument, out of memory). config_validate: 0 = valid, 1 = invalid (diag->msg), -1 = bad argument.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "keys.h"
#include "macro.h"

#define LINE_CHARS 1024

/* ---- diagnostics ---------------------------------------------------------------------------- */

static void diag_init(struct parse_diag *d)
{
    if (d != NULL)
    {
        memset(d, 0, sizeof(*d));
    }
}

/* Formats into a fixed buffer and truncates instead of tripping the CRT invalid-parameter handler. */
static void fmt_trunc(WCHAR *dst, size_t cap, const WCHAR *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    _vsnwprintf_s(dst, cap, _TRUNCATE, fmt, ap);
    va_end(ap);
}

static void diag_err(struct parse_diag *d, int line, const WCHAR *fmt, ...)
{
    va_list ap;

    if (d == NULL || d->msg[0] != 0)
    {
        return; /* keep the first error */
    }
    va_start(ap, fmt);
    _vsnwprintf_s(d->msg, _countof(d->msg), _TRUNCATE, fmt, ap);
    va_end(ap);
    d->line = line;
}

static void diag_warn(struct parse_diag *d)
{
    if (d != NULL)
    {
        d->warnings++;
    }
}

/* ---- tables --------------------------------------------------------------------------------- */

enum chan_kind
{
    CK_BUTTON,
    CK_TRIGGER,
    CK_STICK
};

struct chan
{
    const WCHAR *name;
    DWORD ch;
    WORD xusb;
    enum chan_kind kind;
};

static const struct chan chans[] = {
    {L"A", CH_A, XUSB_GAMEPAD_A, CK_BUTTON},
    {L"B", CH_B, XUSB_GAMEPAD_B, CK_BUTTON},
    {L"X", CH_X, XUSB_GAMEPAD_X, CK_BUTTON},
    {L"Y", CH_Y, XUSB_GAMEPAD_Y, CK_BUTTON},
    {L"LB", CH_LB, XUSB_GAMEPAD_LEFT_SHOULDER, CK_BUTTON},
    {L"RB", CH_RB, XUSB_GAMEPAD_RIGHT_SHOULDER, CK_BUTTON},
    {L"LS", CH_LS, XUSB_GAMEPAD_LEFT_THUMB, CK_BUTTON},
    {L"RS", CH_RS, XUSB_GAMEPAD_RIGHT_THUMB, CK_BUTTON},
    {L"START", CH_START, XUSB_GAMEPAD_START, CK_BUTTON},
    {L"BACK", CH_BACK, XUSB_GAMEPAD_BACK, CK_BUTTON},
    {L"GUIDE", CH_GUIDE, XUSB_GAMEPAD_GUIDE, CK_BUTTON},
    {L"UP", CH_UP, XUSB_GAMEPAD_DPAD_UP, CK_BUTTON},
    {L"DOWN", CH_DOWN, XUSB_GAMEPAD_DPAD_DOWN, CK_BUTTON},
    {L"LEFT", CH_LEFT, XUSB_GAMEPAD_DPAD_LEFT, CK_BUTTON},
    {L"RIGHT", CH_RIGHT, XUSB_GAMEPAD_DPAD_RIGHT, CK_BUTTON},
    {L"LT", CH_LT, 0, CK_TRIGGER},
    {L"RT", CH_RT, 0, CK_TRIGGER},
    {L"LX", CH_LX, 0, CK_STICK},
    {L"LY", CH_LY, 0, CK_STICK},
    {L"RX", CH_RX, 0, CK_STICK},
    {L"RY", CH_RY, 0, CK_STICK},
};

static const struct
{
    const WCHAR *name;
    DWORD button;
} triggers[] = {
    {L"A", STADIA_BUTTON_A},       {L"B", STADIA_BUTTON_B},         {L"X", STADIA_BUTTON_X},
    {L"Y", STADIA_BUTTON_Y},       {L"LB", STADIA_BUTTON_LB},       {L"RB", STADIA_BUTTON_RB},
    {L"LS", STADIA_BUTTON_LS},     {L"RS", STADIA_BUTTON_RS},       {L"UP", STADIA_BUTTON_UP},
    {L"DOWN", STADIA_BUTTON_DOWN}, {L"LEFT", STADIA_BUTTON_LEFT},   {L"RIGHT", STADIA_BUTTON_RIGHT},
    {L"MENU", STADIA_BUTTON_MENU}, {L"OPTIONS", STADIA_BUTTON_OPTIONS}, {L"STADIA", STADIA_BUTTON_STADIA_BTN},
    {L"ASSIST", STADIA_BUTTON_ASSIST}, {L"CAPTURE", STADIA_BUTTON_CAPTURE},
};

/* ---- small helpers -------------------------------------------------------------------------- */

static BOOL is_ws(WCHAR c)
{
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

/* Trims in place; returns the first non-blank character. */
static WCHAR *trim(WCHAR *s)
{
    size_t l;

    while (is_ws(*s))
    {
        s++;
    }
    l = wcslen(s);
    while (l > 0 && is_ws(s[l - 1]))
    {
        s[--l] = 0;
    }
    return s;
}

/* Parses an optionally signed decimal integer covering the whole string. */
static BOOL parse_int(const WCHAR *s, long *out)
{
    BOOL neg = FALSE;
    long v = 0;
    int digits = 0;

    if (*s == L'+' || *s == L'-')
    {
        neg = (*s == L'-');
        s++;
    }
    for (; *s >= L'0' && *s <= L'9'; s++)
    {
        if (++digits > 9)
        {
            return FALSE;
        }
        v = v * 10 + (*s - L'0');
    }
    if (digits == 0 || *s != 0)
    {
        return FALSE;
    }
    *out = neg ? -v : v;
    return TRUE;
}

static BOOL ieq(const WCHAR *a, const WCHAR *b)
{
    return _wcsicmp(a, b) == 0;
}

/* Reads the next line (without line terminator) into buf. Returns FALSE at the end of the text. */
static BOOL next_line(const WCHAR **p, const WCHAR *end, WCHAR *buf, size_t cap, BOOL *too_long)
{
    size_t n = 0;

    *too_long = FALSE;
    if (*p >= end)
    {
        return FALSE;
    }
    while (*p < end && **p != L'\n')
    {
        if (n + 1 < cap)
        {
            buf[n++] = **p;
        }
        else
        {
            *too_long = TRUE;
        }
        (*p)++;
    }
    if (*p < end)
    {
        (*p)++; /* skip '\n' */
    }
    if (n > 0 && buf[n - 1] == L'\r')
    {
        n--;
    }
    buf[n] = 0;
    return TRUE;
}

static SHORT pct_to_axis(long p)
{
    return (SHORT)(p * 32767 / 100);
}

static long axis_to_pct(SHORT v)
{
    return ((long)v * 100 + (v >= 0 ? 16383 : -16383)) / 32767;
}

static const struct chan *find_chan(const WCHAR *name)
{
    size_t i;

    for (i = 0; i < _countof(chans); i++)
    {
        if (ieq(name, chans[i].name))
        {
            return &chans[i];
        }
    }
    return NULL;
}

static void set_value(struct pad_state *v, const struct chan *c, long val)
{
    switch (c->kind)
    {
    case CK_BUTTON:
        if (val != 0)
        {
            v->buttons = (WORD)(v->buttons | c->xusb);
        }
        else
        {
            v->buttons = (WORD)(v->buttons & ~c->xusb);
        }
        break;
    case CK_TRIGGER:
        if (c->ch == CH_LT)
        {
            v->lt = (BYTE)val;
        }
        else
        {
            v->rt = (BYTE)val;
        }
        break;
    case CK_STICK:
        if (c->ch == CH_LX)
        {
            v->lx = pct_to_axis(val);
        }
        else if (c->ch == CH_LY)
        {
            v->ly = pct_to_axis(val);
        }
        else if (c->ch == CH_RX)
        {
            v->rx = pct_to_axis(val);
        }
        else
        {
            v->ry = pct_to_axis(val);
        }
        break;
    }
}

static long get_value(const struct pad_state *v, const struct chan *c)
{
    switch (c->kind)
    {
    case CK_BUTTON:
        return (v->buttons & c->xusb) != 0 ? 1 : 0;
    case CK_TRIGGER:
        return c->ch == CH_LT ? v->lt : v->rt;
    default:
        if (c->ch == CH_LX)
        {
            return axis_to_pct(v->lx);
        }
        if (c->ch == CH_LY)
        {
            return axis_to_pct(v->ly);
        }
        if (c->ch == CH_RX)
        {
            return axis_to_pct(v->rx);
        }
        return axis_to_pct(v->ry);
    }
}

/* ---- step line ------------------------------------------------------------------------------ */

/* Parses "<delay_ms> <NAME=value ...>" or "<delay_ms> END" (comment already removed). Returns 0 or -1 with err. */
static int parse_step_line(const WCHAR *line, struct macro_step *st, WCHAR *err, size_t en)
{
    WCHAR tok[64];
    long v;
    const WCHAR *p = line;
    BOOL first = TRUE;

    memset(st, 0, sizeof(*st));
    for (;;)
    {
        size_t n = 0;

        while (is_ws(*p))
        {
            p++;
        }
        if (*p == 0)
        {
            break;
        }
        while (*p != 0 && !is_ws(*p))
        {
            if (n + 1 >= _countof(tok))
            {
                fmt_trunc(err, en, L"Eintrag zu lang");
                return -1;
            }
            tok[n++] = *p++;
        }
        tok[n] = 0;
        if (first)
        {
            first = FALSE;
            if (!parse_int(tok, &v) || v < 0 || v > MACRO_MAX_DELAY_MS)
            {
                fmt_trunc(err, en, L"Wartezeit muss 0 bis %d ms sein", MACRO_MAX_DELAY_MS);
                return -1;
            }
            st->delay_ms = (DWORD)v;
        }
        else if (ieq(tok, L"END"))
        {
            if (st->set_mask != 0)
            {
                fmt_trunc(err, en, L"END darf keine Zuweisungen enthalten");
                return -1;
            }
            st->end = TRUE;
        }
        else
        {
            WCHAR *eq = wcschr(tok, L'=');
            const struct chan *c;
            long lo = 0;
            long hi = 1;

            if (st->end)
            {
                fmt_trunc(err, en, L"END darf keine Zuweisungen enthalten");
                return -1;
            }
            if (eq == NULL)
            {
                fmt_trunc(err, en, L"Erwartet NAME=Wert statt '%.40ls'", tok);
                return -1;
            }
            *eq = 0;
            c = find_chan(tok);
            if (c == NULL)
            {
                fmt_trunc(err, en, L"Unbekannter Kanal '%.40ls'", tok);
                return -1;
            }
            if (c->kind == CK_TRIGGER)
            {
                hi = 255;
            }
            else if (c->kind == CK_STICK)
            {
                lo = -100;
                hi = 100;
            }
            if (!parse_int(eq + 1, &v) || v < lo || v > hi)
            {
                fmt_trunc(err, en, L"%ls muss %ld bis %ld sein", c->name, lo, hi);
                return -1;
            }
            set_value(&st->v, c, v);
            st->set_mask |= c->ch;
        }
    }
    if (first)
    {
        fmt_trunc(err, en, L"Wartezeit fehlt");
        return -1;
    }
    return 0;
}

/* Structure check shared by steps_parse and config_validate. Returns 0 or -1 with err and *bad (step index). */
static int check_steps(const struct macro_step *s, int n, WCHAR *err, size_t en, int *bad)
{
    ULONGLONG total = 0;
    int i;

    *bad = 0;
    if (n > MACRO_MAX_STEPS)
    {
        *bad = MACRO_MAX_STEPS;
        fmt_trunc(err, en, L"Mehr als %d Schritte", MACRO_MAX_STEPS);
        return -1;
    }
    for (i = 0; i < n; i++)
    {
        *bad = i;
        if (s[i].delay_ms > MACRO_MAX_DELAY_MS)
        {
            fmt_trunc(err, en, L"Wartezeit ueber %d ms", MACRO_MAX_DELAY_MS);
            return -1;
        }
        total += s[i].delay_ms;
        if (total > MACRO_MAX_TOTAL_MS)
        {
            fmt_trunc(err, en, L"Gesamtdauer ueber %d ms", MACRO_MAX_TOTAL_MS);
            return -1;
        }
        if (s[i].end && i != n - 1)
        {
            fmt_trunc(err, en, L"Schritte nach END");
            return -1;
        }
    }
    if (n > 0 && !s[n - 1].end)
    {
        *bad = n - 1;
        fmt_trunc(err, en, L"Das Makro endet nicht mit END");
        return -1;
    }
    return 0;
}

/* ---- memory --------------------------------------------------------------------------------- */

void config_free(struct app_config *c)
{
    int i;

    if (c == NULL)
    {
        return;
    }
    for (i = 0; i < c->macro_count; i++)
    {
        free(c->macros[i].steps);
    }
    free(c->macros);
    memset(c, 0, sizeof(*c));
}

static int macro_push_step(struct macro *m, const struct macro_step *st)
{
    struct macro_step *p = (struct macro_step *)realloc(m->steps, ((size_t)m->step_count + 1) * sizeof(*p));

    if (p == NULL)
    {
        return -1;
    }
    m->steps = p;
    p[m->step_count++] = *st;
    return 0;
}

static void macro_defaults(struct macro *m)
{
    memset(m, 0, sizeof(*m));
    m->type = MACRO_CONTROLLER;
    m->mode = MACRO_ONCE;
}

int config_clone(const struct app_config *src, struct app_config *dst)
{
    int i;

    if (src == NULL || dst == NULL)
    {
        return -1;
    }
    *dst = *src;
    dst->macros = NULL;
    dst->macro_count = 0;
    if (src->macro_count > 0)
    {
        dst->macros = (struct macro *)calloc((size_t)src->macro_count, sizeof(struct macro));
        if (dst->macros == NULL)
        {
            return -1;
        }
        dst->macro_count = src->macro_count;
        for (i = 0; i < src->macro_count; i++)
        {
            dst->macros[i] = src->macros[i];
            dst->macros[i].steps = NULL;
            if (src->macros[i].step_count > 0)
            {
                size_t bytes = (size_t)src->macros[i].step_count * sizeof(struct macro_step);

                dst->macros[i].steps = (struct macro_step *)malloc(bytes);
                if (dst->macros[i].steps == NULL)
                {
                    dst->macros[i].step_count = 0;
                    config_free(dst);
                    return -1;
                }
                memcpy(dst->macros[i].steps, src->macros[i].steps, bytes);
            }
        }
    }
    return 0;
}

/* ---- parse ---------------------------------------------------------------------------------- */

enum section
{
    SEC_NONE,
    SEC_GENERAL,
    SEC_ASSIST,
    SEC_CAPTURE,
    SEC_MACRO,
    SEC_SKIP
};

static BOOL parse_bool(const WCHAR *v, BOOL *out)
{
    long n;

    if (!parse_int(v, &n) || (n != 0 && n != 1))
    {
        return FALSE;
    }
    *out = n != 0;
    return TRUE;
}

static void strip_comment(WCHAR *v, WCHAR marker)
{
    WCHAR *c = wcschr(v, marker);

    if (c != NULL)
    {
        *c = 0;
    }
}

static BOOL parse_trigger(const WCHAR *v, DWORD *out)
{
    size_t i;

    if (ieq(v, L"NONE") || *v == 0)
    {
        *out = 0;
        return TRUE;
    }
    for (i = 0; i < _countof(triggers); i++)
    {
        if (ieq(v, triggers[i].name))
        {
            *out = triggers[i].button;
            return TRUE;
        }
    }
    return FALSE;
}

/* Handles a key of a [button.*] section. */
static void parse_binding_key(struct key_binding *b, const WCHAR *key, WCHAR *val, int line, struct parse_diag *d, BOOL *err)
{
    if (ieq(key, L"enabled"))
    {
        if (!parse_bool(val, &b->enabled))
        {
            diag_err(d, line, L"enabled muss 0 oder 1 sein");
            *err = TRUE;
        }
    }
    else if (ieq(key, L"keys"))
    {
        struct key_combo k;

        if (*val == 0)
        {
            memset(&b->combo, 0, sizeof(b->combo));
        }
        else if (key_combo_parse(val, &k) != 0)
        {
            diag_err(d, line, L"Ungueltige Tastenkombination '%.40ls'", val);
            *err = TRUE;
        }
        else
        {
            b->combo = k;
        }
    }
}

/* Handles a key of a [macro.N] section. */
static int parse_macro_key(struct macro *m, const WCHAR *key, WCHAR *val, int line, struct parse_diag *d, BOOL *err)
{
    long n;

    if (ieq(key, L"name"))
    {
        size_t l = wcslen(val);

        if (l >= MACRO_MAX_NAME)
        {
            l = MACRO_MAX_NAME - 1;
            diag_warn(d);
        }
        memcpy(m->name, val, l * sizeof(WCHAR));
        m->name[l] = 0;
        return 0;
    }
    strip_comment(val, L';');
    val = trim(val);
    if (ieq(key, L"type"))
    {
        if (ieq(val, L"controller"))
        {
            m->type = MACRO_CONTROLLER;
        }
        else if (ieq(val, L"keys"))
        {
            m->type = MACRO_KEYS;
        }
        else
        {
            diag_err(d, line, L"type muss controller oder keys sein");
            *err = TRUE;
        }
    }
    else if (ieq(key, L"enabled"))
    {
        if (!parse_bool(val, &m->enabled))
        {
            diag_err(d, line, L"enabled muss 0 oder 1 sein");
            *err = TRUE;
        }
    }
    else if (ieq(key, L"trigger"))
    {
        if (!parse_trigger(val, &m->trigger))
        {
            diag_err(d, line, L"Unbekannter Ausloeser '%.40ls'", val);
            *err = TRUE;
        }
    }
    else if (ieq(key, L"mode"))
    {
        if (ieq(val, L"once"))
        {
            m->mode = MACRO_ONCE;
        }
        else if (ieq(val, L"repeat"))
        {
            m->mode = MACRO_REPEAT;
        }
        else
        {
            diag_err(d, line, L"mode muss once oder repeat sein");
            *err = TRUE;
        }
    }
    else if (ieq(key, L"jitter_ms"))
    {
        if (!parse_int(val, &n))
        {
            diag_err(d, line, L"jitter_ms muss eine Zahl sein");
            *err = TRUE;
        }
        else
        {
            if (n < 0)
            {
                n = 0;
                diag_warn(d);
            }
            else if (n > MACRO_JITTER_MAX_MS)
            {
                n = MACRO_JITTER_MAX_MS;
                diag_warn(d);
            }
            m->jitter_ms = (BYTE)n;
        }
    }
    else if (ieq(key, L"keys"))
    {
        struct key_combo k;

        if (*val == 0)
        {
            memset(&m->keys, 0, sizeof(m->keys));
        }
        else if (key_combo_parse(val, &k) != 0)
        {
            diag_err(d, line, L"Ungueltige Tastenkombination '%.40ls'", val);
            *err = TRUE;
        }
        else
        {
            m->keys = k;
        }
    }
    else if (ieq(key, L"template"))
    {
        size_t l = wcslen(val);

        if (l >= _countof(m->template_id))
        {
            l = _countof(m->template_id) - 1;
            diag_warn(d);
        }
        memcpy(m->template_id, val, l * sizeof(WCHAR));
        m->template_id[l] = 0;
    }
    else if (ieq(key, L"step"))
    {
        struct macro_step st;
        WCHAR e[96];

        strip_comment(val, L'#');
        if (m->step_count >= MACRO_MAX_STEPS)
        {
            diag_err(d, line, L"Mehr als %d Schritte", MACRO_MAX_STEPS);
            *err = TRUE;
        }
        else if (parse_step_line(val, &st, e, _countof(e)) != 0)
        {
            diag_err(d, line, L"%ls", e);
            *err = TRUE;
        }
        else if (macro_push_step(m, &st) != 0)
        {
            return -1;
        }
    }
    /* unknown keys are ignored on purpose (forward compatibility) */
    return 0;
}

int config_parse(const WCHAR *text, size_t len, struct app_config *out, struct parse_diag *d)
{
    const WCHAR *p = text;
    const WCHAR *end = text + len;
    WCHAR buf[LINE_CHARS];
    BOOL too_long;
    BOOL first = TRUE;
    BOOL err = FALSE;
    enum section sec = SEC_NONE;
    int cur = -1;
    int lineno = 0;

    diag_init(d);
    if (out == NULL || (text == NULL && len != 0))
    {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->version = 1;

    while (next_line(&p, end, buf, _countof(buf), &too_long))
    {
        WCHAR *s = buf;
        WCHAR *eq;
        WCHAR *key;
        WCHAR *val;

        lineno++;
        if (first)
        {
            first = FALSE;
            if (*s == 0xFEFF)
            {
                s++; /* UTF-8 BOM */
            }
        }
        if (too_long)
        {
            diag_err(d, lineno, L"Zeile zu lang");
            err = TRUE;
            continue;
        }
        s = trim(s);
        if (*s == 0 || *s == L';' || *s == L'#')
        {
            continue;
        }
        if (*s == L'[')
        {
            WCHAR *close = wcschr(s, L']');

            if (close == NULL)
            {
                diag_err(d, lineno, L"Abschnittskopf ohne ']'");
                err = TRUE;
                sec = SEC_SKIP;
                continue;
            }
            *close = 0;
            s = trim(s + 1);
            cur = -1;
            if (ieq(s, L"general"))
            {
                sec = SEC_GENERAL;
            }
            else if (ieq(s, L"button.assist"))
            {
                sec = SEC_ASSIST;
            }
            else if (ieq(s, L"button.capture"))
            {
                sec = SEC_CAPTURE;
            }
            else if (_wcsnicmp(s, L"macro.", 6) == 0)
            {
                if (out->macro_count >= MACRO_MAX_MACROS)
                {
                    diag_err(d, lineno, L"Mehr als %d Makros", MACRO_MAX_MACROS);
                    err = TRUE;
                    sec = SEC_SKIP;
                }
                else
                {
                    struct macro *nm = (struct macro *)realloc(out->macros, ((size_t)out->macro_count + 1) * sizeof(*nm));

                    if (nm == NULL)
                    {
                        config_free(out);
                        return -1;
                    }
                    out->macros = nm;
                    cur = out->macro_count++;
                    macro_defaults(&out->macros[cur]);
                    sec = SEC_MACRO;
                }
            }
            else
            {
                sec = SEC_SKIP;
            }
            continue;
        }
        eq = wcschr(s, L'=');
        if (eq == NULL)
        {
            diag_err(d, lineno, L"Zeile ohne '='");
            err = TRUE;
            continue;
        }
        *eq = 0;
        key = trim(s);
        val = trim(eq + 1);
        switch (sec)
        {
        case SEC_GENERAL:
            if (ieq(key, L"version"))
            {
                long n;

                strip_comment(val, L';');
                val = trim(val);
                if (!parse_int(val, &n) || n < 1)
                {
                    diag_err(d, lineno, L"version muss eine Zahl ab 1 sein");
                    err = TRUE;
                }
                else
                {
                    out->version = (int)n;
                    out->read_only = n > 1;
                }
            }
            break;
        case SEC_ASSIST:
        case SEC_CAPTURE:
            strip_comment(val, L';');
            val = trim(val);
            parse_binding_key(sec == SEC_ASSIST ? &out->assist : &out->capture, key, val, lineno, d, &err);
            break;
        case SEC_MACRO:
            if (parse_macro_key(&out->macros[cur], key, val, lineno, d, &err) != 0)
            {
                config_free(out);
                return -1;
            }
            break;
        default:
            break; /* before any section or unknown section: ignored */
        }
    }
    return err ? 1 : 0;
}

/* ---- validate ------------------------------------------------------------------------------- */

static BOOL valid_trigger(DWORD t)
{
    size_t i;

    if (t == 0)
    {
        return TRUE;
    }
    for (i = 0; i < _countof(triggers); i++)
    {
        if (triggers[i].button == t)
        {
            return TRUE;
        }
    }
    return FALSE;
}

int config_validate(const struct app_config *c, struct parse_diag *d)
{
    int i;
    int j;

    diag_init(d);
    if (c == NULL)
    {
        return -1;
    }
    if (c->macro_count < 0 || c->macro_count > MACRO_MAX_MACROS || (c->macro_count > 0 && c->macros == NULL))
    {
        diag_err(d, 0, L"Mehr als %d Makros", MACRO_MAX_MACROS);
        return 1;
    }
    if (c->assist.enabled && c->assist.combo.vk == 0)
    {
        diag_err(d, 0, L"Assist-Taste ist aktiv, hat aber keine Tastenkombination");
        return 1;
    }
    if (c->capture.enabled && c->capture.combo.vk == 0)
    {
        diag_err(d, 0, L"Capture-Taste ist aktiv, hat aber keine Tastenkombination");
        return 1;
    }
    for (i = 0; i < c->macro_count; i++)
    {
        const struct macro *m = &c->macros[i];
        WCHAR e[96];
        int bad;

        if (wcsnlen(m->name, MACRO_MAX_NAME) >= MACRO_MAX_NAME)
        {
            diag_err(d, 0, L"Makro %d: Name zu lang (hoechstens %d Zeichen)", i + 1, MACRO_MAX_NAME - 1);
            return 1;
        }
        if (m->jitter_ms > MACRO_JITTER_MAX_MS)
        {
            diag_err(d, 0, L"Makro '%.40ls': Zufallsabweichung hoechstens %d ms", m->name, MACRO_JITTER_MAX_MS);
            return 1;
        }
        if (!valid_trigger(m->trigger))
        {
            diag_err(d, 0, L"Makro '%.40ls': ungueltiger Ausloeser", m->name);
            return 1;
        }
        if (m->step_count < 0 || (m->step_count > 0 && m->steps == NULL))
        {
            diag_err(d, 0, L"Makro '%.40ls': ungueltige Schritte", m->name);
            return 1;
        }
        if (m->type == MACRO_CONTROLLER)
        {
            if (m->step_count == 0)
            {
                if (m->enabled)
                {
                    diag_err(d, 0, L"Makro '%.40ls': keine Schritte", m->name);
                    return 1;
                }
            }
            else if (check_steps(m->steps, m->step_count, e, _countof(e), &bad) != 0)
            {
                diag_err(d, 0, L"Makro '%.40ls', Schritt %d: %ls", m->name, bad + 1, e);
                return 1;
            }
        }
        if (m->type == MACRO_KEYS && m->enabled && m->trigger != 0 && m->keys.vk == 0)
        {
            diag_err(d, 0, L"Makro '%.40ls': keine Tastenkombination", m->name);
            return 1;
        }
        if (!m->enabled || m->trigger == 0)
        {
            continue;
        }
        for (j = 0; j < i; j++)
        {
            if (c->macros[j].enabled && c->macros[j].trigger == m->trigger)
            {
                diag_err(d, 0, L"Die Makros '%.40ls' und '%.40ls' liegen auf derselben Taste", c->macros[j].name, m->name);
                return 1;
            }
        }
        if ((m->trigger == STADIA_BUTTON_ASSIST && c->assist.enabled) || (m->trigger == STADIA_BUTTON_CAPTURE && c->capture.enabled))
        {
            diag_err(d, 0, L"Makro '%.40ls': die Taste hat schon eine Tastenbindung", m->name);
            return 1;
        }
    }
    return 0;
}

/* ---- serialize ------------------------------------------------------------------------------ */

struct sb
{
    WCHAR *p;
    size_t len;
    size_t cap;
    BOOL fail;
};

static void sb_printf(struct sb *b, const WCHAR *fmt, ...)
{
    va_list ap;
    int n;

    if (b->fail)
    {
        return;
    }
    va_start(ap, fmt);
    n = _vscwprintf(fmt, ap);
    va_end(ap);
    if (n < 0)
    {
        b->fail = TRUE;
        return;
    }
    if (b->len + (size_t)n + 1 > b->cap)
    {
        size_t nc = b->cap == 0 ? 1024 : b->cap;
        WCHAR *np;

        while (nc < b->len + (size_t)n + 1)
        {
            nc *= 2;
        }
        np = (WCHAR *)realloc(b->p, nc * sizeof(WCHAR));
        if (np == NULL)
        {
            b->fail = TRUE;
            return;
        }
        b->p = np;
        b->cap = nc;
    }
    va_start(ap, fmt);
    vswprintf_s(b->p + b->len, b->cap - b->len, fmt, ap);
    va_end(ap);
    b->len += (size_t)n;
}

static const WCHAR *trigger_name(DWORD t)
{
    size_t i;

    for (i = 0; i < _countof(triggers); i++)
    {
        if (triggers[i].button == t)
        {
            return triggers[i].name;
        }
    }
    return L"NONE";
}

static void put_binding(struct sb *b, const WCHAR *section, const struct key_binding *k)
{
    WCHAR combo[64];

    if (k->combo.vk == 0 || key_combo_format(&k->combo, combo, _countof(combo), FALSE) != 0)
    {
        combo[0] = 0;
    }
    sb_printf(b, L"[%ls]\nenabled=%d\nkeys=%ls\n", section, k->enabled ? 1 : 0, combo);
}

static void put_step(struct sb *b, const struct macro_step *st)
{
    size_t i;

    sb_printf(b, L"%lu", (unsigned long)st->delay_ms);
    if (st->end)
    {
        sb_printf(b, L" END");
        return;
    }
    for (i = 0; i < _countof(chans); i++)
    {
        if ((st->set_mask & chans[i].ch) != 0)
        {
            sb_printf(b, L" %ls=%ld", chans[i].name, get_value(&st->v, &chans[i]));
        }
    }
}

int config_serialize(const struct app_config *c, WCHAR **out_text)
{
    struct sb b;
    int i;
    int j;

    if (c == NULL || out_text == NULL)
    {
        return -1;
    }
    *out_text = NULL;
    memset(&b, 0, sizeof(b));
    sb_printf(&b, L"; Stadia-ViGEm Einstellungen (UTF-8)\n[general]\nversion=%d\n", c->version > 0 ? c->version : 1);
    put_binding(&b, L"button.assist", &c->assist);
    put_binding(&b, L"button.capture", &c->capture);
    for (i = 0; i < c->macro_count; i++)
    {
        const struct macro *m = &c->macros[i];
        WCHAR name[MACRO_MAX_NAME];
        WCHAR keys[64];
        size_t k;

        for (k = 0; k + 1 < _countof(name) && m->name[k] != 0; k++)
        {
            name[k] = m->name[k] < L' ' ? L' ' : m->name[k];
        }
        name[k] = 0;
        sb_printf(&b, L"[macro.%d]\nname=%ls\ntype=%ls\nenabled=%d\ntrigger=%ls\nmode=%ls\njitter_ms=%d\n", i + 1, name,
                  m->type == MACRO_KEYS ? L"keys" : L"controller", m->enabled ? 1 : 0, trigger_name(m->trigger),
                  m->mode == MACRO_REPEAT ? L"repeat" : L"once", (int)m->jitter_ms);
        if (m->keys.vk != 0 && key_combo_format(&m->keys, keys, _countof(keys), FALSE) == 0)
        {
            sb_printf(&b, L"keys=%ls\n", keys);
        }
        if (m->template_id[0] != 0)
        {
            sb_printf(&b, L"template=%ls\n", m->template_id);
        }
        for (j = 0; j < m->step_count; j++)
        {
            sb_printf(&b, L"step=");
            put_step(&b, &m->steps[j]);
            sb_printf(&b, L"\n");
        }
    }
    if (b.fail || b.p == NULL)
    {
        free(b.p);
        return -1;
    }
    *out_text = b.p;
    return 0;
}

/* ---- step editor ---------------------------------------------------------------------------- */

int steps_format(const struct macro *m, WCHAR **out_text)
{
    struct sb b;
    int j;

    if (m == NULL || out_text == NULL)
    {
        return -1;
    }
    *out_text = NULL;
    memset(&b, 0, sizeof(b));
    sb_printf(&b, L"%ls", L"");
    for (j = 0; j < m->step_count; j++)
    {
        put_step(&b, &m->steps[j]);
        sb_printf(&b, L"\n");
    }
    if (b.fail || b.p == NULL)
    {
        free(b.p);
        return -1;
    }
    *out_text = b.p;
    return 0;
}

int steps_parse(const WCHAR *text, struct macro *m, struct parse_diag *d)
{
    const WCHAR *p;
    const WCHAR *end;
    WCHAR buf[LINE_CHARS];
    BOOL too_long;
    struct macro_step *steps = NULL;
    int count = 0;
    int lineno = 0;
    int *step_line = NULL;
    WCHAR e[96];
    int bad;

    diag_init(d);
    if (text == NULL || m == NULL)
    {
        return -1;
    }
    p = text;
    end = text + wcslen(text);
    steps = (struct macro_step *)calloc(MACRO_MAX_STEPS, sizeof(*steps));
    step_line = (int *)calloc(MACRO_MAX_STEPS, sizeof(int));
    if (steps == NULL || step_line == NULL)
    {
        free(steps);
        free(step_line);
        return -1;
    }
    while (next_line(&p, end, buf, _countof(buf), &too_long))
    {
        WCHAR *s;

        lineno++;
        if (too_long)
        {
            diag_err(d, lineno, L"Zeile zu lang");
            goto fail;
        }
        s = buf;
        if (lineno == 1 && *s == 0xFEFF)
        {
            s++;
        }
        strip_comment(s, L'#');
        s = trim(s);
        if (*s == 0)
        {
            continue;
        }
        if (count >= MACRO_MAX_STEPS)
        {
            diag_err(d, lineno, L"Mehr als %d Schritte", MACRO_MAX_STEPS);
            goto fail;
        }
        if (parse_step_line(s, &steps[count], e, _countof(e)) != 0)
        {
            diag_err(d, lineno, L"%ls", e);
            goto fail;
        }
        step_line[count++] = lineno;
    }
    if (count > 0 && check_steps(steps, count, e, _countof(e), &bad) != 0)
    {
        diag_err(d, step_line[bad], L"%ls", e);
        goto fail;
    }
    {
        struct macro_step *fresh = NULL;

        if (count > 0)
        {
            fresh = (struct macro_step *)malloc((size_t)count * sizeof(*steps));
            if (fresh == NULL)
            {
                free(steps);
                free(step_line);
                return -1; /* m stays unchanged */
            }
            memcpy(fresh, steps, (size_t)count * sizeof(*steps));
        }
        free(m->steps);
        m->steps = fresh;
        m->step_count = count;
    }
    free(steps);
    free(step_line);
    return 0;

fail:
    free(steps);
    free(step_line);
    return -1;
}
