/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     netsh interface ipv6 set privacy and set global randomizeidentifiers keep their settings where
 *              Windows keeps them: the default value of
 *              HKLM\SYSTEM\CurrentControlSet\Control\Nsi\{eb004a01-9b1a-11d4-9123-0050047759bc}\6, a REG_BINARY of
 *              280 bytes (measured on Windows 10.0.19045, 2026-12-10): dword 0 = UseTemporaryAddresses (1 or 0),
 *              4 = MaxRandomTime, 8 = MaxValidLifetime, 12 = MaxPreferredLifetime, 16 = duplicate address detection
 *              attempts, 20 = RegenerateTime (seconds), byte 113 = RandomizeIdentifiers. A field that was never
 *              set is ff, and a netsh change writes only the fields it was given. Nothing is kept under
 *              Services\Tcpip6\Parameters.
 *              VERIFY ON ORACLE (not measured, so not tested): the other bytes of the blob, a blob shorter or
 *              longer than 280 bytes, and the moment the write is visible after the command (2 to 20 s on Windows).
 *              The values are put back at the end.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <winreg.h>
#include <stdio.h>

#define NSI_KEY     L"SYSTEM\\CurrentControlSet\\Control\\Nsi\\{eb004a01-9b1a-11d4-9123-0050047759bc}\\6"
#define PARAMETERS  L"SYSTEM\\CurrentControlSet\\Services\\Tcpip6\\Parameters"
#define SIZE        280

static BOOL ReadBlob(BYTE *Blob)
{
    HKEY Key;
    DWORD Size = SIZE, Type = 0;
    BOOL Found = FALSE;

    memset(Blob, 0xff, SIZE);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, NSI_KEY, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExW(Key, NULL, NULL, &Type, Blob, &Size) == ERROR_SUCCESS && Type == REG_BINARY)
        Found = TRUE;
    else
        memset(Blob, 0xff, SIZE);
    RegCloseKey(Key);
    return Found;
}

static void PutBlob(BOOL Found, const BYTE *Blob)
{
    HKEY Key;

    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, NSI_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &Key, NULL) != ERROR_SUCCESS)
        return;
    if (Found)
        RegSetValueExW(Key, NULL, 0, REG_BINARY, Blob, SIZE);
    else
        RegDeleteValueW(Key, NULL);
    RegCloseKey(Key);
}

static DWORD Dword(const BYTE *Blob, DWORD Offset)
{
    DWORD Value;

    memcpy(&Value, Blob + Offset, sizeof(Value));
    return Value;
}

/* Runs a command line through cmd with its output in a file; returns the exit code or -1 */
static LONG Run(PCWSTR Command, PCWSTR OutFile)
{
    WCHAR Line[512];
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    DWORD Code = (DWORD)-1;

    _snwprintf(Line, ARRAYSIZE(Line), L"cmd.exe /c %s > \"%s\" 2>&1", Command, OutFile);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (!CreateProcessW(NULL, Line, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
        return -1;
    if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &Code);
    else
        TerminateProcess(pi.hProcess, 99);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (LONG)Code;
}

static BOOL FileHas(PCWSTR File, const char *Text)
{
    char Buffer[4096];
    DWORD Read = 0;
    HANDLE h = CreateFileW(File, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    ReadFile(h, Buffer, sizeof(Buffer) - 1, &Read, NULL);
    CloseHandle(h);
    Buffer[Read] = 0;
    return strstr(Buffer, Text) != NULL;
}

static BOOL ValueExists(PCWSTR Name)
{
    HKEY Key;
    BOOL Found = FALSE;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, PARAMETERS, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
        return FALSE;
    Found = RegQueryValueExW(Key, Name, NULL, NULL, NULL, NULL) == ERROR_SUCCESS;
    RegCloseKey(Key);
    return Found;
}

START_TEST(Ipv6PrivacyStore)
{
    BYTE Before[SIZE], After[SIZE];
    BOOL Had;
    WCHAR Out[MAX_PATH];
    LONG Code;
    int i;
    static const PCWSTR Old[] = {L"UseTemporaryAddresses", L"MaxDadAttempts", L"MaxValidLifetime",
                                 L"MaxPreferredLifetime", L"RegenerateTime", L"MaxRandomTime",
                                 L"RandomizeIdentifiers"};
    BOOL OldBefore[ARRAYSIZE(Old)];

    GetTempPathW(MAX_PATH, Out);
    wcscat(Out, L"ipv6privacystore.txt");

    Code = Run(L"netsh interface ipv6 show privacy", Out);
    if (Code != 0)
    {
        skip("netsh interface ipv6 show privacy: %ld\n", Code);
        return;
    }

    Had = ReadBlob(Before);
    for (i = 0; i < ARRAYSIZE(Old); i++)
        OldBefore[i] = ValueExists(Old[i]);

    Code = Run(L"netsh interface ipv6 set privacy state=disabled maxdadattempts=5 maxvalidlifetime=3d", Out);
    ok(Code == 0, "set privacy: %ld\n", Code);
    ReadBlob(After);
    ok(Dword(After, 0) == 0, "UseTemporaryAddresses field %lx\n", Dword(After, 0));
    ok(Dword(After, 16) == 5, "attempts field %lx\n", Dword(After, 16));
    ok(Dword(After, 8) == 3 * 24 * 3600, "MaxValidLifetime field %lx\n", Dword(After, 8));
    ok(Dword(After, 4) == Dword(Before, 4), "MaxRandomTime field changed: %lx -> %lx\n", Dword(Before, 4), Dword(After, 4));
    ok(Dword(After, 12) == Dword(Before, 12), "MaxPreferredLifetime field changed: %lx -> %lx\n", Dword(Before, 12), Dword(After, 12));
    ok(Dword(After, 20) == Dword(Before, 20), "RegenerateTime field changed: %lx -> %lx\n", Dword(Before, 20), Dword(After, 20));
    ok(After[113] == Before[113], "RandomizeIdentifiers byte changed: %x -> %x\n", Before[113], After[113]);

    Run(L"netsh interface ipv6 show privacy", Out);
    ok(FileHas(Out, "disabled"), "show privacy does not say disabled\n");
    ok(FileHas(Out, ": 5"), "show privacy does not show 5 attempts\n");

    Code = Run(L"netsh interface ipv6 set global randomizeidentifiers=disabled", Out);
    ok(Code == 0, "set global: %ld\n", Code);
    ReadBlob(After);
    ok(After[113] == 0, "RandomizeIdentifiers byte %x\n", After[113]);
    ok(Dword(After, 0) == 0 && Dword(After, 16) == 5, "the privacy fields changed by set global\n");

    for (i = 0; i < ARRAYSIZE(Old); i++)
        ok(ValueExists(Old[i]) == OldBefore[i], "Tcpip6\\Parameters\\%ls was %s\n", Old[i], OldBefore[i] ? "there" : "absent");

    PutBlob(Had, Before);
    DeleteFileW(Out);
}
