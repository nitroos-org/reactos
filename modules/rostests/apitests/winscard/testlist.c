/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for winscard
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_Cards(void);
extern void func_NoService(void);

const struct test winetest_testlist[] =
{
    { "Cards", func_Cards },
    { "NoService", func_NoService },

    { 0, 0 }
};
