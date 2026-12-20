/*
 * macro_templates.h -- Rocket League macro templates.
 * Owner: SV-MAKRO-7 (additive changes only).
 */

#ifndef MACRO_TEMPLATES_H
#define MACRO_TEMPLATES_H

#include "macro.h"

int macro_templates_count(void);
/* Fills out with template i (disabled, no trigger); the caller frees out->steps. Returns 0 on success. */
int macro_templates_get(int i, struct macro *out);

#endif /* MACRO_TEMPLATES_H */
