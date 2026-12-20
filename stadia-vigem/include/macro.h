/*
 * macro.h -- Data model of the settings file: macros, key bindings, step DSL.
 * Owner: SV-MAKRO-2 (additive changes only).
 */

#ifndef MACRO_H
#define MACRO_H

#include <stddef.h>
#include <windows.h>

#include "pad.h"

/* Channels a macro step can set (bits of macro_step.set_mask). */
#define CH_A (1UL << 0)
#define CH_B (1UL << 1)
#define CH_X (1UL << 2)
#define CH_Y (1UL << 3)
#define CH_LB (1UL << 4)
#define CH_RB (1UL << 5)
#define CH_LS (1UL << 6)
#define CH_RS (1UL << 7)
#define CH_START (1UL << 8)
#define CH_BACK (1UL << 9)
#define CH_GUIDE (1UL << 10)
#define CH_UP (1UL << 11)
#define CH_DOWN (1UL << 12)
#define CH_LEFT (1UL << 13)
#define CH_RIGHT (1UL << 14)
#define CH_LT (1UL << 15)
#define CH_RT (1UL << 16)
#define CH_LX (1UL << 17)
#define CH_LY (1UL << 18)
#define CH_RX (1UL << 19)
#define CH_RY (1UL << 20)

/* Modifier bits of key_combo.mods. */
#define KC_CTRL 0x01
#define KC_SHIFT 0x02
#define KC_ALT 0x04
#define KC_WIN 0x08

/* Hard limits of the file format. */
#define MACRO_MAX_MACROS 64
#define MACRO_MAX_STEPS 512
#define MACRO_MAX_NAME 64     /* WCHAR incl. terminator, name <= 63 characters */
#define MACRO_MAX_DELAY_MS 60000
#define MACRO_MAX_TOTAL_MS 60000
#define MACRO_JITTER_MAX_MS 10

enum macro_type
{
    MACRO_CONTROLLER,
    MACRO_KEYS
};

enum macro_mode
{
    MACRO_ONCE,
    MACRO_REPEAT
};

struct key_combo
{
    BYTE mods; /* KC_CTRL | KC_SHIFT | KC_ALT | KC_WIN */
    BYTE vk;   /* virtual-key code, 0 = none */
};

struct macro_step
{
    DWORD delay_ms;    /* wait relative to the previous step (first step: relative to the trigger) */
    DWORD set_mask;    /* CH_* bits set by this step */
    struct pad_state v; /* values of the channels in set_mask */
    BOOL end;          /* END step: releases all owned channels and finishes the macro */
};

struct macro
{
    WCHAR name[MACRO_MAX_NAME];
    enum macro_type type;
    BOOL enabled;
    DWORD trigger; /* exactly one STADIA_BUTTON_*, 0 = none */
    enum macro_mode mode;
    BYTE jitter_ms; /* 0..MACRO_JITTER_MAX_MS, random variation of the waits between steps */
    struct key_combo keys; /* used by MACRO_KEYS */
    WCHAR template_id[32];
    int step_count;
    struct macro_step *steps;
};

struct key_binding
{
    BOOL enabled;
    struct key_combo combo;
};

struct app_config
{
    int version;
    BOOL read_only; /* file has a newer version: read, never write */
    struct key_binding assist, capture;
    int macro_count;
    struct macro *macros;
};

struct parse_diag
{
    int line; /* 1-based line of the first error, 0 = none */
    WCHAR msg[128];
    int warnings;
};

/* config_parse: 0 = ok, 1 = loaded but at least one line was rejected (diag names the first), -1 = unusable. Caller: config_free. */
/* config_validate: 0 = valid, 1 = invalid (diag->msg), -1 = bad argument. steps_parse: 0 = ok, -1 = error (diag->line, 1-based). */
int config_parse(const WCHAR *text, size_t len, struct app_config *out, struct parse_diag *d);
int config_serialize(const struct app_config *c, WCHAR **out_text); /* caller frees with free() */
int config_validate(const struct app_config *c, struct parse_diag *d); /* limits, trigger conflicts */
int steps_parse(const WCHAR *text, struct macro *m, struct parse_diag *d); /* step editor */
int steps_format(const struct macro *m, WCHAR **out_text);
int config_clone(const struct app_config *src, struct app_config *dst);
void config_free(struct app_config *c);

#endif /* MACRO_H */
