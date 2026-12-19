/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list of the MMC tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_MmcHeader(void);
extern void func_MmcHeaderCpp(void);
extern void func_MmcHost(void);
extern void func_MmcLib(void);
extern void func_MmcResult(void);
extern void func_MmcMenu(void);
extern void func_MmcMenuDm(void);

const struct test winetest_testlist[] =
{
    { "MmcHeader", func_MmcHeader },
    { "MmcHeaderCpp", func_MmcHeaderCpp },
    { "MmcHost", func_MmcHost },
    { "MmcLib", func_MmcLib },
    { "MmcResult", func_MmcResult },
    { "MmcMenu", func_MmcMenu },
    { "MmcMenuDm", func_MmcMenuDm },
    { 0, 0 }
};
