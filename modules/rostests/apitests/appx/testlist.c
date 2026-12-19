/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test list for appx_apitest
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AppxTrust(void);
extern void func_AppxPackageRules(void);
extern void func_AppxProvision(void);
extern void func_AppxRunning(void);
extern void func_AppxAlias(void);
extern void func_AppxAsync(void);
extern void func_AppxNames(void);
extern void func_AppxHold(void);
extern void func_AppxWorker(void);
extern void func_AppxPurge(void);
extern void func_AppxFind(void);
extern void func_AppxLastHolder(void);
extern void func_AppxUserPackages(void);
extern void func_AppxUserPackagesLife(void);
extern void func_AppxUserPackagesRecord(void);
extern void func_AppxUserPackagesProvisioned(void);

const struct test winetest_testlist[] =
{
    { "AppxTrust", func_AppxTrust },
    { "AppxPackageRules", func_AppxPackageRules },
    { "AppxProvision", func_AppxProvision },
    { "AppxRunning", func_AppxRunning },
    { "AppxAlias", func_AppxAlias },
    { "AppxAsync", func_AppxAsync },
    { "AppxNames", func_AppxNames },
    { "AppxHold", func_AppxHold },
    { "AppxWorker", func_AppxWorker },
    { "AppxPurge", func_AppxPurge },
    { "AppxFind", func_AppxFind },
    { "AppxLastHolder", func_AppxLastHolder },
    { "AppxUserPackages", func_AppxUserPackages },
    { "AppxUserPackagesLife", func_AppxUserPackagesLife },
    { "AppxUserPackagesRecord", func_AppxUserPackagesRecord },
    { "AppxUserPackagesProvisioned", func_AppxUserPackagesProvisioned },
    { 0, 0 }
};
