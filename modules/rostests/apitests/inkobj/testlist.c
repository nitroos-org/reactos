/*
 * PROJECT:     NitroOS
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test list of the ink objects
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_InkObjects(void);
extern void func_InkRenderer(void);

const struct test winetest_testlist[] =
{
    { "InkObjects", func_InkObjects },
    { "InkRenderer", func_InkRenderer },
    { 0, 0 }
};
