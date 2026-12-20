// LINK: stadia-vigem/src/config_store.c stadia-vigem/src/app_api.c stadia-vigem/src/macro_runtime.c
/*
 * test_config_store.c -- settings.ini persistence (config_store) and app_api apply_config.
 * Works only in a fresh directory below %TEMP% (STADIA_VIGEM_CONFIG_DIR); it refuses to run
 * when the store would resolve to any other place, so the real %APPDATA% is never touched.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#include "app_api.h"
#include "config_store.h"
#include "macro.h"
#include "macro_templates.h"
#include "runtime.h"
#include "tinytest.h"

static WCHAR g_root[MAX_PATH]; /* %TEMP%\stadia-vigem-test-<pid>-<tick> */
static WCHAR g_dir[MAX_PATH];  /* current config directory below g_root */
static WCHAR g_ini[MAX_PATH];  /* g_dir\settings.ini */

/* ---- file helpers ------------------------------------------------------------------------- */

static BOOL read_bytes(const WCHAR *path, BYTE **data, DWORD *len)
{
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    LARGE_INTEGER size;
    DWORD got = 0;

    *data = NULL;
    *len = 0;
    if (h == INVALID_HANDLE_VALUE)
    {
        return FALSE;
    }
    if (!GetFileSizeEx(h, &size) || size.QuadPart > 16 * 1024 * 1024)
    {
        CloseHandle(h);
        return FALSE;
    }
    *data = (BYTE *)malloc((size_t)size.QuadPart + 1);
    if (*data == NULL || !ReadFile(h, *data, (DWORD)size.QuadPart, &got, NULL) || got != (DWORD)size.QuadPart)
    {
        free(*data);
        *data = NULL;
        CloseHandle(h);
        return FALSE;
    }
    CloseHandle(h);
    *len = got;
    return TRUE;
}

static BOOL write_bytes(const WCHAR *path, const void *data, DWORD len)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD put = 0;
    BOOL ok;

    if (h == INVALID_HANDLE_VALUE)
    {
        return FALSE;
    }
    ok = WriteFile(h, data, len, &put, NULL) && put == len;
    CloseHandle(h);
    return ok;
}

static BOOL write_text(const WCHAR *path, const char *text)
{
    return write_bytes(path, text, (DWORD)strlen(text));
}

static BOOL exists(const WCHAR *path)
{
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL last_write(const WCHAR *path, FILETIME *ft)
{
    WIN32_FILE_ATTRIBUTE_DATA a;

    if (!GetFileAttributesExW(path, GetFileExInfoStandard, &a))
    {
        return FALSE;
    }
    *ft = a.ftLastWriteTime;
    return TRUE;
}

/* Number of files in g_dir matching pattern; the first match is copied to first (may be NULL). */
static int count_files(const WCHAR *pattern, WCHAR *first, size_t n)
{
    WCHAR spec[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE f;
    int count = 0;

    swprintf_s(spec, _countof(spec), L"%ls\\%ls", g_dir, pattern);
    f = FindFirstFileW(spec, &fd);
    if (f == INVALID_HANDLE_VALUE)
    {
        return 0;
    }
    do
    {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
        {
            if (count == 0 && first != NULL)
            {
                swprintf_s(first, n, L"%ls\\%ls", g_dir, fd.cFileName);
            }
            count++;
        }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return count;
}

static void delete_tree(const WCHAR *dir)
{
    WCHAR spec[MAX_PATH];
    WCHAR path[MAX_PATH];
    WIN32_FIND_DATAW fd;
    HANDLE f;

    swprintf_s(spec, _countof(spec), L"%ls\\*", dir);
    f = FindFirstFileW(spec, &fd);
    if (f != INVALID_HANDLE_VALUE)
    {
        do
        {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
            {
                continue;
            }
            swprintf_s(path, _countof(path), L"%ls\\%ls", dir, fd.cFileName);
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
            {
                delete_tree(path);
            }
            else
            {
                SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(path);
            }
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    RemoveDirectoryW(dir);
}

/* Points the store to a new empty directory g_root\name. FALSE if the store would resolve elsewhere. */
static BOOL use_dir(const WCHAR *name, BOOL create)
{
    WCHAR resolved[MAX_PATH];
    size_t root_len = wcslen(g_root);

    swprintf_s(g_dir, _countof(g_dir), L"%ls\\%ls", g_root, name);
    swprintf_s(g_ini, _countof(g_ini), L"%ls\\settings.ini", g_dir);
    delete_tree(g_dir);
    if (create && !CreateDirectoryW(g_dir, NULL))
    {
        return FALSE;
    }
    if (!SetEnvironmentVariableW(CONFIG_STORE_DIR_ENV, g_dir))
    {
        return FALSE;
    }
    /* Safety: never let the test touch a store outside the temporary root. */
    if (config_store_path(resolved, _countof(resolved)) != 0 || _wcsnicmp(resolved, g_root, root_len) != 0 ||
        _wcsicmp(resolved, g_ini) != 0)
    {
        return FALSE;
    }
    return TRUE;
}

static BOOL same_file_as(const WCHAR *path, const BYTE *data, DWORD len)
{
    BYTE *now = NULL;
    DWORD now_len = 0;
    BOOL same;

    if (!read_bytes(path, &now, &now_len))
    {
        return FALSE;
    }
    same = now_len == len && memcmp(now, data, len) == 0;
    free(now);
    return same;
}

static BOOL macro_from_steps(struct macro *m, const WCHAR *name, DWORD trigger, BOOL enabled)
{
    memset(m, 0, sizeof(*m));
    wcscpy_s(m->name, _countof(m->name), name);
    m->type = MACRO_CONTROLLER;
    m->mode = MACRO_ONCE;
    m->enabled = enabled;
    m->trigger = trigger;
    m->jitter_ms = 2;
    m->step_count = 2;
    m->steps = (struct macro_step *)calloc(2, sizeof(struct macro_step));
    if (m->steps == NULL)
    {
        return FALSE;
    }
    m->steps[0].set_mask = CH_A;
    m->steps[0].v.buttons = XUSB_GAMEPAD_A;
    m->steps[1].delay_ms = 40;
    m->steps[1].end = TRUE;
    return TRUE;
}

/* ---- cases -------------------------------------------------------------------------------- */

static void test_first_start_creates_defaults(void)
{
    struct app_config c;
    WCHAR warn[200] = L"x";

    CHECK(use_dir(L"first", FALSE)); /* directory does not exist yet */
    CHECK_EQ(config_store_load(&c, warn, _countof(warn)), 0);
    CHECK(warn[0] == L'\0');
    CHECK_EQ(c.version, 1);
    CHECK(!c.read_only);
    CHECK(!c.assist.enabled && !c.capture.enabled);
    CHECK_EQ(c.macro_count, macro_templates_count());
    for (int i = 0; i < c.macro_count; i++)
    {
        CHECK(!c.macros[i].enabled);
        CHECK_EQ(c.macros[i].trigger, 0);
    }
    CHECK(exists(g_ini));
    CHECK_EQ(count_files(L"*.tmp", NULL, 0), 0);
    config_free(&c);
}

static void test_save_roundtrip_leaves_no_tmp(void)
{
    struct app_config c;
    struct app_config back;
    WCHAR warn[200];

    CHECK(use_dir(L"roundtrip", TRUE));
    CHECK_EQ(config_store_defaults(&c), 0);
    c.assist.enabled = TRUE;
    c.assist.combo.mods = KC_CTRL | KC_SHIFT;
    c.assist.combo.vk = VK_F13;
    CHECK_EQ(config_store_save(&c), 0);
    CHECK_EQ(count_files(L"*.tmp", NULL, 0), 0);
    CHECK_EQ(count_files(L"*.bad-*", NULL, 0), 0);
    CHECK_EQ(config_store_load(&back, warn, _countof(warn)), 0);
    CHECK(warn[0] == L'\0');
    CHECK(back.assist.enabled);
    CHECK_EQ(back.assist.combo.mods, KC_CTRL | KC_SHIFT);
    CHECK_EQ(back.assist.combo.vk, VK_F13);
    CHECK_EQ(config_store_save(NULL), -1);
    config_free(&back);
    config_free(&c);
}

/* An interrupted write (disk full after 10 bytes) must leave the previous file intact. */
static void test_interrupted_write_keeps_old_file(void)
{
    struct app_config a;
    struct app_config b;
    BYTE *before = NULL;
    DWORD before_len = 0;

    CHECK(use_dir(L"interrupted", TRUE));
    CHECK_EQ(config_store_defaults(&a), 0);
    a.capture.enabled = TRUE;
    a.capture.combo.mods = KC_WIN | KC_ALT;
    a.capture.combo.vk = VK_SNAPSHOT;
    CHECK_EQ(config_store_save(&a), 0);
    CHECK(read_bytes(g_ini, &before, &before_len));

    CHECK_EQ(config_store_defaults(&b), 0);
    b.assist.enabled = TRUE;
    b.assist.combo.mods = KC_CTRL;
    b.assist.combo.vk = VK_F14;
    config_store_test_fail_write_after(10);
    CHECK(config_store_save(&b) != 0);
    config_store_test_fail_write_after(-1);

    CHECK(before != NULL && same_file_as(g_ini, before, before_len));
    CHECK_EQ(count_files(L"*.tmp", NULL, 0), 0);
    free(before);
    config_free(&a);
    config_free(&b);
}

static void check_corrupt(const void *bytes, DWORD len, int bad_files_expected)
{
    struct app_config c;
    struct app_config again;
    WCHAR warn[200] = L"";
    WCHAR bad[MAX_PATH] = L"";

    CHECK(write_bytes(g_ini, bytes, len));
    CHECK_EQ(config_store_load(&c, warn, _countof(warn)), 0);
    CHECK(wcsstr(warn, L".bad-") != NULL);
    CHECK_EQ(count_files(L"settings.ini.bad-*", bad, _countof(bad)), bad_files_expected);
    if (bad_files_expected == 1)
    {
        CHECK(same_file_as(bad, bytes, len)); /* the broken file is kept byte for byte */
    }
    /* defaults loaded and written as a fresh, valid file */
    CHECK(!c.read_only);
    CHECK(!c.assist.enabled && !c.capture.enabled);
    CHECK_EQ(c.macro_count, macro_templates_count());
    CHECK(exists(g_ini));
    CHECK_EQ(config_store_load(&again, warn, _countof(warn)), 0);
    CHECK(warn[0] == L'\0');
    config_free(&again);
    config_free(&c);
}

static void test_corrupt_file_is_moved_to_bad(void)
{
    static const BYTE garbage[] = {0xFF, 0xFE, 0x00, 0x5B, 0xC3, 0x28, 0x80, 0x0A, 0xE2, 0x82};
    static const BYTE zeros[64] = {0};

    CHECK(use_dir(L"corrupt", TRUE));
    check_corrupt(garbage, sizeof(garbage), 1);
    /* NUL-filled file (typical after a crash); a second backup in the same second gets a suffix */
    check_corrupt(zeros, sizeof(zeros), 2);
    check_corrupt("", 0, 3); /* empty file */
}

static void test_partial_file_keeps_rest_and_backs_up_once(void)
{
    static const char text[] =
        "; Testdatei\n"                 /* 1 */
        "[general]\n"                   /* 2 */
        "version=1\n"                   /* 3 */
        "[button.assist]\n"             /* 4 */
        "enabled=1\n"                   /* 5 */
        "keys=CTRL+SHIFT+F13\n"         /* 6 */
        "das ist kaputt\n"              /* 7 */
        "[macro.1]\n"                   /* 8 */
        "name=Test\n"                   /* 9 */
        "type=controller\n"             /* 10 */
        "enabled=1\n"                   /* 11 */
        "trigger=LEFT\n"                /* 12 */
        "step=0 A=1\n"                  /* 13 */
        "step=abc B=1\n"                /* 14: rejected, the macro would run without it */
        "step=50 END\n"                 /* 15 */
        "[macro.2]\n"                   /* 16 */
        "name=Heil\n"                   /* 17 */
        "enabled=1\n"                   /* 18 */
        "trigger=RIGHT\n"               /* 19 */
        "step=0 X=1\n"                  /* 20 */
        "step=30 END\n";                /* 21 */
    struct app_config c;
    WCHAR warn[200] = L"";
    WCHAR bad[MAX_PATH] = L"";

    CHECK(use_dir(L"partial", TRUE));
    CHECK(write_text(g_ini, text));
    CHECK_EQ(config_store_load(&c, warn, _countof(warn)), 0);
    CHECK(wcsstr(warn, L"Zeile 7") != NULL);
    CHECK(c.assist.enabled); /* a binding with a rejected line cannot run changed: kept */
    CHECK_EQ(c.macro_count, 2);
    if (c.macro_count == 2)
    {
        CHECK(wcscmp(c.macros[0].name, L"Test") == 0);
        CHECK(!c.macros[0].enabled); /* damaged macro is switched off */
        CHECK(c.macros[1].enabled);  /* intact macro stays on */
    }
    CHECK_EQ(count_files(L"settings.ini.bad-*", NULL, 0), 0); /* nothing lost yet: file untouched */

    CHECK_EQ(config_store_save(&c), 0);
    CHECK_EQ(count_files(L"settings.ini.bad-*", bad, _countof(bad)), 1);
    CHECK(same_file_as(bad, (const BYTE *)text, (DWORD)strlen(text)));
    CHECK_EQ(config_store_save(&c), 0);
    CHECK_EQ(count_files(L"settings.ini.bad-*", NULL, 0), 1); /* only the first save backs up */
    config_free(&c);
}

static void test_stale_tmp_is_removed(void)
{
    struct app_config c;
    WCHAR tmp[MAX_PATH];
    WCHAR warn[200];

    CHECK(use_dir(L"staletmp", TRUE));
    swprintf_s(tmp, _countof(tmp), L"%ls.tmp", g_ini);
    CHECK(write_text(g_ini, "[general]\nversion=1\n"));
    CHECK(write_text(tmp, "[gen"));
    CHECK_EQ(config_store_load(&c, warn, _countof(warn)), 0);
    CHECK(!exists(tmp));
    config_free(&c);
}

static void test_locked_file_is_never_overwritten(void)
{
    static const char text[] = "[general]\nversion=1\n[button.assist]\nenabled=1\nkeys=CTRL+F13\n";
    struct app_config c;
    WCHAR warn[200] = L"";
    HANDLE lock;

    CHECK(use_dir(L"locked", TRUE));
    CHECK(write_text(g_ini, text));
    lock = CreateFileW(g_ini, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL); /* no sharing */
    CHECK(lock != INVALID_HANDLE_VALUE);
    CHECK_EQ(config_store_load(&c, warn, _countof(warn)), 0);
    CHECK(warn[0] != L'\0');
    CHECK(c.read_only);
    CHECK_EQ(config_store_save(&c), CONFIG_STORE_READ_ONLY);
    c.read_only = FALSE;
    CHECK_EQ(config_store_save(&c), CONFIG_STORE_READ_ONLY); /* the store remembers it */
    CloseHandle(lock);
    CHECK(same_file_as(g_ini, (const BYTE *)text, (DWORD)strlen(text)));
    CHECK_EQ(count_files(L"settings.ini.bad-*", NULL, 0), 0);
    config_free(&c);
}

/* version=2: read only; neither the store nor app_api->apply_config may write the file. */
static void test_newer_version_is_read_only(void)
{
    static const char text[] = "[general]\nversion=2\n[button.capture]\nenabled=1\nkeys=WIN+ALT+SNAPSHOT\n";
    const struct app_api *api = app_api_get();
    struct app_config c;
    struct app_config ui;
    WCHAR warn[200];
    WCHAR err[160] = L"";
    FILETIME t0;
    FILETIME t1;

    CHECK(use_dir(L"version2", TRUE));
    CHECK(write_text(g_ini, text));
    CHECK(last_write(g_ini, &t0));
    Sleep(20); /* a rewrite would get a later time stamp */
    CHECK_EQ(config_store_load(&c, warn, _countof(warn)), 0);
    CHECK(c.read_only);
    CHECK_EQ(c.version, 2);
    CHECK(c.capture.enabled);
    CHECK_EQ(config_store_save(&c), CONFIG_STORE_READ_ONLY);

    CHECK_EQ(rt_apply_config(&c), 0); /* what main.c does at start */
    CHECK_EQ(api->get_config(&ui), 0);
    CHECK(ui.read_only);
    ui.assist.enabled = TRUE;
    ui.assist.combo.mods = KC_CTRL;
    ui.assist.combo.vk = VK_F13;
    CHECK(api->apply_config(&ui, err, _countof(err)) != 0);
    CHECK(err[0] != L'\0');
    ui.read_only = FALSE; /* a UI that drops the flag must not get past it either */
    CHECK(api->apply_config(&ui, err, _countof(err)) != 0);

    CHECK(same_file_as(g_ini, (const BYTE *)text, (DWORD)strlen(text)));
    CHECK(last_write(g_ini, &t1));
    CHECK(CompareFileTime(&t0, &t1) == 0);
    config_free(&ui);
    config_free(&c);
    rt_shutdown();
}

/* apply_config: validates, stores, activates; a rejected config leaves the file alone. */
static void test_apply_config_validates_and_stores(void)
{
    const struct app_api *api = app_api_get();
    struct app_config c;
    struct app_config ui;
    struct app_config back;
    struct macro m[2];
    WCHAR warn[200];
    WCHAR err[160] = L"x";
    BYTE *before = NULL;
    DWORD before_len = 0;

    CHECK(use_dir(L"apply", TRUE));
    CHECK_EQ(config_store_load(&c, warn, _countof(warn)), 0);
    CHECK_EQ(rt_apply_config(&c), 0);

    CHECK_EQ(api->get_config(&ui), 0);
    ui.assist.enabled = TRUE;
    ui.assist.combo.mods = KC_CTRL | KC_SHIFT;
    ui.assist.combo.vk = VK_F13;
    CHECK_EQ(api->apply_config(&ui, err, _countof(err)), 0);
    CHECK(err[0] == L'\0');
    CHECK_EQ(config_store_load(&back, warn, _countof(warn)), 0);
    CHECK(back.assist.enabled && back.assist.combo.vk == VK_F13);
    config_free(&back);
    config_free(&ui);

    /* conflict: two enabled macros on LEFT -> rejected with a message, file unchanged */
    CHECK(read_bytes(g_ini, &before, &before_len));
    CHECK_EQ(api->get_config(&ui), 0);
    CHECK(macro_from_steps(&m[0], L"Eins", STADIA_BUTTON_LEFT, TRUE));
    CHECK(macro_from_steps(&m[1], L"Zwei", STADIA_BUTTON_LEFT, TRUE));
    config_free(&ui);
    memset(&ui, 0, sizeof(ui));
    ui.version = 1;
    ui.macro_count = 2;
    ui.macros = m;
    CHECK(api->apply_config(&ui, err, _countof(err)) != 0);
    CHECK(wcsstr(err, L"Zwei") != NULL);
    CHECK(before != NULL && same_file_as(g_ini, before, before_len));
    /* the rejected config was not activated either */
    CHECK_EQ(api->get_config(&back), 0);
    CHECK_EQ(back.macro_count, macro_templates_count());
    CHECK(back.assist.enabled);
    config_free(&back);
    free(m[0].steps);
    free(m[1].steps);
    free(before);
    config_free(&c);
    rt_shutdown();
}

int main(void)
{
    WCHAR temp[MAX_PATH];

    if (GetTempPathW(_countof(temp), temp) == 0)
    {
        printf("test_config_store: no temp directory\n");
        return 1;
    }
    swprintf_s(g_root, _countof(g_root), L"%lsstadia-vigem-test-%lu-%lu", temp, GetCurrentProcessId(), GetTickCount());
    if (!CreateDirectoryW(g_root, NULL))
    {
        printf("test_config_store: cannot create the temp directory\n");
        return 1;
    }
    if (!use_dir(L"guard", TRUE))
    {
        printf("test_config_store: STADIA_VIGEM_CONFIG_DIR is not honoured, refusing to run\n");
        delete_tree(g_root);
        return 1;
    }

    test_first_start_creates_defaults();
    test_save_roundtrip_leaves_no_tmp();
    test_interrupted_write_keeps_old_file();
    test_corrupt_file_is_moved_to_bad();
    test_partial_file_keeps_rest_and_backs_up_once();
    test_stale_tmp_is_removed();
    test_locked_file_is_never_overwritten();
    test_newer_version_is_read_only();
    test_apply_config_validates_and_stores();

    delete_tree(g_root);
    return tt_finish("test_config_store");
}
