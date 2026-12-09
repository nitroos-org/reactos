/*
 * PROJECT:     NitroOS unit tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_appxpkg(void);
extern void func_fsnames(void);

const struct test winetest_testlist[] =
{
    { "appxpkg", func_appxpkg },
    { "fsnames", func_fsnames },
    { 0, 0 }
};
