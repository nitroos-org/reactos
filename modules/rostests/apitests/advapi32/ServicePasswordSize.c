/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CreateServiceW and ChangeServiceConfigW take a password of any length the caller gives: none, an
 *              empty one, one character and a long one
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Run as an elevated administrator. The services are made up and removed by the test and never started; the
 * passwords are fixed test text.
 */

#include "precomp.h"

static VOID ChangePassword(SC_HANDLE Service, PCSTR Case, PCWSTR Password)
{
    BOOL Ok;

    SetLastError(0xdeadbeef);
    Ok = ChangeServiceConfigW(Service, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, SERVICE_NO_CHANGE, NULL, NULL, NULL, NULL,
                              NULL, Password, NULL);
    ok(Ok, "ChangeServiceConfigW (%s): %lu\n", Case, GetLastError());
}

static VOID CreateWithPassword(SC_HANDLE Scm, PCWSTR Path, PCSTR Case, PCWSTR Password)
{
    WCHAR Name[48];
    SC_HANDLE Service;

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"svcpwsize%lu_%u", GetCurrentProcessId(), (unsigned)(Password ? wcslen(Password) : 0xffff));
    SetLastError(0xdeadbeef);
    Service = CreateServiceW(Scm, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                             SERVICE_ERROR_IGNORE, Path, NULL, NULL, NULL, NULL, Password);
    ok(Service != NULL, "CreateServiceW (%s): %lu\n", Case, GetLastError());
    if (Service != NULL)
    {
        ok(DeleteService(Service), "DeleteService (%s): %lu\n", Case, GetLastError());
        CloseServiceHandle(Service);
    }
}

START_TEST(ServicePasswordSize)
{
    WCHAR Path[MAX_PATH + 2], Long[128], Name[48];
    SC_HANDLE Scm, Service;
    ULONG i;

    Scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
    if (Scm == NULL)
    {
        skip("OpenSCManagerW failed: %lu (run as an elevated administrator)\n", GetLastError());
        return;
    }

    Path[0] = L'"';
    GetModuleFileNameW(NULL, Path + 1, MAX_PATH);
    StringCchCatW(Path, ARRAYSIZE(Path), L"\"");
    for (i = 0; i < ARRAYSIZE(Long) - 1; i++)
        Long[i] = (WCHAR)(L'A' + (i % 26));
    Long[ARRAYSIZE(Long) - 1] = UNICODE_NULL;

    CreateWithPassword(Scm, Path, "no password", NULL);
    CreateWithPassword(Scm, Path, "empty password", L"");
    CreateWithPassword(Scm, Path, "one character", L"x");
    CreateWithPassword(Scm, Path, "127 characters", Long);

    StringCchPrintfW(Name, ARRAYSIZE(Name), L"svcpwsizechg%lu", GetCurrentProcessId());
    Service = CreateServiceW(Scm, Name, Name, SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START,
                             SERVICE_ERROR_IGNORE, Path, NULL, NULL, NULL, NULL, NULL);
    ok(Service != NULL, "CreateServiceW: %lu\n", GetLastError());
    if (Service != NULL)
    {
        ChangePassword(Service, "one character", L"x");
        ChangePassword(Service, "127 characters", Long);
        ChangePassword(Service, "no password", NULL);
        ChangePassword(Service, "empty password", L"");
        ok(DeleteService(Service), "DeleteService: %lu\n", GetLastError());
        CloseServiceHandle(Service);
    }

    CloseServiceHandle(Scm);
}
