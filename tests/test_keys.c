/*
 * test_keys.c -- key_combo_parse/format and keys_build_inputs (order, extended keys, limits).
 */

#include <string.h>
#include <wchar.h>

#include "keys.h"
#include "tinytest.h"

static void check_format(BYTE mods, BYTE vk, BOOL localized, const WCHAR *expected)
{
    struct key_combo k;
    WCHAR buf[64];

    k.mods = mods;
    k.vk = vk;
    CHECK_EQ(key_combo_format(&k, buf, 64, localized), 0);
    CHECK(wcscmp(buf, expected) == 0);
}

int main(void)
{
    struct key_combo k;
    INPUT in[8];
    WCHAR tiny[4];
    int n;

    /* parse */
    CHECK_EQ(key_combo_parse(L"WIN+ALT+SNAPSHOT", &k), 0);
    CHECK_EQ(k.mods, KC_WIN | KC_ALT);
    CHECK_EQ(k.vk, 0x2C);
    CHECK_EQ(key_combo_parse(L"CTRL+SHIFT+F13", &k), 0);
    CHECK_EQ(k.mods, KC_CTRL | KC_SHIFT);
    CHECK_EQ(k.vk, VK_F13);
    CHECK_EQ(key_combo_parse(L"CTRL+0x7C", &k), 0);
    CHECK_EQ(k.mods, KC_CTRL);
    CHECK_EQ(k.vk, 0x7C);
    CHECK_EQ(key_combo_parse(L" ctrl + a ", &k), 0); /* case and blanks are tolerated */
    CHECK_EQ(k.vk, 'A');
    CHECK_EQ(key_combo_parse(L"Strg+Umschalt+F24", &k), 0); /* display names parse back */
    CHECK_EQ(k.mods, KC_CTRL | KC_SHIFT);
    CHECK_EQ(k.vk, VK_F24);
    CHECK_EQ(key_combo_parse(L"5", &k), 0);
    CHECK_EQ(k.vk, '5');
    CHECK_EQ(key_combo_parse(L"ALT+F4", &k), 0);
    CHECK_EQ(k.vk, VK_F4);
    CHECK_EQ(key_combo_parse(L"PRIOR", &k), 0);
    CHECK_EQ(k.vk, VK_PRIOR);

    /* syntax errors leave the output untouched */
    k.mods = 0x55;
    k.vk = 0x66;
    CHECK_EQ(key_combo_parse(L"", &k), -1);
    CHECK_EQ(key_combo_parse(L"CTRL", &k), -1);       /* modifier only */
    CHECK_EQ(key_combo_parse(L"CTRL+", &k), -1);
    CHECK_EQ(key_combo_parse(L"A+B", &k), -1);        /* two keys */
    CHECK_EQ(key_combo_parse(L"F25", &k), -1);
    CHECK_EQ(key_combo_parse(L"F0", &k), -1);
    CHECK_EQ(key_combo_parse(L"0x00", &k), -1);
    CHECK_EQ(key_combo_parse(L"0x1FF", &k), -1);
    CHECK_EQ(key_combo_parse(L"0xZZ", &k), -1);
    CHECK_EQ(key_combo_parse(L"BANANE", &k), -1);
    CHECK_EQ(key_combo_parse(NULL, &k), -1);
    CHECK_EQ(k.mods, 0x55);
    CHECK_EQ(k.vk, 0x66);

    /* format */
    check_format(KC_CTRL | KC_SHIFT, VK_F13, FALSE, L"CTRL+SHIFT+F13");
    check_format(KC_CTRL | KC_SHIFT, VK_F13, TRUE, L"Strg+Umschalt+F13");
    check_format(KC_WIN | KC_ALT, VK_SNAPSHOT, FALSE, L"ALT+WIN+SNAPSHOT");
    check_format(0, 'Q', FALSE, L"Q");
    check_format(KC_ALT, 0x7C, FALSE, L"ALT+F13");
    check_format(KC_CTRL, 0xE8, FALSE, L"CTRL+0xE8"); /* unnamed vk falls back to hex */

    /* format -> parse is the identity for every combination of modifiers on named keys */
    {
        static const BYTE vks[] = {'A', 'Z', '0', '9', VK_F1, VK_F24, VK_SNAPSHOT, VK_ESCAPE, VK_TAB, VK_SPACE, VK_RETURN, VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN, VK_INSERT, VK_DELETE, VK_HOME, VK_END, VK_PRIOR, VK_NEXT, 0xE8};
        size_t i;
        BYTE m;

        for (i = 0; i < sizeof(vks); i++)
        {
            for (m = 0; m < 16; m++)
            {
                struct key_combo a;
                struct key_combo b;
                WCHAR buf[64];

                a.mods = m;
                a.vk = vks[i];
                CHECK_EQ(key_combo_format(&a, buf, 64, FALSE), 0);
                CHECK_EQ(key_combo_parse(buf, &b), 0);
                CHECK(a.mods == b.mods && a.vk == b.vk);
            }
        }
    }

    /* too tiny a buffer */
    k.mods = KC_CTRL | KC_SHIFT;
    k.vk = VK_F13;
    CHECK_EQ(key_combo_format(&k, tiny, 4, FALSE), -1);

    /* SendInput sequence: CTRL+SHIFT+F13 down = LCtrl, LShift, F13; up = F13, LShift, LCtrl */
    memset(in, 0, sizeof(in));
    n = keys_build_inputs(&k, TRUE, in, 8);
    CHECK_EQ(n, 3);
    CHECK_EQ(in[0].type, INPUT_KEYBOARD);
    CHECK_EQ(in[0].ki.wVk, VK_LCONTROL);
    CHECK_EQ(in[1].ki.wVk, VK_LSHIFT);
    CHECK_EQ(in[2].ki.wVk, VK_F13);
    CHECK_EQ(in[0].ki.dwFlags & KEYEVENTF_KEYUP, 0);
    CHECK_EQ(in[2].ki.dwFlags & KEYEVENTF_KEYUP, 0);

    memset(in, 0, sizeof(in));
    n = keys_build_inputs(&k, FALSE, in, 8);
    CHECK_EQ(n, 3);
    CHECK_EQ(in[0].ki.wVk, VK_F13);
    CHECK_EQ(in[1].ki.wVk, VK_LSHIFT);
    CHECK_EQ(in[2].ki.wVk, VK_LCONTROL);
    CHECK_EQ(in[0].ki.dwFlags & KEYEVENTF_KEYUP, KEYEVENTF_KEYUP);
    CHECK_EQ(in[1].ki.dwFlags & KEYEVENTF_KEYUP, KEYEVENTF_KEYUP);
    CHECK_EQ(in[2].ki.dwFlags & KEYEVENTF_KEYUP, KEYEVENTF_KEYUP);

    /* all four modifiers, fixed order Ctrl, Shift, Alt, Win */
    k.mods = KC_CTRL | KC_SHIFT | KC_ALT | KC_WIN;
    k.vk = 'A';
    n = keys_build_inputs(&k, TRUE, in, 8);
    CHECK_EQ(n, 5);
    CHECK_EQ(in[0].ki.wVk, VK_LCONTROL);
    CHECK_EQ(in[1].ki.wVk, VK_LSHIFT);
    CHECK_EQ(in[2].ki.wVk, VK_LMENU);
    CHECK_EQ(in[3].ki.wVk, VK_LWIN);
    CHECK_EQ(in[4].ki.wVk, 'A');
    CHECK(in[3].ki.dwFlags & KEYEVENTF_EXTENDEDKEY); /* Win is an extended key */
    CHECK_EQ(in[0].ki.dwFlags & KEYEVENTF_EXTENDEDKEY, 0);
    CHECK_EQ(in[4].ki.dwFlags & KEYEVENTF_EXTENDEDKEY, 0);

    /* extended key without modifiers */
    k.mods = 0;
    k.vk = VK_DELETE;
    n = keys_build_inputs(&k, FALSE, in, 8);
    CHECK_EQ(n, 1);
    CHECK_EQ(in[0].ki.dwFlags, KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY);

    /* limits */
    k.mods = KC_CTRL | KC_SHIFT;
    k.vk = VK_F13;
    CHECK_EQ(keys_build_inputs(&k, TRUE, in, 2), -1);
    CHECK_EQ(keys_build_inputs(&k, TRUE, in, 3), 3);
    k.vk = 0;
    CHECK_EQ(keys_build_inputs(&k, TRUE, in, 8), -1);
    CHECK_EQ(keys_build_inputs(NULL, TRUE, in, 8), -1);

    return tt_finish("test_keys");
}
