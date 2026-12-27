/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A call that reports success has given the data it was asked for
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Calls of the workstation, server and browser services that give one object: a caller reads it after NERR_Success.
 * The errors of the first three calls are those of Windows 10 (19045) in a workgroup. The calls of the browser service
 * are not in its netapi32.
 */

#include <apitest.h>

#include <winsvc.h>
#include <lm.h>
#include <lmbrowsr.h>

#define STATUS_ACCESS_VIOLATION 0xc0000005

typedef NET_API_STATUS (WINAPI *PFN_ENUM_NAMES)(LPCWSTR, int, ULONG, PDWORD, LPWSTR **);
typedef NET_API_STATUS (WINAPI *PFN_JOINABLE_OUS)(LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, DWORD *, LPWSTR **);

static void Check(const char *Name, NET_API_STATUS Status, void *Data)
{
    trace("%s: status %lu, data %p\n", Name, Status, Data);
    ok(Status != NERR_Success || Data != NULL, "%s: success without data\n", Name);
    /* netapi32 looks into the answer of some calls itself and catches its own fault: the data was missing there too */
    ok(Status != STATUS_ACCESS_VIOLATION && Status != ERROR_NOACCESS,
       "%s: netapi32 read data that is not there, status 0x%lx\n", Name, Status);
    if (Status == NERR_Success && Data)
        NetApiBufferFree(Data);
}

static BOOL IsRunning(const WCHAR *Name)
{
    SC_HANDLE Manager, Service;
    SERVICE_STATUS Status;
    BOOL Running = FALSE;

    Manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    Service = Manager ? OpenServiceW(Manager, Name, SERVICE_QUERY_STATUS) : NULL;
    if (Service)
    {
        Running = QueryServiceStatus(Service, &Status) && Status.dwCurrentState == SERVICE_RUNNING;
        CloseServiceHandle(Service);
    }
    if (Manager)
        CloseServiceHandle(Manager);
    return Running;
}

START_TEST(NetCallsWithoutData)
{
    static const DWORD BadLevels[] = { 0, 1, 4, 10, 100, 0xffffffff };
    HMODULE Module = GetModuleHandleW(L"netapi32.dll");
    PFN_ENUM_NAMES pNetEnumerateComputerNames = (PFN_ENUM_NAMES)GetProcAddress(Module, "NetEnumerateComputerNames");
    PFN_JOINABLE_OUS pNetGetJoinableOUs = (PFN_JOINABLE_OUS)GetProcAddress(Module, "NetGetJoinableOUs");
    LPBROWSER_STATISTICS Statistics = NULL;
    NET_API_STATUS Status;
    BYTE *Buffer;
    WCHAR **Names;
    DWORD Count, Level;
    int Type, i;

    for (Level = 2; Level <= 3; Level++)
    {
        /* there is no open file with this number */
        Buffer = NULL;
        Status = NetFileGetInfo(NULL, 0x7ffffff1, Level, &Buffer);
        Check(Level == 2 ? "NetFileGetInfo 2" : "NetFileGetInfo 3", Status, Buffer);
        ok(Status == ERROR_FILE_NOT_FOUND, "NetFileGetInfo %lu: status %lu\n", Level, Status);
    }
    for (i = 0; i < _countof(BadLevels); i++)
    {
        /* the level is checked before the number of the file */
        Buffer = NULL;
        Status = NetFileGetInfo(NULL, 0x7ffffff1, BadLevels[i], &Buffer);
        ok(Status == ERROR_INVALID_LEVEL, "NetFileGetInfo %lu: status %lu\n", BadLevels[i], Status);
        ok(Buffer == NULL, "NetFileGetInfo %lu: data %p\n", BadLevels[i], Buffer);
        if (Status == NERR_Success && Buffer)
            NetApiBufferFree(Buffer);
    }

    /* NetPrimaryComputerName, NetAlternateComputerNames, NetAllComputerNames and the end of the list */
    for (Type = 0; pNetEnumerateComputerNames && Type <= 3; Type++)
    {
        Names = NULL;
        Count = 0;
        Status = pNetEnumerateComputerNames(NULL, Type, 0, &Count, &Names);
        Check("NetEnumerateComputerNames", Status, Names);
        ok(Status == ERROR_NOT_SUPPORTED, "NetEnumerateComputerNames %d: status %lu\n", Type, Status);
        ok(Count == 0, "NetEnumerateComputerNames %d: %lu names\n", Type, Count);
    }

    if (pNetGetJoinableOUs)
    {
        /* nobody can answer for a domain that does not exist */
        Names = NULL;
        Count = 0;
        Status = pNetGetJoinableOUs(NULL, L"nodomain.invalid", NULL, NULL, &Count, &Names);
        ok(Status == ERROR_NO_SUCH_DOMAIN, "NetGetJoinableOUs: status %lu\n", Status);
        ok(Count == 0 && !Names, "NetGetJoinableOUs: %lu names at %p\n", Count, Names);
        if (Status == NERR_Success && Names)
            NetApiBufferFree(Names);
    }

    if (!IsRunning(L"Browser"))
    {
        skip("The browser service does not run\n");
        return;
    }
    Status = I_BrowserQueryStatistics(NULL, &Statistics);
    Check("I_BrowserQueryStatistics", Status, Statistics);
    for (Level = 100; Level <= 101; Level++)
    {
        Buffer = NULL;
        Status = NetBrowserStatisticsGet(NULL, Level, &Buffer);
        Check(Level == 100 ? "NetBrowserStatisticsGet 100" : "NetBrowserStatisticsGet 101", Status, Buffer);
    }
}
