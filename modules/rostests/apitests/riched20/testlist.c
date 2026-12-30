/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_RtfMalformed(void);
extern void func_RtfWellFormed(void);

const struct test winetest_testlist[] =
{
    { "RtfMalformed", func_RtfMalformed },
    { "RtfWellFormed", func_RtfWellFormed },
    { 0, 0 }
};
