/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list of the Disk Management snap-in tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_DmSnapin(void);

const struct test winetest_testlist[] =
{
    { "DmSnapin", func_DmSnapin },
    { 0, 0 }
};
