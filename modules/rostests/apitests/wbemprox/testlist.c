/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     testlist
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AmendedQualifiers(void);
extern void func_StandardCimv2(void);
extern void func_Win32_Process(void);

const struct test winetest_testlist[] =
{
    { "AmendedQualifiers", func_AmendedQualifiers },
    { "StandardCimv2", func_StandardCimv2 },
    { "Win32_Process", func_Win32_Process },
    { 0, 0 }
};
