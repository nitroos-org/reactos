/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_OleaccStandardControls(void);

const struct test winetest_testlist[] =
{
    { "OleaccStandardControls", func_OleaccStandardControls },
    { 0, 0 }
};
