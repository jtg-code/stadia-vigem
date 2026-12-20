/*
 * app_api.h -- Interface between the UI and the application (frozen after SV-MAKRO-1).
 * Stub in SV-MAKRO-1, real implementation in SV-MAKRO-5.
 */

#ifndef APP_API_H
#define APP_API_H

#include <stddef.h>
#include <windows.h>

#include "macro.h"

struct app_api
{
    int (*get_config)(struct app_config *out);                         /* caller frees with config_free */
    int (*apply_config)(const struct app_config *c, WCHAR *err, size_t n); /* validate, store, activate */
    int (*rec_start)(void);
    int (*rec_status)(int *steps, DWORD *ms);
    int (*rec_stop)(struct macro *out);
    int (*controller_count)(void);
};

const struct app_api *app_api_get(void);

#endif /* APP_API_H */
