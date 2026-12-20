/*
 * config_store.c -- Persistence of settings.ini: location, tolerant load, atomic save.
 * Behaviour per file state is documented in config_store.h.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <windows.h>
#include <shlobj.h>

#include "config_store.h"
#include "macro_templates.h"

#pragma comment(lib, "shell32.lib")

#define STORE_SUBDIR L"Stadia-ViGEm"
#define STORE_FILE L"settings.ini"
#define STORE_PATH_CHARS (MAX_PATH + 40) /* room for ".tmp" and ".bad-YYYYMMDD-HHMMSS-NN" */
#define WRITE_CHUNK 4096

static BOOL g_protect;             /* loaded file must never be written (newer version or not read) */
static BOOL g_backup_pending;      /* loaded file had rejected lines: copy it before the next save */
static LONGLONG g_fail_after = -1; /* test hook, see config_store_test_fail_write_after */

static void log_error(const WCHAR *what, DWORD err)
{
    WCHAR buf[256];

    swprintf_s(buf, _countof(buf), L"[stadia-vigem] config_store: %ls (Fehler %lu)\n", what, err);
    OutputDebugStringW(buf);
}

static void set_warn(WCHAR *warn, size_t n, const WCHAR *fmt, ...)
{
    va_list ap;

    if (warn == NULL || n == 0)
    {
        return;
    }
    va_start(ap, fmt);
    _vsnwprintf_s(warn, n, _TRUNCATE, fmt, ap);
    va_end(ap);
}

/* ---- paths ------------------------------------------------------------------------------- */

/* Directory of the store as a full path. An over-long override is an error, never a fallback. */
static int store_dir(WCHAR *buf, size_t n)
{
    WCHAR env[MAX_PATH];
    WCHAR appdata[MAX_PATH];
    DWORD len = GetEnvironmentVariableW(CONFIG_STORE_DIR_ENV, env, _countof(env));

    if (len >= _countof(env))
    {
        return -1;
    }
    if (len > 0)
    {
        DWORD full = GetFullPathNameW(env, (DWORD)n, buf, NULL);
        size_t l;

        if (full == 0 || full >= n)
        {
            return -1;
        }
        l = wcslen(buf);
        while (l > 3 && (buf[l - 1] == L'\\' || buf[l - 1] == L'/'))
        {
            buf[--l] = L'\0';
        }
        return 0;
    }
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, SHGFP_TYPE_CURRENT, appdata)))
    {
        return -1;
    }
    return swprintf_s(buf, n, L"%ls\\%ls", appdata, STORE_SUBDIR) < 0 ? -1 : 0;
}

int config_store_path(WCHAR *buf, size_t n)
{
    WCHAR dir[MAX_PATH];

    if (buf == NULL || n == 0 || store_dir(dir, _countof(dir)) != 0)
    {
        return -1;
    }
    return swprintf_s(buf, n, L"%ls\\%ls", dir, STORE_FILE) < 0 ? -1 : 0;
}

static BOOL ensure_dir(const WCHAR *dir)
{
    DWORD attr;
    int rc = SHCreateDirectoryExW(NULL, dir, NULL);

    if (rc == ERROR_SUCCESS)
    {
        return TRUE;
    }
    attr = GetFileAttributesW(dir);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0)
    {
        return TRUE;
    }
    log_error(L"Ordner kann nicht angelegt werden", (DWORD)rc);
    return FALSE;
}

/* Paths of the directory, settings.ini and settings.ini.tmp. */
static BOOL store_paths(WCHAR *dir, WCHAR *ini, WCHAR *tmp)
{
    if (store_dir(dir, MAX_PATH) != 0)
    {
        return FALSE;
    }
    return swprintf_s(ini, STORE_PATH_CHARS, L"%ls\\%ls", dir, STORE_FILE) >= 0 &&
           swprintf_s(tmp, STORE_PATH_CHARS, L"%ls.tmp", ini) >= 0;
}

/*
 * Moves (move = TRUE) or copies the file to <ini>.bad-YYYYMMDD-HHMMSS, with a suffix -2, -3 ...
 * when that name exists. name receives the new path.
 */
static BOOL backup_file(const WCHAR *ini, BOOL move, WCHAR *name, size_t n)
{
    SYSTEMTIME t;

    GetLocalTime(&t);
    for (int k = 1; k < 100; k++)
    {
        BOOL ok;
        DWORD err;

        if (k == 1)
        {
            swprintf_s(name, n, L"%ls.bad-%04u%02u%02u-%02u%02u%02u", ini, t.wYear, t.wMonth, t.wDay, t.wHour,
                       t.wMinute, t.wSecond);
        }
        else
        {
            swprintf_s(name, n, L"%ls.bad-%04u%02u%02u-%02u%02u%02u-%d", ini, t.wYear, t.wMonth, t.wDay, t.wHour,
                       t.wMinute, t.wSecond, k);
        }
        ok = move ? MoveFileExW(ini, name, MOVEFILE_WRITE_THROUGH) : CopyFileW(ini, name, TRUE);
        if (ok)
        {
            return TRUE;
        }
        err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS && err != ERROR_FILE_EXISTS)
        {
            log_error(move ? L"Sicherung (Umbenennen) fehlgeschlagen" : L"Sicherung (Kopie) fehlgeschlagen", err);
            SetLastError(err);
            return FALSE;
        }
    }
    return FALSE;
}

static const WCHAR *file_part(const WCHAR *path)
{
    const WCHAR *slash = wcsrchr(path, L'\\');

    return slash != NULL ? slash + 1 : path;
}

/* ---- save -------------------------------------------------------------------------------- */

void config_store_test_fail_write_after(LONGLONG bytes)
{
    g_fail_after = bytes;
}

static BOOL write_all(HANDLE h, const BYTE *data, DWORD len)
{
    DWORD done = 0;

    while (done < len)
    {
        DWORD chunk = len - done < WRITE_CHUNK ? len - done : WRITE_CHUNK;
        DWORD put = 0;

        if (g_fail_after >= 0 && (LONGLONG)done + chunk > g_fail_after)
        {
            DWORD allowed = g_fail_after > (LONGLONG)done ? (DWORD)(g_fail_after - done) : 0;

            if (allowed > 0)
            {
                WriteFile(h, data + done, allowed, &put, NULL);
            }
            SetLastError(ERROR_DISK_FULL);
            return FALSE;
        }
        if (!WriteFile(h, data + done, chunk, &put, NULL))
        {
            return FALSE;
        }
        if (put != chunk)
        {
            SetLastError(ERROR_WRITE_FAULT);
            return FALSE;
        }
        done += put;
    }
    return TRUE;
}

static char *to_utf8(const WCHAR *text, DWORD *bytes)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char *out;

    if (n <= 0)
    {
        return NULL;
    }
    out = (char *)malloc((size_t)n);
    if (out == NULL)
    {
        return NULL;
    }
    if (WideCharToMultiByte(CP_UTF8, 0, text, -1, out, n, NULL, NULL) != n)
    {
        free(out);
        return NULL;
    }
    *bytes = (DWORD)(n - 1); /* without the terminator */
    return out;
}

int config_store_save(const struct app_config *c)
{
    WCHAR dir[MAX_PATH];
    WCHAR ini[STORE_PATH_CHARS];
    WCHAR tmp[STORE_PATH_CHARS];
    WCHAR bak[STORE_PATH_CHARS];
    WCHAR *text = NULL;
    char *utf8;
    DWORD bytes = 0;
    HANDLE h;
    BOOL ok;
    DWORD err;

    if (c == NULL)
    {
        return -1;
    }
    /* config_serialize itself writes any version: a newer or unread file is protected here. */
    if (c->read_only || c->version > 1 || g_protect)
    {
        log_error(L"Speichern abgelehnt: Datei ist schreibgeschuetzt", 0);
        return CONFIG_STORE_READ_ONLY;
    }
    if (!store_paths(dir, ini, tmp) || !ensure_dir(dir))
    {
        return -1;
    }
    if (config_serialize(c, &text) != 0)
    {
        return -1;
    }
    utf8 = to_utf8(text, &bytes);
    free(text);
    if (utf8 == NULL)
    {
        return -1;
    }
    /* The loaded file had rejected lines: keep the original before it is replaced. */
    if (g_backup_pending && GetFileAttributesW(ini) != INVALID_FILE_ATTRIBUTES)
    {
        if (!backup_file(ini, FALSE, bak, _countof(bak)))
        {
            free(utf8);
            return -1;
        }
    }
    g_backup_pending = FALSE;

    h = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        log_error(L"Temporaere Datei kann nicht angelegt werden", GetLastError());
        free(utf8);
        return -1;
    }
    ok = write_all(h, (const BYTE *)utf8, bytes) && FlushFileBuffers(h);
    err = ok ? 0 : GetLastError();
    CloseHandle(h);
    free(utf8);
    if (ok && !MoveFileExW(tmp, ini, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        ok = FALSE;
        err = GetLastError();
    }
    if (!ok)
    {
        log_error(L"Speichern fehlgeschlagen, alte Datei bleibt erhalten", err);
        DeleteFileW(tmp);
        return -1;
    }
    return 0;
}

/* ---- load -------------------------------------------------------------------------------- */

int config_store_defaults(struct app_config *out)
{
    int count;

    if (out == NULL)
    {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    out->version = 1;
    count = macro_templates_count();
    if (count > MACRO_MAX_MACROS)
    {
        count = MACRO_MAX_MACROS;
    }
    if (count <= 0)
    {
        return 0;
    }
    out->macros = (struct macro *)calloc((size_t)count, sizeof(struct macro));
    if (out->macros == NULL)
    {
        return -1;
    }
    for (int i = 0; i < count; i++)
    {
        struct macro m;

        memset(&m, 0, sizeof(m));
        if (macro_templates_get(i, &m) == 0)
        {
            m.enabled = FALSE;
            m.trigger = 0;
            out->macros[out->macro_count++] = m;
        }
    }
    return 0;
}

/* Defaults that are never written: the file on disk was not read and must be kept. */
static int protected_defaults(struct app_config *out, WCHAR *warn, size_t n, const WCHAR *msg, DWORD err)
{
    if (config_store_defaults(out) != 0)
    {
        return -1;
    }
    out->read_only = TRUE;
    g_protect = TRUE;
    set_warn(warn, n, msg, err);
    return 0;
}

static int first_start(struct app_config *out, WCHAR *warn, size_t n)
{
    if (config_store_defaults(out) != 0)
    {
        return -1;
    }
    if (config_store_save(out) != 0)
    {
        set_warn(warn, n, L"Die Einstellungsdatei konnte nicht angelegt werden.");
    }
    return 0;
}

/* Unreadable content: keep it as .bad-*, continue with written defaults. */
static int corrupt_file(struct app_config *out, const WCHAR *ini, WCHAR *warn, size_t n)
{
    WCHAR bak[STORE_PATH_CHARS];

    if (!backup_file(ini, TRUE, bak, _countof(bak)))
    {
        return protected_defaults(out, warn, n,
                                  L"Die Einstellungsdatei ist besch\u00e4digt und konnte nicht gesichert werden "
                                  L"(Fehler %lu). \u00c4nderungen werden nicht gespeichert.",
                                  GetLastError());
    }
    if (config_store_defaults(out) != 0)
    {
        return -1;
    }
    if (config_store_save(out) != 0)
    {
        set_warn(warn, n,
                 L"Die Einstellungsdatei war besch\u00e4digt und liegt jetzt als %ls. Standardwerte geladen, "
                 L"aber nicht gespeichert.",
                 file_part(bak));
    }
    else
    {
        set_warn(warn, n, L"Die Einstellungsdatei war besch\u00e4digt und liegt jetzt als %ls. Standardwerte geladen.",
                 file_part(bak));
    }
    return 0;
}

/* Reads the whole file. Returns 1 on success, 0 when the content is unusable (too large), -1 on a read error. */
static int read_file(HANDLE h, BYTE **data, DWORD *len)
{
    LARGE_INTEGER size;
    DWORD got = 0;

    *data = NULL;
    *len = 0;
    if (!GetFileSizeEx(h, &size))
    {
        return -1;
    }
    if (size.QuadPart > CONFIG_STORE_MAX_BYTES)
    {
        return 0;
    }
    *data = (BYTE *)malloc((size_t)size.QuadPart + 1);
    if (*data == NULL)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return -1;
    }
    if (!ReadFile(h, *data, (DWORD)size.QuadPart, &got, NULL) || got != (DWORD)size.QuadPart)
    {
        free(*data);
        *data = NULL;
        return -1;
    }
    *len = got;
    return 1;
}

/* UTF-8 (optional BOM) to UTF-16. NULL for empty content, invalid UTF-8 or NUL characters. */
static WCHAR *decode(const BYTE *data, DWORD len, int *wlen)
{
    WCHAR *text;
    int n;

    if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF)
    {
        data += 3;
        len -= 3;
    }
    if (len == 0)
    {
        return NULL;
    }
    n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCCH)data, (int)len, NULL, 0);
    if (n <= 0)
    {
        return NULL;
    }
    text = (WCHAR *)malloc(((size_t)n + 1) * sizeof(WCHAR));
    if (text == NULL)
    {
        return NULL;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (LPCCH)data, (int)len, text, n) != n ||
        wmemchr(text, L'\0', (size_t)n) != NULL)
    {
        free(text);
        return NULL;
    }
    text[n] = L'\0';
    *wlen = n;
    return text;
}

/* TRUE if the line [p, end) is a section header "[macro.*]" (same test as config_parse). */
static BOOL is_macro_header(const WCHAR *p, const WCHAR *end)
{
    const WCHAR *close;

    while (p < end && (*p == L' ' || *p == L'\t' || *p == 0xFEFF))
    {
        p++;
    }
    if (p >= end || *p != L'[')
    {
        return FALSE;
    }
    close = wmemchr(p, L']', (size_t)(end - p));
    if (close == NULL)
    {
        return FALSE;
    }
    p++;
    while (p < close && iswspace(*p))
    {
        p++;
    }
    return close - p >= 6 && _wcsnicmp(p, L"macro.", 6) == 0;
}

static BOOL is_header(const WCHAR *p, const WCHAR *end)
{
    while (p < end && (*p == L' ' || *p == L'\t' || *p == 0xFEFF))
    {
        p++;
    }
    return p < end && *p == L'[' && wmemchr(p, L']', (size_t)(end - p)) != NULL;
}

/*
 * config_parse returned 1: some line was rejected. A rejected step line leaves its macro with a
 * missing step that may still validate, so an enabled macro would run changed. Every macro whose
 * section contains a rejected line is disabled (each [macro.*] section is parsed on its own).
 * If the sections cannot be matched to the loaded macros, all macros are disabled.
 * Returns the number of macros that were enabled and are now disabled.
 */
static int disable_damaged_macros(const WCHAR *text, int len, struct app_config *cfg)
{
    const WCHAR *end = text + len;
    const WCHAR *line = text;
    const WCHAR *sec_start = NULL;
    BOOL damaged[MACRO_MAX_MACROS];
    int sections = 0;
    int disabled = 0;

    memset(damaged, 0, sizeof(damaged));
    for (;;)
    {
        const WCHAR *eol = line;
        BOOL at_end;

        while (eol < end && *eol != L'\n')
        {
            eol++;
        }
        at_end = line >= end;
        if (sec_start != NULL && (at_end || is_header(line, eol)))
        {
            struct app_config part;
            struct parse_diag d;
            int rc = config_parse(sec_start, (size_t)(line - sec_start), &part, &d);

            if (sections < MACRO_MAX_MACROS)
            {
                damaged[sections] = rc != 0;
            }
            sections++;
            if (rc >= 0)
            {
                config_free(&part);
            }
            sec_start = NULL;
        }
        if (at_end)
        {
            break;
        }
        if (is_macro_header(line, eol))
        {
            sec_start = line;
        }
        line = eol < end ? eol + 1 : end;
    }
    if (sections > MACRO_MAX_MACROS)
    {
        sections = MACRO_MAX_MACROS; /* config_parse skips sections beyond the limit */
    }
    for (int i = 0; i < cfg->macro_count; i++)
    {
        BOOL off = sections != cfg->macro_count || damaged[i];

        if (off && cfg->macros[i].enabled)
        {
            cfg->macros[i].enabled = FALSE;
            disabled++;
        }
    }
    return disabled;
}

int config_store_load(struct app_config *out, WCHAR *warn, size_t n)
{
    WCHAR dir[MAX_PATH];
    WCHAR ini[STORE_PATH_CHARS];
    WCHAR tmp[STORE_PATH_CHARS];
    struct parse_diag d;
    struct parse_diag v;
    HANDLE h;
    BYTE *data = NULL;
    DWORD len = 0;
    WCHAR *text;
    int wlen = 0;
    int rc;

    set_warn(warn, n, L"");
    if (out == NULL)
    {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    g_protect = FALSE;
    g_backup_pending = FALSE;

    if (!store_paths(dir, ini, tmp))
    {
        return protected_defaults(out, warn, n,
                                  L"Der Ordner f\u00fcr die Einstellungen ist unbekannt (Fehler %lu). "
                                  L"\u00c4nderungen werden nicht gespeichert.",
                                  GetLastError());
    }
    DeleteFileW(tmp); /* left over by an interrupted save; settings.ini is still the previous file */

    h = CreateFileW(ini, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        DWORD err = GetLastError();

        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        {
            return first_start(out, warn, n);
        }
        log_error(L"Einstellungsdatei kann nicht geoeffnet werden", err);
        return protected_defaults(out, warn, n,
                                  L"Die Einstellungen konnten nicht gelesen werden (Fehler %lu). "
                                  L"\u00c4nderungen werden nicht gespeichert.",
                                  err);
    }
    rc = read_file(h, &data, &len);
    if (rc < 0)
    {
        DWORD err = GetLastError();

        CloseHandle(h);
        return protected_defaults(out, warn, n,
                                  L"Die Einstellungen konnten nicht gelesen werden (Fehler %lu). "
                                  L"\u00c4nderungen werden nicht gespeichert.",
                                  err);
    }
    CloseHandle(h);

    text = rc > 0 ? decode(data, len, &wlen) : NULL;
    free(data);
    if (text == NULL)
    {
        return corrupt_file(out, ini, warn, n);
    }
    rc = config_parse(text, (size_t)wlen, out, &d);
    if (rc < 0)
    {
        free(text);
        return protected_defaults(out, warn, n,
                                  L"Die Einstellungen konnten nicht geladen werden (Fehler %lu). "
                                  L"\u00c4nderungen werden nicht gespeichert.",
                                  ERROR_NOT_ENOUGH_MEMORY);
    }
    if (out->read_only)
    {
        g_protect = TRUE;
        set_warn(warn, n,
                 L"Die Einstellungsdatei hat die neuere Version %d und wird nur gelesen. "
                 L"\u00c4nderungen werden nicht gespeichert.",
                 out->version);
    }
    else if (rc > 0)
    {
        int off = disable_damaged_macros(text, wlen, out);

        g_backup_pending = TRUE;
        set_warn(warn, n,
                 L"Einstellungen: Zeile %d ignoriert (%ls). %d Makro(s) deaktiviert; das Original wird vor dem "
                 L"n\u00e4chsten Speichern gesichert.",
                 d.line, d.msg, off);
    }
    else if (config_validate(out, &v) != 0)
    {
        set_warn(warn, n, L"Einstellungen: %ls", v.msg);
    }
    free(text);
    return 0;
}
