/*
 * macro_format.c -- Parser, serializer and validation of settings.ini (stub, real code: SV-MAKRO-2).
 */

#include "macro.h"

int config_parse(const WCHAR *text, size_t len, struct app_config *out, struct parse_diag *d)
{
    (void)text;
    (void)len;
    (void)out;
    (void)d;
    return -1;
}

int config_serialize(const struct app_config *c, WCHAR **out_text)
{
    (void)c;
    (void)out_text;
    return -1;
}

int config_validate(const struct app_config *c, struct parse_diag *d)
{
    (void)c;
    (void)d;
    return -1;
}

int steps_parse(const WCHAR *text, struct macro *m, struct parse_diag *d)
{
    (void)text;
    (void)m;
    (void)d;
    return -1;
}

int steps_format(const struct macro *m, WCHAR **out_text)
{
    (void)m;
    (void)out_text;
    return -1;
}

int config_clone(const struct app_config *src, struct app_config *dst)
{
    (void)src;
    (void)dst;
    return -1;
}

void config_free(struct app_config *c)
{
    (void)c;
}
