/*
 * config_store.h -- Persistence of settings.ini. Owner: SV-MAKRO-5.
 * Location: %APPDATA%\Stadia-ViGEm\settings.ini, overridable with STADIA_VIGEM_CONFIG_DIR.
 *
 * Not thread-safe: call from one thread (the UI/tray thread).
 *
 * config_store_load, by state of the file:
 * - missing: defaults (version 1, all templates disabled) are returned and written.
 * - unreadable content (empty, invalid UTF-8, NUL characters, larger than
 *   CONFIG_STORE_MAX_BYTES): the file is renamed to settings.ini.bad-YYYYMMDD-HHMMSS, defaults
 *   are returned and written, warn names the backup.
 * - some lines rejected: the rest is returned, warn names the first bad line; the next
 *   successful save first copies the original to settings.ini.bad-YYYYMMDD-HHMMSS.
 * - version > 1: returned with read_only = TRUE; the file is never written.
 * - present but not openable or not parsable (locked, access denied, out of memory): defaults
 *   with read_only = TRUE, so the unread file is never overwritten.
 * A stale settings.ini.tmp from an interrupted save is deleted.
 */

#ifndef CONFIG_STORE_H
#define CONFIG_STORE_H

#include <stddef.h>
#include <windows.h>

#include "macro.h"

#define CONFIG_STORE_DIR_ENV L"STADIA_VIGEM_CONFIG_DIR"
#define CONFIG_STORE_MAX_BYTES (8 * 1024 * 1024)
#define CONFIG_STORE_READ_ONLY (-2) /* config_store_save: refused, the file must not be written */

/* Loads the file; on a missing or unreadable file fills defaults. warn receives a short message or "". Returns 0 on success. */
int config_store_load(struct app_config *out, WCHAR *warn, size_t n);
/* Writes atomically (.tmp + MoveFileEx). Refuses when c->read_only. Returns 0 on success. */
int config_store_save(const struct app_config *c);

/* Full path of settings.ini (directory from STADIA_VIGEM_CONFIG_DIR or %APPDATA%). Returns 0 on success. */
int config_store_path(WCHAR *buf, size_t n);
/* Defaults: version 1, no key bindings, all templates (disabled). Caller: config_free. Returns 0 on success. */
int config_store_defaults(struct app_config *out);
/*
 * Test hook: the next writes fail with ERROR_DISK_FULL after this many bytes of one file
 * (simulates an interrupted write). A negative value switches the hook off (default).
 */
void config_store_test_fail_write_after(LONGLONG bytes);

#endif /* CONFIG_STORE_H */
