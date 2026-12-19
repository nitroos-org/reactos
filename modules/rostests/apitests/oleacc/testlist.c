/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_OleaccLresultObject(void);
extern void func_OleaccStandardControls(void);
extern void func_OleaccWindowObject(void);
extern void func_OleaccWindowParts(void);

const struct test winetest_testlist[] =
{
    { "OleaccLresultObject", func_OleaccLresultObject },
    { "OleaccStandardControls", func_OleaccStandardControls },
    { "OleaccWindowObject", func_OleaccWindowObject },
    { "OleaccWindowParts", func_OleaccWindowParts },
    { 0, 0 }
};
