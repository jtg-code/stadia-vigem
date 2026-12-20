/*
 * app_api.c -- UI-facing application interface (in-memory stub, real code: SV-MAKRO-5).
 */

#include <string.h>

#include "app_api.h"

static struct key_binding stub_assist;
static struct key_binding stub_capture;

static int stub_get_config(struct app_config *out)
{
    memset(out, 0, sizeof(*out));
    out->version = 1;
    out->assist = stub_assist;
    out->capture = stub_capture;
    return 0;
}

static int stub_apply_config(const struct app_config *c, WCHAR *err, size_t n)
{
    if (err != NULL && n > 0)
    {
        err[0] = L'\0';
    }
    stub_assist = c->assist;
    stub_capture = c->capture;
    return 0;
}

static int stub_rec_start(void)
{
    return -1;
}

static int stub_rec_status(int *steps, DWORD *ms)
{
    if (steps != NULL)
    {
        *steps = 0;
    }
    if (ms != NULL)
    {
        *ms = 0;
    }
    return 0;
}

static int stub_rec_stop(struct macro *out)
{
    (void)out;
    return -1;
}

static int stub_controller_count(void)
{
    return 0;
}

static const struct app_api stub_api = {
    .get_config = stub_get_config,
    .apply_config = stub_apply_config,
    .rec_start = stub_rec_start,
    .rec_status = stub_rec_status,
    .rec_stop = stub_rec_stop,
    .controller_count = stub_controller_count};

const struct app_api *app_api_get(void)
{
    return &stub_api;
}
