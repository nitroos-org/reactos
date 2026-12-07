/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the Visual C++ runtime DLLs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_vcruntime140(void);
extern void func_FrameHelpers(void);

const struct test winetest_testlist[] =
{
    { "vcruntime140", func_vcruntime140 },

    { "FrameHelpers", func_FrameHelpers },
    { 0, 0 }
};
