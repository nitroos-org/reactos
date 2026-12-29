/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_CutReply(void);
extern void func_ReservedPort(void);
extern void func_SharedConnection(void);
extern void func_SilentReply(void);
extern void func_UnclaimedReply(void);

const struct test winetest_testlist[] =
{
    { "CutReply", func_CutReply },
    { "ReservedPort", func_ReservedPort },
    { "SharedConnection", func_SharedConnection },
    { "SilentReply", func_SilentReply },
    { "UnclaimedReply", func_UnclaimedReply },
    { 0, 0 }
};
