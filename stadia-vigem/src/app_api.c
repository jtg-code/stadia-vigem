/*
 * app_api.c -- UI-facing application interface: active configuration (runtime), validation,
 * persistence (config_store) and macro recording with paused engines. Called on the UI thread.
 *
 * apply_config: validate -> refuse when the file is read only -> save atomically -> activate.
 * Returns 0, or non-zero with a message in err; on any error neither the file nor the active
 * configuration changes.
 */

#include <string.h>
#include <wchar.h>

#include "app_api.h"
#include "config_store.h"
#include "runtime.h"

static void set_err(WCHAR *err, size_t n, const WCHAR *msg)
{
    if (err != NULL && n > 0)
    {
        wcsncpy_s(err, n, msg, _TRUNCATE);
    }
}

static int api_get_config(struct app_config *out)
{
    return rt_get_config(out);
}

static int api_apply_config(const struct app_config *c, WCHAR *err, size_t n)
{
    struct parse_diag d;
    struct app_config active;
    struct app_config copy;
    BOOL read_only;
    int rc;

    set_err(err, n, L"");
    if (c == NULL)
    {
        set_err(err, n, L"Keine Einstellungen \u00fcbergeben.");
        return -1;
    }
    if (config_validate(c, &d) != 0)
    {
        set_err(err, n, d.msg[0] != L'\0' ? d.msg : L"Die Einstellungen sind ung\u00fcltig.");
        return 1;
    }
    if (rt_get_config(&active) != 0)
    {
        set_err(err, n, L"Nicht genug Speicher.");
        return -1;
    }
    read_only = active.read_only || c->read_only || c->version > 1;
    config_free(&active);
    if (read_only)
    {
        set_err(err, n,
                L"Die Einstellungsdatei ist schreibgesch\u00fctzt (neuere Version oder nicht lesbar). "
                L"\u00c4nderungen werden nicht gespeichert.");
        return 2;
    }
    if (config_clone(c, &copy) != 0)
    {
        set_err(err, n, L"Nicht genug Speicher.");
        return -1;
    }
    copy.version = 1;
    rc = config_store_save(&copy);
    if (rc != 0)
    {
        set_err(err, n,
                rc == CONFIG_STORE_READ_ONLY
                    ? L"Die Einstellungsdatei ist schreibgesch\u00fctzt. \u00c4nderungen werden nicht gespeichert."
                    : L"Die Einstellungen konnten nicht gespeichert werden.");
        config_free(&copy);
        return 3;
    }
    if (rt_apply_config(&copy) != 0)
    {
        set_err(err, n, L"Gespeichert, aber nicht aktiviert (nicht genug Speicher).");
        config_free(&copy);
        return 4;
    }
    config_free(&copy);
    return 0;
}

static int api_rec_start(void)
{
    return rt_rec_start();
}

static int api_rec_status(int *steps, DWORD *ms)
{
    return rt_rec_status(steps, ms);
}

static int api_rec_stop(struct macro *out)
{
    return rt_rec_stop(out);
}

static int api_controller_count(void)
{
    return rt_device_count();
}

static const struct app_api api = {
    .get_config = api_get_config,
    .apply_config = api_apply_config,
    .rec_start = api_rec_start,
    .rec_status = api_rec_status,
    .rec_stop = api_rec_stop,
    .controller_count = api_controller_count};

const struct app_api *app_api_get(void)
{
    return &api;
}
