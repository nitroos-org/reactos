/*
 * PROJECT:     NitroOS update engine (verification core)
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Delta planning and the refusal of releases that change boot-critical files
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */
#include <stdlib.h>
#include <string.h>
#include "nu_core.h"

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

/* case-insensitive glob with '*' only */
static int glob_ci(const char *pat, const char *s)
{
    for (; *pat; pat++, s++)
    {
        if (*pat == '*')
        {
            while (pat[1] == '*')
                pat++;
            for (;; s++)
            {
                if (glob_ci(pat + 1, s))
                    return 1;
                if (!*s)
                    return 0;
            }
        }
        if (!*s || lower(*pat) != lower(*s))
            return 0;
    }
    return !*s;
}

/* Files the kernel and the boot loader need before any service runs, plus ntdll.dll and ci.dll (the same list the publisher uses).
 * Anything outside the system directory (freeldr.sys, freeldr.ini, rosload.exe) is not addressable by a release at all. */
int nu_dest_is_boot_critical_builtin(const char *dest)
{
    static const char *const pats[] =
    {
        "system32/ntoskrnl.exe", "system32/ntkrnl*.exe", "system32/hal*.dll", "system32/kd*.dll", "system32/bootvid.dll",
        "system32/win32k.sys", "system32/ntdll.dll", "system32/ci.dll", "system32/drivers/*.nitroboot", NULL
    };
    for (int i = 0; pats[i]; i++)
        if (glob_ci(pats[i], dest))
            return 1;
    return 0;
}

int nu_plan_delta(const nu_release *rel, const nu_host *host, nu_plan *plan, const char **offender)
{
    size_t n = 0;

    memset(plan, 0, sizeof(*plan));
    if (offender)
        *offender = NULL;
    plan->change = calloc(rel->nfiles ? rel->nfiles : 1, sizeof(*plan->change));
    if (!plan->change)
        return NU_E_NOMEM;
    for (size_t i = 0; i < rel->nfiles; i++)
    {
        const nu_file *f = &rel->files[i];
        uint8_t h[32];
        int exists = 0, same = 0;

        int hr = host->file_hash(host->ctx, f->dest, h, &exists);
        if (hr)
        {
            if (offender)
                *offender = f->dest;
            nu_plan_free(plan);
            return hr == 2 ? NU_E_BAD_DEST : NU_E_MISSING;
        }
        same = exists && !memcmp(h, f->sha256, 32);
        if (same)
        {
            plan->nsame++;
            continue;
        }
        int hb = host->is_boot_critical ? host->is_boot_critical(host->ctx, f->dest) : 0;

        if (hb == 2)
        {
            if (offender)
                *offender = f->dest;
            nu_plan_free(plan);
            return NU_E_BOOT_LIST;                          /* fail closed: no list, no change */
        }
        if (f->boot_critical || nu_dest_is_boot_critical_builtin(f->dest) || hb)
        {
            if (offender)
                *offender = f->dest;
            nu_plan_free(plan);
            return NU_E_BOOT_CRITICAL;
        }
        plan->change[n++] = f;
    }
    plan->nchange = n;
    return NU_OK;
}

void nu_plan_free(nu_plan *plan)
{
    free(plan->change);
    memset(plan, 0, sizeof(*plan));
}
