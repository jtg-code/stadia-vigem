/*
 * macro_templates.c -- Rocket League macro templates (SV-MAKRO-7).
 *
 * Only timing numbers and button assignments are taken from the sources named below. No code
 * was copied. All timings are UNVERIFIED starting values: fine-tune them on your own setup.
 * Templates are disabled and have no trigger (the user picks the key). Air Roll left = LT,
 * Air Roll right = RB. Everything else is the standard Rocket League Xbox layout (assumption A1).
 */

#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "macro_templates.h"

#define TPL_JITTER_MS 2
#define TPL_COUNT 4

/* Speedflip links: numbers from tynidev/SpeedFlipTrainer (GPL-3.0), BotAttempt::Become26Bot. */
static const WCHAR tpl_speedflip_left[] =
    L"# Speedflip links (rl_speedflip_left)\n"
    L"# Quelle: tynidev/SpeedFlipTrainer (GPL-3.0), BotAttempt::Become26Bot; nur Zahlenwerte uebernommen.\n"
    L"# unverifiziert, am eigenen Setup feinjustieren\n"
    L"0 RT=255 B=1\n"
    L"490 A=1 LX=100\n"
    L"92 A=0\n"
    L"25 A=1 LX=-44 LY=90\n"
    L"42 A=0 LX=0 LY=-100\n"
    L"492 LX=-75 LY=-75\n"
    L"133 LX=0 LY=-100 LT=255\n"
    L"333 END\n";

/* Speedflip rechts: mirror of the left template (LX sign flipped, LT=255 replaced by RB=1). */
static const WCHAR tpl_speedflip_right[] =
    L"# Speedflip rechts (rl_speedflip_right)\n"
    L"# Quelle: tynidev/SpeedFlipTrainer (GPL-3.0), BotAttempt::Become26Bot; Spiegel der linken Vorlage.\n"
    L"# unverifiziert, am eigenen Setup feinjustieren\n"
    L"0 RT=255 B=1\n"
    L"490 A=1 LX=-100\n"
    L"92 A=0\n"
    L"25 A=1 LX=44 LY=90\n"
    L"42 A=0 LX=0 LY=-100\n"
    L"492 LX=75 LY=-75\n"
    L"133 LX=0 LY=-100 RB=1\n"
    L"333 END\n";

/* Fast Aerial: RLBot Jumping-Physics, VirxERLU util/routines.py (numbers only). */
static const WCHAR tpl_fast_aerial[] =
    L"# Fast Aerial (rl_fast_aerial)\n"
    L"# Quellen: RLBot \"Jumping-Physics\"; VirxERLU util/routines.py (nur Zahlenwerte uebernommen).\n"
    L"# unverifiziert, am eigenen Setup feinjustieren\n"
    L"0 A=1 B=1 LY=-100\n"
    L"200 A=0 LY=0\n"
    L"25 A=1\n"
    L"50 A=0 LY=-100\n"
    L"250 END\n";

/* Half Flip: ViliamVadocz/Otter, atalantus/IAmHuman, Darxeal/BotimusPrime (numbers only). */
static const WCHAR tpl_half_flip[] =
    L"# Half Flip (rl_half_flip)\n"
    L"# Quellen: ViliamVadocz/Otter half_flip.py; atalantus/IAmHuman half_flip.py; Darxeal/BotimusPrime\n"
    L"# half_flip.py (nur Zahlenwerte uebernommen).\n"
    L"# unverifiziert, am eigenen Setup feinjustieren\n"
    L"0 A=1 LY=-100\n"
    L"100 A=0\n"
    L"50 A=1\n"
    L"200 A=0 LY=100\n"
    L"150 RB=1 B=1\n"
    L"450 END\n";

struct tpl_def
{
    const WCHAR *id;
    const WCHAR *name;
    const WCHAR *text;
};

static const struct tpl_def tpl_defs[TPL_COUNT] = {
    {L"rl_speedflip_left", L"Speedflip links", tpl_speedflip_left},
    {L"rl_speedflip_right", L"Speedflip rechts", tpl_speedflip_right},
    {L"rl_fast_aerial", L"Fast Aerial", tpl_fast_aerial},
    {L"rl_half_flip", L"Half Flip", tpl_half_flip},
};

int macro_templates_count(void)
{
    return TPL_COUNT;
}

int macro_templates_get(int i, struct macro *out)
{
    const struct tpl_def *t;
    struct parse_diag d;

    if (out == NULL || i < 0 || i >= TPL_COUNT)
    {
        return -1;
    }
    t = &tpl_defs[i];
    memset(out, 0, sizeof(*out));
    if (steps_parse(t->text, out, &d) != 0)
    {
        free(out->steps);
        memset(out, 0, sizeof(*out));
        return -1;
    }
    wcscpy_s(out->name, _countof(out->name), t->name);
    wcscpy_s(out->template_id, _countof(out->template_id), t->id);
    out->type = MACRO_CONTROLLER;
    out->enabled = FALSE;
    out->trigger = 0;
    out->mode = MACRO_ONCE;
    out->jitter_ms = TPL_JITTER_MS;
    return 0;
}
