/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_UiaClientWalk(void);
extern void func_UiaDisconnectAllProviders(void);
extern void func_UiaMsaaPatterns(void);
extern void func_UiaDesktopChildren(void);
extern void func_UiaRealControls(void);
extern void func_UiaRealControlTypes(void);
extern void func_UiaRootAfterDestroy(void);
extern void func_UiaOwnedWindows(void);
extern void func_UiaCompareElements(void);
extern void func_UiaFindConditions(void);
extern void func_UiaLocalizedControlType(void);
extern void func_UiaElementProperties(void);
extern void func_UiaNodeValues(void);

const struct test winetest_testlist[] =
{
    { "UiaClientWalk", func_UiaClientWalk },
    { "UiaDisconnectAllProviders", func_UiaDisconnectAllProviders },
    { "UiaMsaaPatterns", func_UiaMsaaPatterns },
    { "UiaDesktopChildren", func_UiaDesktopChildren },
    { "UiaRealControls", func_UiaRealControls },
    { "UiaRealControlTypes", func_UiaRealControlTypes },
    { "UiaRootAfterDestroy", func_UiaRootAfterDestroy },
    { "UiaOwnedWindows", func_UiaOwnedWindows },
    { "UiaCompareElements", func_UiaCompareElements },
    { "UiaFindConditions", func_UiaFindConditions },
    { "UiaLocalizedControlType", func_UiaLocalizedControlType },
    { "UiaElementProperties", func_UiaElementProperties },
    { "UiaNodeValues", func_UiaNodeValues },
    { 0, 0 }
};
