/*
 * config_store.h -- Persistence of settings.ini. Owner: SV-MAKRO-5.
 * Location: %APPDATA%\Stadia-ViGEm\settings.ini, overridable with STADIA_VIGEM_CONFIG_DIR.
 */

#ifndef CONFIG_STORE_H
#define CONFIG_STORE_H

#include <stddef.h>
#include <windows.h>

#include "macro.h"

/* Loads the file; on a missing or unreadable file fills defaults. warn receives a short message or "". Returns 0 on success. */
int config_store_load(struct app_config *out, WCHAR *warn, size_t n);
/* Writes atomically (.tmp + MoveFileEx). Refuses when c->read_only. Returns 0 on success. */
int config_store_save(const struct app_config *c);

#endif /* CONFIG_STORE_H */
