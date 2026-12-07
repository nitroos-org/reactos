/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     IoDriverEntryFail test, user-mode part
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * iodriverentryfail_drv.sys counts its runs in the value RunCount of its own service key and fails its
 * DriverEntry. The image of a driver that failed is not kept: every start right after the failed one must
 * run the driver again and return the same error, and a second service on the same image file must run
 * it too. (A start that is answered with ERROR_SERVICE_ALREADY_RUNNING without running the driver means
 * that the image of the failed driver is still on the loaded module list.)
 */

#include <kmt_test.h>
#include <strsafe.h>

#define SERVICE_A   L"KmtDriverEntryFailA"
#define SERVICE_B   L"KmtDriverEntryFailB"
#define KEY_PREFIX  L"SYSTEM\\CurrentControlSet\\Services\\"

static
VOID
DeleteServiceByName(
    _In_ SC_HANDLE Scm,
    _In_ PCWSTR Name)
{
    SC_HANDLE Service;

    Service = OpenServiceW(Scm, Name, DELETE);
    if (Service)
    {
        DeleteService(Service);
        CloseServiceHandle(Service);
    }
}

static
SC_HANDLE
CreateDriverService(
    _In_ SC_HANDLE Scm,
    _In_ PCWSTR Name,
    _In_ PCWSTR ImagePath)
{
    SC_HANDLE Service;

    Service = CreateServiceW(Scm, Name, NULL, SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER,
                             SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, ImagePath,
                             NULL, NULL, NULL, NULL, NULL);
    ok(Service != NULL, "CreateService(%ls) failed with %lu\n", Name, GetLastError());
    return Service;
}

static
DWORD
ReadRunCount(
    _In_ PCWSTR ServiceName)
{
    WCHAR KeyName[128];
    HKEY Key;
    DWORD Count = 0, Type, Size = sizeof(Count), Error;

    StringCbPrintfW(KeyName, sizeof(KeyName), KEY_PREFIX L"%ls", ServiceName);
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, KeyName, 0, KEY_QUERY_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return 0;
    Error = RegQueryValueExW(Key, L"RunCount", NULL, &Type, (PBYTE)&Count, &Size);
    RegCloseKey(Key);
    return Error == ERROR_SUCCESS ? Count : 0;
}

static
DWORD
StartFailing(
    _In_ SC_HANDLE Service)
{
    BOOL Ret = StartServiceW(Service, 0, NULL);
    DWORD Error = GetLastError();

    ok(!Ret, "The driver started: its DriverEntry returns a failure status\n");
    return Ret ? ERROR_SUCCESS : Error;
}

START_TEST(IoDriverEntryFail)
{
    SC_HANDLE Scm, ServiceA, ServiceB;
    WCHAR DriverPath[MAX_PATH];
    PWCHAR Slash;
    DWORD FirstError, Error, Count, i;

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!Scm)
    {
        ok(0, "OpenSCManager failed with %lu\n", GetLastError());
        return;
    }

    if (!GetModuleFileNameW(NULL, DriverPath, RTL_NUMBER_OF(DriverPath)) ||
        !(Slash = wcsrchr(DriverPath, L'\\')))
    {
        ok(0, "GetModuleFileName failed with %lu\n", GetLastError());
        CloseServiceHandle(Scm);
        return;
    }
    StringCbCopyW(Slash + 1, sizeof(DriverPath) - (Slash + 1 - DriverPath) * sizeof(WCHAR), L"iodriverentryfail_drv.sys");

    DeleteServiceByName(Scm, SERVICE_A);
    DeleteServiceByName(Scm, SERVICE_B);

    ServiceA = CreateDriverService(Scm, SERVICE_A, DriverPath);
    ServiceB = CreateDriverService(Scm, SERVICE_B, DriverPath);
    if (ServiceA && ServiceB)
    {
        /* Three starts in a row of the same service: the driver runs each time and fails the same way */
        FirstError = ERROR_SUCCESS;
        for (i = 1; i <= 3; i++)
        {
            Error = StartFailing(ServiceA);
            Count = ReadRunCount(SERVICE_A);
            trace("start %lu of the first service: error %lu, DriverEntry has run %lu times\n", i, Error, Count);
            ok(Error != ERROR_SERVICE_ALREADY_RUNNING,
               "start %lu returned ERROR_SERVICE_ALREADY_RUNNING without a failed driver being gone\n", i);
            ok_eq_ulong(Count, i);
            if (i == 1)
                FirstError = Error;
            else
                ok_eq_ulong(Error, FirstError);
        }

        /* A second service on the same image file: the driver runs for it too */
        Error = StartFailing(ServiceB);
        Count = ReadRunCount(SERVICE_B);
        trace("start of the second service: error %lu, DriverEntry has run %lu times\n", Error, Count);
        ok(Error != ERROR_SERVICE_ALREADY_RUNNING, "the second service returned ERROR_SERVICE_ALREADY_RUNNING\n");
        ok_eq_ulong(Count, 1);
        ok_eq_ulong(Error, FirstError);

        /* ... and the first one once more, after the second */
        Error = StartFailing(ServiceA);
        Count = ReadRunCount(SERVICE_A);
        ok(Error != ERROR_SERVICE_ALREADY_RUNNING, "the first service returned ERROR_SERVICE_ALREADY_RUNNING\n");
        ok_eq_ulong(Count, 4);
    }

    if (ServiceA)
        CloseServiceHandle(ServiceA);
    if (ServiceB)
        CloseServiceHandle(ServiceB);
    DeleteServiceByName(Scm, SERVICE_A);
    DeleteServiceByName(Scm, SERVICE_B);
    CloseServiceHandle(Scm);
}
