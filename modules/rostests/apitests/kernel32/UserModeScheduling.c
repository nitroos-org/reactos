/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the user-mode scheduling functions 64-bit programs look up at run time
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

START_TEST(UserModeScheduling)
{
#ifdef _WIN64
    static const char *const names[] =
    {
        "CreateUmsCompletionList", "CreateUmsThreadContext", "DeleteUmsCompletionList",
        "DeleteUmsThreadContext", "DequeueUmsCompletionListItems", "EnterUmsSchedulingMode",
        "ExecuteUmsThread", "GetCurrentUmsThread", "GetNextUmsListItem", "GetUmsCompletionListEvent",
        "GetUmsSystemThreadInformation", "QueryUmsThreadInformation", "SetUmsThreadInformation",
        "UmsThreadYield",
    };
    BOOL (WINAPI *pCreateUmsCompletionList)(PVOID *);
    BOOL (WINAPI *pDeleteUmsCompletionList)(PVOID);
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    PVOID list = NULL;
    BOOL ret;
    UINT i;

    if (LOBYTE(GetVersion()) < 6 || (LOBYTE(GetVersion()) == 6 && HIBYTE(LOWORD(GetVersion())) < 1))
    {
        skip("User-mode scheduling needs Windows 7\n");
        return;
    }

    for (i = 0; i < ARRAYSIZE(names); i++)
        ok(GetProcAddress(kernel32, names[i]) != NULL, "%s is missing\n", names[i]);

    pCreateUmsCompletionList = (void *)GetProcAddress(kernel32, "CreateUmsCompletionList");
    pDeleteUmsCompletionList = (void *)GetProcAddress(kernel32, "DeleteUmsCompletionList");
    if (!pCreateUmsCompletionList || !pDeleteUmsCompletionList)
    {
        skip("No user-mode scheduling functions\n");
        return;
    }

    /* Works before Windows 11, fails with ERROR_NOT_SUPPORTED from then on */
    SetLastError(0xdeadbeef);
    ret = pCreateUmsCompletionList(&list);
    ok(ret || GetLastError() == ERROR_NOT_SUPPORTED, "Failed with %lu\n", GetLastError());
    if (ret)
        ok(pDeleteUmsCompletionList(list), "Failed with %lu\n", GetLastError());
#else
    skip("User-mode scheduling is for 64-bit programs\n");
#endif
}
