/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for appxsvc_apitest
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AppxEndpoint(void);
extern void func_AppxCaller(void);
extern void func_AppxQueue(void);
extern void func_AppxRecords(void);
extern void func_AppxService(void);
extern void func_AppxStage(void);
extern void func_AppxStore(void);
extern void func_AppxStoreParent(void);
extern void func_AppxWorker(void);
extern void func_AppxLyingWorker(void);
extern void func_AppxUpgrade(void);
extern void func_AppxQuotaPost(void);

const struct test winetest_testlist[] =
{
    { "AppxEndpoint", func_AppxEndpoint },
    { "AppxCaller", func_AppxCaller },
    { "AppxQueue", func_AppxQueue },
    { "AppxRecords", func_AppxRecords },
    { "AppxService", func_AppxService },
    { "AppxStage", func_AppxStage },
    { "AppxStore", func_AppxStore },
    { "AppxStoreParent", func_AppxStoreParent },
    { "AppxWorker", func_AppxWorker },
    { "AppxLyingWorker", func_AppxLyingWorker },
    { "AppxUpgrade", func_AppxUpgrade },
    { "AppxQuotaPost", func_AppxQuotaPost },
    { 0, 0 }
};
