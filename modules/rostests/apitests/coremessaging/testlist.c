/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test list for coremessaging_apitest
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_DispatcherQueue(void);
extern void func_DispatcherQueueThreads(void);
extern void func_DispatcherQueueForge(void);

const struct test winetest_testlist[] =
{
    { "DispatcherQueue", func_DispatcherQueue },
    { "DispatcherQueueThreads", func_DispatcherQueueThreads },
    { "DispatcherQueueForge", func_DispatcherQueueForge },
    { 0, 0 }
};
