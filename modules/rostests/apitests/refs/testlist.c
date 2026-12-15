/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-only (https://spdx.org/licenses/GPL-2.0-only)
 * PURPOSE:     Test list of the read-only ReFS tests
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_ReFsControlDevice(void);
extern void func_ReFsInformation(void);
extern void func_ReFsMap(void);
extern void func_ReFsRead(void);
extern void func_ReFsRefusals(void);
extern void func_ReFsWalk(void);

const struct test winetest_testlist[] =
{
    { "ReFsControlDevice", func_ReFsControlDevice },
    { "ReFsInformation", func_ReFsInformation },
    { "ReFsMap", func_ReFsMap },
    { "ReFsRead", func_ReFsRead },
    { "ReFsRefusals", func_ReFsRefusals },
    { "ReFsWalk", func_ReFsWalk },
    { 0, 0 }
};
