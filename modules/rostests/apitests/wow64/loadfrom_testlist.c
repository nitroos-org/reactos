/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     loadfrom_testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>
extern void func_RtlDosApplyFileIsolationRedirection_LoadFrom(void);
const struct test winetest_testlist[] =
{
    { "LoadFrom", func_RtlDosApplyFileIsolationRedirection_LoadFrom },
    { NULL, NULL }
};
