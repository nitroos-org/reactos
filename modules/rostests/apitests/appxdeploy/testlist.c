/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for appxdeploy_apitest
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AppxWriter(void);
extern void func_AppxDeploy(void);
extern void func_AppxExtrasLine(void);
extern void func_AppxAppListEntry(void);
extern void func_AppxUninstall(void);

const struct test winetest_testlist[] =
{
    { "AppxAppListEntry", func_AppxAppListEntry },
    { "AppxDeploy", func_AppxDeploy },
    { "AppxExtrasLine", func_AppxExtrasLine },
    { "AppxUninstall", func_AppxUninstall },
    { "AppxWriter", func_AppxWriter },
    { 0, 0 }
};
