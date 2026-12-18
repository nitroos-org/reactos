/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A start request with an argument that is not a string, and a dependency list that is not a multi-string
 *              inside its size, are refused with ERROR_INVALID_PARAMETER and change nothing
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include "ServiceRequestChecksRpc.h"

START_TEST(ServiceRequestChecksRefused)
{
    static const WCHAR Good[] = L"Tcpip\0";
    /* no terminator at all, a string without the end of the list, and a list with its terminators missing */
    static const WCHAR NoTerminator[3] = { L'A', L'A', L'A' };
    static const WCHAR NoListEnd[2] = { L'A', 0 };
    SC_HANDLE hScm, hService;
    WCHAR Name[64], Missing[64];
    DWORD Err, cb = 0;
    LPQUERY_SERVICE_CONFIGW pCfg;
    PVOID hRaw;
    LPWSTR ArgsW[2] = { L"first", NULL };
    LPSTR ArgsA[2] = { NULL, "second" };
    static const WCHAR Binary[] = L"C:\\nitro-no-such-dir\\request-checks.exe";

    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hScm)
    {
        skip("no access to the service control manager (%lu)\n", GetLastError());
        return;
    }
    StringCbPrintfW(Name, sizeof(Name), L"NitroReqR%lu_%lu", GetCurrentProcessId(), GetTickCount());
    hService = CreateServiceW(hScm, Name, NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                              SERVICE_ERROR_IGNORE, Binary, NULL, NULL, Good, NULL, NULL);
    ok(hService != NULL, "CreateService failed: %lu\n", GetLastError());
    if (!hService)
    {
        CloseServiceHandle(hScm);
        return;
    }

    Err = SrcRawStartW(hService, 2, ArgsW);
    ok(Err == ERROR_INVALID_PARAMETER, "StartServiceW with a missing string: %lu\n", Err);
    Err = SrcRawStartA(hService, 2, ArgsA);
    ok(Err == ERROR_INVALID_PARAMETER, "StartServiceA with a missing string: %lu\n", Err);
    Err = SrcRawStartANoVector(hService, 2);
    ok(Err == ERROR_INVALID_PARAMETER, "StartServiceA with arguments counted and no vector: %lu\n", Err);
    /* VERIFY ON ORACLE: the code for the W form without a vector (the A form is the same) */
    Err = SrcRawStartWNoVector(hService, 2);
    ok(Err == ERROR_INVALID_PARAMETER, "StartServiceW with arguments counted and no vector: %lu\n", Err);

    /* the ANSI forms: a list that does not end inside its size */
    {
        static const CHAR AnsiNoEnd[] = { 'A', 'A', 'A', 'A', 'A', 'A' };
        static const CHAR AnsiNoListEnd[] = { 'A', 0 };
        CHAR NameA[64], BinaryA[] = "C:\\nitro-no-such-dir\\request-checks.exe";

        Err = SrcRawChangeDependenciesA(hService, AnsiNoEnd, sizeof(AnsiNoEnd));
        ok(Err == ERROR_INVALID_PARAMETER, "ANSI dependencies without a terminator: %lu\n", Err);
        Err = SrcRawChangeDependenciesA(hService, AnsiNoListEnd, sizeof(AnsiNoListEnd));
        ok(Err == ERROR_INVALID_PARAMETER, "ANSI dependencies without the end of the list: %lu\n", Err);
        Err = SrcRawChangeDependenciesA(hService, Good, 0);
        ok(Err == ERROR_INVALID_PARAMETER, "ANSI dependencies with the size 0: %lu\n", Err);
        StringCbPrintfA(NameA, sizeof(NameA), "NitroReqRA%lu_%lu", GetCurrentProcessId(), GetTickCount());
        Err = SrcRawCreateA(hScm, NameA, BinaryA, AnsiNoListEnd, sizeof(AnsiNoListEnd), &hRaw);
        ok(Err == ERROR_INVALID_PARAMETER, "CreateServiceA with dependencies that end outside the size: %lu\n", Err);
        ok(hRaw == NULL, "a service handle was returned\n");
    }

    Err = SrcRawChangeDependencies(hService, NoTerminator, sizeof(NoTerminator));
    ok(Err == ERROR_INVALID_PARAMETER, "dependencies without a terminator: %lu\n", Err);
    Err = SrcRawChangeDependencies(hService, NoListEnd, sizeof(NoListEnd));
    ok(Err == ERROR_INVALID_PARAMETER, "dependencies without the end of the list: %lu\n", Err);
    Err = SrcRawChangeDependencies(hService, Good, 0);
    ok(Err == ERROR_INVALID_PARAMETER, "dependencies with the size 0: %lu\n", Err);
    Err = SrcRawChangeDependencies(hService, Good, sizeof(Good) - sizeof(WCHAR));
    ok(Err == ERROR_INVALID_PARAMETER, "dependencies without the empty string that ends the list: %lu\n", Err);

    /* the refused requests changed nothing: the list the service was created with is there */
    QueryServiceConfigW(hService, NULL, 0, &cb);
    pCfg = HeapAlloc(GetProcessHeap(), 0, cb);
    ok(pCfg && QueryServiceConfigW(hService, pCfg, cb, &cb), "QueryServiceConfig failed: %lu\n", GetLastError());
    if (pCfg)
    {
        ok(pCfg->lpDependencies && !lstrcmpW(pCfg->lpDependencies, L"Tcpip") && !pCfg->lpDependencies[6],
           "the dependency list changed\n");
        HeapFree(GetProcessHeap(), 0, pCfg);
    }

    /* CreateService with a list that is not inside its size makes no service */
    StringCbPrintfW(Missing, sizeof(Missing), L"%lsX", Name);
    Err = SrcRawCreate(hScm, Missing, Binary, NoListEnd, sizeof(NoListEnd), &hRaw);
    ok(Err == ERROR_INVALID_PARAMETER, "CreateService with dependencies that end outside the size: %lu\n", Err);
    ok(hRaw == NULL, "a service handle was returned\n");
    SetLastError(0);
    hRaw = OpenServiceW(hScm, Missing, SERVICE_QUERY_STATUS);
    ok(hRaw == NULL && GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST, "the service exists: %lu\n", GetLastError());
    if (hRaw)
        CloseServiceHandle((SC_HANDLE)hRaw);

    DeleteService(hService);
    CloseServiceHandle(hService);
    CloseServiceHandle(hScm);
}
