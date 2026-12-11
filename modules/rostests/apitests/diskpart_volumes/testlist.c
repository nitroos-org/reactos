/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_diskpart_volumes(void);
extern void func_diskpart_assign(void);

const struct test winetest_testlist[] =
{
    { "diskpart_volumes", func_diskpart_volumes },
    { "diskpart_assign", func_diskpart_assign },
    { 0, 0 }
};
