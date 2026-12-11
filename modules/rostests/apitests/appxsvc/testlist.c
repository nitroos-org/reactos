/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for appxsvc_apitest
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AppxRecords(void);
extern void func_AppxWorker(void);

const struct test winetest_testlist[] =
{
    { "AppxRecords", func_AppxRecords },
    { "AppxWorker", func_AppxWorker },
    { 0, 0 }
};
