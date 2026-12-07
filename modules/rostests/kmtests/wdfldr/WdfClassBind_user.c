/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfClassBind test, user-mode part: a KMDF client whose class extension cannot be loaded
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * wdfclassbind_drv.sys binds to class extensions in its DriverEntry (see WdfClassBind_drv.c): one whose
 * service, KmtNoClass0101, has an image that does not exist, one with no service at all, and the first
 * again. Every bind must fail with an error status and the system must go on running: before the loader
 * checked that the class library had registered, the failed load was dereferenced and the machine stopped
 * (0x7E in WdfVersionBindClass).
 *
 * On i386 a start right after a start whose DriverEntry failed is answered with ERROR_SERVICE_ALREADY_RUNNING
 * and does not run the driver (the image of the failed driver is still loaded); a run of the test that meets
 * this reports it and skips.
 */

#include <kmt_test.h>
#include <strsafe.h>

#define CLASS_SERVICE   L"KmtNoClass0101"
#define CLIENT_SERVICE  L"KmtWdfClassBind"
#define CLIENT_KEY      L"SYSTEM\\CurrentControlSet\\Services\\" CLIENT_SERVICE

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
ReadBindStatus(
    _In_ HKEY Key,
    _In_ PCWSTR Name,
    _Out_ PDWORD Status)
{
    DWORD Type, Size = sizeof(*Status);

    *Status = 0;
    return RegQueryValueExW(Key, Name, NULL, &Type, (PBYTE)Status, &Size);
}

START_TEST(WdfClassBind)
{
    SC_HANDLE Scm, ClassService, ClientService;
    WCHAR DriverPath[MAX_PATH];
    PWCHAR Slash;
    DWORD Error, Status, i;
    HKEY Key;
    static const PCWSTR Values[] = { L"BindStatus1", L"BindStatus2", L"BindStatus3" };
    static const PCSTR Rows[] = { "class service with a missing image", "class without a service", "the first class again" };

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (!Scm)
    {
        ok(0, "OpenSCManager failed with %lu\n", GetLastError());
        return;
    }

    if (!GetModuleFileNameW(NULL, DriverPath, RTL_NUMBER_OF(DriverPath)))
    {
        ok(0, "GetModuleFileName failed with %lu\n", GetLastError());
        CloseServiceHandle(Scm);
        return;
    }
    Slash = wcsrchr(DriverPath, L'\\');
    if (!Slash)
    {
        ok(0, "No directory in %ls\n", DriverPath);
        CloseServiceHandle(Scm);
        return;
    }
    StringCbCopyW(Slash + 1, sizeof(DriverPath) - (Slash + 1 - DriverPath) * sizeof(WCHAR), L"wdfclassbind_drv.sys");

    DeleteServiceByName(Scm, CLIENT_SERVICE);
    DeleteServiceByName(Scm, CLASS_SERVICE);
    DeleteServiceByName(Scm, L"KmtNoSvc0101");

    ClassService = CreateDriverService(Scm, CLASS_SERVICE, L"System32\\drivers\\KmtNoClassImageThatDoesNotExist.sys");
    ClientService = CreateDriverService(Scm, CLIENT_SERVICE, DriverPath);
    if (ClassService && ClientService)
    {
        if (StartServiceW(ClientService, 0, NULL))
        {
            ok(0, "The driver started: its DriverEntry returns a failure status\n");
        }
        else
        {
            Error = GetLastError();
            trace("start of the client returned %lu\n", Error);
            if (Error == ERROR_SERVICE_ALREADY_RUNNING)
            {
                skip(FALSE, "The image of the failed driver of an earlier run is still loaded\n");
            }
            else
            {
                Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, CLIENT_KEY, 0, KEY_QUERY_VALUE, &Key);
                ok_eq_int(Error, ERROR_SUCCESS);
                if (Error == ERROR_SUCCESS)
                {
                    for (i = 0; i < RTL_NUMBER_OF(Values); i++)
                    {
                        Error = ReadBindStatus(Key, Values[i], &Status);
                        ok(Error == ERROR_SUCCESS, "%s: no bind status recorded (%lu): DriverEntry did not get there\n",
                           Rows[i], Error);
                        if (Error == ERROR_SUCCESS)
                        {
                            trace("%s: bind returned 0x%08lx\n", Rows[i], Status);
                            ok(Status >= 0xC0000000UL, "%s: the bind returned 0x%08lx, expected an error status\n",
                               Rows[i], Status);
                        }
                    }
                    RegCloseKey(Key);
                }
            }
        }
    }

    /* Reaching this line is the other half of the test: the machine did not stop */
    ok(1, "the system is still running\n");

    if (ClientService)
        CloseServiceHandle(ClientService);
    if (ClassService)
        CloseServiceHandle(ClassService);
    DeleteServiceByName(Scm, CLIENT_SERVICE);
    DeleteServiceByName(Scm, CLASS_SERVICE);
    CloseServiceHandle(Scm);
}
