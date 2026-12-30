/*
 * PROJECT:     ReactOS kernel-mode tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WdfDeviceSecurity test, user-mode part: the devices of a KMDF driver have the security it asked for
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The driver (WdfDeviceSecurity_drv.c) creates one device for administrators, one that everyone may read and one that
 * nobody in user mode may open, three with other strings, and a named function device without a string, which has the
 * default access of its type. The accesses of a standard user are those of a thread that impersonates a token of the
 * administrator without the Administrators group. The driver stays loaded: a KMDF driver image is not stopped on request.
 */

#include <kmt_test.h>
#include <strsafe.h>

#define SERVICE_NAME L"KmtWdfDevSec"

static
DWORD
TryOpen(
    _In_ PCWSTR Name,
    _In_ DWORD Access)
{
    WCHAR Path[64];
    HANDLE Device;

    StringCbPrintfW(Path, sizeof(Path), L"\\\\.\\%ls", Name);
    Device = CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (Device == INVALID_HANDLE_VALUE)
        return GetLastError();
    CloseHandle(Device);
    return ERROR_SUCCESS;
}

/* The caller's token with the Administrators group for deny only and without privileges */
static
HANDLE
StandardUserToken(VOID)
{
    BYTE Buffer[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(Buffer);
    SID_AND_ATTRIBUTES Disable = { Buffer, 0 };
    HANDLE Token, Restricted = NULL, Impersonation = NULL;

    if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Buffer, &Size))
        return NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Token))
        return NULL;
    if (CreateRestrictedToken(Token, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &Restricted))
    {
        DuplicateTokenEx(Restricted, TOKEN_IMPERSONATE | TOKEN_QUERY, NULL, SecurityImpersonation, TokenImpersonation,
                         &Impersonation);
        CloseHandle(Restricted);
    }
    CloseHandle(Token);
    return Impersonation;
}

START_TEST(WdfDeviceSecurity)
{
    static const struct
    {
        PCWSTR Name;
        DWORD Access;
        DWORD Administrator;
        DWORD User;
    } Tests[] =
    {
        { L"KmtWdfAdmins",  GENERIC_READ,                 ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfAdmins",  GENERIC_READ | GENERIC_WRITE, ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfReaders", GENERIC_READ,                 ERROR_SUCCESS,       ERROR_SUCCESS },
        { L"KmtWdfReaders", GENERIC_READ | GENERIC_WRITE, ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfKernel",  GENERIC_READ,                 ERROR_ACCESS_DENIED, ERROR_ACCESS_DENIED },
        { L"KmtWdfKernel",  GENERIC_WRITE,                ERROR_ACCESS_DENIED, ERROR_ACCESS_DENIED },
        /* A name below the device has the security of the device */
        { L"KmtWdfAdmins\\Below",  GENERIC_READ,          ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfAdmins\\Below",  FILE_READ_ATTRIBUTES,  ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfReaders\\Below", GENERIC_READ,          ERROR_SUCCESS,       ERROR_SUCCESS },
        { L"KmtWdfReaders\\Below", GENERIC_WRITE,         ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfKernel\\Below",  GENERIC_READ,          ERROR_ACCESS_DENIED, ERROR_ACCESS_DENIED },
        { L"KmtWdfUmdf",    GENERIC_READ | GENERIC_WRITE, ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfUmdf",    GENERIC_READ,                 ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfDomain",  GENERIC_READ | GENERIC_WRITE, ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfDomain",  GENERIC_READ,                 ERROR_SUCCESS,       ERROR_SUCCESS },
        { L"KmtWdfUnread",  GENERIC_READ | GENERIC_WRITE, ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfUnread",  GENERIC_READ,                 ERROR_SUCCESS,       ERROR_ACCESS_DENIED },
        { L"KmtWdfDefault", GENERIC_READ,                 ERROR_SUCCESS,       ERROR_SUCCESS },
        { L"KmtWdfDefault", GENERIC_READ | GENERIC_WRITE, ERROR_SUCCESS,       ERROR_SUCCESS },
    };
    WCHAR DriverPath[MAX_PATH];
    SC_HANDLE Scm, Service;
    DWORD Error, Results[RTL_NUMBER_OF(Tests)];
    PWCHAR Slash;
    HANDLE Token;
    ULONG i;

    GetModuleFileNameW(NULL, DriverPath, RTL_NUMBER_OF(DriverPath));
    Slash = wcsrchr(DriverPath, L'\\');
    if (!Slash)
        return;
    StringCbCopyW(Slash + 1, sizeof(DriverPath) - (Slash + 1 - DriverPath) * sizeof(WCHAR), L"wdfdevicesecurity_drv.sys");

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    ok(Scm != NULL, "OpenSCManager failed with %lu\n", GetLastError());
    if (!Scm)
        return;
    Service = CreateServiceW(Scm, SERVICE_NAME, NULL, SERVICE_ALL_ACCESS, SERVICE_KERNEL_DRIVER, SERVICE_DEMAND_START,
                             SERVICE_ERROR_NORMAL, DriverPath, NULL, NULL, NULL, NULL, NULL);
    if (!Service && GetLastError() == ERROR_SERVICE_EXISTS)
        Service = OpenServiceW(Scm, SERVICE_NAME, SERVICE_ALL_ACCESS);
    /* An earlier run has left the driver loaded and its service marked for deletion: the devices are there */
    Error = Service ? ERROR_SUCCESS : GetLastError();
    ok(Error == ERROR_SUCCESS || Error == ERROR_SERVICE_MARKED_FOR_DELETE, "CreateService failed with %lu\n", Error);
    if (Service)
    {
        Error = StartServiceW(Service, 0, NULL) ? ERROR_SUCCESS : GetLastError();
        ok(Error == ERROR_SUCCESS || Error == ERROR_SERVICE_ALREADY_RUNNING, "StartService failed with %lu\n", Error);
        DeleteService(Service);
        CloseServiceHandle(Service);
    }

    if (Error == ERROR_SUCCESS || Error == ERROR_SERVICE_ALREADY_RUNNING || Error == ERROR_SERVICE_MARKED_FOR_DELETE)
    {
        for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
        {
            Error = TryOpen(Tests[i].Name, Tests[i].Access);
            ok(Error == Tests[i].Administrator, "%ls, access 0x%lx, administrator: error %lu\n", Tests[i].Name,
               Tests[i].Access, Error);
        }

        Token = StandardUserToken();
        ok(Token != NULL, "No token, error %lu\n", GetLastError());
        if (Token)
        {
            ok(ImpersonateLoggedOnUser(Token), "ImpersonateLoggedOnUser failed with %lu\n", GetLastError());
            for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
                Results[i] = TryOpen(Tests[i].Name, Tests[i].Access);
            RevertToSelf();
            CloseHandle(Token);
            for (i = 0; i < RTL_NUMBER_OF(Tests); i++)
            {
                ok(Results[i] == Tests[i].User, "%ls, access 0x%lx, user: error %lu\n", Tests[i].Name, Tests[i].Access,
                   Results[i]);
            }
        }
    }
    CloseServiceHandle(Scm);
}
