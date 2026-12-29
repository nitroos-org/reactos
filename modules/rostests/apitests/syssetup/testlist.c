/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>
extern void func_ProgramFiles(void);
extern void func_ThemePage(void);
const struct test winetest_testlist[] = {
    { "ProgramFiles", func_ProgramFiles },
    { "ThemePage", func_ThemePage },
    { 0, 0 }
};
