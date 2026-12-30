/*
 * PROJECT:         ReactOS API tests
 * LICENSE:         GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:         Tests for the NtSetDefaultLocale API
 * COPYRIGHT:       Copyright 2023 George Bișoc <george.bisoc@reactos.org>
 */

#include "precomp.h"

#include <winreg.h>

#define LANGUAGE_KEY L"System\\CurrentControlSet\\Control\\Nls\\Language"

/* The value the machine has stored as its default locale */
static BOOL
GetStoredSystemLocale(
    _Out_writes_(Chars) PWSTR Text,
    _In_ ULONG Chars)
{
    HKEY Key;
    DWORD Type = 0, Size = (Chars - 1) * sizeof(WCHAR);
    LONG Error;

    Text[0] = UNICODE_NULL;
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, LANGUAGE_KEY, 0, KEY_QUERY_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
        return FALSE;
    Error = RegQueryValueExW(Key, L"Default", NULL, &Type, (LPBYTE)Text, &Size);
    RegCloseKey(Key);
    if (Error != ERROR_SUCCESS || Type != REG_SZ)
        return FALSE;
    Text[Size / sizeof(WCHAR)] = UNICODE_NULL;
    return TRUE;
}

/*
 * The locale of the machine is changed by a caller that may write the key of the machine, and by no other:
 * a token that the key refuses the write gets the refusal and nothing changes; this process, if the key lets
 * it write, changes the locale and puts the old one back.
 */
static void
TestSystemLocaleAccess(void)
{
    static const LCID Candidates[] = { 0x0409, 0x0809, 0x0407, 0x040C };
    WCHAR Before[32], Now[32], Expected[32];
    LCID Old = 0, Current = 0, Other = 0;
    HANDLE Token = NULL, Restricted = NULL, Impersonation = NULL;
    UCHAR WorldBuffer[SECURITY_MAX_SID_SIZE];
    SID_AND_ATTRIBUTES Restricting;
    DWORD Cb = sizeof(WorldBuffer);
    NTSTATUS Status;
    HKEY Key;
    LONG Error;
    ULONG i;

    Status = NtQueryDefaultLocale(FALSE, &Old);
    ok_ntstatus(Status, STATUS_SUCCESS);
    if (!NT_SUCCESS(Status) || !GetStoredSystemLocale(Before, RTL_NUMBER_OF(Before)))
    {
        skip("The default locale of the machine cannot be read\n");
        return;
    }
    for (i = 0; i < RTL_NUMBER_OF(Candidates); i++)
    {
        if (Candidates[i] != Old)
        {
            Other = Candidates[i];
            break;
        }
    }

    /* A token restricted to Everyone, without privileges */
    Restricting.Sid = (PSID)WorldBuffer;
    Restricting.Attributes = 0;
    if (!CreateWellKnownSid(WinWorldSid, NULL, Restricting.Sid, &Cb) ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY, &Token) ||
        !CreateRestrictedToken(Token, DISABLE_MAX_PRIVILEGE, 0, NULL, 0, NULL, 1, &Restricting, &Restricted) ||
        !DuplicateToken(Restricted, SecurityImpersonation, &Impersonation) ||
        !SetThreadToken(NULL, Impersonation))
    {
        skip("No restricted token (%lu)\n", GetLastError());
    }
    else
    {
        /* What the key itself answers this token */
        Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, LANGUAGE_KEY, 0, KEY_SET_VALUE, &Key);
        if (Error == ERROR_SUCCESS)
        {
            RegCloseKey(Key);
            RevertToSelf();
            skip("The key lets the restricted token write\n");
        }
        else
        {
            ok(Error == ERROR_ACCESS_DENIED, "RegOpenKeyExW gave %ld\n", Error);
            Status = NtSetDefaultLocale(FALSE, Other);
            ok_ntstatus(Status, STATUS_ACCESS_DENIED);
            Status = NtSetDefaultLocale(FALSE, Old);
            ok_ntstatus(Status, STATUS_ACCESS_DENIED);
            ok(RevertToSelf(), "RevertToSelf failed (%lu)\n", GetLastError());

            Status = NtQueryDefaultLocale(FALSE, &Current);
            ok_ntstatus(Status, STATUS_SUCCESS);
            ok(Current == Old, "The locale of the machine is 0x%lx, was 0x%lx\n", Current, Old);
            ok(GetStoredSystemLocale(Now, RTL_NUMBER_OF(Now)) && !wcscmp(Now, Before),
               "The stored locale is '%ls', was '%ls'\n", Now, Before);
        }
    }
    if (Impersonation)
        CloseHandle(Impersonation);
    if (Restricted)
        CloseHandle(Restricted);
    if (Token)
        CloseHandle(Token);

    /* This process: only if the key lets it write */
    Error = RegOpenKeyExW(HKEY_LOCAL_MACHINE, LANGUAGE_KEY, 0, KEY_SET_VALUE, &Key);
    if (Error != ERROR_SUCCESS)
    {
        Status = NtSetDefaultLocale(FALSE, Old);
        ok_ntstatus(Status, STATUS_ACCESS_DENIED);
        skip("This process may not write the key (%ld)\n", Error);
        return;
    }

    Status = NtSetDefaultLocale(FALSE, Other);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        /* Not an installed locale: the one the machine has is */
        Other = Old;
        Status = NtSetDefaultLocale(FALSE, Other);
    }
    ok_ntstatus(Status, STATUS_SUCCESS);
    Current = 0;
    Status = NtQueryDefaultLocale(FALSE, &Current);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Current == Other, "The locale of the machine is 0x%lx, expected 0x%lx\n", Current, Other);
    StringCbPrintfW(Expected, sizeof(Expected), L"%04lx", Other & 0xFFFF);
    ok(GetStoredSystemLocale(Now, RTL_NUMBER_OF(Now)) && !wcscmp(Now, Expected),
       "The stored locale is '%ls', expected '%ls'\n", Now, Expected);

    /* The old one back, and the stored text exactly as it was */
    Status = NtSetDefaultLocale(FALSE, Old);
    ok_ntstatus(Status, STATUS_SUCCESS);
    Error = RegSetValueExW(Key, L"Default", 0, REG_SZ, (const BYTE *)Before,
                           (DWORD)((wcslen(Before) + 1) * sizeof(WCHAR)));
    ok(Error == ERROR_SUCCESS, "RegSetValueExW gave %ld\n", Error);
    RegCloseKey(Key);
    Current = 0;
    Status = NtQueryDefaultLocale(FALSE, &Current);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok(Current == Old, "The locale of the machine is 0x%lx, was 0x%lx\n", Current, Old);
    ok(GetStoredSystemLocale(Now, RTL_NUMBER_OF(Now)) && !wcscmp(Now, Before),
       "The stored locale is '%ls', was '%ls'\n", Now, Before);
}

START_TEST(NtSetDefaultLocale)
{
    NTSTATUS Status, ExpectedStatus;

    if (GetNTVersion() >= _WIN32_WINNT_WIN10)
    {
        ExpectedStatus = STATUS_SUCCESS;
    }
    else if (GetNTVersion() >= _WIN32_WINNT_VISTA)
    {
        ExpectedStatus = STATUS_OBJECT_NAME_NOT_FOUND;
    }
    else
    {
        ExpectedStatus = STATUS_INVALID_PARAMETER;
    }

    Status = NtSetDefaultLocale(TRUE, 0xffffffff);
    ok_ntstatus(Status, ExpectedStatus);

    Status = NtSetDefaultLocale(TRUE, 0xfffffffe);
    ok_ntstatus(Status, ExpectedStatus);

    Status = NtSetDefaultLocale(TRUE, 0x7fffffff);
    ok_ntstatus(Status, ExpectedStatus);

    Status = NtSetDefaultLocale(TRUE, 0x7ffffffe);
    ok_ntstatus(Status, ExpectedStatus);

    Status = NtSetDefaultLocale(TRUE, 0x80000000);
    ok_ntstatus(Status, ExpectedStatus);

    Status = NtSetDefaultLocale(TRUE, 0x80000001);
    ok_ntstatus(Status, ExpectedStatus);

    Status = NtSetDefaultLocale(TRUE, 0x10000);
    ok_ntstatus(Status, ExpectedStatus);

    if (GetNTVersion() >= _WIN32_WINNT_WIN10)
    {
        ExpectedStatus = STATUS_SUCCESS;
    }
    else
    {
        ExpectedStatus = STATUS_OBJECT_NAME_NOT_FOUND;
    }

    Status = NtSetDefaultLocale(TRUE, 1);
    ok_ntstatus(Status, STATUS_OBJECT_NAME_NOT_FOUND);

    Status = NtSetDefaultLocale(TRUE, 0x0C);
    ok_ntstatus(Status, STATUS_OBJECT_NAME_NOT_FOUND);

    Status = NtSetDefaultLocale(TRUE, 0x1000);
    ok_ntstatus(Status, STATUS_OBJECT_NAME_NOT_FOUND);

    TestSystemLocaleAccess();
}
