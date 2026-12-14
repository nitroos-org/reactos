/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the state the service manager reports for a file system driver that it did not load itself
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The file system recognizer loads the driver of the system volume while the system starts, not the service manager.
 * On Windows 10 such a driver is reported as running (exit code 0, stop accepted) by QueryServiceStatus,
 * QueryServiceStatusEx and EnumServicesStatusEx, as it is for a driver the service manager started. Only queries are made.
 */

#include "precomp.h"

static const WCHAR *SystemVolumeService(VOID)
{
    WCHAR Root[MAX_PATH], Fs[32];

    if (!GetSystemDirectoryW(Root, ARRAYSIZE(Root)) || Root[1] != L':')
        return NULL;
    Root[2] = L'\\';
    Root[3] = UNICODE_NULL;
    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, Fs, ARRAYSIZE(Fs)))
        return NULL;
    if (!_wcsicmp(Fs, L"NTFS"))
        return L"Ntfs";
    if (!_wcsicmp(Fs, L"FAT") || !_wcsicmp(Fs, L"FAT32"))
        return L"fastfat";
    return NULL;
}

START_TEST(ServiceLoadedDriverStatus)
{
    const WCHAR *Name = SystemVolumeService();
    SC_HANDLE hScm, hService;
    SERVICE_STATUS Status;
    SERVICE_STATUS_PROCESS Process;
    DWORD Needed, Returned, Resume, i;
    BYTE Buffer[64 * 1024];
    LPENUM_SERVICE_STATUS_PROCESSW Entries = (LPENUM_SERVICE_STATUS_PROCESSW)Buffer;
    BOOL Ret, Found = FALSE;

    if (!Name)
    {
        skip("the system volume is not NTFS or FAT\n");
        return;
    }

    hScm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ENUMERATE_SERVICE);
    ok(hScm != NULL, "OpenSCManagerW failed, error %lu\n", GetLastError());
    if (!hScm)
        return;

    hService = OpenServiceW(hScm, Name, SERVICE_QUERY_STATUS);
    if (!hService)
    {
        skip("no service %ls, error %lu\n", Name, GetLastError());
        CloseServiceHandle(hScm);
        return;
    }

    memset(&Status, 0xcc, sizeof(Status));
    Ret = QueryServiceStatus(hService, &Status);
    ok(Ret, "QueryServiceStatus failed, error %lu\n", GetLastError());
    ok(Status.dwServiceType == SERVICE_FILE_SYSTEM_DRIVER, "%ls: type 0x%lx\n", Name, Status.dwServiceType);
    ok(Status.dwCurrentState == SERVICE_RUNNING, "%ls: state %lu, expected running\n", Name, Status.dwCurrentState);
    ok(Status.dwWin32ExitCode == ERROR_SUCCESS, "%ls: exit code %lu\n", Name, Status.dwWin32ExitCode);
    ok(Status.dwServiceSpecificExitCode == 0, "%ls: specific exit code %lu\n", Name, Status.dwServiceSpecificExitCode);
    ok(Status.dwControlsAccepted & SERVICE_ACCEPT_STOP, "%ls: controls 0x%lx\n", Name, Status.dwControlsAccepted);

    memset(&Process, 0xcc, sizeof(Process));
    Ret = QueryServiceStatusEx(hService, SC_STATUS_PROCESS_INFO, (LPBYTE)&Process, sizeof(Process), &Needed);
    ok(Ret, "QueryServiceStatusEx failed, error %lu\n", GetLastError());
    ok(Process.dwCurrentState == SERVICE_RUNNING, "%ls: Ex state %lu, expected running\n", Name, Process.dwCurrentState);
    ok(Process.dwWin32ExitCode == ERROR_SUCCESS, "%ls: Ex exit code %lu\n", Name, Process.dwWin32ExitCode);
    ok(Process.dwProcessId == 0, "%ls: Ex process id %lu\n", Name, Process.dwProcessId);

    Resume = 0;
    Ret = EnumServicesStatusExW(hScm, SC_ENUM_PROCESS_INFO, SERVICE_FILE_SYSTEM_DRIVER, SERVICE_STATE_ALL,
                                Buffer, sizeof(Buffer), &Needed, &Returned, &Resume, NULL);
    ok(Ret, "EnumServicesStatusExW failed, error %lu\n", GetLastError());
    for (i = 0; Ret && i < Returned; i++)
    {
        if (!_wcsicmp(Entries[i].lpServiceName, Name))
        {
            Found = TRUE;
            ok(Entries[i].ServiceStatusProcess.dwCurrentState == SERVICE_RUNNING,
               "%ls: enumerated state %lu, expected running\n", Name, Entries[i].ServiceStatusProcess.dwCurrentState);
        }
    }
    ok(Found, "%ls was not enumerated\n", Name);

    CloseServiceHandle(hService);
    CloseServiceHandle(hScm);
}
