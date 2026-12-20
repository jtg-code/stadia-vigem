/*
 * test_stadia_parse.c -- stadia_parse_report: Assist/Capture bits, length and header checks.
 */

#include <string.h>

#include "stadia.h"
#include "tinytest.h"

static BOOL parse(const BYTE *r, size_t n, struct stadia_state *s)
{
    memset(s, 0xAA, sizeof(*s));
    return stadia_parse_report(r, n, s);
}

int main(void)
{
    struct stadia_state s;

    /* Neutral report with only the Assist bit (byte 2 bit 1). */
    const BYTE assist[10] = {0x03, 0x08, 0x02, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00};
    CHECK(parse(assist, sizeof(assist), &s));
    CHECK_EQ(s.buttons, STADIA_BUTTON_ASSIST);
    CHECK_EQ(s.left_stick_x, 0x80);
    CHECK_EQ(s.right_stick_y, 0x80);
    CHECK_EQ(s.left_trigger, 0);
    CHECK_EQ(s.right_trigger, 0);

    /* Capture is byte 2 bit 0. */
    BYTE capture[10] = {0x03, 0x08, 0x01, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00};
    CHECK(parse(capture, sizeof(capture), &s));
    CHECK_EQ(s.buttons, STADIA_BUTTON_CAPTURE);

    /* Stadia button is byte 2 bit 4 and must stay separate from Assist/Capture. */
    BYTE stadia_btn[10] = {0x03, 0x08, 0x10, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00};
    CHECK(parse(stadia_btn, sizeof(stadia_btn), &s));
    CHECK_EQ(s.buttons, STADIA_BUTTON_STADIA_BTN);

    /* Both bits together. */
    BYTE both[10] = {0x03, 0x08, 0x03, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00};
    CHECK(parse(both, sizeof(both), &s));
    CHECK_EQ(s.buttons, STADIA_BUTTON_ASSIST | STADIA_BUTTON_CAPTURE);

    /* Existing mapping still works: D-pad, face buttons, sticks, triggers. */
    BYTE full[10] = {0x03, 0x02, 0xE0, 0x7F, 0x10, 0x20, 0x30, 0x40, 0x55, 0x66};
    CHECK(parse(full, sizeof(full), &s));
    CHECK_EQ(s.buttons, STADIA_BUTTON_RIGHT | STADIA_BUTTON_RS | STADIA_BUTTON_OPTIONS | STADIA_BUTTON_MENU |
                            STADIA_BUTTON_A | STADIA_BUTTON_B | STADIA_BUTTON_X | STADIA_BUTTON_Y |
                            STADIA_BUTTON_LB | STADIA_BUTTON_RB | STADIA_BUTTON_LS);
    CHECK_EQ(s.left_stick_x, 0x10);
    CHECK_EQ(s.left_stick_y, 0x20);
    CHECK_EQ(s.right_stick_x, 0x30);
    CHECK_EQ(s.right_stick_y, 0x40);
    CHECK_EQ(s.left_trigger, 0x55);
    CHECK_EQ(s.right_trigger, 0x66);

    /* Too short (9 bytes) is rejected and leaves the output untouched. */
    CHECK(!parse(assist, 9, &s));
    CHECK_EQ(s.buttons, 0xAAAAAAAAu);

    /* Wrong identifier is rejected. */
    BYTE wrong_id[10] = {0x04, 0x08, 0x02, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00};
    CHECK(!parse(wrong_id, sizeof(wrong_id), &s));

    /* Null arguments are rejected. */
    CHECK(!stadia_parse_report(NULL, 10, &s));
    CHECK(!stadia_parse_report(assist, sizeof(assist), NULL));

    /* Longer reports are accepted. */
    BYTE longer[12] = {0x03, 0x08, 0x02, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00, 0x00, 0x00, 0x00};
    CHECK(parse(longer, sizeof(longer), &s));
    CHECK_EQ(s.buttons, STADIA_BUTTON_ASSIST);

    return tt_finish("test_stadia_parse");
}
