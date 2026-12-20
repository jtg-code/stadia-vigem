/*
 * keys.h -- Keyboard combinations: text form and SendInput sequences.
 * Owner: SV-MAKRO-2 (additive changes only).
 */

#ifndef KEYS_H
#define KEYS_H

#include <stddef.h>
#include <windows.h>

#include "macro.h"

/* "WIN+ALT+SNAPSHOT", "CTRL+0x7C". Returns 0 on success, -1 on a syntax error. */
int key_combo_parse(const WCHAR *s, struct key_combo *out);
/* "CTRL+SHIFT+F13", or localized "Strg+Umschalt+F13". Returns 0 on success, -1 if buf is too small. */
int key_combo_format(const struct key_combo *k, WCHAR *buf, size_t n, BOOL localized);
/* Pure: modifiers Ctrl, Shift, Alt, Win (left variants) then the key when pressing, reversed when releasing. Returns the event count or -1. */
int keys_build_inputs(const struct key_combo *k, BOOL down, INPUT *out, int max);

#endif /* KEYS_H */
