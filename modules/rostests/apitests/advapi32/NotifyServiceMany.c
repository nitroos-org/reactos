/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for NotifyServiceStatusChangeW: many pending registrations of one process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows Server 2022 showed no limit on the pending registrations of one process (30000 accepted on one handle,
 * places given back when the handle is closed). The service control manager here refused the
 * 257th registration of a process. The service is RpcSs, which is running: a registration for STOPPED stays pending.
 */

#include "precomp.h"

#define MANY_SHORT 1200
/* the count the reference was measured at: the polling client needs minutes to give the cancelled
   registrations back, so it is a test of its own and not part of the short run */
#define MANY_LONG 30000

static VOID CALLBACK NotifyCallback(PVOID Param)
{
    (void)Param;
}

static VOID RunMany(DWORD Many)
{
    HMODULE hAdvapi = LoadLibraryW(L"advapi32.dll");
    DWORD (WINAPI *pW)(SC_HANDLE, DWORD, SERVICE_NOTIFYW *) = (PVOID)GetProcAddress(hAdvapi, "NotifyServiceStatusChangeW");
    SC_HANDLE hScm, hQuery;
    SERVICE_NOTIFYW *Notify;
    SERVICE_STATUS_PROCESS Status;
    DWORD Err, Needed, i, Round, Failed;

    if (pW == NULL)
    {
        skip("NotifyServiceStatusChangeW is not exported\n");
        return;
    }
    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    ok(hScm != NULL, "OpenSCManager failed: %lu\n", GetLastError());
    if (hScm == NULL)
        return;
    hQuery = OpenServiceW(hScm, L"RpcSs", SERVICE_QUERY_STATUS);
    if (hQuery == NULL)
    {
        skip("cannot open RpcSs: %lu\n", GetLastError());
        CloseServiceHandle(hScm);
        return;
    }
    if (!QueryServiceStatusEx(hQuery, SC_STATUS_PROCESS_INFO, (LPBYTE)&Status, sizeof(Status), &Needed) ||
        Status.dwCurrentState != SERVICE_RUNNING)
    {
        skip("RpcSs is not running\n");
        CloseServiceHandle(hQuery);
        CloseServiceHandle(hScm);
        return;
    }

    Notify = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Many * sizeof(*Notify));
    ok(Notify != NULL, "no memory\n");
    if (Notify == NULL)
    {
        CloseServiceHandle(hQuery);
        CloseServiceHandle(hScm);
        return;
    }

    trace("%lu registrations per round\n", Many);

    /* two rounds: the places are given back when the handle is closed, and are there again */
    for (Round = 0; Round < 2; Round++)
    {
        Failed = 0;
        Err = ERROR_SUCCESS;
        for (i = 0; i < Many; i++)
        {
            Notify[i].dwVersion = SERVICE_NOTIFY_STATUS_CHANGE;
            Notify[i].pfnNotifyCallback = NotifyCallback;
            Err = pW(hQuery, SERVICE_NOTIFY_STOPPED, &Notify[i]);
            if (Err != ERROR_SUCCESS)
            {
                Failed = i;
                break;
            }
        }
        ok(Failed == 0 && Err == ERROR_SUCCESS, "round %lu: registration %lu failed with %lu, more than 256 are allowed\n",
           Round, Failed + 1, Err);

        /* closing the handle cancels the registrations: the structures may be freed after that */
        CloseServiceHandle(hQuery);
        hQuery = OpenServiceW(hScm, L"RpcSs", SERVICE_QUERY_STATUS);
        ok(hQuery != NULL, "OpenService failed: %lu\n", GetLastError());
        if (hQuery == NULL)
            break;
    }

    if (hQuery != NULL)
        CloseServiceHandle(hQuery);
    CloseServiceHandle(hScm);
    HeapFree(GetProcessHeap(), 0, Notify);
}

START_TEST(NotifyServiceMany)
{
    RunMany(MANY_SHORT);
}

START_TEST(NotifyServiceManyLong)
{
    RunMany(MANY_LONG);
}
