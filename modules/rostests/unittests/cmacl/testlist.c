/*
 * PROJECT:     NitroOS unit tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_UserHiveVerdict(void);

const struct test winetest_testlist[] =
{
    { "UserHiveVerdict", func_UserHiveVerdict },
    { 0, 0 }
};
