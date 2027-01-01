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

/* Files the kernel and the boot loader need before any service runs, plus ci.dll, and what is held or in use when the boot-time step of the
 * update program runs: ntdll.dll (the kernel keeps the section of both, the native one and the 32-bit one, from boot to shutdown), the session
 * manager and that step itself, which cannot be replaced then, so a plan that changes one is refused here instead of staying pending at every
 * boot. The disk check, a native program that runs just before the step, stays with them. The publisher reads this list from this file.
 * Anything outside the system directory (freeldr.sys, freeldr.ini, rosload.exe) is not addressable by a release at all. */
int nu_dest_is_boot_critical_builtin(const char *dest)
{
    static const char *const pats[] =
    {
        "system32/ntoskrnl.exe", "system32/ntkrnl*.exe", "system32/hal*.dll", "system32/kd*.dll", "system32/bootvid.dll",
        "system32/win32k.sys", "system32/ntdll.dll", "syswow64/ntdll.dll", "system32/ci.dll", "system32/drivers/*.nitroboot",
        "system32/smss.exe", "system32/autochk.exe", "system32/nitro-bootrec.exe", NULL
    };
    for (int i = 0; pats[i]; i++)
        if (glob_ci(pats[i], dest))
            return 1;
    return 0;
}

/* A boot-critical file whose bytes are not the release's (h) and that a plan leaves alone instead of refusing the release:
 * - the release has for it what the installed release had: the release does not change it, somebody else did;
 * - it is a driver that is not in the built-in list (a vendor's driver under our file name) and the record does not show that a release put these
 *   bytes there. Without a record nothing tells, and the file is left as it is: it is never replaced either way.
 * Everything else refuses the release: a file of the built-in list the release changes, or one there is no record of, and a driver a release put
 * there that the release changes (also one that was marked as kept and since has the recorded bytes again). */
static int left_as_it_is(const nu_release *rel, const nu_host *host, const nu_file *f, const uint8_t h[32], int hb)
{
    uint8_t rec[32];
    int r = host->recorded_hash ? host->recorded_hash(host->ctx, f->dest, rec) : 0;
    size_t n = strlen(f->dest);

    if (r && (!memcmp(rec, f->sha256, 32) || nu_release_has_variant(rel, f->dest, rec)))
        return 1;                               /* also the kernel or HAL variant setup installed, when the release still holds it */
    if (nu_dest_is_boot_critical_builtin(f->dest) || n < 4)
        return 0;
    if (!glob_ci("*.sys", f->dest) && !(hb == 1 && glob_ci("*.dll", f->dest)))
        return 0;
    return !r || memcmp(rec, h, 32);
}

/* 1 when the record says that this file was left as it was, and it still is not the recorded release's */
static int marked_as_kept(const nu_host *host, const nu_file *f, const uint8_t h[32])
{
    uint8_t rec[32];

    return host->recorded_hash && host->recorded_hash(host->ctx, f->dest, rec) == 2 && memcmp(rec, h, 32);
}

/* Extensions of files that are run, loaded or interpreted (or that start something): never class config. EVERY extension of the last component
 * is compared (x.dll.config has dll and config), case-insensitively; a name without a dot has none. */
int nu_dest_is_executable_ext(const char *dest)
{
    static const char *const ext[] =
    {
        "exe", "dll", "sys", "drv", "ocx", "cpl", "scr", "com", "ax", "acm", "efi", "mui", "mun", "tsp", "vxd", "bat", "cmd", "ps1",
        "psm1", "psd1", "vbs", "vbe", "js", "jse", "wsf", "wsh", "msi", "msc", "lnk", "pif", "hta", "inf", "reg", "nitroboot", NULL
    };
    const char *base = strrchr(dest, '/'), *p;

    base = base ? base + 1 : dest;
    for (p = strchr(base, '.'); p; p = strchr(p, '.'))
    {
        const char *e = ++p, *end = strchr(e, '.');
        size_t n = end ? (size_t)(end - e) : strlen(e);

        for (int i = 0; ext[i]; i++)
        {
            size_t k = 0;
            while (k < n && ext[i][k] && lower(e[k]) == ext[i][k])
                k++;
            if (k == n && !ext[i][k])
                return 1;
        }
    }
    return 0;
}

/* The files a release may mark class config (files that users edit): exact destinations, compared case-insensitively like every other rule.
 * Widening this list is a spec change. 1 if dest is on it. */
int nu_dest_config_allowed(const char *dest)
{
    static const char *const names[] =
    {
        "system.ini", "win.ini", "system32/telnet.ini", "system32/telnet.cfg",
        "system32/drivers/etc/hosts", "system32/drivers/etc/lmhosts.sam", "system32/drivers/etc/networks",
        "system32/drivers/etc/protocol", "system32/drivers/etc/services", NULL
    };
    for (int i = 0; names[i]; i++)
    {
        const char *a = names[i], *b = dest;
        while (*a && *b && lower(*b) == *a) { a++; b++; }
        if (!*a && !*b)
            return 1;
    }
    return 0;
}

/* The directories a release may change or add files in: the directories a full release writes below the system root, minus the
 * engine's own directory (also refused by nu_dest_check) and the registry hives (system32/config, not a row). dir is lower case and relative
 * to the system directory; "" is the system directory itself. max_below is how many path components a destination may have below dir.
 * Every fixed directory is its own EXACT row (max_below 1: files directly in it, nothing below). Parent plus depth is used only where the
 * names below the parent change from release to release:
 *   featmgr/payload (2)                       one directory per feature, named by the feature
 *   resources/themes (2)                      one directory per theme, named by the theme
 *   system32/windowspowershell/v1.0/modules (3)  module / version / file; module and version names vary
 *   winsxs (2)                                assembly directories carry version numbers (and manifests/ is one of them)
 *   microsoft.net/framework, framework64 (2)  one directory per .NET version
 *   system32/gecko, syswow64/gecko (8)        the HTML engine: a directory named by its version, and its own tree below that
 * The table is compiled into the engine that is installed, so a later release cannot add to it: what Setup can install (the optional components
 * included, their files are on the media and in every release) must fit, and a directory named after a component's version is covered by the
 * depth below a parent without a version, never by its name. Features installs its packs by itself; they are not files of a release.
 * A destination whose directory matches no row is refused with DIR_REFUSED (whole release). Widening this table is a spec change.
 * The apply step additionally refuses any directory that non-administrators can write (checked on the real ACL at apply time). */
const nu_dir_rule nu_dir_allow[] =
{
    { "", 1 },
    { "3rdparty", 1 }, { "apppatch", 1 },
    { "bin", 1 }, { "bin/suppl", 1 }, { "bin/testdata", 1 }, { "bin/testdata/old", 1 },
    { "featmgr/catalog", 1 }, { "featmgr/payload", 2 },
    { "fonts", 1 }, { "globalization/icu", 1 }, { "inf", 1 }, { "media", 1 },
    { "microsoft.net/framework", 2 }, { "microsoft.net/framework64", 2 },
    { "repair", 1 }, { "resources/themes", 2 },
    { "syswow64", 1 }, { "syswow64/gecko", 8 }, { "syswow64/wbem", 1 }, { "syswow64/windowspowershell/v1.0", 1 }, { "syswow64/winmetadata", 1 },
    { "system32", 1 }, { "system32/drivers", 1 }, { "system32/drivers/etc", 1 }, { "system32/gecko", 8 },
    { "system32/spool/drivers/color", 1 }, { "system32/spool/drivers/w32x86/3", 1 }, { "system32/spool/drivers/x64/3", 1 },
    { "system32/spool/prtprocs/w32x86", 1 }, { "system32/spool/prtprocs/x64", 1 },
    { "system32/wbem", 1 }, { "system32/windowspowershell/v1.0", 1 }, { "system32/windowspowershell/v1.0/modules", 3 },
    { "system32/winmetadata", 1 },
    { "web/wallpaper", 1 }, { "winsxs", 2 },
    { NULL, 0 }
};

int nu_dest_dir_check(const char *dest)
{
    for (const nu_dir_rule *r = nu_dir_allow; r->dir; r++)
    {
        size_t n = strlen(r->dir), below = 1, i;
        const char *p;

        if (n)
        {
            if (strlen(dest) <= n + 1 || dest[n] != '/')
                continue;
            for (i = 0; i < n; i++)
                if (lower(dest[i]) != r->dir[i])
                    break;
            if (i < n)
                continue;
            p = dest + n + 1;
        }
        else
            p = dest;
        for (; *p; p++)
            if (*p == '/')
                below++;
        if (below <= r->max_below)
            return NU_OK;
    }
    return NU_E_DIR_REFUSED;
}

int nu_release_has_variant(const nu_release *rel, const char *dest, const uint8_t h[32])
{
    static const struct { const char *installed, *source; } renames[] =
    {
        { "system32/ntoskrnl.exe", "system32/ntkrnlmp.exe" },
        { "system32/hal.dll", "system32/halaacpi.dll" }, { "system32/hal.dll", "system32/halacpi.dll" },
        { "system32/hal.dll", "system32/halapic.dll" }, { "system32/hal.dll", "system32/halmacpi.dll" },
        { "system32/hal.dll", "system32/halmp.dll" }, { "system32/hal.dll", "system32/halpc98.dll" },
        { "system32/hal.dll", "system32/halxbox.dll" },
    };

    for (size_t r = 0; r < sizeof(renames) / sizeof(renames[0]); r++)
    {
        const char *a = renames[r].installed, *b = dest;

        while (*a && lower(*b) == *a) { a++; b++; }
        if (*a || *b)
            continue;
        for (size_t i = 0; i < rel->nfiles; i++)
        {
            const char *x = renames[r].source, *y = rel->files[i].dest;

            while (*x && lower(*y) == *x) { x++; y++; }
            if (!*x && !*y && !memcmp(rel->files[i].sha256, h, 32))
                return 1;
        }
    }
    return 0;
}

/* the boot-critical files every installation has, whatever the machine: one of them missing is not a choice setup made */
static int every_installation_has(const char *dest)
{
    static const char *const names[] =
    {
        "system32/ntoskrnl.exe", "system32/hal.dll", "system32/kdcom.dll", "system32/bootvid.dll", "system32/ci.dll", "system32/ntdll.dll",
        "system32/win32k.sys", "system32/smss.exe", "system32/autochk.exe", "system32/nitro-bootrec.exe", NULL
    };

    for (int i = 0; names[i]; i++)
    {
        const char *a = names[i], *b = dest;

        while (*a && lower(*b) == *a) { a++; b++; }
        if (!*a && !*b)
            return 1;
    }
    return 0;
}

/* The Files lines of boot/bootdata/components.inf (the host check compares the two). The table of the INSTALLED engine decides. */
static const struct { const char *id, *files; } components[] =
{
    { "wow64", "syswow64/* microsoft.net/framework/v4.0.30319/wminet_utils.dll winsxs/x86_* winsxs/manifests/x86_*" },
    { "powershell7", "featmgr/payload/powershell-7/*" },
    { "gl", "system32/libgallium_wgl.dll system32/mesa3d-licenses.txt system32/llvm-licenses.txt" },
    { "vulkan", "system32/vulkan_lvp.dll system32/lvp_icd.json system32/vulkan-1.dll system32/vulkan-loader-licenses.txt" },
    { "gl-wow64", "syswow64/libgallium_wgl.dll syswow64/mesa3d-licenses.txt" },
    { "fonts-cjk", "fonts/notosanssc-regular.otf fonts/notosanskr-regular.otf 3rdparty/notosanscjk-license.txt" },
    { "fonts-emoji", "fonts/notoemoji-regular.ttf fonts/notosanssymbols2-regular.ttf 3rdparty/notoemoji-license.txt 3rdparty/notosanssymbols2-license.txt" },
    { "games", "system32/sol.exe system32/spider.exe system32/winmine.exe system32/cards.dll" },
    { "accessories", "system32/calc.exe system32/charmap.exe system32/clipbrd.exe system32/fontview.exe system32/mplay32.exe system32/mspaint.exe "
                     "system32/sndrec32.exe system32/wordpad.exe system32/write.exe syswow64/calc.exe syswow64/charmap.exe syswow64/mspaint.exe syswow64/write.exe" },
    { "net-legacy", "system32/finger.exe system32/ftp.exe system32/telnet.exe system32/telnet.ini system32/telnet.cfg system32/whois.exe "
                    "system32/telnetd.exe system32/tftpd.exe system32/tcpsvcs.exe system32/drivers/etc/quotes syswow64/ftp.exe" },
    { "tests", "bin/* system32/rosautotest.exe" },
};

const char *nu_component_id(size_t i) { return i < sizeof(components) / sizeof(components[0]) ? components[i].id : NULL; }
const char *nu_component_files(size_t i) { return nu_component_id(i) ? components[i].files : NULL; }

int nu_component_has(size_t i, const char *dest)
{
    const char *p = nu_component_files(i);

    while (p && *p)
    {
        const char *d = dest;

        while (*p && *p != ' ' && *p != '*' && lower(*d) == *p) { p++; d++; }
        if (*p == '*' || ((!*p || *p == ' ') && !*d))           /* a '*' only ends a pattern: the rest of dest is free */
            return 1;
        while (*p && *p != ' ') p++;
        while (*p == ' ') p++;
    }
    return 0;
}

int nu_plan_delta(const nu_release *rel, const nu_host *host, nu_plan *plan, const char **offender)
{
    size_t n = 0, nk = 0;
    const char *boot = NULL;      /* the first boot-critical file that refuses the release */
    const char *dir = NULL;       /* the first file in a directory no release of this engine may change */

    memset(plan, 0, sizeof(*plan));
    if (offender)
        *offender = NULL;
    plan->change = calloc(rel->nfiles ? rel->nfiles : 1, sizeof(*plan->change));
    plan->kept = calloc(rel->nfiles ? rel->nfiles : 1, sizeof(*plan->kept));
    plan->absent = calloc(rel->nfiles ? rel->nfiles : 1, sizeof(*plan->absent));
    plan->foreign = calloc(rel->nfiles ? rel->nfiles : 1, sizeof(*plan->foreign));
    if (!plan->change || !plan->kept || !plan->absent || !plan->foreign)
    {
        nu_plan_free(plan);
        return NU_E_NOMEM;
    }
    for (size_t i = 0; i < rel->nfiles; i++)
    {
        const nu_file *f = &rel->files[i];
        uint8_t h[32];
        int exists = 0, same = 0;

        if (nu_dest_dir_check(f->dest))                   /* first: files in a directory that would be refused are never read */
        {
            if (!dir)
                dir = f->dest;
            continue;
        }
        int hr = host->file_hash(host->ctx, f->dest, h, &exists);
        if (hr)
        {
            if (offender)
                *offender = f->dest;
            nu_plan_free(plan);
            return hr == 2 ? NU_E_BAD_DEST : NU_E_MISSING;
        }
        same = exists && !memcmp(h, f->sha256, 32);
        int hb = host->is_boot_critical ? host->is_boot_critical(host->ctx, f->dest) : 0;

        if (f->is_config && hb == 1)                        /* config applies to non-executable files only */
        {
            if (offender)
                *offender = f->dest;
            nu_plan_free(plan);
            return NU_E_CONFIG_CLASS;
        }
        if (same)
        {
            plan->nsame++;
            continue;
        }
        if (!exists && hb == 0 && !f->boot_critical && !nu_dest_is_boot_critical_builtin(f->dest) && host->is_left_out)
        {
            int c = host->is_left_out(host->ctx, f->dest);

            if (c)
            {
                plan->nleft++;                              /* its component is not installed: it stays out */
                plan->left_mask |= 1u << ((c - 1) & 31);
                continue;
            }
        }

        if (hb == 2)
        {
            if (offender)
                *offender = f->dest;
            nu_plan_free(plan);
            return NU_E_BOOT_LIST;                          /* fail closed: no list, no change */
        }
        if (f->boot_critical || nu_dest_is_boot_critical_builtin(f->dest) || hb)
        {
            if (!exists && hb != 1 && !every_installation_has(f->dest))
            {
                plan->absent[plan->nabsent++] = f;          /* not part of this installation: never added */
                continue;
            }
            if (exists && nu_release_has_variant(rel, f->dest, h))     /* h is the hash of a file only when there is one */
            {
                plan->nsame++;
                continue;
            }
            if (exists && left_as_it_is(rel, host, f, h, hb))
            {
                plan->foreign[plan->nforeign++] = f;
                continue;
            }
            /* the other files are still asked: this answer means that nothing else refuses the release (see nu_txn_engine_offer) */
            if (!boot)
                boot = f->dest;
            continue;
        }
        if (!f->is_config && exists && marked_as_kept(host, f, h))
        {
            /* no list names it today: the record's mark is enough, a file that was left is not written later */
            plan->foreign[plan->nforeign++] = f;
            continue;
        }
        if (f->is_config && exists)
        {
            uint8_t rec[32];

            /* installed, differs from the release: replace only when it is still exactly what the previous release put there;
             * an edited file, or a file with no record, stays. */
            if (!host->recorded_hash || !host->recorded_hash(host->ctx, f->dest, rec) || memcmp(rec, h, 32))
            {
                plan->kept[nk++] = f;
                continue;
            }
        }
        plan->change[n++] = f;
    }
    /* these only after every file was asked: the answer then says that nothing else refuses the release (see nu_txn_engine_offer) */
    if (dir || boot || rel->nregops)
    {
        if (offender)
            *offender = dir ? dir : boot;
        nu_plan_free(plan);
        return dir ? NU_E_DIR_REFUSED : boot ? NU_E_BOOT_CRITICAL : NU_E_REGISTRY_OPS;
    }
    plan->nchange = n;
    plan->nkept = nk;
    return NU_OK;
}

void nu_plan_free(nu_plan *plan)
{
    free(plan->change);
    free(plan->kept);
    free((void *)plan->absent);
    free((void *)plan->foreign);
    memset(plan, 0, sizeof(*plan));
}
