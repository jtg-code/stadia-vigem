/*
 * test_format.c -- settings.ini parser/serializer/validation and the step DSL.
 */

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "macro.h"
#include "tinytest.h"

static int parse(const WCHAR *text, struct app_config *c, struct parse_diag *d)
{
    return config_parse(text, wcslen(text), c, d);
}

static BOOL same_macro(const struct macro *a, const struct macro *b)
{
    int i;

    if (wcscmp(a->name, b->name) != 0 || a->type != b->type || a->enabled != b->enabled || a->trigger != b->trigger ||
        a->mode != b->mode || a->jitter_ms != b->jitter_ms || a->keys.mods != b->keys.mods || a->keys.vk != b->keys.vk ||
        wcscmp(a->template_id, b->template_id) != 0 || a->step_count != b->step_count)
    {
        return FALSE;
    }
    for (i = 0; i < a->step_count; i++)
    {
        const struct macro_step *x = &a->steps[i];
        const struct macro_step *y = &b->steps[i];

        if (x->delay_ms != y->delay_ms || x->set_mask != y->set_mask || x->end != y->end || x->v.buttons != y->v.buttons ||
            x->v.lt != y->v.lt || x->v.rt != y->v.rt || x->v.lx != y->v.lx || x->v.ly != y->v.ly || x->v.rx != y->v.rx ||
            x->v.ry != y->v.ry)
        {
            return FALSE;
        }
    }
    return TRUE;
}

static BOOL same_config(const struct app_config *a, const struct app_config *b)
{
    int i;

    if (a->version != b->version || a->read_only != b->read_only || a->assist.enabled != b->assist.enabled ||
        a->assist.combo.mods != b->assist.combo.mods || a->assist.combo.vk != b->assist.combo.vk ||
        a->capture.enabled != b->capture.enabled || a->capture.combo.mods != b->capture.combo.mods ||
        a->capture.combo.vk != b->capture.combo.vk || a->macro_count != b->macro_count)
    {
        return FALSE;
    }
    for (i = 0; i < a->macro_count; i++)
    {
        if (!same_macro(&a->macros[i], &b->macros[i]))
        {
            return FALSE;
        }
    }
    return TRUE;
}

static const WCHAR full_file[] =
    L"\xFEFF; Stadia-ViGEm Einstellungen (UTF-8)\r\n"
    L"[general]\r\nversion=1\r\n"
    L"[button.assist]\r\nenabled=1\r\nkeys=CTRL+SHIFT+F13\r\n"
    L"[button.capture]\r\nenabled=1\r\nkeys=WIN+ALT+SNAPSHOT ; Bildschirmfoto\r\n"
    L"[macro.1]\r\nname=Speedflip links\r\ntype=controller          ; controller | keys\r\nenabled=1\r\n"
    L"trigger=LEFT             ; Ausloeser\r\nmode=once\r\njitter_ms=2\r\ntemplate=rl_speedflip_left\r\n"
    L"step=0 RT=255 B=1\r\n"
    L"step=490 A=1 LX=-100 LY=50   # Kommentar\r\n"
    L"step=0 LT=0 B=0\r\n"
    L"step=333 END\r\n"
    L"[macro.2]\r\nname=Tasten; Test\r\ntype=keys\r\nenabled=0\r\ntrigger=NONE\r\nmode=repeat\r\nkeys=CTRL+F5\r\n"
    L"[unbekannt.1]\r\nfoo=bar\r\n";

int main(void)
{
    struct app_config c;
    struct app_config c2;
    struct app_config c3;
    struct parse_diag d;
    WCHAR *text = NULL;
    WCHAR *text2 = NULL;

    /* full file: BOM, CRLF, inline comments, unknown section, unknown semantics */
    CHECK_EQ(parse(full_file, &c, &d), 0);
    CHECK_EQ(d.line, 0);
    CHECK_EQ(c.version, 1);
    CHECK(!c.read_only);
    CHECK(c.assist.enabled);
    CHECK_EQ(c.assist.combo.mods, KC_CTRL | KC_SHIFT);
    CHECK_EQ(c.assist.combo.vk, VK_F13);
    CHECK_EQ(c.capture.combo.mods, KC_WIN | KC_ALT);
    CHECK_EQ(c.capture.combo.vk, 0x2C);
    CHECK_EQ(c.macro_count, 2);
    CHECK(wcscmp(c.macros[0].name, L"Speedflip links") == 0);
    CHECK_EQ(c.macros[0].type, MACRO_CONTROLLER);
    CHECK(c.macros[0].enabled);
    CHECK_EQ(c.macros[0].trigger, STADIA_BUTTON_LEFT);
    CHECK_EQ(c.macros[0].jitter_ms, 2);
    CHECK(wcscmp(c.macros[0].template_id, L"rl_speedflip_left") == 0);
    CHECK_EQ(c.macros[0].step_count, 4);
    CHECK_EQ(c.macros[0].steps[0].delay_ms, 0);
    CHECK_EQ(c.macros[0].steps[0].set_mask, CH_RT | CH_B);
    CHECK_EQ(c.macros[0].steps[0].v.rt, 255);
    CHECK_EQ(c.macros[0].steps[0].v.buttons, XUSB_GAMEPAD_B);
    CHECK_EQ(c.macros[0].steps[1].delay_ms, 490);
    CHECK_EQ(c.macros[0].steps[1].v.lx, -32767);
    CHECK_EQ(c.macros[0].steps[1].v.ly, 16383);
    CHECK_EQ(c.macros[0].steps[2].set_mask, CH_LT | CH_B);
    CHECK_EQ(c.macros[0].steps[2].v.buttons, 0); /* B=0 is set and releases */
    CHECK(c.macros[0].steps[3].end);
    CHECK_EQ(c.macros[0].steps[3].delay_ms, 333);
    CHECK(wcscmp(c.macros[1].name, L"Tasten; Test") == 0); /* ';' is part of a name */
    CHECK_EQ(c.macros[1].type, MACRO_KEYS);
    CHECK_EQ(c.macros[1].mode, MACRO_REPEAT);
    CHECK_EQ(c.macros[1].keys.mods, KC_CTRL);
    CHECK_EQ(c.macros[1].keys.vk, VK_F5);
    CHECK_EQ(config_validate(&c, &d), 0);

    /* roundtrip parse -> serialize -> parse is identical, and serialize is stable */
    CHECK_EQ(config_serialize(&c, &text), 0);
    CHECK(text != NULL);
    CHECK_EQ(parse(text, &c2, &d), 0);
    CHECK(same_config(&c, &c2));
    CHECK_EQ(config_serialize(&c2, &text2), 0);
    CHECK(wcscmp(text, text2) == 0);
    free(text);
    free(text2);

    /* clone is deep */
    CHECK_EQ(config_clone(&c, &c3), 0);
    CHECK(same_config(&c, &c3));
    CHECK(c3.macros != c.macros && c3.macros[0].steps != c.macros[0].steps);
    config_free(&c);
    CHECK(c.macros == NULL && c.macro_count == 0);
    CHECK_EQ(c3.macros[0].steps[0].v.rt, 255); /* still valid after freeing the source */
    config_free(&c3);
    config_free(&c2);

    /* jitter: 15 -> 10 with warning, -3 -> 0, missing -> 0 */
    CHECK_EQ(parse(L"[macro.1]\njitter_ms=15\n[macro.2]\njitter_ms=-3\n[macro.3]\nname=x\n[macro.4]\njitter_ms=7\n", &c, &d), 0);
    CHECK_EQ(c.macro_count, 4);
    CHECK_EQ(c.macros[0].jitter_ms, MACRO_JITTER_MAX_MS);
    CHECK_EQ(c.macros[1].jitter_ms, 0);
    CHECK_EQ(c.macros[2].jitter_ms, 0);
    CHECK_EQ(c.macros[3].jitter_ms, 7);
    CHECK_EQ(d.warnings, 2);
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1]\njitter_ms=abc\n", &c, &d), 1);
    CHECK_EQ(d.line, 2);
    config_free(&c);

    /* jitter above the limit set directly in memory is a validation error */
    CHECK_EQ(parse(L"[macro.1]\nname=a\n", &c, &d), 0);
    c.macros[0].jitter_ms = MACRO_JITTER_MAX_MS + 1;
    CHECK_EQ(config_validate(&c, &d), 1);
    config_free(&c);

    /* newer version: read-only, content still read */
    CHECK_EQ(parse(L"[general]\nversion=2\n[macro.1]\nname=neu\nneues_feld=1\n", &c, &d), 0);
    CHECK_EQ(c.version, 2);
    CHECK(c.read_only);
    CHECK_EQ(c.macro_count, 1);
    config_free(&c);

    /* defaults for an empty or foreign file */
    CHECK_EQ(parse(L"", &c, &d), 0);
    CHECK_EQ(c.version, 1);
    CHECK(!c.read_only);
    CHECK(!c.assist.enabled && !c.capture.enabled);
    CHECK_EQ(c.macro_count, 0);
    CHECK_EQ(config_validate(&c, &d), 0);
    config_free(&c);
    CHECK_EQ(parse(L"das ist keine ini\nnoch eine zeile", &c, &d), 1);
    CHECK_EQ(d.line, 1);
    CHECK_EQ(c.macro_count, 0);
    config_free(&c);

    /* broken line 7: first error is reported, everything else is loaded */
    CHECK_EQ(parse(L"[general]\n"
                   L"version=1\n"
                   L"[macro.1]\n"
                   L"name=Eins\n"
                   L"enabled=1\n"
                   L"trigger=A\n"
                   L"step=0 FOO=1\n"
                   L"step=100 END\n"
                   L"[macro.2]\n"
                   L"name=Zwei\n"
                   L"trigger=B\n"
                   L"step=0 A=1\n"
                   L"step=50 END\n",
                   &c, &d),
             1);
    CHECK_EQ(d.line, 7);
    CHECK(d.msg[0] != 0);
    CHECK_EQ(c.macro_count, 2);
    CHECK_EQ(c.macros[0].step_count, 1); /* only the bad step is dropped */
    CHECK_EQ(c.macros[1].step_count, 2);
    config_free(&c);

    /* garbage values */
    CHECK_EQ(parse(L"[macro.1]\ntype=banane\n", &c, &d), 1);
    CHECK_EQ(d.line, 2);
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1]\ntrigger=ZZ\n", &c, &d), 1);
    config_free(&c);
    CHECK_EQ(parse(L"[button.assist]\nkeys=A+B\n", &c, &d), 1);
    CHECK(c.assist.combo.vk == 0);
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1\nname=x\n", &c, &d), 1);
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1]\nstep=70000 A=1\n", &c, &d), 1); /* delay > 60000 */
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1]\nstep=0 RT=256\n", &c, &d), 1);
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1]\nstep=0 LX=101\n", &c, &d), 1);
    config_free(&c);

    /* embedded NUL / binary junk and the text length limit do not crash */
    {
        WCHAR junk[64];
        size_t i;

        for (i = 0; i < 64; i++)
        {
            junk[i] = (WCHAR)(i * 37 + 1);
        }
        CHECK(config_parse(junk, 64, &c, &d) >= 0);
        config_free(&c);
        CHECK_EQ(config_parse(NULL, 5, &c, &d), -1);
        CHECK_EQ(config_parse(NULL, 0, &c, &d), 0);
        config_free(&c);
    }

    /* over-long name is cut with a warning */
    {
        WCHAR big[200];
        WCHAR txt[260];

        wmemset(big, L'n', 100);
        big[100] = 0;
        wcscpy_s(txt, 260, L"[macro.1]\nname=");
        wcscat_s(txt, 260, big);
        CHECK_EQ(parse(txt, &c, &d), 0);
        CHECK_EQ((long long)wcslen(c.macros[0].name), MACRO_MAX_NAME - 1);
        CHECK_EQ(d.warnings, 1);
        config_free(&c);
    }

    /* more than 64 macros: extra ones are rejected, the first 64 stay */
    {
        WCHAR *big = (WCHAR *)malloc(70 * 16 * sizeof(WCHAR));
        size_t pos = 0;
        int i;

        for (i = 0; i < 66; i++)
        {
            pos += (size_t)swprintf_s(big + pos, 70 * 16 - pos, L"[macro.%d]\n", i + 1);
        }
        CHECK_EQ(config_parse(big, pos, &c, &d), 1);
        CHECK_EQ(c.macro_count, MACRO_MAX_MACROS);
        config_free(&c);
        free(big);
    }

    /* validation: conflicts */
    CHECK_EQ(parse(L"[macro.1]\nname=a\nenabled=1\ntrigger=LEFT\nstep=0 A=1\nstep=10 END\n"
                   L"[macro.2]\nname=b\nenabled=1\ntrigger=LEFT\nstep=0 A=1\nstep=10 END\n",
                   &c, &d),
             0);
    CHECK_EQ(config_validate(&c, &d), 1); /* two active macros on LEFT */
    CHECK(d.msg[0] != 0);
    c.macros[1].enabled = FALSE;
    CHECK_EQ(config_validate(&c, &d), 0); /* a disabled one is no conflict */
    c.macros[1].enabled = TRUE;
    c.macros[1].trigger = STADIA_BUTTON_RIGHT;
    CHECK_EQ(config_validate(&c, &d), 0);
    config_free(&c);

    CHECK_EQ(parse(L"[button.assist]\nenabled=1\nkeys=CTRL+F13\n"
                   L"[macro.1]\nname=a\nenabled=1\ntrigger=ASSIST\nstep=0 A=1\nstep=10 END\n",
                   &c, &d),
             0);
    CHECK_EQ(config_validate(&c, &d), 1); /* macro on ASSIST while the binding is active */
    c.assist.enabled = FALSE;
    CHECK_EQ(config_validate(&c, &d), 0);
    c.macros[0].trigger = STADIA_BUTTON_CAPTURE;
    c.capture.enabled = TRUE;
    c.capture.combo.vk = VK_F14;
    CHECK_EQ(config_validate(&c, &d), 1);
    c.capture.combo.vk = 0; /* active binding without a key */
    CHECK_EQ(config_validate(&c, &d), 1);
    config_free(&c);

    /* validation: macro without END */
    CHECK_EQ(parse(L"[macro.1]\nname=ohne\nenabled=1\ntrigger=A\nstep=0 A=1\nstep=100 A=0\n", &c, &d), 0);
    CHECK_EQ(config_validate(&c, &d), 1);
    CHECK(wcsstr(d.msg, L"END") != NULL);
    config_free(&c);

    /* validation: total duration and END in the middle */
    CHECK_EQ(parse(L"[macro.1]\nname=lang\ntrigger=A\nstep=40000 A=1\nstep=30000 END\n", &c, &d), 0);
    CHECK_EQ(config_validate(&c, &d), 1);
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1]\nname=mitte\ntrigger=A\nstep=0 END\nstep=10 A=1\nstep=10 END\n", &c, &d), 0);
    CHECK_EQ(config_validate(&c, &d), 1);
    config_free(&c);

    /* validation: enabled controller macro without steps; keys macros need no steps */
    CHECK_EQ(parse(L"[macro.1]\nname=leer\nenabled=1\ntrigger=A\n", &c, &d), 0);
    CHECK_EQ(config_validate(&c, &d), 1);
    c.macros[0].type = MACRO_KEYS;
    CHECK_EQ(config_validate(&c, &d), 1); /* active keys macro without a key combination */
    CHECK(d.msg[0] != 0);
    c.macros[0].keys.vk = VK_F5;
    CHECK_EQ(config_validate(&c, &d), 0);
    c.macros[0].keys.vk = 0;
    c.macros[0].enabled = FALSE;
    CHECK_EQ(config_validate(&c, &d), 0); /* inactive: no key needed */
    config_free(&c);

    /* limit: 513 steps */
    {
        struct macro m;
        WCHAR *big = (WCHAR *)malloc(600 * 8 * sizeof(WCHAR));
        size_t pos = 0;
        int i;

        memset(&m, 0, sizeof(m));
        for (i = 0; i < 513; i++)
        {
            pos += (size_t)swprintf_s(big + pos, 600 * 8 - pos, L"1 A=1\n");
        }
        CHECK_EQ(steps_parse(big, &m, &d), -1);
        CHECK_EQ(d.line, 513);
        CHECK_EQ(m.step_count, 0);
        free(big);
    }

    /* limits at the exact boundary: name 63/64, 512 steps via config_parse, total 60000 ms */
    {
        WCHAR txt[200];

        wcscpy_s(txt, 200, L"[macro.1]\nname=");
        wmemset(txt + wcslen(txt), L'n', 63);
        wcscpy_s(txt + 15 + 63, 200 - 78, L"\n");
        CHECK_EQ(parse(txt, &c, &d), 0);
        CHECK_EQ((long long)wcslen(c.macros[0].name), 63);
        CHECK_EQ(d.warnings, 0);
        CHECK_EQ(config_validate(&c, &d), 0);
        wmemset(c.macros[0].name, L'n', MACRO_MAX_NAME); /* no terminator left */
        CHECK_EQ(config_validate(&c, &d), 1);
        config_free(&c);
        wcscpy_s(txt, 200, L"[macro.1]\nname=");
        wmemset(txt + wcslen(txt), L'n', 64);
        wcscpy_s(txt + 15 + 64, 200 - 79, L"\n");
        CHECK_EQ(parse(txt, &c, &d), 0);
        CHECK_EQ((long long)wcslen(c.macros[0].name), 63);
        CHECK_EQ(d.warnings, 1);
        config_free(&c);
    }
    {
        size_t cap = 600 * 16;
        WCHAR *big = (WCHAR *)malloc(cap * sizeof(WCHAR));
        size_t pos;
        int i;

        pos = (size_t)swprintf_s(big, cap, L"[macro.1]\nname=x\nenabled=1\ntrigger=A\n");
        for (i = 0; i < 511; i++)
        {
            pos += (size_t)swprintf_s(big + pos, cap - pos, L"step=1 A=1\n");
        }
        pos += (size_t)swprintf_s(big + pos, cap - pos, L"step=1 END\n");
        CHECK_EQ(config_parse(big, pos, &c, &d), 0); /* 512 steps: allowed */
        CHECK_EQ(c.macros[0].step_count, MACRO_MAX_STEPS);
        CHECK_EQ(config_validate(&c, &d), 0);
        config_free(&c);
        pos = (size_t)swprintf_s(big, cap, L"[macro.1]\nname=x\nenabled=1\ntrigger=A\n");
        for (i = 0; i < 512; i++)
        {
            pos += (size_t)swprintf_s(big + pos, cap - pos, L"step=1 A=1\n");
        }
        pos += (size_t)swprintf_s(big + pos, cap - pos, L"step=1 END\n");
        CHECK_EQ(config_parse(big, pos, &c, &d), 1); /* the 513th step is rejected */
        CHECK(d.msg[0] != 0);
        CHECK_EQ(c.macros[0].step_count, MACRO_MAX_STEPS);
        config_free(&c);
        free(big);
    }
    CHECK_EQ(parse(L"[macro.1]\nname=t\ntrigger=A\nstep=30000 A=1\nstep=30000 END\n", &c, &d), 0);
    CHECK_EQ(config_validate(&c, &d), 0); /* exactly 60000 ms */
    config_free(&c);
    CHECK_EQ(parse(L"[macro.1]\nname=t\ntrigger=A\nstep=30000 A=1\nstep=30001 END\n", &c, &d), 0);
    CHECK_EQ(config_validate(&c, &d), 1); /* 60001 ms */
    config_free(&c);
    {
        struct macro m;

        memset(&m, 0, sizeof(m));
        CHECK_EQ(steps_parse(L"30000 A=1\n30000 END\n", &m, &d), 0);
        free(m.steps);
        memset(&m, 0, sizeof(m));
        CHECK_EQ(steps_parse(L"30000 A=1\n30001 END\n", &m, &d), -1);
        free(m.steps);
    }

    /* over-long values must not crash (invalid-parameter handler) and are reported */
    {
        WCHAR *txt = (WCHAR *)malloc(1200 * sizeof(WCHAR));
        WCHAR val[1024];
        int i;

        for (i = 0; i < 2; i++)
        {
            size_t len = i == 0 ? 97 : 300;

            wmemset(val, L'k', len);
            val[len] = 0;
            swprintf_s(txt, 1200, L"[macro.1]\ntype=keys\nkeys=%ls\n", val);
            CHECK_EQ(parse(txt, &c, &d), 1);
            CHECK_EQ(d.line, 3);
            CHECK(d.msg[0] != 0);
            config_free(&c);
            swprintf_s(txt, 1200, L"[button.assist]\nkeys=%ls\n", val);
            CHECK_EQ(parse(txt, &c, &d), 1);
            CHECK(d.msg[0] != 0);
            config_free(&c);
        }
        wmemset(val, L'T', 800);
        val[800] = 0;
        swprintf_s(txt, 1200, L"[macro.1]\ntrigger=%ls\n", val);
        CHECK_EQ(parse(txt, &c, &d), 1);
        CHECK_EQ(d.line, 2);
        CHECK(d.msg[0] != 0);
        config_free(&c);
        /* a corrupt long line does not stop the other macros from loading */
        swprintf_s(txt, 1200, L"[macro.1]\nname=a\ntrigger=%ls\n[macro.2]\nname=b\ntrigger=B\nenabled=1\n", val);
        CHECK_EQ(parse(txt, &c, &d), 1);
        CHECK_EQ(c.macro_count, 2);
        CHECK(wcscmp(c.macros[1].name, L"b") == 0);
        CHECK_EQ(c.macros[1].trigger, STADIA_BUTTON_B);
        config_free(&c);
        free(txt);
    }

    /* two active macros with maximal names on one trigger: message is cut, no crash */
    {
        struct macro_step s[2];
        struct macro two[2];

        memset(two, 0, sizeof(two));
        memset(s, 0, sizeof(s));
        s[0].set_mask = CH_A;
        s[0].v.buttons = XUSB_GAMEPAD_A;
        s[1].end = TRUE;
        s[1].delay_ms = 10;
        c.version = 1;
        c.macro_count = 2;
        c.macros = two;
        c.assist.enabled = c.capture.enabled = FALSE;
        wmemset(two[0].name, L'a', 63);
        wmemset(two[1].name, L'b', 63);
        two[0].enabled = two[1].enabled = TRUE;
        two[0].trigger = two[1].trigger = STADIA_BUTTON_LEFT;
        two[0].steps = two[1].steps = s;
        two[0].step_count = two[1].step_count = 2;
        CHECK_EQ(config_validate(&c, &d), 1);
        CHECK(wcsstr(d.msg, L"derselben Taste") != NULL);
        wmemset(two[0].name, L'a', 41);
        two[0].name[41] = 0;
        wmemset(two[1].name, L'b', 41);
        two[1].name[41] = 0;
        CHECK_EQ(config_validate(&c, &d), 1);
        CHECK(d.msg[0] != 0);
        memset(&c, 0, sizeof(c)); /* two[] lives on the stack: nothing to free */
    }

    /* step editor: parse, error line, format, unchanged macro on error */
    {
        struct macro m;
        WCHAR *t = NULL;
        WCHAR *t2 = NULL;
        struct macro m2;

        memset(&m, 0, sizeof(m));
        memset(&m2, 0, sizeof(m2));
        CHECK_EQ(steps_parse(L"# Speedflip\n0 RT=255 B=1\n\n490 A=1 LX=100 LY=-100\n333 END\n", &m, &d), 0);
        CHECK_EQ(m.step_count, 3);
        CHECK_EQ(m.steps[1].v.lx, 32767);
        CHECK_EQ(m.steps[1].v.ly, -32767);
        CHECK(m.steps[2].end);
        CHECK_EQ(steps_format(&m, &t), 0);
        CHECK(wcscmp(t, L"0 B=1 RT=255\n490 A=1 LX=100 LY=-100\n333 END\n") == 0);
        CHECK_EQ(steps_parse(t, &m2, &d), 0);
        CHECK_EQ(steps_format(&m2, &t2), 0);
        CHECK(wcscmp(t, t2) == 0);
        free(t);
        free(t2);
        free(m2.steps);

        CHECK_EQ(steps_parse(L"0 A=1\n10 B=2\n20 END\n", &m, &d), -1);
        CHECK_EQ(d.line, 2);
        CHECK_EQ(m.step_count, 3); /* previous steps are kept */
        CHECK_EQ(steps_parse(L"0 A=1\n10 B=1\n", &m, &d), -1); /* no END */
        CHECK_EQ(d.line, 2);
        CHECK_EQ(steps_parse(L"abc A=1\n", &m, &d), -1);
        CHECK_EQ(d.line, 1);
        CHECK_EQ(steps_parse(L"10 NOPE=1\n", &m, &d), -1);
        CHECK_EQ(steps_parse(L"10 END A=1\n", &m, &d), -1);
        CHECK_EQ(steps_parse(L"", &m, &d), 0); /* empty text clears the steps */
        CHECK_EQ(m.step_count, 0);
        free(m.steps);
    }

    return tt_finish("test_format");
}
