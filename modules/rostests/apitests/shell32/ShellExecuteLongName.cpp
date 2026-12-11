/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ShellExecuteEx with a long name or URL (a stack overflow in SHELL_FindExecutable, a cut command line)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "shelltest.h"
#include <stdio.h>
#include <shlwapi.h>

static BOOL Execute(PCWSTR File)
{
    SHELLEXECUTEINFOW info = { sizeof(info) };

    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpVerb = L"open";
    info.lpFile = File;
    info.nShow = SW_HIDE;
    return ShellExecuteExW(&info);
}

static void FillName(PWSTR Buffer, PCWSTR Prefix, UINT Length)
{
    UINT i, Start = lstrlenW(Prefix);

    lstrcpyW(Buffer, Prefix);
    for (i = Start; i < Length; i++)
        Buffer[i] = L'a' + (i % 20);
    Buffer[Length] = UNICODE_NULL;
}

static BOOL ReadResult(PCWSTR Path, char *Text, DWORD Size)
{
    for (int i = 0; i < 100; i++)
    {
        HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (File != INVALID_HANDLE_VALUE)
        {
            DWORD Read = 0;
            BOOL Ok = ReadFile(File, Text, Size - 1, &Read, NULL);
            CloseHandle(File);
            Text[Read] = 0;
            /* the handler ends the line when it is done */
            if (Ok && Read && strchr(Text, '\n'))
                return TRUE;
        }
        Sleep(100);
    }
    return FALSE;
}

START_TEST(ShellExecuteLongName)
{
    static WCHAR Name[5000];
    static const UINT Lengths[] = { 259, 260, 261, 400, 600, 1000, 1030, 1100, 2000, 4500 };
    WCHAR Result[MAX_PATH], Command[MAX_PATH * 2], Sys[MAX_PATH];
    char Text[6000], Want[6000];
    HKEY Key;
    UINT i;

    /* A name that cannot be a file name: it has to fail, not crash (it overflowed a MAX_PATH buffer) */
    for (i = 0; i < _countof(Lengths); i++)
    {
        BOOL Ret;
        FillName(Name, L"", Lengths[i]);
        SetLastError(0xdeadbeef);
        Ret = Execute(Name);
        ok(!Ret, "length %u: ShellExecuteEx succeeded\n", Lengths[i]);
    }

    /* A protocol handler: the whole URL reaches it, however long (the command line was cut at 1024 characters) */
    GetSystemDirectoryW(Sys, _countof(Sys));
    GetTempPathW(_countof(Result), Result);
    lstrcatW(Result, L"shexlong.txt");
    swprintf(Command, _countof(Command), L"\"%ls\\cmd.exe\" /c echo %%1>\"%ls\"", Sys, Result);

    SHDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\nitroshlong");
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\nitroshlong\\shell\\open\\command", 0, NULL, 0,
                        KEY_ALL_ACCESS, NULL, &Key, NULL) != ERROR_SUCCESS)
    {
        skip("Cannot register the test protocol\n");
        return;
    }
    RegSetValueExW(Key, NULL, 0, REG_SZ, (const BYTE *)Command, (lstrlenW(Command) + 1) * sizeof(WCHAR));
    RegCloseKey(Key);
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\nitroshlong", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExW(Key, L"URL Protocol", 0, REG_SZ, (const BYTE *)L"", sizeof(WCHAR));
        RegCloseKey(Key);
    }

    for (i = 0; i < _countof(Lengths); i++)
    {
        UINT k, Length = Lengths[i];
        BOOL Ret;

        if (Length < 20 || Length > 2100)
            continue;
        FillName(Name, L"nitroshlong:", Length);
        DeleteFileW(Result);
        Ret = Execute(Name);
        ok(Ret, "URL of %u characters: ShellExecuteEx failed, error %lu\n", Length, GetLastError());
        if (!Ret)
            continue;
        if (!ReadResult(Result, Text, sizeof(Text)))
        {
            ok(0, "URL of %u characters: the handler wrote nothing\n", Length);
            continue;
        }
        for (k = 0; k < Length; k++)
            Want[k] = (char)Name[k];
        Want[k] = 0;
        /* the handler's echo ends the line with CR LF */
        while (strlen(Text) && (Text[strlen(Text) - 1] == '\n' || Text[strlen(Text) - 1] == '\r'))
            Text[strlen(Text) - 1] = 0;
        ok(!strcmp(Text, Want), "URL of %u characters: the handler saw %u characters\n", Length, (UINT)strlen(Text));
    }

    SHDeleteKeyW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Classes\\nitroshlong");
    DeleteFileW(Result);
}
