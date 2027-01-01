/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_ArchiveNames(void);
extern void func_FciFdi(void);
extern void func_FdiBounds(void);
extern void func_FdiNotify(void);

const struct test winetest_testlist[] =
{
    { "ArchiveNames", func_ArchiveNames },
    { "FciFdi", func_FciFdi },
    { "FdiBounds", func_FdiBounds },
    { "FdiNotify", func_FdiNotify },
    { 0, 0 }
};
