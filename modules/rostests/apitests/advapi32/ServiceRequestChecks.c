/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The requests that a service control manager routine now checks before it reads through them:
 *              the arguments of StartService and the dependency list of CreateService / ChangeServiceConfig.
 *              Requests of honest callers (advapi32, and the same request sent raw) are served as before.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The refusals are in ServiceRequestChecksRefused.c.
 */

#include "precomp.h"

#include "ServiceRequestChecksRpc.h"

#define NAME_FMT L"NitroReq%lu_%lu"

static WCHAR g_name[64];
static const WCHAR g_binary[] = L"C:\\nitro-no-such-dir\\request-checks.exe";

/* the dependency list of the service, or NULL; *pcch is its length in characters including the terminators */
static LPWSTR
QueryDependencies(SC_HANDLE hService, DWORD *pcch)
{
    DWORD cb = 0, i;
    LPQUERY_SERVICE_CONFIGW pCfg;
    LPWSTR pRes = NULL;

    *pcch = 0;
    QueryServiceConfigW(hService, NULL, 0, &cb);
    pCfg = HeapAlloc(GetProcessHeap(), 0, cb);
    if (pCfg && QueryServiceConfigW(hService, pCfg, cb, &cb) && pCfg->lpDependencies)
    {
        for (i = 0; pCfg->lpDependencies[i]; i += lstrlenW(pCfg->lpDependencies + i) + 1)
            ;
        *pcch = i + 1;
        pRes = HeapAlloc(GetProcessHeap(), 0, *pcch * sizeof(WCHAR));
        if (pRes)
            CopyMemory(pRes, pCfg->lpDependencies, *pcch * sizeof(WCHAR));
    }
    HeapFree(GetProcessHeap(), 0, pCfg);
    return pRes;
}

START_TEST(ServiceRequestChecks)
{
    static const WCHAR Deps[] = L"Tcpip\0+NitroGroup\0Afd\0";
    static const WCHAR One[] = L"Tcpip\0";
    SC_HANDLE hScm, hService;
    DWORD ErrApi, ErrRaw, cch;
    LPWSTR pDeps;
    PVOID hRaw;
    WCHAR Created[64];
    LPWSTR Args[2] = { L"first", L"second" };
    LPSTR ArgsA[2] = { "first", "second" };
    LPCWSTR ArgsApi[2] = { L"first", L"second" };
    LPCSTR ArgsApiA[2] = { "first", "second" };

    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!hScm)
    {
        skip("no access to the service control manager (%lu)\n", GetLastError());
        return;
    }
    StringCbPrintfW(g_name, sizeof(g_name), NAME_FMT, GetCurrentProcessId(), GetTickCount());
    hService = CreateServiceW(hScm, g_name, NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                              SERVICE_ERROR_IGNORE, g_binary, NULL, NULL, NULL, NULL, NULL);
    ok(hService != NULL, "CreateService failed: %lu\n", GetLastError());
    if (!hService)
    {
        CloseServiceHandle(hScm);
        return;
    }

    /* StartService with two string arguments: the raw request is answered as advapi32's (the program is not there) */
    SetLastError(0);
    ok(!StartServiceW(hService, 2, ArgsApi), "StartService of a program that is not there succeeded\n");
    ErrApi = GetLastError();
    ErrRaw = SrcRawStartW(hService, 2, Args);
    ok(ErrRaw == ErrApi, "raw StartServiceW: %lu, advapi32: %lu\n", ErrRaw, ErrApi);
    ok(ErrRaw != ERROR_INVALID_PARAMETER, "StartServiceW with two strings: %lu\n", ErrRaw);
    SetLastError(0);
    ok(!StartServiceA(hService, 2, ArgsApiA), "StartServiceA of a program that is not there succeeded\n");
    ErrApi = GetLastError();
    ErrRaw = SrcRawStartA(hService, 2, ArgsA);
    ok(ErrRaw == ErrApi, "raw StartServiceA: %lu, advapi32: %lu\n", ErrRaw, ErrApi);
    ok(ErrRaw != ERROR_INVALID_PARAMETER, "StartServiceA with two strings: %lu\n", ErrRaw);
    ErrRaw = SrcRawStartW(hService, 0, NULL);
    ok(ErrRaw != ERROR_INVALID_PARAMETER, "StartServiceW with no argument: %lu\n", ErrRaw);

    /* the dependency list: advapi32 sends the list with its terminators in its size */
    ok(ChangeServiceConfigW(hService, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL,
                            Deps, NULL, NULL, NULL), "ChangeServiceConfig with dependencies failed: %lu\n", GetLastError());
    pDeps = QueryDependencies(hService, &cch);
    ok(pDeps != NULL && cch == ARRAYSIZE(Deps), "the dependency list read back has %lu characters\n", cch);
    HeapFree(GetProcessHeap(), 0, pDeps);

    /* the same kind of request sent raw, with the exact size, is served; so is the empty list */
    ErrRaw = SrcRawChangeDependencies(hService, One, sizeof(One));
    ok(ErrRaw == ERROR_SUCCESS, "raw change of the dependencies with the exact size: %lu\n", ErrRaw);
    pDeps = QueryDependencies(hService, &cch);
    ok(pDeps != NULL && cch == ARRAYSIZE(One) && !memcmp(pDeps, One, sizeof(One)),
       "the dependency list read back has %lu characters\n", cch);
    HeapFree(GetProcessHeap(), 0, pDeps);
    ok(ChangeServiceConfigW(hService, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL,
                            L"", NULL, NULL, NULL), "ChangeServiceConfig with an empty list failed: %lu\n", GetLastError());
    pDeps = QueryDependencies(hService, &cch);
    ok(pDeps == NULL || cch == 1, "the empty list left dependencies of %lu characters\n", cch);
    HeapFree(GetProcessHeap(), 0, pDeps);

    /* CreateService with a list */
    StringCbPrintfW(Created, sizeof(Created), L"%lsB", g_name);
    {
        SC_HANDLE hNew = CreateServiceW(hScm, Created, NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                                        SERVICE_DEMAND_START, SERVICE_ERROR_IGNORE, g_binary, NULL, NULL, Deps,
                                        NULL, NULL);
        ok(hNew != NULL, "CreateService with dependencies failed: %lu\n", GetLastError());
        if (hNew)
        {
            pDeps = QueryDependencies(hNew, &cch);
            ok(pDeps != NULL && cch == ARRAYSIZE(Deps), "the list of the new service has %lu characters\n", cch);
            HeapFree(GetProcessHeap(), 0, pDeps);
            DeleteService(hNew);
            CloseServiceHandle(hNew);
        }
    }
    /* a group marker with no name between two names: the call succeeds and the two names are what is stored */
    {
        static const WCHAR Lone[] = L"Tcpip\0+\0Afd\0";
        static const CHAR LoneA[] = "Tcpip\0+\0Afd\0";

        ok(ChangeServiceConfigW(hService, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL,
                                Lone, NULL, NULL, NULL), "ChangeServiceConfig with a nameless group marker failed: %lu\n", GetLastError());
        pDeps = QueryDependencies(hService, &cch);
        ok(pDeps != NULL && cch == 11 && !lstrcmpW(pDeps, L"Tcpip") && !lstrcmpW(pDeps + 6, L"Afd"),
           "the list after the nameless group marker has %lu characters\n", cch);
        HeapFree(GetProcessHeap(), 0, pDeps);
        ok(ChangeServiceConfigW(hService, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL,
                                L"", NULL, NULL, NULL), "ChangeServiceConfig with an empty list failed: %lu\n", GetLastError());
        ok(ChangeServiceConfigA(hService, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL,
                                LoneA, NULL, NULL, NULL), "ChangeServiceConfigA with a nameless group marker failed: %lu\n", GetLastError());
        pDeps = QueryDependencies(hService, &cch);
        ok(pDeps != NULL && cch == 11 && !lstrcmpW(pDeps, L"Tcpip") && !lstrcmpW(pDeps + 6, L"Afd"),
           "the list after the nameless group marker (ANSI) has %lu characters\n", cch);
        HeapFree(GetProcessHeap(), 0, pDeps);
    }

    /* the ANSI forms of both calls, which the service controller converts */
    {
        static const CHAR DepsA[] = "Tcpip\0+NitroGroup\0Afd\0";
        CHAR NameA[64];
        SC_HANDLE hNew;

        StringCbPrintfA(NameA, sizeof(NameA), "NitroReq%lu_%luA", GetCurrentProcessId(), GetTickCount());
        hNew = CreateServiceA(hScm, NameA, NULL, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                              SERVICE_ERROR_IGNORE, "C:\\nitro-no-such-dir\\request-checks.exe", NULL, NULL, DepsA,
                              NULL, NULL);
        ok(hNew != NULL, "CreateServiceA with dependencies failed: %lu\n", GetLastError());
        if (hNew)
        {
            pDeps = QueryDependencies(hNew, &cch);
            ok(pDeps != NULL && cch == ARRAYSIZE(Deps), "the list of the new ANSI service has %lu characters\n", cch);
            HeapFree(GetProcessHeap(), 0, pDeps);
            ok(ChangeServiceConfigA(hNew, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL,
                                    "Afd\0\0", NULL, NULL, NULL), "ChangeServiceConfigA with a list failed: %lu\n", GetLastError());
            pDeps = QueryDependencies(hNew, &cch);
            ok(pDeps != NULL && cch == 5 && !lstrcmpW(pDeps, L"Afd"), "the list after ChangeServiceConfigA has %lu characters\n", cch);
            HeapFree(GetProcessHeap(), 0, pDeps);
            DeleteService(hNew);
            CloseServiceHandle(hNew);
        }
    }
    StringCbPrintfW(Created, sizeof(Created), L"%lsC", g_name);
    ErrRaw = SrcRawCreate(hScm, Created, g_binary, One, sizeof(One), &hRaw);
    ok(ErrRaw == ERROR_SUCCESS, "raw CreateService with the exact size: %lu\n", ErrRaw);
    if (hRaw)
    {
        DeleteService((SC_HANDLE)hRaw);
        CloseServiceHandle((SC_HANDLE)hRaw);
    }

    DeleteService(hService);
    CloseServiceHandle(hService);
    CloseServiceHandle(hScm);
}
