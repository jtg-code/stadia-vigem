/*
 * keys_build.c -- Key combination parsing and SendInput sequences (stub, real code: SV-MAKRO-2).
 */

#include "keys.h"

int key_combo_parse(const WCHAR *s, struct key_combo *out)
{
    (void)s;
    (void)out;
    return -1;
}

int key_combo_format(const struct key_combo *k, WCHAR *buf, size_t n, BOOL localized)
{
    (void)k;
    (void)buf;
    (void)n;
    (void)localized;
    return -1;
}

int keys_build_inputs(const struct key_combo *k, BOOL down, INPUT *out, int max)
{
    (void)k;
    (void)down;
    (void)out;
    (void)max;
    return -1;
}
