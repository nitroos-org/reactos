/*
 * PROJECT:     ReactOS sysdm.cpl API Tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Test list
 */

#define STANDALONE
#include <apitest.h>

extern void func_StartupRecovery(void);
extern void func_RemoteLogic(void);

const struct test winetest_testlist[] =
{
    { "RemoteLogic", func_RemoteLogic },
    { "StartupRecovery", func_StartupRecovery },

    { 0, 0 }
};
